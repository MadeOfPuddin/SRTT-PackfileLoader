// needs.cpp -- content counts for LimitAdjuster's auto-sizing (see needs.h)
//
// What is counted (checked 2026-10-11 against a live read: every count equals the game's):
//   items_3d             <Item> entries of items_3d.xtbl + dlc1..3_items_3d.xtbl (447 = 412 + 3 + 25 + 7)
//   store camera views   HD <camera_view>s of item_cust_cameras.xtbl (a view with <standard_def> is
//                        the SD half of an HD view and takes no slot) (46)
//   interface images     <Properties> of every sheet table listed in bitmap_sheets.xtbl (1293)
//   weapon media per bank  the biggest file count of a mod's wep_*_media.bnk_pc (VWSB u32 at +0x18)
//   vehicle media per bank  the same for veh_*_media.bnk_pc (2026-12-22)
// 2026-12-22: name pools, container registry / pool, preload pool, weapon stream banks (in ComputeNeeds)
// phase 2 (2026-10-12, prototype counts = live: vehicles 133, items_inventory 108, Mixtape 152,
//   radio cues 999 of the stations): vehicles, items_inventory, Mixtape tracks, radio cues
// 2026-12-23: text memory (string tables of the language that needs most)
// Only the <Table> element is counted; <TableTemplates> holds entries the game never loads.

#include "needs.h"
#include "content.h"
#include "asm_merge.h"
#include "merge_cache.h"
#include <cstring>
#include <cstdlib>
#include <cctype>
#include <set>

struct Need { std::string name; DWORD count; };
static std::vector<Need> g_Needs;
static NeedStepFn g_Step;

// the <Table>...</Table> body, or empty
static std::string TableBody(const std::string& x)
{
    size_t a = x.find("<Table>");
    if (a == std::string::npos) return std::string();
    a += 7;
    size_t b = x.find("</Table>", a);
    return x.substr(a, b == std::string::npos ? std::string::npos : b - a);
}

static size_t CountOf(const std::string& s, const char* what)
{
    size_t n = 0, len = strlen(what);
    for (size_t p = s.find(what); p != std::string::npos; p = s.find(what, p + len)) n++;
    return n;
}

size_t CountTableEntries(const std::string& xtbl, const char* tag)
{
    std::string body = TableBody(xtbl);
    size_t n = 0, tagLen = strlen(tag);
    int depth = 0;
    for (size_t p = body.find('<'); p != std::string::npos; p = body.find('<', p + 1))
    {
        if (body.compare(p, 4, "<!--") == 0)
        {
            size_t e = body.find("-->", p);
            if (e == std::string::npos) break;
            p = e;
            continue;
        }
        size_t e = body.find('>', p);
        if (e == std::string::npos) break;
        char c = p + 1 < body.size() ? body[p + 1] : 0;
        if (c == '?' || c == '!') { p = e; continue; }
        if (c == '/') { depth--; p = e; continue; }
        bool selfClosing = body[e - 1] == '/';
        if (depth == 0 && body.compare(p + 1, tagLen, tag) == 0)
        {
            char after = body[p + 1 + tagLen];
            if (after == '>' || after == ' ' || after == '/' || after == '\t' || after == '\r' || after == '\n') n++;
        }
        if (!selfClosing) depth++;
        p = e;
    }
    return n;
}

// what a string costs in the game's string pools (FUN_00DB53A0): its bytes + the end byte, padded to an even length
// (two end bytes when the length is even)
static DWORD PoolCost(size_t len) { return (DWORD)(len & 1 ? len + 3 : len + 2); }

static std::string Trimmed(const std::string& s)
{
    size_t a = s.find_first_not_of(" \t\r\n"), b = s.find_last_not_of(" \t\r\n");
    return a == std::string::npos ? std::string() : s.substr(a, b - a + 1);
}

static std::string LowerText(std::string s)
{
    for (char& c : s) c = (char)tolower((unsigned char)c);
    return s;
}

// calls fn(text) for every <tag>text</tag> of s (text = up to the next closing tag of the same name)
template <class F> static void EachElement(const std::string& s, const char* tag, F fn)
{
    std::string open = std::string("<") + tag + ">", close = std::string("</") + tag + ">";
    for (size_t p = s.find(open); p != std::string::npos; p = s.find(open, p))
    {
        p += open.size();
        size_t e = s.find(close, p);
        if (e == std::string::npos) return;
        fn(s.substr(p, e - p));
        p = e;
    }
}

// one string pool: Add = the game's FUN_00DB53A0 (every call stores a copy), AddOnce = FUN_00DB5500 (a string that is
// already in the pool, upper / lower case ignored, costs nothing)
struct PoolCount
{
    DWORD bytes = 0;
    std::set<std::string> seen;
    void Add(const std::string& s) { bytes += PoolCost(s.size()); seen.insert(LowerText(s)); }
    void AddOnce(const std::string& s) { if (seen.insert(LowerText(s)).second) bytes += PoolCost(s.size()); }
};

// The size of a weapon upgrade's data by xml field (FUN_00B75A50). Not listed = 4 bytes. *_OM elements name the field
// they belong to and can create its record on their own.
static DWORD UpgradeFieldBytes(const std::string& field)
{
    static const struct { const char* name; DWORD bytes; } sizes[] = {
        {"Time_Management", 0x10}, {"Alt_Time_Management", 0x10}, {"Damage_Max", 0xC}, {"Damage_Min", 0xC},
        {"Melee_Damage_Overrides", 0x10}, {"Tracer_Info", 0x14}, {"Alt_Tracer_Info", 0x14}, {"Flat_Spread_Metrics", 0x14},
        {"Fire_Cone_Metrics", 0x60}, {"Effect_Situations", 8}, {"Projectile_Info", 0x68}, {"Alt_Projectile_Info", 0x68},
        {"Target_Lockon", 0x28}, {"Camera_Info", 100}, {"Burst_Fire_Info", 8}, {"Charge_Release_Info", 0x28},
        {"Overheat_Info", 0x18}, {"Ragdoll_Info", 0x20}, {"Flags", 0xC}, {"Display_Name_Override", 4 + 4 + 0x14 + 4}};
    for (auto& s : sizes)
        if (_stricmp(field.c_str(), s.name) == 0) return s.bytes;
    if (field.size() >= 6 && _stricmp(field.c_str() + field.size() - 6, "Spread") == 0) return 0x4C;
    return 4;
}

