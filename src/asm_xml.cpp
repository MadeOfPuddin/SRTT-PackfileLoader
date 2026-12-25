// asm_xml.cpp -- see asm_xml.h
#include "asm_xml.h"
#include <cstring>

namespace
{
std::string Lower(std::string s)
{
    for (char& c : s) c = (char)tolower((unsigned char)c);
    return s;
}
bool Same(const std::string& a, const std::string& b) { return _stricmp(a.c_str(), b.c_str()) == 0; }
bool Ends(const std::string& s, const char* e)
{
    size_t n = strlen(e);
    return s.size() >= n && s.compare(s.size() - n, n, e) == 0;
}
std::string Trim(const std::string& s)
{
    size_t a = 0, b = s.size();
    while (a < b && isspace((unsigned char)s[a])) a++;
    while (b > a && isspace((unsigned char)s[b - 1])) b--;
    return s.substr(a, b - a);
}
std::string Ext(const std::string& s)
{
    size_t dot = s.rfind('.');
    return dot == std::string::npos ? std::string() : s.substr(dot);
}
std::string Stem(const std::string& s) { return s.substr(0, s.size() - Ext(s).size()); }

// ---- XML ----
// Elements and text only: attributes, comments, <?...?> and <!...> are skipped.
struct Xml
{
    enum What { START, END, DONE, BAD };
    const std::string& d;
    size_t p = 0;
    std::string name, text, err;    // text: what came before this tag
    bool pendingEnd = false;        // of an <empty/> element

    explicit Xml(const std::string& s) : d(s) { if (d.compare(0, 3, "\xEF\xBB\xBF") == 0) p = 3; }
    size_t counted = 0;
    int lines = 1, depth = 0;
    int Line()
    {
        for (; counted < p && counted < d.size(); counted++) lines += d[counted] == '\n';
        return lines;
    }
    What Fail(const std::string& why) { if (err.empty()) err = "line " + std::to_string(Line()) + ": " + why; return BAD; }

    size_t FindIn(char c, size_t a, size_t b) const // npos: not between a and b
    {
        const char* at = (const char*)memchr(d.data() + a, c, b - a);
        return at ? at - d.data() : std::string::npos;
    }
    void Append(size_t a, size_t b)
    {
        while (a < b)
        {
            size_t amp = FindIn('&', a, b);
            if (amp == std::string::npos) { text.append(d, a, b - a); return; }
            text.append(d, a, amp - a);
            size_t semi = FindIn(';', amp, b);
            std::string e = semi != std::string::npos ? d.substr(amp + 1, semi - amp - 1) : "";
            static const struct { const char* n; char c; } known[] = {{"amp", '&'}, {"lt", '<'}, {"gt", '>'}, {"quot", '"'}, {"apos", '\''}};
            char c = 0;
            for (auto& k : known) if (e == k.n) c = k.c;
            if (!c && e.size() > 1 && e[0] == '#')
            {
                long v = e[1] == 'x' ? strtol(e.c_str() + 2, nullptr, 16) : strtol(e.c_str() + 1, nullptr, 10);
                if (v > 0 && v < 256) c = (char)v;
            }
            if (c) { text += c; a = semi + 1; }
            else { text += '&'; a = amp + 1; }
        }
    }

    What Next()
    {
        if (!err.empty()) return BAD;
        text.clear();
        if (pendingEnd) { pendingEnd = false; return END; }
        for (;;)
        {
            size_t lt = d.find('<', p);
            if (lt == std::string::npos) { Append(p, d.size()); p = d.size(); return DONE; }
            Append(p, lt);
            p = lt;
            bool comment = d.compare(lt, 4, "<!--") == 0;
            size_t gt = d.find(comment ? "-->" : ">", comment ? lt + 4 : lt);
            if (gt == std::string::npos) return Fail(comment ? "a comment without -->" : "a tag without >");
            if (comment) { p = gt + 3; continue; }
            char first = d[lt + 1];
            if (first == '?' || first == '!') { p = gt + 1; continue; }
            bool end = first == '/';
            size_t a = lt + 1 + end, b = a;
            while (b < gt && !isspace((unsigned char)d[b]) && d[b] != '/') b++;
            name.assign(d, a, b - a);
            if (name.empty()) return Fail("a tag without a name");
            pendingEnd = !end && d[gt - 1] == '/';
            p = gt + 1;
            return end ? END : START;
        }
    }

