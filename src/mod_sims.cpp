// mod_sims.cpp -- cloth physics files (.sim_pc) in mod packfiles.
//
// SR3 only registers sims that are files of preload_rigs (or a DLC); containers can't carry one, so new physics items need
// their .sim_pc registered globally. Every .sim_pc in a mounted mod packfile (loose mod folders included, compressed packs
// too) is registered, in mod priority order: the first copy of a name wins; vanilla / DLC names can't be replaced.
// Registered through the game's FUN_0073FAB0 (insert + relocate in place) right after preload_rigs (mid hook 0x0070F026);
// each file gets its own never-freed 16-aligned buffer, because the registry keeps pointing at it.
// The game's registry holds 384 and is nearly full (376 used); LimitAdjuster replaces it with a bigger one
// ([Customization] ClothSims). Without that, what doesn't fit is left out and logged.

#include "content.h"
#include "safetyhook.hpp"
#include <malloc.h>

static const DWORD SIM_MAP = 0x04953880, SIM_N = 0x180;
static const DWORD ADDR_SIM_REGISTER = 0x0073FAB0;        // cdecl(name w/o ext, 0, data, size, 0, 0)
static const DWORD ADDR_PRELOAD_RIGS_DONE = 0x0070F026;   // FUN_0070EFE0 after preload_rigs: push ebx/ebp/esi
static const BYTE BYTES_SIM_REGISTER[] = {0x83, 0xEC, 0x48, 0xA1, 0xCC, 0xC9, 0x74, 0x04};
static const BYTE BYTES_PRELOAD_RIGS_DONE[] = {0x53, 0x55, 0x56};

// ---- the registry: LimitAdjuster's (capacity 0 = off), or the game's hash map ----
static int (__cdecl* g_Find)(const char* key);
static DWORD (__cdecl* g_Count)();
static DWORD g_Cap;

static void PickRegistry()
{
    auto cap = (DWORD (__cdecl*)())AdjusterFn("SrttLimits_SimCapacity");
    g_Find = (int (__cdecl*)(const char*))AdjusterFn("SrttLimits_SimFind");
    g_Count = (DWORD (__cdecl*)())AdjusterFn("SrttLimits_SimCount");
    g_Cap = cap && g_Find && g_Count ? cap() : 0;
}

// the game's map: +0 vtable, +4 u16 free head, +6 u16 bucket[N], +6+2N u16 next[N], +0x1208 names (0x40 each)
static DWORD GameMapFree()
{
    const WORD* next = (const WORD*)(SIM_MAP + 6 + 2 * SIM_N);
    DWORD free = 0;
    for (WORD i = *(const WORD*)(SIM_MAP + 4); i < SIM_N && free <= SIM_N; i = next[i]) free++;
    return free > SIM_N ? 0 : free;
}

// the key the game looks sims up by (FUN_007412C0): at most 27 characters of the name
static bool Registered(const char* name)
{
    char key[0x1C];
    strncpy(key, name, 0x1B);
    key[0x1B] = 0;
    if (g_Cap) return g_Find(key) >= 0;
    for (DWORD s = 0; s < SIM_N; s++)
    {
        const char* n = (const char*)(SIM_MAP + 0x1208 + s * 0x40);
        if (n[0] && _stricmp(n, key) == 0) return true;
    }
    return false;
}

static SafetyHookMid g_ModSimsHook;
static bool g_ModSimsDone;

struct SimCounts { int ok, dup, bad, full; };

static void __cdecl RegisterModSim(void* ctx, const char* file, const char* source, const void* data, DWORD size)
{
    SimCounts& n = *(SimCounts*)ctx;
    std::string name(file, strlen(file) - 7);         // without .sim_pc
    if (size < 0x40 || *(const DWORD*)data != 2)
    {
        Log("  mod sim %s: not an SR3 .sim_pc (version %u, %u bytes) -- skipped", source, size >= 4 ? *(const DWORD*)data : 0, size);
        n.bad++;
        return;
    }
    if (Registered(name.c_str()))
    {
        Log("  mod sim %s: name already registered (game or higher-priority mod) -- skipped", source);
        n.dup++;
        return;
    }
    if (!g_Cap && GameMapFree() == 0)                 // LimitAdjuster's registry grows by itself
    {
        Log("  mod sim %s: the game has no room for more physics files -- skipped (LimitAdjuster.asi makes room)", source);
        n.full++;
        return;
    }
    void* buf = _aligned_malloc(size, 16);            // never freed: the registry points here
    if (!buf) { n.bad++; return; }
    memcpy(buf, data, size);
    ((void(__cdecl*)(const char*, int, void*, DWORD, int, int))ADDR_SIM_REGISTER)(name.c_str(), 0, buf, size, 0, 0);
    bool done = Registered(name.c_str());
    if (!done) Log("  mod sim %s (%u bytes): FAILED", source, size);
    (done ? n.ok : n.bad)++;
}

static void RegisterModSims(SafetyHookContext&)
{
    if (g_ModSimsDone) return;
    g_ModSimsDone = true;
    PickRegistry();
    SimCounts n = {};
    ForEachModFile(".sim_pc", RegisterModSim, &n);
    if (n.ok + n.dup + n.bad + n.full == 0) return;
    Log("mod sims: %d registered, %d already existing, %d failed, %d without room; registry %u/%u", n.ok, n.dup, n.bad, n.full,
        g_Cap ? g_Count() : SIM_N - GameMapFree(), g_Cap ? g_Cap : SIM_N);
}

void InstallModSims()
{
    if (*(const BYTE*)ADDR_PRELOAD_RIGS_DONE == 0xE9)       // a jump: hooked before us
    {
        Log("  mod sims: another plugin already hooked this (an older LimitAdjuster.asi? update it) -- not loaded");
        return;
    }
    if (!Matches(ADDR_SIM_REGISTER, BYTES_SIM_REGISTER, sizeof BYTES_SIM_REGISTER) ||
        !Matches(ADDR_PRELOAD_RIGS_DONE, BYTES_PRELOAD_RIGS_DONE, sizeof BYTES_PRELOAD_RIGS_DONE))
    {
        Log("  mod sims: unexpected bytes at 0x%08X / 0x%08X -- not loaded", ADDR_SIM_REGISTER, ADDR_PRELOAD_RIGS_DONE);
        return;
    }
    auto r = safetyhook::MidHook::create((void*)ADDR_PRELOAD_RIGS_DONE, RegisterModSims);
    if (!r)
    {
        Log("  mod sims: hook at 0x%08X failed (error %d)", ADDR_PRELOAD_RIGS_DONE, (int)r.error().type);
        return;
    }
    g_ModSimsHook = std::move(*r);
}