// bytes one <Weapon_Upgrade> takes in the upgrade arena, on the safe side: a 0x14 entry, the name, and per field a
// pointer, a 0x14 record and its data; effect / melee material lists by their entries
static DWORD UpgradeBytes(const std::string& x)
{
    std::set<std::string> fields;
    DWORD bytes = 0x14;
    int depth = 0;
    for (size_t p = x.find('<'); p != std::string::npos; p = x.find('<', p + 1))
    {
        size_t e = x.find('>', p);
        if (e == std::string::npos) break;
        char c = x[p + 1];
        if (c == '/') { depth--; p = e; continue; }
        if (c == '!' || c == '?') { p = e; continue; }
        if (depth == 0)
        {
            std::string f = x.substr(p + 1, e - p - 1);
            f = f.substr(0, f.find_first_of(" /\t\r\n"));
            if (f.size() > 3 && _stricmp(f.c_str() + f.size() - 3, "_OM") == 0) f.resize(f.size() - 3);
            fields.insert(f);
        }
        if (x[e - 1] != '/') depth++;
        p = e;
    }
    for (auto& f : fields)
    {
        if (_stricmp(f.c_str(), "Name") == 0 || _stricmp(f.c_str(), "_Editor") == 0 || _stricmp(f.c_str(), "upgrade_price") == 0
            || _stricmp(f.c_str(), "upgrade_description") == 0)
            continue;
        bytes += 4 + 0x14 + UpgradeFieldBytes(f);
    }
    EachElement(x, "Name", [&](const std::string& t) { bytes += (DWORD)t.size() + 4; });
    EachElement(x, "Weapon_Prop_Point", [&](const std::string& t) { bytes += (DWORD)t.size() + 4; });
    bytes += (DWORD)(CountOf(x, "<Constant_Effect") * 0x34 + CountOf(x, "<material_effect>") * 4
                     + CountOf(x, "<melee_material_effects>") * 0x84);
    return bytes;
}

// container pool bytes of a container (FUN_00DB7D80 / FUN_00DD7800 / FUN_00DB78E0): 0x44 + name + its file list
// (4 bytes each) + its extra data (16-aligned, up to 1 KB), per file 0x20 + name; + 3 bytes of alignment per block
static DWORD ContainerBytes(size_t name, size_t prims, size_t extra) { return (DWORD)(0x44 + name + 4 + prims * 4 + 4 + (extra ? extra + 16 : 0)); }
static DWORD PrimBytes(size_t name) { return (DWORD)(0x20 + name + 4); }

static void Add(const char* name, DWORD count, Report* log)
{
    g_Needs.push_back({name, count});
    if (name[0] != '#') Print(log, "  content needs: %s %u\n", name, count);
}

static DWORD Counted(const char* name)
{
    for (auto& n : g_Needs)
        if (n.name == name) return n.count;
    return 0;
}

// One part of the count, only done again when something it read has changed; what it adds is kept with it.
template <class F> static void Part(const char* id, const std::string& param, Report* log, F count)
{
    std::string kept = g_Step(id, param, [&](std::string& data, Report* partLog) {
        size_t before = g_Needs.size();
        count(partLog);
        Packer p;
        for (size_t i = before; i < g_Needs.size(); i++) { p.Str(g_Needs[i].name); p.Num(g_Needs[i].count); }
        g_Needs.resize(before);
        data = p.s;
    }, log);
    Unpacker u(kept);
    while (u.ok && u.p < kept.size())
    {
        std::string name = u.Str();
        g_Needs.push_back({name, u.Num()});
    }
}

static std::string Lines(const std::vector<std::string>& v)
{
    std::string s;
    for (auto& x : v) s += x + "\n";
    return s;
}

typedef DWORD (__cdecl* NeedFn)(const char* name, DWORD count);

// The string tables of a language are loaded whole into two fixed pools: the game's own and the character list of the
// fonts into 0x110000 bytes, 16-aligned; the DLCs' into 0xC800 bytes, which German fills to 97% without mods. A table
// that doesn't fit is left out, so all its texts show as their keys.
static const DWORD TEXT_ROOM = 0x110000, DLC_TEXT_ROOM = 0xC800;

// The game's own limits, for the warnings without LimitAdjuster (its *_OLD constants, all checked in the code).
// "estimate": the count above is an over-estimate, so the number is that estimate for a full table: where the unmodded
// game already fills it (weapon upgrades, startup tables, weapon streams), the estimate for the unmodded game.
static const struct { const char* name; DWORD limit; } GAME_LIMITS[] = {
    {"items_3d", 430}, {"store camera views", 46}, {"interface images", 1664}, {"weapon media per bank", 24},
    {"vehicle media per bank", 15}, {"vehicle components cpu", 0x10000}, {"vehicle components gpu", 0x902000},
    {"compositing layers", 600}, {"customization normals", 8}, {"obscured slots", 1500}, {"obscured VIDs", 10000},
    {"vehicle camera sets", 160}, {"vehicle camera views", 46}, {"vehicles", 132}, {"items_inventory", 110},
    {"characters", 468}, {"cheats", 200}, {"sound banks", 547}, {"main homies", 28}, {"Mixtape tracks", 145},
    {"radio cues", 925}, {"effects", 675}, {"explosions", 100}, {"vfx", 600}, {"vehicle slot", 0x200000},
    {"character slot", 0x200000}, {"character close-up", 0x280000},
    {"item preload cpu", 0xA0000}, {"item preload gpu", 0xCC0000}, {"weapon close-up gpu", 0x190000},
    {"weapon close-up cpu", 0x4000}, {"spawn ranks", 55}, {"ai personalities", 20}, {"animations", 6500},
    {"animation triggers", 7500}, {"animation sounds", 1600}, {"Mixtape names", 0x1000}, {"image names", 0xC000},
    {"character names", 0x2800}, {"compositing names", 0xA000}, {"customization names", 0xB400},
    {"text memory", TEXT_ROOM}, {"DLC text memory", DLC_TEXT_ROOM},
    {"interface slot", 0x85000}, {"unlockables", 384}, {"animation groups", 33},   // the names are compiled in: no new one
    {"anim table heap", 1180000},          // estimate
    {"xml startup pool", 7489653},         // estimate, full in the unmodded game
    {"weapon upgrade bytes", 25917},       // estimate, full in the unmodded game
    {"weapon stream banks", 39},           // estimate: 32 at once, all banks of the unmodded game
    {"containers", 10000},                 // estimate: 9000
    {"containers pool", 1049000}};         // estimate: 832 KB

// without LimitAdjuster: what goes over the game's own limits
static void WarnOverGameLimits(Report* log)
{
    if (!log) return;
    int over = 0;
    for (auto& n : g_Needs)
        for (auto& l : GAME_LIMITS)
            if (n.name == l.name && n.count > l.limit)
            {
                Print(log, "  WARNING: %s: %u needed, the game has room for %u\n", n.name.c_str(), n.count, l.limit);
                if (strstr(l.name, "text memory"))
                    Print(log, "  WARNING: string tables that don't fit are left out, the game shows the keys of their texts\n");
                over++;
            }
    if (over)
        Print(log, "  WARNING: %d limit(s) of the game exceeded: missing items or crashes are likely. Install LimitAdjuster.asi.\n", over);
}

