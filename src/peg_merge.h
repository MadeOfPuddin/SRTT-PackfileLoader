#pragma once
// Texture-level merging of peg texture packs (.cpeg_pc header + .gpeg_pc
// pixel data, version 13) that mods ship, against the game's own copy.
//
// cpeg: 0x18-byte header {char 'GEKV'[4]; u16 version 13; u16 platform;
// u32 cpeg size; u32 gpeg size; u16 bitmap count; u16 flags; u16 total
// entries; u16 alignment}, then one 0x48-byte entry per bitmap {u32 offset
// into the gpeg; u32 0; u16 width, height, format; ...; +0x23 u8 mip
// count; +0x24 u32 data size; ...}, then the NUL-terminated names in entry
// order. gpeg: the pixel data, each texture aligned.
//
// Merging is a 3-way merge against the game's copy, like bnk_merge.h:
//   - textures are matched by name (case-insensitive). A texture a mod left
//     identical to the game's (entry minus its offset, and data) doesn't
//     count; a texture a mod leaves out is KEPT, so a mod may ship a partial
//     peg holding only the textures it adds or changes. Nothing is removed
//     by omission.
//   - a changed texture is taken from the mod; new textures are appended
//     after the game's, highest-priority mod first, each in its own order.
//   - two mods changing one texture differently: the higher-priority mod
//     wins, reported as CONFLICT.
// Only pegs whose bitmap count equals their entry count (no multi-frame
// textures) are merged; others fall back to the highest-priority copy.

#include <string>
#include <vector>

struct PegTexture
{
    std::string name;
    std::string entry;   // 0x48 bytes
    std::string data;    // pixel data (data size from the entry, unpadded)
};

struct PegFile
{
    std::string header;  // 0x18 bytes
    std::vector<PegTexture> textures;
};

bool ParsePeg(const std::string& cpeg, const std::string& gpeg, PegFile& out, std::string& err);
void BuildPeg(const PegFile& p, std::string& cpeg, std::string& gpeg);

struct PegSource
{
    std::string label;
    const std::string* cpeg;
    const std::string* gpeg;
};

// mods in priority order, highest first. false + err if a copy isn't a
// mergeable peg; the caller then falls back to the highest-priority copy.
bool MergePeg(const std::string& baseC, const std::string& baseG, const std::vector<PegSource>& mods,
              std::string& outC, std::string& outG, std::vector<std::string>& report, std::string& err);
