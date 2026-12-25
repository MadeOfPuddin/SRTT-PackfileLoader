#pragma once
// Localized strings: the .le_strings tables of the game and of mods, and the
// plain-text "strings files" mods use to add or change strings.
//
// Game side (SaintsRowTheThird_DX11.exe):
// - Tables are "<table>_<LANG>.le_strings" (FUN_00848c00 formats
//   "%s_%s.le_strings", LANG = US/DE/ES/FR/IT/NL/PL/RU/CZ...), loaded into 14
//   fixed slots of 0x54 bytes at 0x05720CA0: static hud activity diversion
//   mission menu multiplayer customize subtitle (list at 0x01305AA8),
//   platform_PC, patch0, then one per DLC framework as it registers
//   (FUN_00849100, named after the framework). All 14 are used with the 3
//   DLCs, so a mod can't add a table -- strings are merged into existing ones.
//   voice_script, platform_ps3 and platform_xbox360 are never loaded, nor are
//   the JP and SK tables of the DLCs and patch0 (static has no JP / SK). No
//   game package (.str2_pc) holds a table.
// - Lookup (FUN_00848960): hash = CRC-32 (reflected, init 0, no final xor)
//   of the key, each char lowercased (FUN_00da2920); the slots are searched
//   in load order and the first hit wins. Only one id is in two tables of a
//   language (0x2370E5A4, menu and platform_pc, not in US).
// - File: u32 magic 0xA84C7F73, u16 version 1, u16 bucket count (power of
//   2), u32 string count, buckets {u32 count, u32 offset of a u32 array of
//   entry offsets, 0xFFFFFFFF if empty}, entries {u32 hash, UTF-16LE text,
//   u16 0}. Bucket = hash & (count - 1). The game's compiler lists each
//   bucket's entries newest-first; BuildLeStrings does the same, so
//   parse + build reproduces 161 of the 165 game files byte-for-byte (the
//   other 4, voice_script_*, never loaded, differ only in bucket order).
//
// Strings file (UTF-8, BOM optional):
//     # comment (also ;)
//     KEY = text            default text, used for every language
//     [de]                  following lines only for German; [default] switches back
//     KEY = Text
// In a file for one language (foo_de.strings.txt) the lines outside of
// sections are for that language. [en] is the same as [us].
// Escapes in the text: \n new line, \\ backslash. Keys are printable ASCII.

#include <cstdint>
#include <string>
#include <vector>

uint32_t StringKeyHash(const std::string& key);

struct LeStrings
{
    unsigned buckets = 0;
    std::vector<std::pair<uint32_t, std::u16string>> entries; // file order; of two with one id the game finds the last
};
bool ParseLeStrings(const std::string& data, LeStrings& out, std::string& err);
std::string BuildLeStrings(const LeStrings& t);

struct StringDef
{
    std::string lang;     // lowercase, "" = default
    std::string key;
    uint32_t hash;
    std::u16string text;
    std::string source;   // "<file> line N"
};
// Appends the definitions in `text`; problems go to `warnings`, bad lines are skipped.
// fileLang: of the lines outside of sections, "" = default
void ParseStringsText(const std::string& text, const std::string& label, const std::string& fileLang,
                      std::vector<StringDef>& out, std::vector<std::string>& warnings);

std::string Utf16ToUtf8(const std::u16string& s);