// without LimitAdjuster: the DLC tables load into fixed slots right after the game's own entries, so what mods add
// to these base tables is overwritten (cars: takes the first DLC car's slot)
static void WarnAddedToBaseTables(EffectiveReadFn read, Report* log)
{
    static const struct { const char* table; const char* tag; DWORD own; const char* what; } tables[] = {
        {"vehicles", "Vehicle", 104, "cars"}, {"items_inventory", "Inventory_Item", 94, "inventory items"},
        {"weapons", "Weapon", 82, "weapons"}, {"effects", "Effect", 606, "effects"}};
    if (!log) return;
    std::string t;
    for (auto& b : tables)
    {
        bool dlc = false;
        for (const char* d : {"dlc1_", "dlc2_", "dlc3_"}) dlc = dlc || read(std::string(d) + b.table + ".xtbl", t);
        if (!dlc || !read(std::string(b.table) + ".xtbl", t)) continue;
        DWORD n = (DWORD)CountTableEntries(t, b.tag);
        if (n > b.own)
            Print(log, "  WARNING: mods add %u %s to %s.xtbl. The DLC tables overwrite them: they need LimitAdjuster.asi.\n",
                    n - b.own, b.what, b.table);
    }
}

// without LimitAdjuster: the game's registry of cloth physics files has 384 slots, 376 in use (mod_sims.cpp)
static void WarnClothPhysics(const std::vector<std::string>& modFiles, Report* log)
{
    if (!log) return;
    DWORD n = 0;
    for (const std::string& f : modFiles) n += f.size() > 7 && _stricmp(f.c_str() + f.size() - 7, ".sim_pc") == 0;
    if (n > 8)
        Print(log, "  WARNING: mods have %u cloth physics files (.sim_pc), the game has room for 8 new ones. The rest needs LimitAdjuster.asi.\n", n);
}

void SendNeeds(const NeedList& needs, const NameLists& names, FILE* log)
{
    // cars that crush others, and what is new
    if (auto send = (void (__cdecl*)(const char*, const char*))AdjusterFn("SrttLimits_Names"))
        for (auto& l : names) send(l.first.c_str(), l.second.c_str());
    int firstAdded = 0, entries = -1;
    for (auto& n : needs)
        if (n.first == "#effects first") firstAdded = (int)n.second;
        else if (n.first == "#effects entries") entries = (int)n.second;
    if (entries >= 0)
        if (auto slots = (int (__cdecl*)(int, int))AdjusterFn("SrttLimits_EffectSlots")) slots(firstAdded, entries);
    NeedFn need = (NeedFn)AdjusterFn("SrttLimits_Need");
    if (!need) return;                     // offline dry run / no LimitAdjuster
    for (auto& n : needs)
    {
        if (n.first[0] == '#') continue;
        DWORD cap = need(n.first.c_str(), n.second);
        if (log) fprintf(log, "  content needs: %s %u -> adjuster capacity %u\n", n.first.c_str(), n.second, cap);
    }
}

