#pragma once
// Content counts for LimitAdjuster's auto-sizing ([Auto], 2026-10-11): after the merge the
// loader counts what the installed content (base game + DLC + mods) needs and reports it through
// the adjuster's export SrttLimits_Need(name, count), still inside DllMain, before any game code
// runs.

#include "report.h"
#include <windows.h>
#include <functional>
#include <string>
#include <utility>
#include <vector>

// the copy of `name` the game will load: merged, else the top mod's, else the game's own
typedef bool (*EffectiveReadFn)(const std::string& name, std::string& out);

// One part of the count, kept for the next start (Memo in srtt_packfile_loader.cpp): run is only called when a file
// that part read last time, or `param`, is different now. Prints what run printed; returns the data it left.
typedef std::function<void(std::string& data, Report* log)> NeedRun;
typedef std::string (*NeedStepFn)(const std::string& id, const std::string& param, const NeedRun& run, Report* log);

typedef std::vector<std::pair<std::string, DWORD>> NeedList;    // names starting with # are notes, not limits
typedef std::vector<std::pair<std::string, std::string>> NameLists;    // list -> names, each followed by \n

// modFiles = every file name in the mod packs
// gameLimits = no LimitAdjuster: also warns in the log about everything over the game's own limits
NeedList ComputeNeeds(EffectiveReadFn read, NeedStepFn step, const std::vector<std::string>& modFiles, bool gameLimits, Report* log);

// tells LimitAdjuster; names = the lists of ModCrushers and ModAddedNames. Nothing happens without it.
void SendNeeds(const NeedList& needs, const NameLists& names, FILE* log);

// every file name in the game's own packfiles (srtt_packfile_loader.cpp)
const std::vector<std::string>& GameFileNames();

// uncompressed size of all files of one of the game's own packfiles, 0 = not readable (srtt_packfile_loader.cpp)
DWORD GamePackDataSize(const char* name);

// entries (direct children named `tag`) of the <Table> element only -- never <TableTemplates>
size_t CountTableEntries(const std::string& xtbl, const char* tag);