    // After START of an element: each(name) for every element in it; each must read that element to its end
    // (Children, Text or Skip). Ends after this element's end tag.
    template <class F> bool Children(F each)
    {
        std::string self = name;
        if (depth > 50) { Fail("elements nested too deep"); return false; }
        depth++;
        for (;;)
        {
            What w = Next();
            if (w == START) { std::string n = name; if (!each(n)) return false; continue; }
            if (w == END) { depth--; return Close(self); }
            if (w == DONE) Fail("<" + self + "> isn't closed");
            return false;
        }
    }
    bool Close(const std::string& self)
    {
        if (name == self) return true;
        Fail("</" + name + "> where </" + self + "> was expected");
        return false;
    }
    bool Text(std::string& out)
    {
        std::string self = name;
        What w = Next();
        if (w == START) Fail("<" + name + "> inside <" + self + ">");
        else if (w == DONE) Fail("<" + self + "> isn't closed");
        if (w != END || !Close(self)) return false;
        out = Trim(text);
        return true;
    }
    bool Skip() { return Children([&](const std::string&) { return Skip(); }); }
};

bool Number(const std::string& s, unsigned& v)
{
    if (s.empty()) return false;
    char* end;
    bool hex = s.size() > 2 && s[0] == '0' && (s[1] == 'x' || s[1] == 'X');
    long long n = _strtoi64(s.c_str(), &end, hex ? 16 : 10);
    if (*end || n < INT_MIN || n > UINT_MAX) return false;
    v = (unsigned)n;
    return true;
}

bool FlagWords(const std::string& s, int bits, unsigned& v)
{
    if (Number(s, v)) return bits == 32 || v < 1u << bits;
    v = 0;
    for (size_t i = 0; i < s.size();)
    {
        size_t e = s.find_first_of(" ,\t\r\n", i);
        if (e == std::string::npos) e = s.size();
        std::string w = s.substr(i, e - i);
        i = e + 1;
        if (w.empty()) continue;
        unsigned n = 2; // IsSplit: the file has a gpu half (Gibbed's name for bit 2 of a primitive)
        if (!(bits == 8 && w == "IsSplit") && (w.compare(0, 7, "Unknown") != 0 || !Number(w.substr(7), n) || n >= (unsigned)bits)) return false;
        v |= 1u << n;
    }
    return true;
}

bool Base64(const std::string& s, std::string& out)
{
    static const char set[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    unsigned v = 0;
    int bits = 0;
    out.clear();
    for (char c : s)
    {
        if (isspace((unsigned char)c)) continue;
        if (c == '=') break;
        const char* at = strchr(set, c);
        if (!at || !c) return false;
        v = v << 6 | (unsigned)(at - set);
        if ((bits += 6) >= 8) { bits -= 8; out += (char)(v >> bits & 0xFF); }
    }
    return true;
}

// ---- rules ----
struct Rule { const char *type, *ext, *prim, *alloc; int flags, index, group; };
const Rule RULES[] = {
#include "asm_rules.inc"
};

bool HasRules(const std::string& type)
{
    for (auto& r : RULES) if (Same(type, r.type)) return true;
    return false;
}

bool FindRule(const std::string& type, const std::string& file, Rule& out)
{
    std::string f = Lower(file), e = Ext(f);
    if (Same(type, "Cust Component") && Ends(f, "_scr.cmorph_pc")) e = "_scr.cmorph_pc";
    for (auto& r : RULES)
        if (Same(type, r.type) && e == r.ext) { out = r; return true; }
    // The game has no such file in a container of this type (a texture in a preloaded item): a texture or mesh is
    // the same everywhere, the allocator and group are those of the container type, if all its files share them.
    const Rule *sameType = nullptr, *sameExt = nullptr;
    for (auto& r : RULES)
    {
        if (Same(type, r.type))
        {
            if (sameType && (strcmp(sameType->alloc, r.alloc) != 0 || sameType->group != r.group)) return false;
            sameType = &r;
        }
        static const char* const common[] = {"Peg", "Character mesh", "Static Mesh", "Rig"};
        for (auto c : common)
            if (e == r.ext && strcmp(r.prim, c) == 0) sameExt = &r;
    }
    if (!sameType || !sameExt) return false;
    out = *sameExt;
    out.alloc = sameType->alloc;
    out.group = sameType->group;
    return true;
}

typedef std::vector<std::pair<std::string, unsigned char>> Table;
const std::string* NameOf(const Table& t, unsigned id)
{
    for (auto& e : t) if (e.second == id) return &e.first;
    return nullptr;
}
bool IdOf(const Table& t, const std::string& name, unsigned char& id)
{
    for (auto& e : t) if (Same(e.first, name)) { id = e.second; return true; }
    return false;
}

// a number (of the XML's own table if it has one, else of the game's) or a name -> the game's id
bool Resolve(const std::string& s, int table, const AsmXml* from, const AsmFile& base, unsigned char& id, std::string& err)
{
    static const char* const what[] = {"allocator", "primitive type", "container type"};
    const Table& game = base.tables[table];
    unsigned n;
    std::string name = s;
    if (Number(s, n))
    {
        if (n > 255) { err = "there is no " + std::string(what[table]) + " " + s; return false; }
        id = (unsigned char)n;
        bool own = from && !from->tables[table].empty();
        const std::string* t = NameOf(own ? from->tables[table] : game, n);
        // 0 = none; the game's own files have a few more numbers without a name
        if (!t && (n == 0 || own)) return true;
        if (!t) { err = "there is no " + std::string(what[table]) + " " + s; return false; }
        name = *t;
    }
    if (IdOf(game, name, id)) return true;
    err = "the game has no " + std::string(what[table]) + " \"" + name + "\"";
    return false;
}

// the files of a str2 that are primitives: not the g... half of a c... file
std::vector<std::string> PrimFiles(const Str2Info& s)
{
    std::vector<std::string> out;
    for (auto& f : s.files)
    {
        std::string l = Lower(f), e = Ext(l);
        if (e.size() > 1 && e[1] == 'g' && s.sizes.count(Stem(l) + ".c" + e.substr(2))) continue;
        out.push_back(f);
    }
    return out;
}

// text of the elements of an .xtbl's <Table>: each(depth, element, text) at every end tag
template <class F> void EachTableValue(const std::string& data, F each)
{
    size_t a = data.find("<Table>"), b = data.find("</Table>");
    if (a == std::string::npos || b == std::string::npos || b < a) return;
    std::string body = data.substr(a, b - a);
    Xml x(body);
    for (;;)
    {
        Xml::What w = x.Next();
        if (w != Xml::START && w != Xml::END) return;
        if (w == Xml::END) each(x.name, Trim(x.text));
    }
}
} // namespace

bool ParseAsmXml(const std::string& text, AsmXml& a, std::string& err)
{
    Xml x(text);
    a = AsmXml();
    std::string s;
    auto unknown = [&](const std::string& n) {
        if (a.warnings.size() < 5) a.warnings.push_back("line " + std::to_string(x.Line()) + ": <" + n + "> isn't known, ignored");
        return x.Skip();
    };
    auto number = [&](std::optional<unsigned>& v, unsigned most = UINT_MAX) {
        std::string el = x.name;
        unsigned n;
        if (!x.Text(s)) return false;
        if (s.empty()) return true;
        if (!Number(s, n) || n > most) { x.Fail("<" + el + "> can't be \"" + s + "\""); return false; }
        v = n;
        return true;
    };
    auto flags = [&](std::optional<unsigned>& v, int bits) {
        unsigned n;
        if (!x.Text(s)) return false;
        if (!FlagWords(s, bits, n)) { x.Fail("<Flags> can't be \"" + s + "\""); return false; }
        v = n;
        return true;
    };
    auto word = [&](std::optional<std::string>& v) {
        if (!x.Text(s)) return false;
        if (!s.empty()) v = s;
        return true;
    };
    auto primitive = [&](AsmXmlPrim& p) {
        return x.Children([&](const std::string& n) {
            if (n == "Name") return x.Text(p.name);
            if (n == "Type") return word(p.type);
            if (n == "Allocator") return word(p.alloc);
            if (n == "Flags") return flags(p.flags, 8);
            if (n == "SplitIndex") return number(p.ext, 255);
            if (n == "CPUSize") return number(p.cpu);
            if (n == "GPUSize") return number(p.gpu);
            if (n == "Unknown7") return number(p.group, 255);
            return unknown(n);
        });
    };
    auto container = [&](AsmXmlContainer& c) {
        c.line = x.Line();
        bool ok = x.Children([&](const std::string& n) {
            if (n == "Name") return x.Text(c.name);
            if (n == "Type") return word(c.type);
            if (n == "Flags") return flags(c.flags, 16);
            if (n == "DataOffset") return number(c.base);
            if (n == "CompressedSize") return number(c.read);
            if (n == "Parent") { if (!x.Text(s)) return false; c.stub = s; return true; }
            if (n == "Extra")
            {
                std::string bytes;
                if (!x.Text(s)) return false;
                if (!Base64(s, bytes)) { x.Fail("<Extra> isn't base64"); return false; }
                c.aux = bytes;
                return true;
            }
            if (n == "Sizes")
            {
                c.sizes.emplace();
                return x.Children([&](const std::string& m) {
                    if (m != "PrimitiveSize") return unknown(m);
                    std::optional<unsigned> cpu, gpu;
                    if (!x.Children([&](const std::string& k) { return k == "CPUSize" ? number(cpu) : k == "GPUSize" ? number(gpu) : unknown(k); }))
                        return false;
                    c.sizes->push_back({cpu.value_or(0), gpu.value_or(0)});
                    return true;
                });
            }
            if (n == "Primitives")
            {
                c.prims.emplace();
                return x.Children([&](const std::string& m) {
                    if (m != "PrimitiveEntry") return unknown(m);
                    AsmXmlPrim p;
                    if (!primitive(p)) return false;
                    if (p.name.empty()) { x.Fail("a <PrimitiveEntry> without a <Name>"); return false; }
                    c.prims->push_back(std::move(p));
                    return true;
                });
            }
            return unknown(n);
        });
        if (ok && c.name.empty()) { x.Fail("a <ContainerEntry> without a <Name>"); return false; }
        return ok;
    };

    bool ok = x.Next() == Xml::START;
    if (!ok || x.name != "AsmFile") { err = x.err.empty() ? "not an <AsmFile>" : x.err; return false; }
    ok = x.Children([&](const std::string& n) {
        if (n == "Endian") { if (!x.Text(s)) return false; if (s != "Little") { x.Fail("<Endian> must be Little"); return false; } return true; }
        if (n == "Version") { if (!x.Text(s)) return false; if (s != "11") { x.Fail("<Version> must be 11"); return false; } return true; }
        int t = n == "AllocatorTypes" ? 0 : n == "PrimitiveTypes" ? 1 : n == "ContainerTypes" ? 2 : -1;
        if (t >= 0)
            return x.Children([&](const std::string& m) {
                if (m != "TypeId") return unknown(m);
                std::optional<unsigned> id;
                std::string name;
                if (!x.Children([&](const std::string& k) { return k == "Id" ? number(id, 255) : k == "Name" ? x.Text(name) : unknown(k); })) return false;
                if (id) a.tables[t].push_back({name, (unsigned char)*id});
                return true;
            });
        if (n == "Containers")
            return x.Children([&](const std::string& m) {
                if (m != "ContainerEntry") return unknown(m);
                a.containers.emplace_back();
                return container(a.containers.back());
            });
        return unknown(n);
    });
    if (ok && x.Next() != Xml::DONE) { ok = false; x.Fail("something after </AsmFile>"); }
    if (!ok) err = x.err;
    return ok;
}

const AsmFacts::Item* AsmFacts::FindItem(const std::string& n)
{
    if (!haveItems)
    {
        haveItems = true;
        std::string data, name;
        Item it = {"", false};
        if (table("items_3d.xtbl", data))
            EachTableValue(data, [&](const std::string& e, const std::string& v) {
                if (e == "Name" && name.empty()) name = Lower(v);
                else if (e == "streaming_category") it.category = Lower(v);
                else if (e == "LargeProp") it.large = Same(v, "True");
                else if (e == "Item") { if (!name.empty()) items[name] = it; name.clear(); it = {"", false}; }
            });
    }
    auto i = items.find(n);
    return i == items.end() ? nullptr : &i->second;
}
bool AsmFacts::IsCharacter(const std::string& n)
{
    if (!haveCharacters)
    {
        haveCharacters = true;
        std::string data;
        if (table("character.xtbl", data)) EachTableValue(data, [&](const std::string&, const std::string& v) { if (!v.empty()) characters.insert(Lower(v)); });
    }
    return characters.count(n) != 0;
}
bool AsmFacts::IsUiImage(const std::string& n)
{
    if (!haveUi)
    {
        haveUi = true;
        std::string data;
        if (table("ui_images.xtbl", data)) EachTableValue(data, [&](const std::string&, const std::string& v) { if (!v.empty()) uiImages.insert(Lower(v)); });
    }
    return uiImages.count(n) != 0;
}
int AsmFacts::FullyCustomizable(const std::string& car, int fileId)
{
    auto known = cars.find(car);
    if (known == cars.end())
    {
        known = cars.emplace(car, std::unordered_map<int, bool>()).first;
        std::string data;
        int id = -1;
        bool fc = false;
        if (table(car + ".xtbl", data))
            EachTableValue(data, [&](const std::string& e, const std::string& v) {
                unsigned n;
                if (e == "File_Id" && Number(v, n)) id = (int)n;
                else if (e == "Fully_Customizable") fc = v == "1" || Same(v, "true");
                else if (e == "Variant") { if (id >= 0) known->second[id] = fc; id = -1; fc = false; }
            });
    }
    auto v = known->second.find(fileId);
    return v == known->second.end() ? -1 : v->second;
}

// Every rule here gives the right type for all the game's own containers it speaks up for (selftest asm-guess).
ContainerGuess GuessContainer(const std::string& str2Name, AsmFacts& facts)
{
    ContainerGuess g;
    g.name = str2Name.substr(0, str2Name.size() - 8);
    const std::string l = Lower(g.name);
    const Str2Info* info = facts.str2(l + ".str2_pc");
    if (!info) { g.why = "there is no " + str2Name; return g; }
    std::vector<std::string> files = PrimFiles(*info);
    std::unordered_set<std::string> exts, names;
    for (auto& f : files) { f = Lower(f); exts.insert(Ext(f)); names.insert(f); }
    auto only = [&](std::initializer_list<const char*> set) {
        for (auto& e : exts)
        {
            bool in = false;
            for (auto s : set) in = in || e == s;
            if (!in) return false;
        }
        return !exts.empty();
    };
    auto is = [&](const char* type, const char* asmName) { g.type = type; g.asmName = asmName; return g; };
    auto no = [&](const std::string& why) { g.why = why; return g; };

    if (exts.count(".vint_doc"))
    {
        g.name += ".vint_doc";
        return is("UI", "vint_doc_containers.asm_pc");
    }
    // the textures of a UI document foo are in foo2
    if (l.size() > 1 && l.back() == '2' && (files.empty() || only({".cvbm_pc", ".cpeg_pc"})))
        if (const Str2Info* doc = facts.str2(l.substr(0, l.size() - 1) + ".str2_pc"))
            if (doc->sizes.count(l.substr(0, l.size() - 1) + ".vint_doc"))
            {
                g.name += ".vint_doc";
                return is("UI peg", "vint_doc_containers.asm_pc");
            }
    if (files.empty()) return no("it is empty");
    if (l.compare(0, 9, "custmesh_") == 0)
    {
        size_t a = l.size() > 9 && l[9] == '-' ? 10 : 9, b = l.back() == 'f' ? l.size() - 1 : l.size();
        if (b > a && l.find_first_not_of("0123456789", a) >= b) return is("Cust Component", "customize_item.asm_pc");
    }
    if (names.count(l + ".ccar_pc"))
    {
        size_t u = l.rfind('_');
        unsigned id = 0;
        int fc = u != std::string::npos && Number(l.substr(u + 1), id) ? facts.FullyCustomizable(l.substr(0, u), (int)id) : -1;
        if (fc < 0) return no("it is a vehicle, but no <Variant> of its .xtbl has this <File_Id>");
        return is(fc ? "Vehicle Fully Customizable" : "Vehicle", "vehicle_containers.asm_pc");
    }
    if (names.count(l + ".cefct_pc") && only({".cefct_pc", ".cvbm_pc", ".cpeg_pc"}))
    {
        g.name += ".cefct_pc";
        return is("Effects Preload", "vfx_preload_containers.asm_pc");
    }
    if (only({".cvbm_pc", ".cpeg_pc"}))
    {
        if (l.compare(0, 3, "ui_") == 0 || (l.compare(0, 2, "l_") == 0 && files.size() == 1) || facts.IsUiImage(l)) return is("UI peg", "ui_images.asm_pc");
        return no("only textures: a UI image (UI peg), or one for the character's skin and clothes (Cust Composite, Cust Shaderball)");
    }
    if (files.size() == 1 && exts.count(".matlib_pc") && files[0].compare(0, 9, "vfx_decal") == 0) return is("Decal", "decal_containers.asm_pc");
    if (Ends(l, "_high") && only({".cpeg_pc", ".matlib_pc"}))
    {
        if (files.size() == 2 && names.count(l + ".cpeg_pc") && names.count(l + ".matlib_pc")) return is("Weapon High Res", "items_containers.asm_pc");
        if (facts.IsCharacter(l.substr(0, l.size() - 5))) return is("Character High Res", "character_containers.asm_pc");
        return no("the close-up files of a weapon (Weapon High Res) or a character (Character High Res)");
    }
    if (only({".csmesh_pc", ".ccmesh_pc", ".rig_pc", ".matlib_pc", ".cmorph_pc", ".cpeg_pc", ".cvbm_pc", ".sim_pc"}) &&
        (exts.count(".csmesh_pc") || exts.count(".ccmesh_pc")))
    {
        const AsmFacts::Item* item = facts.FindItem(l);
        bool character = facts.IsCharacter(l);
        if (item && character) return no("both items_3d.xtbl and character.xtbl have its name");
        if (item)
        {
            if (item->category.compare(0, 9, "permanent") == 0) return is("Items Preload", "items_preload_containers.asm_pc");
            if (item->category == "action node") return is(item->large ? "Large static mesh" : "Small static mesh", "items_containers.asm_pc");
            if (item->category == "environmental") return is("Environmental item", "items_containers.asm_pc");
            return no("its <streaming_category> in items_3d.xtbl is \"" + item->category + "\"");
        }
        if (character && exts.count(".ccmesh_pc")) return is("Character", "character_containers.asm_pc");
        return no("neither items_3d.xtbl nor character.xtbl has an entry of its name");
    }
    std::string all;
    for (auto& f : files)
        if (all.find(Ext(f)) == std::string::npos) all += (all.empty() ? "" : " ") + Ext(f);
    return no("its files (" + all + ") don't tell");
}

bool CompleteContainer(const AsmXmlContainer& x, const AsmXml* from, const AsmFile& base, AsmFacts& facts,
                       AsmContainer& c, std::string& err)
{
    auto fail = [&](const std::string& why) { err = why; return false; };
    if (x.name.size() > 63) return fail("its name is longer than 63 characters");
    c = AsmContainer();
    c.name = x.name;
    const AsmContainer* game = nullptr;
    for (auto& g : base.containers) if (Same(g.name, x.name)) { game = &g; break; }
    const std::string s2 = ContainerStr2Name(x.name);
    const Str2Info* info = facts.str2(s2);

    if (x.type) { if (!Resolve(*x.type, 2, from, base, c.type, err)) return false; }
    else if (game) c.type = game->type;
    else
    {
        ContainerGuess g = GuessContainer(s2, facts);
        if (g.type.empty()) return fail("it needs a <Type>: " + g.why);
        if (!Same(g.name, x.name)) return fail("it needs a <Type>, or the name " + g.name);
        if (!IdOf(base.tables[2], g.type, c.type)) return fail("the game has no container type \"" + g.type + "\"");
    }
    const std::string* typeName = NameOf(base.tables[2], c.type);
    const std::string type = typeName ? *typeName : std::string();

    if (x.flags) c.flags = (unsigned short)*x.flags;
    else if (game) c.flags = game->flags;
    else if (HasRules(type)) c.flags = 0x80;
    else return fail("a new container of type \"" + type + "\" needs <Flags>");
    c.stub = x.stub ? *x.stub : game ? game->stub : std::string();
    c.aux = x.aux ? *x.aux : game ? game->aux : std::string();
    if (c.stub.size() > 63) return fail("<Parent> is longer than 63 characters");

    std::vector<AsmXmlPrim> prims;
    if (x.prims) prims = *x.prims;
    else if (info)
        for (auto& f : PrimFiles(*info)) { prims.emplace_back(); prims.back().name = f; }
    else if (game)
        for (auto& p : game->prims) { prims.emplace_back(); prims.back().name = p.name; }
    else return fail("there is no " + s2 + " to take its files from, so it needs <Primitives>");
    if (x.sizes && x.sizes->size() != prims.size())
        return fail("<Sizes> has " + std::to_string(x.sizes->size()) + " entries for " + std::to_string(prims.size()) + " files");

    for (size_t i = 0; i < prims.size(); i++)
    {
        const AsmXmlPrim& q = prims[i];
        AsmPrim p{};
        p.name = q.name;
        if (p.name.size() > 63) return fail(p.name + ": a name longer than 63 characters");
        const AsmPrim* old = nullptr;
        if (game) for (auto& g : game->prims) if (Same(g.name, p.name)) { old = &g; break; }
        Rule r;
        bool rule = false;
        if (!old && !(q.type && q.alloc && q.flags && q.ext && q.group))
        {
            rule = FindRule(type, p.name, r);
            // which texture goes where in a composite is in the group
            if (rule && Same(type, "Cust Composite") && prims.size() > 1 && !q.group) return fail(p.name + " needs <Unknown7> (the game numbers the textures of such a container 0, 1, 2 ...)");
            if (!rule) return fail("the game has no " + Ext(p.name) + " in a container of type \"" + type + "\", so " + p.name +
                                   " needs <Type>, <Allocator>, <Flags>, <SplitIndex> and <Unknown7>");
        }
        if (q.type) { if (!Resolve(*q.type, 1, from, base, p.type, err)) return fail(p.name + ": " + err); }
        else if (old) p.type = old->type;
        else if (!IdOf(base.tables[1], r.prim, p.type)) return fail("the game has no primitive type \"" + std::string(r.prim) + "\"");
        if (q.alloc) { if (!Resolve(*q.alloc, 0, from, base, p.alloc, err)) return fail(p.name + ": " + err); }
        else if (old) p.alloc = old->alloc;
        else if (*r.alloc && !IdOf(base.tables[0], r.alloc, p.alloc)) return fail("the game has no allocator \"" + std::string(r.alloc) + "\"");
        p.flags = (unsigned char)(q.flags ? *q.flags : old ? old->flags : r.flags);
        p.ext = (unsigned char)(q.ext ? *q.ext : old ? old->ext : r.index);
        p.group = (unsigned char)(q.group ? *q.group : old ? old->group : r.group);

        const std::string l = Lower(p.name), e = Ext(l);
        const bool here = info && info->sizes.count(l);
        if (q.cpu) p.cpu = *q.cpu;
        else if (x.sizes) p.cpu = (*x.sizes)[i].first;
        else if (here) p.cpu = info->sizes.at(l);
        else if (old) p.cpu = old->cpu;
        else return fail(p.name + " isn't in " + s2 + ", so it needs <CPUSize> and <GPUSize>");
        if (q.gpu) p.gpu = *q.gpu;
        else if (x.sizes) p.gpu = (*x.sizes)[i].second;
        else if (here)
        {
            auto half = e.size() > 1 && e[1] == 'c' ? info->sizes.find(Stem(l) + ".g" + e.substr(2)) : info->sizes.end();
            p.gpu = half == info->sizes.end() ? 0 : half->second;
        }
        else if (old) p.gpu = old->gpu;
        c.sizes.push_back(x.sizes ? (*x.sizes)[i] : std::make_pair(p.cpu, p.gpu));
        c.prims.push_back(std::move(p));
    }

    if (x.base) c.base = *x.base;
    else if (info) c.base = info->base;
    else if (game) c.base = game->base;
    else return fail("there is no " + s2 + ", so it needs <DataOffset> and <CompressedSize>");
    if (x.read) c.totalRead = (int)*x.read;
    else if (info) c.totalRead = (int)info->readSize;
    else if (game) c.totalRead = game->totalRead;
    else return fail("there is no " + s2 + ", so it needs <CompressedSize>");
    return true;
}

AsmFile CompleteAsm(const AsmXml& x, const AsmFile& base, AsmFacts& facts, std::vector<std::string>& report)
{
    AsmFile out;
    out.version = 11;
    for (int t = 0; t < 3; t++) out.tables[t] = base.tables[t];
    for (auto& w : x.warnings) report.push_back(w);
    for (auto& c : x.containers)
    {
        AsmContainer done;
        std::string err;
        if (CompleteContainer(c, &x, base, facts, done, err)) out.containers.push_back(std::move(done));
        else report.push_back("line " + std::to_string(c.line) + ": container '" + c.name + "' LEFT OUT: " + err);
    }
    return out;
}
