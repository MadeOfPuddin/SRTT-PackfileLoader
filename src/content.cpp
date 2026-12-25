// content.cpp -- shared helpers of the content groups (see content.h), link to LimitAdjuster

#include "content.h"
#include <cstdio>
#include <cstdarg>
#include <mutex>

char g_ContentLogPath[MAX_PATH];
static std::mutex g_LogLock;

void Log(const char* fmt, ...)
{
    std::lock_guard<std::mutex> lk(g_LogLock);
    FILE* f = fopen(g_ContentLogPath, "a");
    if (!f) return;
    SYSTEMTIME t;
    GetLocalTime(&t);
    fprintf(f, "%02d:%02d:%02d.%03d ", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds);
    va_list a;
    va_start(a, fmt);
    vfprintf(f, fmt, a);
    va_end(a);
    fputc('\n', f);
    fclose(f);
}

void Write32(DWORD addr, DWORD v)
{
    DWORD old;
    VirtualProtect((void*)addr, 4, PAGE_EXECUTE_READWRITE, &old);
    *(DWORD*)addr = v;
    VirtualProtect((void*)addr, 4, old, &old);
    FlushInstructionCache(GetCurrentProcess(), (void*)addr, 4);
}

// exports every version that works with this loader has
static const char* const ADJUSTER_EXPORTS[] = {"SrttLimits_Need", "SrttLimits_ModPackfiles", "SrttLimits_InterfaceTextures",
                                               "SrttLimits_EffectSlots", "SrttLimits_Names"};

FARPROC AdjusterFn(const char* name)
{
    HMODULE m = GetModuleHandleA("LimitAdjuster.asi");
    return m ? GetProcAddress(m, name) : nullptr;
}

bool LoadAdjuster(const char* gameDir, const char* pluginDir)
{
    // next to this plugin, or in any folder the ASI loader loads plugins from; its own load finds it loaded then
    const std::string game = gameDir, dirs[] = {pluginDir, game, game + "scripts\\", game + "plugins\\"};
    for (const std::string& d : dirs)
        if (!GetModuleHandleA("LimitAdjuster.asi")) LoadLibraryA((d + "LimitAdjuster.asi").c_str());
    for (const char* e : ADJUSTER_EXPORTS)
        if (!AdjusterFn(e)) return false;
    return true;
}
