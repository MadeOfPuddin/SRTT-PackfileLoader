#pragma once
// Record-level merging of vehicles_preload's externalized_components model
// (.cvcomp_pc CPU half + .gvcomp_pc GPU half): the wheel / rim / tire
// records every car's W_* / R_* components resolve to, plus records mods
// add for their own use. Without merging, the pair can only ship whole,
// so two mods that add records would override each other.
//
// cvcomp (version 0xF), offsets absolute in the file:
//   +0x04 mesh block, +0x08/+0x0C -1 (no damage morph), +0x10 bucket count,
//   +0x14 max probes, +0x18 u16 buckets, +0x1C u32 key per record,
//   +0x20 0x20-byte 'HKCM' block, +0x24 record count, +0x30 records (0xE0
//   each, the ccar part layout): +0x40 name offset, +0x58/+0x5C mesh group
//   count / first, +0xB8/+0xBC VID count / offset, +0xC0/+0xC4 0x40-byte
//   struct count / offset (struct +4 = HKCM index). Lookup (FUN_00aa8530):
//   bucket = mix(key) % count, linear probing over at most +0x14 buckets,
//   bucket value = record index (0xFFFF empty). Mesh block = the ccar one
//   (as in a vehicle's .ccar_pc); gvcomp = the render
//   mesh's index + vertex data.
//
// Merging is a 3-way merge against the game's copy, like peg_merge.h:
//   - records are matched by name (case-insensitive). A record compares by
//     content: its record bytes (minus offsets), VIDs, structs and every
//     mesh group it owns (VID, LOD submeshes, surfaces' materials, indices
//     and vertices). A record a mod left as the game's doesn't count; one a
//     mod leaves out is KEPT, so a mod may ship only the records it adds or
//     changes (or the game's whole file plus them, as the tools build it).
//   - new records are appended after the game's, highest-priority mod
//     first, with the mod's own lookup key; a changed game record keeps its
//     slot and key and gets the mod's groups. Their geometry is appended to
//     a vertex buffer of the same layout (a new one when none has room),
//     their materials appended; the hash table is rebuilt (twice the record
//     count, grown until every key fits the probe limit).
//   - two mods changing / adding one record differently: the higher-priority
//     mod wins, reported as CONFLICT.

#include <string>
#include <vector>

struct CompSource
{
    std::string label;
    const std::string* cpu;   // .cvcomp_pc
    const std::string* gpu;   // .gvcomp_pc
};

// mods in priority order, highest first. false + err if a copy can't be
// parsed; the caller then falls back to the highest-priority copy.
bool MergeComp(const std::string& baseC, const std::string& baseG, const std::vector<CompSource>& mods,
               std::string& outC, std::string& outG, std::vector<std::string>& report, std::string& err);

// parse + rebuild unchanged (selftest: must reproduce the game's file byte for byte)
bool RoundTripComp(const std::string& c, const std::string& g, std::string& outC, std::string& outG, std::string& err);

// record names + group counts, for the selftest's listing
bool ListComp(const std::string& c, const std::string& g, std::vector<std::string>& lines, std::string& err);
