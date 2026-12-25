#pragma once
// Container entries for .asm_pc files without a binary .asm_pc: from XML text a mod ships (<asm name>.asm.xml), or
// worked out from a .str2_pc alone.
//
// The XML is the form Gibbed's ConvertASM writes (<AsmFile>), so its files work as they are. More than that tool takes:
//   - everything that can be worked out may be left out: the type tables, Flags, DataOffset, CompressedSize, Sizes,
//     Primitives, and each field of a primitive. It comes from the game's container of that name if there is one,
//     else from the .str2_pc (files, order, sizes) and the rules in asm_rules.inc (what a file of that extension gets
//     in a container of that type; from all the game's own entries). Type too, when GuessContainer is sure of it.
//   - Type and Allocator may be names ("Weapon High Res") instead of numbers; Flags may be a number.
// A listed <Primitives> is the whole list. A name the game's tables don't have is refused: the game stops reading an
// .asm_pc at the first unknown name, so one such entry would cost all others.

#include "asm_merge.h"
#include <functional>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

struct AsmXmlPrim
{
    std::string name;
    std::optional<std::string> type, alloc;     // number or name
    std::optional<unsigned> flags, ext, cpu, gpu, group;
};

struct AsmXmlContainer
{
    int line = 0;
    std::string name;
    std::optional<std::string> type, stub, aux;
    std::optional<unsigned> flags, base, read;
    std::optional<std::vector<std::pair<unsigned, unsigned>>> sizes;
    std::optional<std::vector<AsmXmlPrim>> prims;
};

struct AsmXml
{
    std::vector<std::pair<std::string, unsigned char>> tables[3];
    std::vector<AsmXmlContainer> containers;
    std::vector<std::string> warnings;          // elements it doesn't know
};
bool ParseAsmXml(const std::string& text, AsmXml& out, std::string& err);

// What the guess and the rules may ask. str2: null = there is none.
struct AsmFacts
{
    std::function<const Str2Info*(const std::string& lowerStr2)> str2;
    std::function<bool(const std::string& name, std::string& data)> table;  // .xtbl, as the game will load it

    // from items_3d.xtbl, character.xtbl, ui_images.xtbl; read when first asked for
    struct Item { std::string category; bool large; };
    const Item* FindItem(const std::string& lowerName);
    bool IsCharacter(const std::string& lowerName);
    bool IsUiImage(const std::string& lowerName);
    // -1: the car or the variant isn't there
    int FullyCustomizable(const std::string& lowerCar, int fileId);
private:
    std::unordered_map<std::string, Item> items;
    std::unordered_set<std::string> characters, uiImages;
    bool haveItems = false, haveCharacters = false, haveUi = false;
    std::unordered_map<std::string, std::unordered_map<int, bool>> cars;
};

struct ContainerGuess
{
    std::string type;       // "" = not sure, see why
    std::string name;       // of the container, e.g. "hud.vint_doc"
    std::string asmName;    // the .asm_pc that lists containers like it
    std::string why;
};
ContainerGuess GuessContainer(const std::string& str2Name, AsmFacts& facts);

// One entry, with what is missing filled in. base: the game's copy of the .asm_pc (its tables give the ids).
bool CompleteContainer(const AsmXmlContainer& c, const AsmXml* from, const AsmFile& base, AsmFacts& facts,
                       AsmContainer& out, std::string& err);

// All entries of an XML -> an .asm_pc with just those. Refused entries are left out and reported.
AsmFile CompleteAsm(const AsmXml& x, const AsmFile& base, AsmFacts& facts, std::vector<std::string>& report);
