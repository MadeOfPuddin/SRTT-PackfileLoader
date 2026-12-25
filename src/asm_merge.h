#pragma once
// Container-level merging of .asm_pc ("asset assembler", v11) files, and
// keeping their container sizes in step with the str2_pc packages mods ship.
//
// An asm_pc lists containers: {name, type, flags, base (data offset inside
// the container's <name minus extension>.str2_pc), stub, aux, total_read
// (bytes the game reads = the str2's compressed data size), and per
// primitive (file inside the str2) its CPU/GPU sizes}. The game reads a
// str2 through these numbers, so a str2 whose files changed size MUST have
// its container updated, or the game reads garbage. Three id tables
// (allocators, primitive types, container types) name the u8 ids.
//
// Merging (same spirit as xtbl_merge.h):
//   - containers are matched by name (case-insensitive) against the game's
//     copy of the same asm file; a container a mod left identical to the
//     game's doesn't count, so a full copy only contributes what it changed;
//   - a changed container replaces the game's in place; new containers are
//     appended; nothing is ever removed by omission, so a mod may ship an
//     asm with only its own containers;
//   - two mods changing the same container differently: the higher-priority
//     mod (earlier in the list) wins, reported as CONFLICT;
//   - a mod's ids are translated through the id tables by name.
//
// Size sync: SyncContainer() recomputes a container's base / total_read /
// primitive sizes from a str2. Verified offline against all 6198 vanilla
// containers that have a matching str2 (identical) -- the only differences
// are 12 stale entries in the base vint_doc_containers.asm_pc that the
// official patch's patch_vint_doc_containers.asm_pc overrides.

#include <map>
#include <set>
#include <string>
#include <vector>

struct AsmPrim
{
    std::string name;
    unsigned char type, alloc, flags, ext;
    unsigned cpu, gpu;
    unsigned char group;
};

struct AsmContainer
{
    std::string name;
    unsigned char type;
    unsigned short flags;
    unsigned base;
    std::string stub, aux;
    int totalRead;
    std::vector<std::pair<unsigned, unsigned>> sizes;
    std::vector<AsmPrim> prims;
};

struct AsmFile
{
    unsigned short version = 11;
    std::vector<std::pair<std::string, unsigned char>> tables[3]; // allocators, primitive types, container types
    std::vector<AsmContainer> containers;
};

bool ParseAsm(const std::string& data, AsmFile& out, std::string& err);
std::string BuildAsm(const AsmFile& a);

struct AsmSource
{
    std::string label;
    const std::string* data;
};

// base may be null. mods in priority order, highest first. false + err if
// anything can't be parsed or an id can't be translated; the caller then
// falls back to the highest-priority copy.
// mergedStr2 (lower str2 names, may be null): str2 packages the loader merged
// from several mods (str2_merge.h). Their containers are merged by primitive:
// size-only differences don't count (the size sync recomputes them), and when
// several mods change one, the primitives of all of them are kept (new ones
// inserted after their predecessor; same primitive changed differently or a
// different container header -> higher priority, CONFLICT).
bool MergeAsm(const std::string* base, const std::vector<AsmSource>& mods,
              AsmFile& out, std::vector<std::string>& report, std::string& err,
              const std::set<std::string>* mergedStr2 = nullptr);

struct Str2Info
{
    unsigned base = 0;      // data offset
    unsigned readSize = 0;  // compressed data size (or data size if stored)
    std::map<std::string, unsigned> sizes; // lower-case file name -> size
    std::vector<std::string> files;        // as spelled, in the order of the package
};
bool ParseStr2Info(const std::string& data, Str2Info& out, std::string& err);

// "hud.vint_doc" -> "hud.str2_pc", "car_x_0" -> "car_x_0.str2_pc" (lower case)
std::string ContainerStr2Name(const std::string& container);

enum SyncResult { SYNC_UNCHANGED, SYNC_UPDATED, SYNC_NOT_APPLICABLE };
// NOT_APPLICABLE: no primitives, or a primitive isn't in the str2 (zone /
// mission containers whose files live elsewhere) -- left untouched.
SyncResult SyncContainer(AsmContainer& c, const Str2Info& s);
