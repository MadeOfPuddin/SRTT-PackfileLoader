// added_names.cpp -- what mods add to the game, by name, for LimitAdjuster's content_icons.cpp.
//
// Added = names in the tables the game will load (merged) that the game's own base and DLC tables don't have. Changed
// vanilla entries don't count. Rims: icons of the components that the merged vehicle_wheel_groups offer and the game's don't.
// Also the game's own DLC weapons: its weapon lists don't say which ones they are.

#include "added_names.h"
#include <algorithm>
#include <functional>
#include <iterator>
#include <map>
#include <set>

static std::string LowerOf(std::string s)
{
    for (char& c : s) c = (char)tolower((unsigned char)c);
    return s;
}

// fn(path depth inside <Table>, tag, text) for every element without child elements
static void EachLeaf(const std::string& x, const std::function<void(int, const std::string&, const std::string&)>& fn)
{
    size_t p = x.find("<Table>");
    if (p == std::string::npos) return;
    p += 7;
    int depth = 0;
    size_t open = 0;
    std::string tag;
    while ((p = x.find('<', p)) != std::string::npos)
    {
        if (x.compare(p, 4, "<!--") == 0)
        {
            p = x.find("-->", p);
            if (p == std::string::npos) return;
            continue;
        }
        size_t e = x.find('>', p);
        if (e == std::string::npos) return;
        char c = x[p + 1];
        if (c == '/')
        {
            if (depth == 0) return;               // </Table>
            if (open)
            {
                size_t a = x.find_first_not_of(" \t\r\n", open), b = x.find_last_not_of(" \t\r\n", p - 1);
                fn(depth, tag, a >= p || b < a ? std::string() : x.substr(a, b - a + 1));
            }
            open = 0;
            depth--;
        }
        else if (c != '?' && c != '!' && x[e - 1] != '/')
        {
            depth++;
            tag = x.substr(p + 1, x.find_first_of(" \t\r\n>", p) - p - 1);
            open = e + 1;
        }
        else open = 0;
        p = e + 1;
    }
}

typedef std::set<std::string> Names;
static void EntryNames(const std::string& xtbl, Names& out)
{
    EachLeaf(xtbl, [&](int depth, const std::string& tag, const std::string& text) {
        if (depth == 2 && !text.empty() && _stricmp(tag.c_str(), "Name") == 0) out.insert(LowerOf(text));
    });
}

// names (lower case) in the tables the game will load minus those of the game's own copies
static Names AddedNames(const char* table, EffectiveReadFn now, EffectiveReadFn game)
{
    Names have, vanilla, out;
    for (const char* prefix : {"", "dlc1_", "dlc2_", "dlc3_"})
    {
        std::string t, name = std::string(prefix) + table;
        if (now(name, t)) EntryNames(t, have);
        if (game(name, t)) EntryNames(t, vanilla);
    }
    if (vanilla.empty()) return out;              // game copy unreadable: don't mark everything
    std::set_difference(have.begin(), have.end(), vanilla.begin(), vanilla.end(), std::inserter(out, out.end()));
    return out;
}

static Names RimIcons(EffectiveReadFn read)
{
    Names out;
    std::string t, component;
    std::map<std::string, std::string> icons;     // component -> icon
    if (!read("externalized_vehicle_components.xtbl", t)) return out;
    int nameDepth = 0;
    EachLeaf(t, [&](int depth, const std::string& tag, const std::string& text) {
        if (tag == "Name") { component = LowerOf(text); nameDepth = depth; }
        else if (tag == "Icon_name" && depth == nameDepth && !text.empty()) icons[component] = LowerOf(text);
    });
    if (!read("vehicle_wheel_groups.xtbl", t)) return out;
    EachLeaf(t, [&](int, const std::string&, const std::string& text) {
        auto it = icons.find(LowerOf(text));
        if (it != icons.end()) out.insert(it->second);
    });
    return out;
}

// everything in dlc1-3_weapons.xtbl + entries of the base table with Is_DLC True (pre-order guns)
static Names DlcWeapons(EffectiveReadFn game)
{
    Names out;
    std::string t, name;
    for (const char* table : {"dlc1_weapons.xtbl", "dlc2_weapons.xtbl", "dlc3_weapons.xtbl"})
        if (game(table, t)) EntryNames(t, out);
    if (game("weapons.xtbl", t))
        EachLeaf(t, [&](int depth, const std::string& tag, const std::string& text) {
            if (depth != 2) return;
            if (tag == "Name") name = LowerOf(text);
            else if (tag == "Is_DLC" && _stricmp(text.c_str(), "True") == 0) out.insert(name);
        });
    return out;
}

static std::string Lines(const Names& names)
{
    std::string out;
    for (auto& n : names) out += n + "\n";
    return out;
}

static const struct { const char *list, *table, *what; } LISTS[] = {
    {"items", "customization_items.xtbl", "clothing / hair item(s)"}, {"outfits", "customization_outfits.xtbl", "outfit(s)"},
    {"vehicles", "vehicles.xtbl", "vehicle(s)"}, {"weapons", "weapons.xtbl", "weapon(s)"}, {"rims", nullptr, "rim(s)"}};

NameLists ModAddedNames(EffectiveReadFn now, EffectiveReadFn game, NeedStepFn step, const std::vector<std::string>& modFiles, Report* log)
{
    NameLists out;
    for (auto& l : LISTS)
    {
        bool touched = false;           // no mod has such a table: nothing to compare
        for (const std::string& f : modFiles)
        {
            std::string n = f.compare(0, 3, "dlc") == 0 && f.size() > 5 && f[4] == '_' ? f.substr(5) : f;
            touched = touched || (l.table ? n == l.table : n == "externalized_vehicle_components.xtbl" || n == "vehicle_wheel_groups.xtbl");
        }
        std::string names;
        if (touched)
            names = step(std::string("added ") + l.list, "", [&](std::string& data, Report*) {
                if (l.table) { data = Lines(AddedNames(l.table, now, game)); return; }
                Names rims = RimIcons(now), vanilla = RimIcons(game), added;
                if (!vanilla.empty())
                    std::set_difference(rims.begin(), rims.end(), vanilla.begin(), vanilla.end(), std::inserter(added, added.end()));
                data = Lines(added);
            }, log);
        if (!names.empty()) Print(log, "  added by mods: %u %s\n", (unsigned)std::count(names.begin(), names.end(), '\n'), l.what);
        out.push_back({l.list, names});
    }
    out.push_back({"dlc weapons", step("dlc weapons", "", [&](std::string& data, Report*) { data = Lines(DlcWeapons(game)); }, log)});
    return out;
}
