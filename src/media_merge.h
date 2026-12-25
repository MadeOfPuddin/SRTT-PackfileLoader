#pragma once
// Sound-by-sound merging of the banks that hold the audio itself (<bank>_media.bnk_pc, "VWSB" files).
//
// Layout (checked on all 584 of the game's, 2026-12-23):
//   0x00 "VWSBPC  "    0x08 u32 0    0x0C u32 0x10002    0x10 u32 bank id (FNV-1 of the bank's lower case name)
//   0x14 u32 0x2C + 16 * count       0x18 u32 count
//   0x1C count x {u32 sound id, u32 offset, u32 lead, u32 size}, in no order of ids
// A sound is `lead` bytes ("DMAV" data for the lip movement; a multiple of 0x800, 0 = none) and then `size` bytes of audio
// (RIFF). Each starts at the next multiple of 0x800 after the one before; the file is padded to 0x800.
// <bank>_media.mbnk_pc is exactly the first 0x1C + 16 * count bytes. It lies in soundboot.vpp_pc, for 494 of the banks;
// the game reads the table from there, and the audio from the .bnk_pc by offset (so both must fit together).
// What the game keeps of a sound (FUN_0048bf80): offset >> 11 in 16 bits, lead >> 11 in 8 bits, size. So a sound must
// start on a multiple of 0x800 and before 128 MB. The count is kept in 16 bits.
// LimitAdjuster keeps 20 bits of the offset and 4 of the lead (never more than 0x4000): up to 2 GB, where the game's seek ends.
//
// Merging: sounds are matched by id. New ones are added, changed ones replaced, sounds a mod leaves out are kept.
// Two mods with different audio for one id: the higher-priority mod wins, reported as CONFLICT.

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

static const uint32_t MEDIA_SECTORS_GAME = 0x10000, MEDIA_SECTORS_MAX = 0x100000;
extern uint32_t g_MediaSectors;     // a sound must start before this many x 0x800 bytes; what a merge gives depends on it

struct MediaSound { uint32_t id, offset, lead, size; };

struct MediaBank
{
    uint32_t bankId = 0;
    std::vector<MediaSound> sounds;
    bool aligned = true;            // every sound starts where the game can find it
};

static const size_t MEDIA_HEAD = 0x1C;
// Length of the header with its table, from the first MEDIA_HEAD bytes; 0 = not a media bank.
size_t MediaHeadSize(const std::string& start);
// head: at least the header with its table; fileSize: of the whole bank.
bool ParseMediaHead(const std::string& head, uint32_t fileSize, MediaBank& out, std::string& err);
std::string BuildMediaHead(const MediaBank& b);

struct MediaSource
{
    std::string label;
    MediaBank bank;
    std::function<bool(uint32_t offset, size_t len, char* to, std::string& err)> read;
};

struct MediaPlan
{
    struct From { int source; uint32_t offset; };   // source: index of the mod, -1 = the game's copy
    MediaBank bank;                                 // the merged one
    std::vector<From> from;                         // one per sound
    uint32_t size = 0;                              // of the merged file
    bool sameAsTop = false;                         // mods[0]'s own file holds exactly these sounds
};

// game may be null (a bank only mods have); mods: highest priority first, at least one. Reads the audio only where sounds
// have to be compared. false + err: something couldn't be read.
bool PlanMedia(const MediaSource* game, const std::vector<MediaSource>& mods, MediaPlan& plan, std::vector<std::string>& report,
               std::string& err);
// Writes the merged file in pieces of up to 1 MB.
bool WriteMedia(const MediaPlan& plan, const MediaSource* game, const std::vector<MediaSource>& mods,
                const std::function<bool(const char* data, size_t len)>& put, std::string& err);
