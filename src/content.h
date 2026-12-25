#pragma once
// Shared helpers and the link to LimitAdjuster:
//   mod_anims.cpp         preloads the mods' .anim_pc animations
//   mod_sims.cpp          registers the mods' .sim_pc cloth physics
//   mod_files.cpp         reads the mods' files for both
// Runtime lines go to PackfileLoader.log. What content added by mods needs in the game (vehicle / weapon /
// effect slots, animation groups, limits) is LimitAdjuster's,
// reached through LoadAdjuster() + its exports SrttLimits_*. Without it the loader stays within the game's own limits.

#include <windows.h>
#include <cstring>
#include <string>
#include <vector>

// set up by srtt_packfile_loader.cpp before the first Log()
extern char g_ContentLogPath[MAX_PATH];

void Log(const char* fmt, ...);                 // appends a timestamped line to the loader's log
void Write32(DWORD addr, DWORD v);               // code / data patch with protection change + flush
inline DWORD Read32(DWORD addr) { return *(DWORD*)addr; }
inline bool Matches(DWORD addr, const void* b, size_t n) { return memcmp((void*)addr, b, n) == 0; }

// the mounted mod packfiles in priority order (first = wins), without the merged-tables pack:
// {label for the log, packfile path on disk}; loose folders are their auto-built packs
void ContentModPacks(std::vector<std::pair<std::string, std::string>>& out);

bool LoadAdjuster(const char* gameDir, const char* pluginDir);          // loads LimitAdjuster.asi if the ASI loader hasn't yet; false = missing or too old
FARPROC AdjusterFn(const char* name);           // one of its exports, null = not there

void InstallModAnims();         // mod_anims.cpp
void InstallModSims();          // mod_sims.cpp; both once the mods are chosen

// mod_files.cpp: each() gets every file with this extension of the mounted mod packs, the highest priority first; the
// data is only valid during the call. name = file name, source = "<mod>:<file>" for logs
typedef void (__cdecl* ModFileFn)(void* ctx, const char* name, const char* source, const void* data, DWORD size);
void __cdecl ForEachModFile(const char* ext, ModFileFn each, void* ctx);
