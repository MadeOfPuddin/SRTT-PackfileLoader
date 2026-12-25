// fake_adjuster.cpp -- stand-in for LimitAdjuster.asi in the offline cache tests: writes every call to the
// file named in FAKE_ADJUSTER_LOG and gives fixed answers.
#include <windows.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>

static void Line(const char* fmt, ...)
{
    const char* path = getenv("FAKE_ADJUSTER_LOG");
    FILE* f = path ? fopen(path, "a") : nullptr;
    if (!f) return;
    va_list a;
    va_start(a, fmt);
    vfprintf(f, fmt, a);
    va_end(a);
    fclose(f);
}

extern "C" {
__declspec(dllexport) DWORD __cdecl SrttLimits_Need(const char* name, DWORD n)
{
    // a question, not a need: FAKE_MEDIA_SECTORS, or 0 like a version that doesn't know it; not in the list of calls
    if (!strcmp(name, "media bank sectors")) { const char* v = getenv("FAKE_MEDIA_SECTORS"); return v ? strtoul(v, nullptr, 0) : 0; }
    Line("Need %s %u\n", name, n); return n + 1; }
__declspec(dllexport) int __cdecl SrttLimits_ModPackfiles(DWORD files, DWORD packs, DWORD pool) { Line("ModPackfiles %u %u %u\n", files, packs, pool); return 1; }
__declspec(dllexport) DWORD __cdecl SrttLimits_InterfaceTextures(DWORD bytes) { Line("InterfaceTextures %u\n", bytes); return 0xC20000 + bytes; }
__declspec(dllexport) int __cdecl SrttLimits_EffectSlots(int first, int entries) { Line("EffectSlots %d %d\n", first, entries); return 1; }
__declspec(dllexport) void __cdecl SrttLimits_Names(const char* what, const char* names) { Line("Names %s [%s]\n", what, names); }
}
