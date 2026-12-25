// boot_files.cpp -- loaded after the loader into the suspended copy of the game (selftest boot-check): adds an animation to
// the game's anim_files table, runs the game code the loader hooked after preload_anim (0x0070F120) and checks that the
// record got the data of the first mod that has it. Works on the vanilla table and on the one the Limit Adjuster moved.
// Then the same for the cloth physics files (hook 0x0070F026, after preload_rigs). Without the Limit Adjuster the game's
// registry gets two free slots, so that the third new file has no room.
// Writes boot_files.txt into the run folder.
#include <windows.h>
#include <cstdio>
#include <cstring>

static DWORD At(DWORD a) { return *(DWORD*)a; }
static void Poke(DWORD at, BYTE v)
{
    DWORD old;
    VirtualProtect((void*)at, 1, PAGE_EXECUTE_READWRITE, &old);
    *(BYTE*)at = v;
    VirtualProtect((void*)at, 1, old, &old);
    FlushInstructionCache(GetCurrentProcess(), (void*)at, 1);
}

// 0x0070F026: push ebx/ebp/esi/edi; mov [esp+10h], imm; next instruction 0x0070F032 <- jmp SimsDone
static __declspec(naked) void SimsDone() { __asm { pop edi } __asm { pop esi } __asm { pop ebp } __asm { pop ebx } __asm { add esp, 60h } __asm { ret } }
static __declspec(naked) void RunSimsHook()
{
    __asm {
        sub esp, 60h
        mov eax, 0070F026h
        jmp eax
    }
}

static void RunSims(FILE* f)
{
    HMODULE a = GetModuleHandleA("LimitAdjuster.asi");
    if (*(BYTE*)0x0070F026 != 0xE9) { fprintf(f, "sims hook missing\n"); return; }
    if (!a)                                                           // the game's map as its constructor leaves it, 2 of 384 free
    {
        const DWORD MAP = 0x04953880, N = 384;
        for (DWORD i = 0; i < N; i++) { ((WORD*)(MAP + 6))[i] = 0xFFFF; ((WORD*)(MAP + 6 + 2 * N))[i] = 0xFFFF; }
        *(WORD*)(MAP + 4) = 0;
        ((WORD*)(MAP + 6 + 2 * N))[0] = 1;
    }
    BYTE jmp[5] = {0xE9};
    *(DWORD*)(jmp + 1) = (DWORD)SimsDone - (0x0070F032 + 5);
    for (int i = 0; i < 5; i++) Poke(0x0070F032 + i, jmp[i]);
    RunSimsHook();
    RunSimsHook();
    int slot = 0;
    DWORD data = 0;
    if (a)
    {
        slot = ((int(__cdecl*)(const char*))GetProcAddress(a, "SrttLimits_SimFind"))("srtt_test_sim");
        if (slot >= 0) data = ((DWORD(__cdecl*)(int))GetProcAddress(a, "SrttLimits_SimData"))(slot);
    }
    else if (_stricmp((char*)0x04953880 + 0x1208, "srtt_test_sim") == 0) data = At(0x04954488);
    fprintf(f, "sim mark %c\n", data ? *(char*)(data + 0x1F0) : '-');
}

static void Run(FILE* f)
{
    HMODULE m = GetModuleHandleA("PackfileLoader.asi");
    auto mount = m ? (void(__cdecl*)())GetProcAddress(m, "OfflineMountAll") : nullptr;
    if (!mount) { fprintf(f, "loader missing\n"); return; }
    if (*(BYTE*)0x0070F120 != 0xE9) { fprintf(f, "hook missing\n"); return; }
    mount();
    memset((void*)At(0x004A8140), 0xFF, 4 * At(0x004AA626));          // the name table, as the game empties it
    static char name[] = "srtt_test_anim.animx";
    DWORD id = ((DWORD(__cdecl*)(const char*, DWORD, DWORD))0x004B62B0)(name, 0, 0);     // find or add
    DWORD rec = At(0x004998FD) + id * 0x24;
    Poke(0x00DDF700, 0xC3);                                           // what the hooked code calls, and what follows
    Poke(0x0070F125, 0xC3);
    ((void(__cdecl*)())0x0070F120)();
    DWORD data = At(rec + 0x20);
    fprintf(f, "record %u size %u mark %c\n", id, At(rec + 0x1C), data ? *(char*)(data + 0x40) : '-');
    ((void(__cdecl*)())0x0070F120)();
    fprintf(f, "again %s\n", At(rec + 0x20) == data ? "same" : "CHANGED");
    RunSims(f);
}

BOOL APIENTRY DllMain(HMODULE h, DWORD reason, LPVOID)
{
    if (reason != DLL_PROCESS_ATTACH) return TRUE;
    char p[MAX_PATH];
    GetModuleFileNameA(h, p, MAX_PATH);
    strcpy(strrchr(p, '\\') + 1, "boot_files.txt");
    if (FILE* f = fopen(p, "w")) { Run(f); fclose(f); }
    return TRUE;
}
