#pragma once
// Object-level merging of Wwise sound banks (.bnk_pc, bank version 53 =
// SR3's) that mods ship, against the game's own copy.
//
// A v53 bank is a list of chunks {char tag[4]; u32 size; data}: BKHD
// (u32 version, u32 bank id, ...), optionally DIDX + DATA (embedded media),
// HIRC (u32 count, objects {u8 type, u32 size, u32 id, body[size-4]}),
// STID (bank names), ... The game's VWSB "_media" wavebanks also end in
// .bnk_pc but aren't BKHD banks; they're never merged.
//
// Merging is a 3-way merge against the game's copy, in the spirit of
// xtbl_merge.h / asm_merge.h:
//   - HIRC objects are matched by id. An object a mod left identical to the
//     game's doesn't count; an object a mod leaves out is KEPT, so a mod may
//     ship a partial bank holding only the objects it adds or changes
//     (BKHD + HIRC is enough). Objects are never removed by omission.
//   - a changed object is taken from the mod; new objects are placed right
//     after the object preceding them in the mod's file (several mods'
//     additions after the same object stay in priority order).
//   - two mods changing one object differently: if it's a switch container
//     (type 6) whose node part (everything before the group id) is the same
//     in all copies, its tables are merged -- children, each switch value's
//     child list, and the 18-byte child-parameter list (keyed by child id) --
//     as a true 3-way merge: an item the game has that a mod's copy of the
//     object lacks is removed, new items are added, the same item changed
//     differently by two mods is a CONFLICT (higher priority wins). Two mods'
//     different child lists for one value are merged item by item, never a
//     conflict. The children stay in ascending order, like the game's. Any other object changed differently by two mods: the
//     higher-priority mod wins, reported as CONFLICT.
//   - other chunks are compared whole (DIDX + DATA as one unit): a changed
//     chunk is taken from the mod, two different changes are a CONFLICT,
//     a chunk a mod leaves out is kept.
// What both of the vehicle tools' patches need: the engine port adds a
// switch value + its child parameters to 5 shared switch containers copied
// into every Veh_*.bnk_pc; the siren patch adds child ids to existing values
// of 2 switch containers in vehicles_cache.bnk_pc.

#include <string>
#include <vector>

struct BnkObject
{
    unsigned char type;
    unsigned id;
    std::string body;
};

struct BnkFile
{
    std::vector<std::pair<std::string, std::string>> chunks; // tag, data (HIRC's data is rebuilt from objects)
    int hirc = -1;                                           // index of the HIRC chunk, -1 if none
    std::vector<BnkObject> objects;
};

// Only v53 banks with unique chunk tags and object ids; false + err otherwise.
bool ParseBnk(const std::string& data, BnkFile& out, std::string& err);
std::string BuildBnk(const BnkFile& b);

struct BnkSwitch
{
    std::string head;  // node part, everything before the group id
    unsigned group = 0, def = 0;
    unsigned char cont = 0;
    std::vector<unsigned> kids;
    std::vector<std::pair<unsigned, std::vector<unsigned>>> values; // switch value -> child ids
    std::vector<std::string> params;                                // 18 bytes each, first u32 = child id
};
// Offset of the group id in a switch container body when exactly one offset
// parses as the switch tables up to the end of the body, else -1.
int FindSwitchTables(const std::string& body);
// headLen: offset of the group id. false if the tables don't parse there or
// child ids in the parameter list repeat.
bool ParseSwitch(const std::string& body, int headLen, BnkSwitch& out);
std::string BuildSwitch(const BnkSwitch& s);

struct BnkSource
{
    std::string label;
    const std::string* data;
};

// mods in priority order, highest first. false + err if the game's copy or
// a mod's copy isn't a mergeable bank; the caller then falls back to the
// highest-priority copy.
bool MergeBnk(const std::string& base, const std::vector<BnkSource>& mods,
              std::string& out, std::vector<std::string>& report, std::string& err);
