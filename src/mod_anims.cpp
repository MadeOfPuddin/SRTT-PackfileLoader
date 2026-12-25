// mod_anims.cpp -- mod animations (2026-10-15): .anim_pc files in mod packfiles become preloaded
// animations, like the ones in the game's own preload_anim. Works without LimitAdjuster, which
// only raises how many animations the game has room for.
//
// SR3 keeps preloaded animations only in preload_anim.vpp_pc (a condensed, uncompressed pack):
// FUN_0070F100 loads it as one memory block and FUN_0070EF10 passes every file to the handler
// registered for its extension (table 0x0491E5A0, 16-byte records: 12-byte ext + handler; .anim =
// FUN_004AAF30, registered at 0x0073E026). That handler turns the entry's name (entry +0) into
// "<name>.animx", finds the anim_files.xtbl record by hash (FUN_004AA5F0: -1 = not in anim_files)
// and attaches the data (FUN_004AA450: record +0x20 data, +0x1C size; only if the record has no
// data yet; the file's version byte +4 must be 0x0E). Files of mod packfiles never get there, so
// a mod's new animations (anim_files entries with <Preload>True</Preload>) had no data and did
// not play (e.g. a new weapon's reloads).
// Fix: a mid hook right after preload_anim is processed (0x0070F120) calls the same handler for
// every .anim_pc of the mounted mod packs, in mod priority order, each from its own never-freed
// 16-aligned buffer (the record keeps pointing at it). Names that already have data (vanilla
// preload anims, or a higher-priority mod's copy) are left alone: the game keeps the first.

#include "content.h"
#include "safetyhook.hpp"
#include <malloc.h>

static const DWORD ADDR_ANIM_HANDLER = 0x004AAF30;        // cdecl(entry*, data): entry +0 name, +0xC size
static const DWORD ADDR_ANIM_FIND = 0x004AA5F0;           // cdecl(hash) -> record index or -1
static const DWORD ADDR_ANIM_HASH = 0x00DA2A90;           // thiscall, see AnimRecord
static const DWORD ADDR_PRELOAD_ANIM_DONE = 0x0070F120;   // FUN_0070F100: call FUN_00DDF700 after preload_anim
// records base: read from the game's own operand (lea esi, [esi*4 + records] at 0x004998FA): LimitAdjuster
// [Anim] Animations moves the table (vanilla 0x0647E440); a hard-coded base made every mod anim FAIL (10-15 19:35)
static const DWORD ANIM_RECORDS_OPERAND = 0x004998FD, ANIM_RECORD_SIZE = 0x24, ANIM_COUNT = 0x06315C78;
static const BYTE BYTES_ANIM_HANDLER[] = {0x83, 0xEC, 0x48, 0xA1, 0xCC, 0xC9, 0x74, 0x04};
static const BYTE BYTES_PRELOAD_ANIM_DONE[] = {0xE8, 0xDB, 0x05, 0x6D, 0x00};

static SafetyHookMid g_ModAnimsHook;
static bool g_ModAnimsDone;

// the anim_files record the handler would use for <name>.animx: -1 = not in anim_files.xtbl
// (same steps as FUN_004AAF30: FUN_00DAC9A0 swaps the extension, FUN_00DA2A90 hashes)
static const BYTE* AnimRecord(const std::string& file)
{
    std::string key = file.substr(0, file.rfind('.')) + ".animx";
    DWORD hash = 0;
    void* fn = (void*)ADDR_ANIM_HASH;
    const char* s = key.c_str();
    __asm {
        push -1
        push 0
        push s
        lea ecx, hash
        call fn
    }
    int idx = ((int(__cdecl*)(DWORD))ADDR_ANIM_FIND)(hash);
    if (idx < 0 || idx >= *(int*)ANIM_COUNT) return nullptr;
    return (const BYTE*)(*(const DWORD*)ANIM_RECORDS_OPERAND + idx * ANIM_RECORD_SIZE);
}

struct AnimCounts { int ok, dup, missing, bad; };

static void __cdecl RegisterModAnim(void* ctx, const char* file, const char* source, const void* data, DWORD size)
{
    AnimCounts& n = *(AnimCounts*)ctx;
    if (size < 0x30 || memcmp(data, "ANIM", 4) != 0 || ((const BYTE*)data)[4] != 0x0E)
    {
        Log("  mod anim %s: not an SR3 anim (version 0x0E) -- skipped", source);
        n.bad++;
        return;
    }
    const BYTE* rec = AnimRecord(file);
    if (!rec)
    {
        Log("  mod anim %s: no anim_files.xtbl entry for it -- skipped (add one with <Preload>True</Preload>)", source);
        n.missing++;
        return;
    }
    if (*(const DWORD*)(rec + 0x20))
    {
        Log("  mod anim %s: already loaded (game or higher-priority mod) -- skipped", source);
        n.dup++;
        return;
    }
    void* buf = _aligned_malloc(size, 16);            // never freed: the anim record points here
    if (!buf) { n.bad++; return; }
    memcpy(buf, data, size);
    std::string name = file;                          // the entry's name (the handler re-extends it)
    DWORD entry[6] = {(DWORD)name.c_str(), 0, 0, size, 0, 0};
    ((void(__cdecl*)(void*, void*))ADDR_ANIM_HANDLER)(entry, buf);
    bool done = *(const DWORD*)(rec + 0x20) == (DWORD)buf;
    if (!done) Log("  mod anim %s (%u bytes): FAILED", source, size);
    (done ? n.ok : n.bad)++;
}

static void RegisterModAnims(SafetyHookContext&)
{
    if (g_ModAnimsDone) return;
    g_ModAnimsDone = true;
    AnimCounts n = {};
    ForEachModFile(".anim_pc", RegisterModAnim, &n);
    if (n.ok + n.dup + n.missing + n.bad == 0) return;
    Log("mod anims: %d loaded, %d already loaded, %d without an anim_files entry, %d failed", n.ok, n.dup, n.missing, n.bad);
}

void InstallModAnims()
{
    if (*(const BYTE*)ADDR_PRELOAD_ANIM_DONE == 0xE9)       // a jump: hooked before us
    {
        Log("  mod anims: another plugin already hooked this (an older LimitAdjuster.asi? update it) -- not loaded");
        return;
    }
    if (!Matches(ADDR_ANIM_HANDLER, BYTES_ANIM_HANDLER, sizeof BYTES_ANIM_HANDLER) ||
        !Matches(ADDR_PRELOAD_ANIM_DONE, BYTES_PRELOAD_ANIM_DONE, sizeof BYTES_PRELOAD_ANIM_DONE))
    {
        Log("  mod anims: unexpected bytes at 0x%08X / 0x%08X -- not loaded", ADDR_ANIM_HANDLER, ADDR_PRELOAD_ANIM_DONE);
        return;
    }
    auto r = safetyhook::MidHook::create((void*)ADDR_PRELOAD_ANIM_DONE, RegisterModAnims);
    if (!r)
    {
        Log("  mod anims: hook at 0x%08X failed (error %d)", ADDR_PRELOAD_ANIM_DONE, (int)r.error().type);
        return;
    }
    g_ModAnimsHook = std::move(*r);
}
