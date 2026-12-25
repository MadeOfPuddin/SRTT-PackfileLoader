#pragma once
// Merging .str2_pc packages (VPP v6 "streamed" containers: UI documents,
// vehicle / weapon meshes, effects) that several mods ship.
//
// A str2 is a small packfile of its own. The game's are flags 0x4803:
// compressed + condensed -- the files lie back to back in uncompressed space
// and are compressed as ONE zlib stream with a sync flush after each file
// (no final block); the directory's compressed size is each file's share.
// The game reads a str2 through its asm_pc container (sizes, total_read),
// which the loader's size sync recomputes from the merged result.
//
// MergeStr2 rules:
//   - every inner file is compared with the game's copy of the str2; a mod
//     whose file equals the game's doesn't count;
//   - changed by one mod (or identically by several) -> that copy;
//   - changed differently by several -> by type: .xtbl (xtbl_merge.h),
//     .cpeg_pc + .gpeg_pc pairs (peg_merge.h), .bnk_pc (bnk_merge.h), .lua /
//     .txt: 3-way LINE merge against the game's file -- edits that don't
//     overlap are all kept; a hunk two mods changed differently comes from
//     the higher-priority mod (CONFLICT logged per hunk). Lines several mods
//     only ADD at the same spot (no base line deleted or changed there, e.g.
//     functions appended at the end) are all kept, higher priority first
//     (2026-10-11). A copy closer to another mod's copy than to the game's
//     (built on top of it, e.g. skins' Lua on attachments' Lua) is merged
//     against that copy instead, so its changes to the other mod's lines
//     aren't conflicts. Any other file
//     (.vint_doc, meshes, ...): the higher-priority mod's copy, CONFLICT.
//     A type merge that fails falls back to the higher-priority copy;
//   - files the game's str2 lacks are added (inserted after the file that
//     precedes them in the mod's str2); nothing is removed by omission;
//   - no game copy (str2 only mods have): files unioned, same-named files
//     that differ -> higher priority wins (xtbl still merged).
// The result is packed like the game's (same flags, deflate.h). If its
// contents equal the highest-priority mod's copy, that copy is used as is.

#include <string>
#include <vector>

struct Str2File
{
    std::string name;
    std::string data;
};

struct Str2Pack
{
    unsigned flags = 0x4803;
    std::vector<Str2File> files; // directory order
};

bool UnpackStr2(const std::string& data, Str2Pack& out, std::string& err);
// Always condensed + compressed like the game's (flags kept, bits 0|1 forced).
std::string PackStr2(const Str2Pack& p);
// Like PackStr2, but `orig` (a condensed + compressed str2, unpacked as
// `origPack`) keeps its compressed pieces where it can: `p` must list the same
// files in the same order (data may differ). Only the changed files and the
// unchanged ones within 32 KB (the deflate window) after the last change are
// compressed again -- with no history, so they never refer back into older
// data; every other piece is copied as is. Much faster than PackStr2 for big
// containers with one changed file. Falls back to PackStr2 when the layouts
// don't match.
std::string PackStr2Splice(const std::string& orig, const Str2Pack& origPack, const Str2Pack& p);

struct Str2Source
{
    std::string label;
    const std::string* data;
};

// base may be null. mods in priority order, highest first. `same` = the
// merged contents equal mods[0]'s, out is then mods[0]'s bytes unchanged.
// false + err if a copy can't be unpacked; the caller then uses mods[0].
bool MergeStr2(const std::string* base, const std::vector<Str2Source>& mods, const std::string& str2Name,
               std::string& out, bool& same, std::vector<std::string>& report, std::string& err);

struct TextSource
{
    std::string label;
    const std::string* text;
};

// 3-way line merge of text files against base (see rules above); mods in
// priority order, highest first. Report lines name `what` (the file).
std::string MergeText(const std::string& base, const std::vector<TextSource>& mods, const std::string& what,
                      std::vector<std::string>& report);