NeedList ComputeNeeds(EffectiveReadFn read, NeedStepFn step, const std::vector<std::string>& modFiles, bool gameLimits, Report* log)
{
    g_Needs.clear();
    g_Step = step;
    std::string t;
    auto endsWith = [](const std::string& s, const char* end) {
        size_t n = strlen(end);
        return s.size() >= n && _stricmp(s.c_str() + s.size() - n, end) == 0;
    };
    std::vector<std::string> mediaBanks;
    for (const std::string& f : modFiles)
        if (endsWith(f, "_media.bnk_pc")) mediaBanks.push_back(f);

    Part("items", "", log, [&](Report* log) {
    DWORD items = 0;
    const char* itemTables[] = {"items_3d.xtbl", "dlc1_items_3d.xtbl", "dlc2_items_3d.xtbl", "dlc3_items_3d.xtbl"};
    for (const char* n : itemTables)
        if (read(n, t)) items += (DWORD)CountTableEntries(t, "Item");
    if (items) Add("items_3d", items, log);

    if (read("item_cust_cameras.xtbl", t))
    {
        std::string body = TableBody(t);
        size_t views = CountOf(body, "<camera_view>"), sd = CountOf(body, "<standard_def>");
        Add("store camera views", (DWORD)(views > sd ? views - sd : 0), log);
    }

    if (read("bitmap_sheets.xtbl", t))
    {
        std::string body = TableBody(t), sheet;
        DWORD images = 0;
        for (size_t p = body.find("<Name>"); p != std::string::npos; p = body.find("<Name>", p + 6))
        {
            size_t e = body.find("</Name>", p);
            if (e == std::string::npos) break;
            if (read(body.substr(p + 6, e - p - 6) + ".xtbl", sheet))
                images += (DWORD)CountOf(TableBody(sheet), "<Properties>");
        }
        if (images) Add("interface images", images, log);
    }
    });

    Part("media", Lines(mediaBanks), log, [&](Report* log) {
    DWORD media = 0, vehMedia = 0;
    for (const std::string& f : mediaBanks)
    {
        bool wep = _strnicmp(f.c_str(), "wep_", 4) == 0;
        if (f.size() < 17 || (!wep && _strnicmp(f.c_str(), "veh_", 4) != 0)
            || _stricmp(f.c_str() + f.size() - 13, "_media.bnk_pc") != 0 || !read(f, t))
            continue;
        if (t.size() >= 0x1C && memcmp(t.data(), "VWSBPC  ", 8) == 0)
        {
            DWORD n = *(const DWORD*)(t.data() + 0x18);
            DWORD& most = wep ? media : vehMedia;
            if (n > most) most = n;
        }
    }
    if (media) Add("weapon media per bank", media, log);
    // the vanilla 15 are exactly enough for a bank of 15 (no spare needed), so a smaller one isn't reported
    if (vehMedia > 15) Add("vehicle media per bank", vehMedia, log);
    else if (vehMedia) Print(log, "  content needs: vehicle media per bank = %u (vanilla room 15)\n", vehMedia);
    });

    Part("components", "", log, [&](Report* log) {
    // vehicles_preload's externalized_components (wheel / plate records, comp_merge.h) load into
    // two fixed pools set up by FUN_005d3ac0: CPU 0x10000 = always_loaded_veh.cpeg + cvcomp + cpeg,
    // GPU 0x902000 = always_loaded_veh.gpeg + gvcomp + gpeg, each 0x80-aligned. Too big -> the load
    // fails silently and the first car with a wheel crashes (0x007517D4). In BYTES.
    {
        auto al = [](size_t x) { return (DWORD)((x + 0x7F) & ~(size_t)0x7F); };
        DWORD cpu = 0, gpu = 0;
        bool ok = true;
        const char* cpuFiles[] = {"always_loaded_veh.cpeg_pc", "externalized_components.cvcomp_pc", "externalized_components.cpeg_pc"};
        const char* gpuFiles[] = {"always_loaded_veh.gpeg_pc", "externalized_components.gvcomp_pc", "externalized_components.gpeg_pc"};
        for (const char* n : cpuFiles) { ok = ok && read(n, t); cpu += al(t.size()); }
        for (const char* n : gpuFiles) { ok = ok && read(n, t); gpu += al(t.size()); }
        if (ok)
        {
            Add("vehicle components cpu", cpu, log);
            Add("vehicle components gpu", gpu, log);
            if ((cpu > 0x10000 || gpu > 0x902000))
                Print(log, "  NOTE: vehicle components need more than the game's pools (CPU 65536 / GPU 9445376 bytes):"
                             " LimitAdjuster must raise them ([Vehicles] ExternalizedCpuKB / ExternalizedGpuKB)\n");
        }
    }
    });

    Part("customization", "", log, [&](Report* log) {
    // customization compositing layers / normals (FUN_009FBCC0; vanilla caps 600 / 8, 374 / 8 used)
    if (read("customization_compositing.xtbl", t))
        if (DWORD n = (DWORD)CountTableEntries(t, "Composite_Layer")) Add("compositing layers", n, log);
    if (read("customization_normals.xtbl", t))
        if (DWORD n = (DWORD)CountTableEntries(t, "Normals")) Add("customization normals", n, log);

    // obscured slot / VID entries of all customization items (each from one shared pool: vanilla 1500 /
    // 10000, a full pool crashes the item load) -- base + DLC tables, <Table> only
    {
        DWORD slots = 0, vids = 0;
        const char* itemTables[] = {"customization_items.xtbl", "dlc1_customization_items.xtbl",
                                    "dlc2_customization_items.xtbl", "dlc3_customization_items.xtbl"};
        for (const char* n : itemTables)
            if (read(n, t))
            {
                std::string body = TableBody(t);
                slots += (DWORD)CountOf(body, "<Obscured_slot>");
                vids += (DWORD)CountOf(body, "<Obscured_VID>");
            }
        if (slots) Add("obscured slots", slots, log);
        if (vids) Add("obscured VIDs", vids, log);
    }
    });

    Part("vehicles", "", log, [&](Report* log) {
    // vehicle tuning cameras (vehicle_cust_cameras_new.xtbl, the same parser as the store cameras):
    // <camera> sets, and the most HD <camera_view>s in one set (a view with <standard_def> is the
    // SD half of its HD view and takes no slot)
    if (read("vehicle_cust_cameras_new.xtbl", t))
    {
        std::string body = TableBody(t);
        DWORD sets = (DWORD)CountTableEntries(t, "camera"), most = 0;
        for (size_t p = body.find("<camera>"); p != std::string::npos;)
        {
            size_t next = body.find("<camera>", p + 8);
            std::string set = body.substr(p, next == std::string::npos ? std::string::npos : next - p);
            size_t views = CountOf(set, "<camera_view>"), sd = CountOf(set, "<standard_def>");
            if (views > sd && views - sd > most) most = (DWORD)(views - sd);
            p = next;
        }
        if (sets) Add("vehicle camera sets", sets, log);
        if (most) Add("vehicle camera views", most, log);
    }

    // slots that are shared with the DLC
    // vehicles: slots the cars take -- base 0..103, DLC from 104 (dlc1..3_vehicles.xtbl), the main
    // table's cars past the vanilla 104 from max(121, last DLC slot + 1) (content_vehicles.cpp)
    if (read("vehicles.xtbl", t))
    {
        DWORD main = (DWORD)CountTableEntries(t, "Vehicle"), dlc = 0;
        const char* dlcTables[] = {"dlc1_vehicles.xtbl", "dlc2_vehicles.xtbl", "dlc3_vehicles.xtbl"};
        for (const char* n : dlcTables)
            if (read(n, t)) dlc += (DWORD)CountTableEntries(t, "Vehicle");
        DWORD first = 104 + dlc > 121 ? 104 + dlc : 121;
        if (main) Add("vehicles", main > 104 ? first + main - 104 : 104 + dlc, log);
    }
    });

    Part("tables", "", log, [&](Report* log) {
    // items_inventory slots: base 0..93, DLC 94..103 (dlc2/3_items_inventory.xtbl), the main table's
    // items past the vanilla 94 from 104 (content_weapons.cpp INV_FIRST_ADDED)
    if (read("items_inventory.xtbl", t))
    {
        DWORD main = (DWORD)CountTableEntries(t, "Inventory_Item"), dlc = 0;
        const char* dlcTables[] = {"dlc1_items_inventory.xtbl", "dlc2_items_inventory.xtbl", "dlc3_items_inventory.xtbl"};
        for (const char* n : dlcTables)
            if (read(n, t)) dlc += (DWORD)CountTableEntries(t, "Inventory_Item");
        DWORD added = main > 94 ? main - 94 : 0;
        if (main) Add("items_inventory", 94 + (dlc > 10 ? dlc : 10) + added, log);
    }
    // characters: <Character> entries of character.xtbl + dlc1..3_character.xtbl (FUN_00BE7C80, 405 on 10-12)
    {
        DWORD n = 0;
        const char* tables[] = {"character.xtbl", "dlc1_character.xtbl", "dlc2_character.xtbl", "dlc3_character.xtbl"};
        for (const char* f : tables)
            if (read(f, t)) n += (DWORD)CountTableEntries(t, "Character");
        if (n) Add("characters", n, log);
    }
    // cheats: <Cheats> entries of cheats.xtbl (FUN_006FA890, 109 on 10-12)
    if (read("cheats.xtbl", t))
        if (DWORD n = (DWORD)CountTableEntries(t, "Cheats")) Add("cheats", n, log);
    // phase 3: sound banks = entries of audio_banks.xtbl + dlc1..3_audio_banks.xtbl (549 on 10-12 = live);
    // main homies = homies.xtbl <Homie> entries without a <Framework> (DLC homies have their own pool; 25)
    {
        DWORD n = 0;
        const char* tables[] = {"audio_banks.xtbl", "dlc1_audio_banks.xtbl", "dlc2_audio_banks.xtbl", "dlc3_audio_banks.xtbl"};
        for (const char* f : tables)
            if (read(f, t)) n += (DWORD)CountTableEntries(t, "NewEntity");
        if (n) Add("sound banks", n, log);
    }
    if (read("homies.xtbl", t))
    {
        std::string body = TableBody(t);
        DWORD n = 0;
        for (size_t p = body.find("<Homie>"); p != std::string::npos;)
        {
            size_t e = body.find("</Homie>", p);
            if (e == std::string::npos) break;
            std::string h = body.substr(p, e - p);
            size_t f = h.find("<Framework>");
            bool dlc = false;
            if (f != std::string::npos)
            {
                size_t v = h.find_first_not_of(" \t\r\n", f + 11);
                dlc = v != std::string::npos && h[v] != '<';
            }
            if (!dlc) n++;
            p = body.find("<Homie>", e);
        }
        if (n) Add("main homies", n, log);
    }
    // Mixtape tracks: <Track>s of playlist_artist_track.xtbl (FUN_0083D130)
    if (read("playlist_artist_track.xtbl", t))
        if (DWORD n = (DWORD)CountOf(TableBody(t), "<Track>")) Add("Mixtape tracks", n, log);
    // radio cues: every distinct <Cue> name of the station tables in radio_stations.xtbl (FUN_0055B630
    // registers each name once); plugins that register more ask the Limit Adjuster themselves
    if (read("radio_stations.xtbl", t))
    {
        std::string list = TableBody(t), st;
        std::set<std::string> cues;
        for (size_t p = list.find("<Filename>"); p != std::string::npos; p = list.find("<Filename>", p + 10))
        {
            size_t e = list.find("</Filename>", p);
            if (e == std::string::npos) break;
            if (!read(list.substr(p + 10, e - p - 10), st)) continue;
            std::string body = TableBody(st);
            for (size_t c = body.find("<Cue>"); c != std::string::npos; c = body.find("<Cue>", c + 5))
            {
                size_t ce = body.find("</Cue>", c);
                if (ce == std::string::npos) break;
                std::string name = body.substr(c + 5, ce - c - 5);
                size_t a = name.find_first_not_of(" \t\r\n"), b = name.find_last_not_of(" \t\r\n");
                if (a == std::string::npos) continue;
                name = name.substr(a, b - a + 1);
                for (char& ch : name) ch = (char)tolower((unsigned char)ch);
                cues.insert(name);
            }
        }
        DWORD n = (DWORD)cues.size();
        if (n) Add("radio cues", n, log);
    }
    });

    Part("texts", "", log, [&](Report* log) {
    static const char* const languages[] = {"us", "de", "es", "fr", "it", "nl", "cz", "pl", "ru"};     // of FUN_00848E20
    static const char* const own[] = {"static", "hud", "activity", "diversion", "mission", "menu", "multiplayer", "customize",
                                      "subtitle", "platform_pc", "patch0"};
    static const char* const dlcs[] = {"dlc1", "dlc2", "dlc3"};
    DWORD most = 0, mostDlc = 0;
    const char *lang = "", *langDlc = "";
    for (const char* l : languages)
    {
        DWORD bytes = 0, dlcBytes = 0;
        for (const char* n : own)
            if (read(std::string(n) + "_" + l + ".le_strings", t)) bytes = ((bytes + 15) & ~15u) + (DWORD)t.size();
        for (const char* n : dlcs)
            if (read(std::string(n) + "_" + l + ".le_strings", t)) dlcBytes += (DWORD)t.size();
        if (bytes && read(std::string("charlist_") + l + ".dat", t))
        {
            size_t p = t.find("count=");
            if (p != std::string::npos) bytes = ((bytes + 15) & ~15u) + 4 * strtoul(t.c_str() + p + 6, nullptr, 10);
        }
        if (bytes > most) { most = bytes; lang = l; }
        if (dlcBytes > mostDlc) { mostDlc = dlcBytes; langDlc = l; }
    }
    // exact, so no spare is needed: only reported when the game's room isn't enough
    if (most > TEXT_ROOM) Add("text memory", most, log);
    if (mostDlc > DLC_TEXT_ROOM) Add("DLC text memory", mostDlc, log);
    if (most) Print(log, "  text memory: %u of the game's %u bytes (%s), DLC %u of %u (%s)\n", most, TEXT_ROOM, lang, mostDlc, DLC_TEXT_ROOM, langDlc);
    });

    Part("effects", "", log, [&](Report* log) {
    // effect info slots (the Limit Adjuster's added effects, 2026-10-14): the DLC effects tables load from their first
    // entry's Info_Slot_Index (vanilla 606 / 627 / 652) and may carry mod rows (some mods
    // append to dlc3_effects.xtbl) -> added base entries start after the last DLC table's end
    {
        int firstAdded = 666, mainCount = 0;
        if (read("effects.xtbl", t))
            mainCount = (int)CountTableEntries(t, "Effect");
        const char* fxTables[] = {"dlc1_effects.xtbl", "dlc2_effects.xtbl", "dlc3_effects.xtbl"};
        for (const char* n : fxTables)
        {
            if (!read(n, t)) continue;
            std::string body = TableBody(t);
            size_t p = body.find("<Info_Slot_Index>");
            if (p == std::string::npos) continue;
            int start = atoi(body.c_str() + p + 17);
            int end = start + (int)CountTableEntries(t, "Effect");
            Print(log, "  content needs: %s effect slots %d..%d\n", n, start, end - 1);
            if (end > firstAdded) firstAdded = end;
        }
        Add("#effects first", (DWORD)firstAdded, log);      // for SrttLimits_EffectSlots
        Add("#effects entries", (DWORD)mainCount, log);
        Print(log, "  content needs: effects.xtbl %d entries (vanilla 606): added ones from slot %d\n", mainCount, firstAdded);
        // LimitAdjuster [Effects]: slots in use = the last DLC end + the
        // base entries past the vanilla 606 (placed after it, see above)
        int slots = firstAdded + (mainCount > 606 ? mainCount - 606 : 0);
        if (mainCount > slots) slots = mainCount;
        Add("effects", (DWORD)slots, log);
    }
    // explosions (no bound in the game: base + DLC appended) and vfx (no bound)
    {
        DWORD ex = 0, vx = 0;
        const char* exTables[] = {"explosions.xtbl", "dlc1_explosions.xtbl", "dlc2_explosions.xtbl", "dlc3_explosions.xtbl"};
        for (const char* n : exTables)
            if (read(n, t)) ex += (DWORD)CountTableEntries(t, "Explosion");
        const char* vxTables[] = {"vfx.xtbl", "dlc1_vfx.xtbl", "dlc2_vfx.xtbl", "dlc3_vfx.xtbl"};
        for (const char* n : vxTables)
            if (read(n, t)) vx += (DWORD)CountTableEntries(t, "Effect");
        if (ex) Add("explosions", ex, log);
        if (vx) Add("vfx", vx, log);
    }
    });

    Part("containers", "", log, [&](Report* log) {
    // vehicle slot (bytes): every streamed vehicle container (types 1 / 2) must fit ONE stream slot with its cpu + gpu
    // + 0x80 per primitive (FUN_005D42D0 / FUN_00DDAF50; vanilla 2 MB, too big = the car is deleted on spawn)
    {
        DWORD most = 0;
        const char* asms[] = {"vehicle_containers.asm_pc", "dlc1_vehicle_containers.asm_pc", "dlc2_vehicle_containers.asm_pc",
                              "dlc3_vehicle_containers.asm_pc"};
        for (const char* f : asms)
        {
            AsmFile a;
            std::string err;
            if (!read(f, t) || !ParseAsm(t, a, err)) continue;
            for (auto& c : a.containers)
            {
                if (c.type != 1 && c.type != 2) continue;
                DWORD use = 0;
                for (auto& p : c.prims) use += p.cpu + p.gpu + 0x80;
                if (use > most) most = use;
            }
        }
        if (most) Add("vehicle slot", most, log);
    }
    // characters (bytes, gpu): a container of type 7 (in the world) must fit one of the 25 "Character slots" {cpu 80 KB, gpu
    // 2 MB}, one of type 8 (<name>_high) a close-up slot {cpu 38 KB, gpu 2.5 MB} (FUN_005D42D0). Only gpu, the textures and
    // meshes, can be raised; the game's own use half of the cpu part.
    {
        DWORD most[2] = {0, 0};
        const DWORD cpuRoom[2] = {0x14000, 0x9800};
        const char* asms[] = {"character_containers.asm_pc", "dlc1_character_containers.asm_pc", "dlc2_character_containers.asm_pc",
                              "dlc3_character_containers.asm_pc"};
        for (const char* f : asms)
        {
            AsmFile a;
            std::string err;
            if (!read(f, t) || !ParseAsm(t, a, err)) continue;
            for (auto& c : a.containers)
            {
                if (c.type != 7 && c.type != 8) continue;
                const int kind = c.type - 7;
                DWORD gpu = 0, cpu = 0;
                for (auto& p : c.prims) { gpu += p.gpu + 0x80; cpu += p.cpu + 0x10; }
                if (gpu > most[kind]) most[kind] = gpu;
                if (cpu > cpuRoom[kind])
                    Print(log, "  WARNING: character '%s': %u bytes of cpu data, the game has room for %u: it won't load\n",
                          c.name.c_str(), cpu, cpuRoom[kind]);
            }
        }
        if (most[0]) Add("character slot", most[0], log);
        if (most[1]) Add("character close-up", most[1], log);
    }
    // item preload (bytes): allocator 7 holds every Permanent items_3d item's container of items_preload_containers.asm_pc
    // + the shared peg (FUN_008FA9D0; vanilla cpu 640 KB / gpu 12.75 MB, full = invisible weapons / no low-res textures).
    // The sum over all containers (+ 16 B alignment per prim) is a slight over-estimate (live 10-10: -43 KB / -238 KB).
    {
        AsmFile a;
        std::string err;
        if (read("items_preload_containers.asm_pc", t) && ParseAsm(t, a, err))
        {
            DWORD cpu = 0, gpu = 0;
            for (auto& c : a.containers)
                for (auto& p : c.prims) { cpu += p.cpu + 0x10; gpu += p.gpu + 0x10; }
            if (cpu) Add("item preload cpu", cpu, log);
            if (gpu) Add("item preload gpu", gpu, log);
        }
    }
    // weapon close-up pool (bytes): the biggest weapon high-res container (asm type 6, <mesh>_high) of the item asms
    // must fit the "weapon high res gpu" mempool (FUN_005D42D0; vanilla 1,638,400 gpu / 16 KB cpu); + alignment slack
    // per primitive (gpu 4 KB, cpu 0x80)
    {
        DWORD gpu = 0, cpu = 0;
        const char* asms[] = {"items_containers.asm_pc", "dlc1_items_containers.asm_pc", "dlc2_items_containers.asm_pc",
                              "dlc3_items_containers.asm_pc"};
        for (const char* f : asms)
        {
            AsmFile a;
            std::string err;
            if (!read(f, t) || !ParseAsm(t, a, err)) continue;
            for (auto& c : a.containers)
            {
                if (c.type != 6) continue;
                DWORD g = 0, k = 0;
                for (auto& p : c.prims) { g += p.gpu + 0x1000; k += p.cpu + 0x80; }
                if (g > gpu) gpu = g;
                if (k > cpu) cpu = k;
            }
        }
        if (gpu) Add("weapon close-up gpu", gpu, log);
        if (cpu) Add("weapon close-up cpu", cpu, log);
    }
    });

    Part("anims", "", log, [&](Report* log) {
    // anim table heap (bytes): the parsed anim tables stay in one mempool (vanilla 768 KB; full = empty anim system).
    // Need = ~0.14 x all anim tables (the anim_* / plym / plyf xtbls + every set file anim_set_filenames.xtbl lists):
    // live 10-18 628,516 B for 4,502,510 B of tables -> x 0.2 + 64 KB
    {
        static const char* tables[] = {
            "anim_actions.xtbl", "anim_auto.xtbl", "anim_blend_trees.xtbl", "anim_boats.xtbl", "anim_boats_craft.xtbl",
            "anim_boats_sped1.xtbl", "anim_correction_offsets.xtbl", "anim_customization.xtbl", "anim_default.xtbl",
            "anim_environment.xtbl", "anim_face.xtbl", "anim_files.xtbl", "anim_files_flags.xtbl", "anim_flinches.xtbl",
            "anim_gang_customization.xtbl", "anim_groups.xtbl", "anim_heli.xtbl", "anim_ik_location.xtbl",
            "anim_ik_situation.xtbl", "anim_jet.xtbl", "anim_moto.xtbl", "anim_moto_atv.xtbl", "anim_moto_cruiser.xtbl",
            "anim_moto_dirt.xtbl", "anim_moto_jetbike.xtbl", "anim_moto_rocket.xtbl", "anim_plane_standard.xtbl",
            "anim_planes.xtbl", "anim_police_4d.xtbl", "anim_prop_sets.xtbl", "anim_set_filenames.xtbl",
            "anim_set_properties.xtbl", "anim_states.xtbl", "anim_synced.xtbl", "anim_transitions.xtbl",
            "anim_triggers.xtbl", "anim_vehicles.xtbl", "plyf.xtbl", "plym.xtbl"};
        std::set<std::string> seen;
        unsigned long long bytes = 0;
        for (const char* f : tables)
            if (read(f, t)) { bytes += t.size(); seen.insert(f); }
        if (read("anim_set_filenames.xtbl", t))
        {
            std::string body = TableBody(t), tag = "<Anim_Set_Filename><Name>";
            for (size_t p = body.find(tag); p != std::string::npos; p = body.find(tag, p + 1))
            {
                size_t a = p + tag.size(), e = body.find('<', a);
                if (e == std::string::npos) break;
                std::string name = body.substr(a, e - a);
                for (auto& ch : name) ch = (char)tolower((unsigned char)ch);
                std::string data;
                if (seen.insert(name).second && read(name.c_str(), data)) bytes += data.size();
            }
        }
        if (bytes) Add("anim table heap", (DWORD)(bytes / 5) + 0x10000, log);
    }
    // spawn ranks: <Rank> entries of spawn_info_ranks.xtbl (FUN_00BE8FD0 appends them without a bound; 55 in the
    // patch_compressed copy = the whole vanilla table)
    if (read("spawn_info_ranks.xtbl", t))
        if (DWORD n = (DWORD)CountTableEntries(t, "Rank")) Add("spawn ranks", n, log);
    // ai personalities: <Personality> entries of ai_personalities.xtbl (FUN_005067D0 stops at 20; 17 vanilla)
    if (read("ai_personalities.xtbl", t))
        if (DWORD n = (DWORD)CountTableEntries(t, "Personality")) Add("ai personalities", n, log);
    // animation properties: one record per <Anim_file> of anim_files.xtbl (<Files><Anim_files><Anim_file>, nested;
    // FUN_0049A110; 5993 with mods 10-15), the anim sets add the few they name that anim_files doesn't list (spare)
    if (read("anim_files.xtbl", t))
    {
        std::string body = TableBody(t);
        if (DWORD n = (DWORD)CountOf(body, "<Anim_file>")) Add("animations", n, log);

        // xml startup pool (bytes): the startup xtbl parse pool (vanilla 5 MB) ran out in anim_files at line 5995 of 6162
        // (10-18, parser error text) -> ~2 x the file; x 2.5 + 1 MB
        Add("xml startup pool", (DWORD)((unsigned long long)t.size() * 5 / 2) + 0x100000, log);
        // animation triggers: every <Trigger> is one 8-byte entry of the trigger list pool (7232 with mods 10-15 = live)
        if (DWORD n = (DWORD)CountOf(body, "<Trigger>")) Add("animation triggers", n, log);
        // animation sounds: every <Sound> is one 28-byte entry of a table with no bound (vanilla 1600; 1596 used 10-18)
        if (DWORD n = (DWORD)CountOf(body, "<Sound>")) Add("animation sounds", n, log);
    }
    });

    Part("names", "", log, [&](Report* log) {
    // ---- pools of names and small records, sized in BYTES (2026-12-22) ----
    // Text pools: the game's own cost per string (PoolCost); the rest are estimates on the safe side. All were compared
    // with a live log (2026-12-21): none is below the real use.

    // Mixtape: <Artist_Name> + <Track_Name> of every track, each text stored once (FUN_0083D130)
    if (read("playlist_artist_track.xtbl", t))
    {
        PoolCount pool;
        std::string body = TableBody(t);
        for (const char* tag : {"Artist_Name", "Track_Name"})
            EachElement(body, tag, [&](const std::string& x) { pool.AddOnce(Trimmed(x)); });
        if (pool.bytes) Add("Mixtape names", pool.bytes, log);
    }
    // interface image names: sheet names + every image name (FUN_00E90660 / FUN_00E902F0), no sharing
    if (read("bitmap_sheets.xtbl", t))
    {
        PoolCount pool;
        std::string sheet;
        EachElement(TableBody(t), "Name", [&](const std::string& n) {
            pool.Add(Trimmed(n) + "_____");                      // stored with an extension
            if (read(Trimmed(n) + ".xtbl", sheet))
                EachElement(TableBody(sheet), "Properties", [&](const std::string& prop) {
                    size_t a = prop.find("<Name>"), b = prop.find("</Name>");
                    pool.Add(a == std::string::npos || b == std::string::npos ? std::string() : prop.substr(a + 6, b - a - 6));
                });
        });
        if (pool.bytes) Add("image names", pool.bytes, log);
    }
    // character names: every <Character>'s <Name> + its <ForcedVariant> (FUN_00BE7C80), no sharing
    {
        PoolCount pool;
        for (const char* f : {"character.xtbl", "dlc1_character.xtbl", "dlc2_character.xtbl", "dlc3_character.xtbl"})
            if (read(f, t))
            {
                std::string body = TableBody(t);
                EachElement(body, "Name", [&](const std::string& x) { pool.Add(Trimmed(x)); });
                EachElement(body, "ForcedVariant", [&](const std::string& x) { pool.Add(Trimmed(x)); });
            }
        if (pool.bytes) Add("character names", pool.bytes, log);
    }
    // compositing names (FUN_009FBCC0): texture file names of the normals (each stored) and layers (stored once)
    {
        PoolCount pool;
        auto leafs = [&](const std::string& body, bool once) {
            for (size_t p = body.find('>'); p != std::string::npos; p = body.find('>', p + 1))
            {
                size_t e = body.find('<', p);
                if (e == std::string::npos) break;
                std::string x = Trimmed(body.substr(p + 1, e - p - 1));
                if (x.empty() || body[e + 1] != '/') continue;
                if (once) pool.AddOnce(x); else pool.Add(x);
            }
        };
        if (read("customization_normals.xtbl", t)) leafs(TableBody(t), false);
        if (read("customization_compositing.xtbl", t)) leafs(TableBody(t), true);
        if (pool.bytes) Add("compositing names", pool.bytes, log);
    }
    // customization names (FUN_009FC980): mesh and cloth simulation file names of every wear option and variant, stored
    // once; + the body / face slider names of player_creation.xtbl (FUN_009F5960)
    // the wear options' own lists (VIDs, materials, variants) go into the container pool, see below
    DWORD custBytes = 0;
    {
        PoolCount pool;
        for (const char* f : {"customization_items.xtbl", "dlc1_customization_items.xtbl", "dlc2_customization_items.xtbl",
                              "dlc3_customization_items.xtbl"})
            if (read(f, t))
            {
                std::string body = TableBody(t);
                EachElement(body, "Filename", [&](const std::string& x) { pool.AddOnce(Trimmed(x)); });
                EachElement(body, "Cloth_Sim_Filename", [&](const std::string& x) { if (x.find('<') == std::string::npos) pool.AddOnce(Trimmed(x)); });
                EachElement(body, "Wear_Option", [&](const std::string& w) {
                    custBytes += 0x60 + 4 * (DWORD)(CountOf(w, "<VID>") + CountOf(w, "<Material>")) + 0x20 * (DWORD)CountOf(w, "<Variant>");
                });
            }
        if (read("player_creation.xtbl", t))
            EachElement(TableBody(t), "Name", [&](const std::string& x) { pool.AddOnce(Trimmed(x)); });
        if (pool.bytes) Add("customization names", pool.bytes, log);
        if (custBytes) Add("#wear option bytes", custBytes, log);
    }
    if (read("weapon_upgrades.xtbl", t))
    {
        DWORD bytes = 0;
        EachElement(TableBody(t), "Weapon_Upgrade", [&](const std::string& x) { bytes += UpgradeBytes(x); });
        if (bytes) Add("weapon upgrade bytes", bytes, log);
    }
    });

    // preload pool: the game loads these two packs whole (FUN_0070F100 / FUN_0070EFE0) and takes ~486 KB more of it for
    // the animation system; live 18,181,364 B, unchanged from 10-10 to 12-21
    {
        DWORD bytes = GamePackDataSize("preload_anim.vpp_pc"), rigs = GamePackDataSize("preload_rigs.vpp_pc");
        if (bytes && rigs) Add("preload pool", bytes + rigs + 0x100000, log);
    }
    // weapon stream banks: every wep_*_media bank the game can play from; one that was streamed stays registered
    // (FUN_00552830, no unload), so all of them is the most there can be
    {
        std::set<std::string> banks;
        std::vector<std::string> names = GameFileNames();
        names.insert(names.end(), modFiles.begin(), modFiles.end());
        for (const std::string& n : names)
        {
            std::string l = LowerText(n);
            if (l.size() >= 17 && l.compare(0, 4, "wep_") == 0 && l.compare(l.size() - 13, 13, "_media.bnk_pc") == 0) banks.insert(l);
        }
        if (!banks.empty()) Add("weapon stream banks", (DWORD)banks.size(), log);
    }
    // animation files: one record per distinct anim the game streams; the table FILLS AT RUNTIME (10-21: 6494 at boot,
    // 8000 = full after 3 min), far past the anim_files count -> every distinct .anim_pc name the game can load: pack
    // entries (game + mods) and the primitives of every .asm_pc (anims inside str2 containers). ~16300 on 10-21.
    {
        std::vector<std::string> names = GameFileNames();
        names.insert(names.end(), modFiles.begin(), modFiles.end());
        std::set<std::string> anims, asms;
        auto lower = [](std::string x) { for (auto& ch : x) ch = (char)tolower((unsigned char)ch); return x; };
        auto isAnim = [](const std::string& x) { return x.size() > 8 && x.compare(x.size() - 8, 8, ".anim_pc") == 0; };
        for (const std::string& n : names)
        {
            std::string l = lower(n);
            if (isAnim(l)) anims.insert(l);
            else if (l.size() > 7 && l.compare(l.size() - 7, 7, ".asm_pc") == 0) asms.insert(l);
            else if (l.size() > 8 && l.compare(l.size() - 8, 8, ".asm.xml") == 0) asms.insert(l.substr(0, l.size() - 8) + ".asm_pc");
        }
        DWORD bad = 0, uiSlot = 0;
        DWORD containers = 0, poolBytes = 0;
        // the container pool 0x0489CAC0 holds the containers of these asms (their loads pass it: FUN_008F97E0, FUN_005CD1F0,
        // FUN_00821170, FUN_009FB1D0, FUN_00BE3CF0, FUN_00903870, FUN_00BB6110); the DLC ones go elsewhere
        static const std::set<std::string> pooled = {
            "items_preload_containers.asm_pc", "items_containers.asm_pc", "vfx_preload_containers.asm_pc", "vfx_containers.asm_pc",
            "customize_item.asm_pc", "customize_player.asm_pc", "character_containers.asm_pc", "morph_containers.asm_pc",
            "skybox_container.asm_pc"};
        size_t direct = anims.size();
        for (const std::string& f : asms)
        {
            // per file: containers, bytes in the container pool, biggest UI container, animation names; or why not
            std::string kept = step("asm " + f, "", [&](std::string& data, Report*) {
                AsmFile a;
                std::string err, t;
                Packer p;
                if (!read(f, t) || !ParseAsm(t, a, err))
                {
                    p.Num(0);
                    p.Str(err);
                    data = p.s;
                    return;
                }
                int uiType = -1;
                bool inPool = pooled.count(f) != 0;
                DWORD pool = 0, ui = 0;
                std::set<std::string> found;
                for (auto& e : a.tables[2])
                    if (_stricmp(e.first.c_str(), "UI") == 0) uiType = e.second;
                for (auto& c : a.containers)
                {
                    DWORD cpu = 0;
                    if (inPool) pool += ContainerBytes(c.name.size(), c.prims.size(), c.aux.size());
                    for (auto& p : c.prims)
                    {
                        if (inPool) pool += PrimBytes(p.name.size());
                        std::string l = lower(p.name);
                        if (isAnim(l)) found.insert(l);
                        cpu += p.cpu + 0x10;
                    }
                    if (c.type == uiType && cpu > ui) ui = cpu;
                }
                p.Num(1);
                p.Num((DWORD)a.containers.size());
                p.Num(pool);
                p.Num(ui);
                p.Num((DWORD)found.size());
                for (auto& n : found) p.Str(n);
                data = p.s;
            }, log);
            Unpacker u(kept);
            if (!u.Num())
            {
                if (bad++ < 20) Print(log, "  animation files: can't read %s (%s)\n", f.c_str(), u.Str().c_str());
                continue;
            }
            containers += u.Num();
            poolBytes += u.Num();
            DWORD ui = u.Num();
            if (ui > uiSlot) uiSlot = ui;
            for (DWORD n = u.Num(); n && u.ok; n--) anims.insert(u.Str());
        }
        Print(log, "  animation files: %u pack entries, %u in %u asms, %u file names\n", (unsigned)direct, (unsigned)(anims.size() - direct), (unsigned)asms.size(), (unsigned)names.size());
        if (bad) Print(log, "  animation files: %u of %u asms unreadable\n", bad, (unsigned)asms.size());
        // container registry: one entry per loaded container. Every declaration of every asm, an over-estimate (interiors
        // and city zones come and go, some are declared twice) that covers the few the game makes itself
        // (12-22: 8928 declared, live peak 7244)
        if (containers) Add("containers", containers, log);
        // + the lists of the wear options and 64 KB for the action nodes' load (12-22: 1,125,171, live 913,552)
        if (poolBytes) Add("containers pool", poolBytes + Counted("#wear option bytes") + 0x10000, log);
        if (!anims.empty()) Add("animation files", (DWORD)anims.size(), log);
        // interface slot (bytes): allocator 20 "Interface slots" is ONE 0x85000 block; the biggest UI container (asm
        // type "UI": hud.str2_pc, 545,941 cpu in one merge = no HUD) must fit, + 16 B alignment per prim
        if (uiSlot) Add("interface slot", uiSlot, log);
    }

    if (gameLimits)
    {
        // two more that LimitAdjuster sizes by itself
        DWORD n = 0;
        for (const char* f : {"unlockables.xtbl", "dlc1_unlockables.xtbl", "dlc2_unlockables.xtbl", "dlc3_unlockables.xtbl"})
            if (read(f, t)) n += (DWORD)CountTableEntries(t, "Unlockable");
        if (n) Add("unlockables", n, log);
        if (read("anim_groups.xtbl", t))
            if (DWORD g = (DWORD)CountTableEntries(t, "Anim_Group")) Add("animation groups", g, log);
        WarnOverGameLimits(log);
        WarnAddedToBaseTables(read, log);
        WarnClothPhysics(modFiles, log);
    }
    NeedList out;
    for (auto& n : g_Needs) out.push_back({n.name, n.count});
    return out;
}
