// asm_merge.cpp -- see asm_merge.h
#include "asm_merge.h"
#include <cstring>

static const unsigned ASM_MAGIC = 0xBEEFFEED;

namespace
{
struct Reader
{
    const std::string& d;
    size_t p = 0;
    bool bad = false;
    explicit Reader(const std::string& data) : d(data) {}
    bool Need(size_t n) { if (p + n > d.size()) bad = true; return !bad; }
    unsigned U(int n)
    {
        if (!Need(n)) return 0;
        unsigned v = 0;
        memcpy(&v, d.data() + p, n);
        p += n;
        return v;
    }
    std::string Bytes(size_t n)
    {
        if (!Need(n)) return std::string();
        std::string s = d.substr(p, n);
        p += n;
        return s;
    }
    std::string Str() { return Bytes(U(2)); }
};

void PutU(std::string& o, unsigned v, int n) { o.append((const char*)&v, n); }
void PutStr(std::string& o, const std::string& s) { PutU(o, (unsigned)s.size(), 2); o += s; }

std::string Lower(std::string s)
{
    for (char& c : s) c = (char)tolower((unsigned char)c);
    return s;
}

std::string BuildContainer(const AsmContainer& c)
{
    std::string o;
    PutStr(o, c.name);
    PutU(o, c.type, 1);
    PutU(o, c.flags, 2);
    PutU(o, (unsigned)c.prims.size(), 2);
    PutU(o, c.base, 4);
    PutStr(o, c.stub);
    PutU(o, (unsigned)c.aux.size(), 4);
    o += c.aux;
    PutU(o, (unsigned)c.totalRead, 4);
    for (auto& s : c.sizes) { PutU(o, s.first, 4); PutU(o, s.second, 4); }
    for (auto& p : c.prims)
    {
        PutStr(o, p.name);
        PutU(o, p.type, 1); PutU(o, p.alloc, 1); PutU(o, p.flags, 1); PutU(o, p.ext, 1);
        PutU(o, p.cpu, 4); PutU(o, p.gpu, 4); PutU(o, p.group, 1);
    }
    return o;
}

// Translates one id from the mod's table to the base's by name, adding the
// name to the base table (keeping the mod's id) if it's new and that id is free.
bool MapId(unsigned char& id, const std::vector<std::pair<std::string, unsigned char>>& from,
           std::vector<std::pair<std::string, unsigned char>>& to, std::string& err)
{
    const std::string* name = nullptr;
    for (auto& e : from) if (e.second == id) { name = &e.first; break; }
    if (!name) return true; // id not in the mod's own table: leave it (vanilla has a few, e.g. 255 groups)
    for (auto& e : to) if (_stricmp(e.first.c_str(), name->c_str()) == 0) { id = e.second; return true; }
    for (auto& e : to)
        if (e.second == id) { err = "id table entry '" + *name + "' clashes with '" + e.first + "'"; return false; }
    to.push_back({*name, id});
    return true;
}

bool Translate(AsmContainer& c, const AsmFile& from, AsmFile& to, std::string& err)
{
    if (!MapId(c.type, from.tables[2], to.tables[2], err)) return false;
    for (auto& p : c.prims)
        if (!MapId(p.type, from.tables[1], to.tables[1], err) || !MapId(p.alloc, from.tables[0], to.tables[0], err))
            return false;
    return true;
}
} // namespace

bool ParseAsm(const std::string& data, AsmFile& a, std::string& err)
{
    Reader r(data);
    unsigned magic = r.U(4);
    a.version = (unsigned short)r.U(2);
    unsigned nc = r.U(2);
    if (r.bad || magic != ASM_MAGIC || a.version != 11) { err = "not an asm_pc v11"; return false; }
    for (auto& t : a.tables)
    {
        t.clear();
        unsigned n = r.U(4);
        for (unsigned i = 0; i < n && !r.bad; i++)
        {
            std::string name = r.Str();
            t.push_back({name, (unsigned char)r.U(1)});
        }
    }
    a.containers.clear();
    for (unsigned i = 0; i < nc && !r.bad; i++)
    {
        AsmContainer c;
        c.name = r.Str();
        c.type = (unsigned char)r.U(1);
        c.flags = (unsigned short)r.U(2);
        unsigned np = r.U(2);
        c.base = r.U(4);
        c.stub = r.Str();
        c.aux = r.Bytes(r.U(4));
        c.totalRead = (int)r.U(4);
        for (unsigned k = 0; k < np && !r.bad; k++) { unsigned cpu = r.U(4); c.sizes.push_back({cpu, r.U(4)}); }
        for (unsigned k = 0; k < np && !r.bad; k++)
        {
            AsmPrim p;
            p.name = r.Str();
            p.type = (unsigned char)r.U(1); p.alloc = (unsigned char)r.U(1);
            p.flags = (unsigned char)r.U(1); p.ext = (unsigned char)r.U(1);
            p.cpu = r.U(4); p.gpu = r.U(4); p.group = (unsigned char)r.U(1);
            c.prims.push_back(p);
        }
        a.containers.push_back(std::move(c));
    }
    if (r.bad) { err = "truncated asm_pc"; return false; }
    if (r.p != data.size()) { err = "trailing bytes after the last container"; return false; }
    return true;
}

std::string BuildAsm(const AsmFile& a)
{
    std::string o;
    PutU(o, ASM_MAGIC, 4);
    PutU(o, a.version, 2);
    PutU(o, (unsigned)a.containers.size(), 2);
    for (auto& t : a.tables)
    {
        PutU(o, (unsigned)t.size(), 4);
        for (auto& e : t) { PutStr(o, e.first); PutU(o, e.second, 1); }
    }
    for (auto& c : a.containers) o += BuildContainer(c);
    return o;
}

// A container with every size zeroed: what's left is what a mod really changed
// when the size sync recomputes the rest.
static std::string WithoutSizes(AsmContainer c)
{
    c.base = 0;
    c.totalRead = 0;
    for (auto& s : c.sizes) s = {0, 0};
    for (auto& p : c.prims) p.cpu = p.gpu = 0;
    return BuildContainer(c);
}

// Adds src's primitives to dst (see MergeAsm, mergedStr2); src has priority.
static void UnionPrims(AsmContainer& dst, const AsmContainer& src, const std::string& srcLabel, const std::string& dstLabel,
                       std::vector<std::string>& report)
{
    auto header = [](const AsmContainer& c) {
        std::string h; h += (char)c.type; h.append((const char*)&c.flags, 2); h += c.stub + '|' + c.aux; return h; };
    if (header(dst) != header(src))
    {
        report.push_back("    CONFLICT container '" + src.name + "' header: " + srcLabel + " wins over " + dstLabel);
        dst.type = src.type; dst.flags = src.flags; dst.stub = src.stub; dst.aux = src.aux;
    }
    int pred = -1, added = 0;
    for (const AsmPrim& p : src.prims)
    {
        int at = -1;
        for (size_t i = 0; i < dst.prims.size(); i++)
            if (_stricmp(dst.prims[i].name.c_str(), p.name.c_str()) == 0) { at = (int)i; break; }
        if (at < 0)
        {
            at = pred + 1;
            dst.prims.insert(dst.prims.begin() + at, p);
            dst.sizes.insert(dst.sizes.begin() + at, {p.cpu, p.gpu});
            added++;
        }
        else
        {
            AsmPrim& d = dst.prims[at];
            if (d.type != p.type || d.alloc != p.alloc || d.flags != p.flags || d.ext != p.ext || d.group != p.group)
            {
                report.push_back("    CONFLICT container '" + src.name + "' primitive '" + p.name + "': " + srcLabel + " wins over " + dstLabel);
                d = p;
            }
        }
        pred = at;
    }
    report.push_back("    container '" + src.name + "': primitives of " + srcLabel + " and " + dstLabel + " merged (" +
                     std::to_string(added) + " added)");
}

bool MergeAsm(const std::string* base, const std::vector<AsmSource>& mods,
              AsmFile& out, std::vector<std::string>& report, std::string& err,
              const std::set<std::string>* mergedStr2)
{
    std::vector<AsmFile> parsed(mods.size());
    for (size_t m = 0; m < mods.size(); m++)
        if (!ParseAsm(*mods[m].data, parsed[m], err)) { err = mods[m].label + ": " + err; return false; }
    if (base)
    {
        if (!ParseAsm(*base, out, err)) { err = "game's copy: " + err; return false; }
    }
    else
    {
        out = AsmFile();
        out.version = parsed[0].version;
        for (int t = 0; t < 3; t++) out.tables[t] = parsed[0].tables[t];
    }

    std::map<std::string, size_t> index; // lower name -> position in out.containers
    for (size_t i = 0; i < out.containers.size(); i++) index.emplace(Lower(out.containers[i].name), i);
    std::map<std::string, std::string> baseBytes;
    for (auto& c : out.containers) baseBytes.emplace(Lower(c.name), BuildContainer(c));
    std::map<std::string, size_t> changedBy; // lower name -> mod index that last set it
    std::map<std::string, std::string> baseNoSizes; // containers of merged str2s only
    if (mergedStr2)
        for (auto& c : out.containers)
            if (mergedStr2->count(ContainerStr2Name(c.name))) baseNoSizes.emplace(Lower(c.name), WithoutSizes(c));

    // Lowest priority first, so higher-priority mods overwrite.
    for (size_t m = mods.size(); m-- > 0;)
    {
        int changed = 0, added = 0;
        for (const AsmContainer& src : parsed[m].containers)
        {
            AsmContainer c = src;
            if (!Translate(c, parsed[m], out, err)) { err = mods[m].label + ", container '" + c.name + "': " + err; return false; }
            std::string key = Lower(c.name), bytes = BuildContainer(c);
            auto b = baseBytes.find(key);
            if (b != baseBytes.end() && b->second == bytes) continue; // untouched copy of the game's
            auto prev = changedBy.find(key);
            if (mergedStr2 && mergedStr2->count(ContainerStr2Name(c.name)))
            {
                auto bn = baseNoSizes.find(key);
                if (bn != baseNoSizes.end() && bn->second == WithoutSizes(c)) continue; // only sizes differ
                if (prev != changedBy.end())
                {
                    UnionPrims(out.containers[index[key]], c, mods[m].label, mods[prev->second].label, report);
                    changedBy[key] = m;
                    changed++;
                    continue;
                }
            }
            if (prev != changedBy.end() && BuildContainer(out.containers[index[key]]) != bytes)
                report.push_back("    CONFLICT container '" + c.name + "': " + mods[m].label + " wins over " + mods[prev->second].label);
            auto at = index.find(key);
            if (at == index.end())
            {
                index[key] = out.containers.size();
                out.containers.push_back(std::move(c));
                added++;
            }
            else
            {
                out.containers[at->second] = std::move(c);
                if (b != baseBytes.end()) changed++; else added++;
            }
            changedBy[key] = m;
        }
        report.push_back("    " + mods[m].label + ": " + std::to_string(changed) + " container(s) changed, " +
                         std::to_string(added) + " added");
    }
    return true;
}

bool ParseStr2Info(const std::string& d, Str2Info& s, std::string& err)
{
    auto u32 = [&](size_t o) { unsigned v = 0; if (o + 4 <= d.size()) memcpy(&v, d.data() + o, 4); return v; };
    auto align = [](unsigned x) { return (x + 0x7FFu) & ~0x7FFu; };
    if (d.size() < 0x800 || u32(0) != 0x51890ACE || u32(4) != 6) { err = "not a VPP v6 str2"; return false; }
    unsigned flags = u32(0x14C), nf = u32(0x154), dsz = u32(0x15C), nsz = u32(0x160), dtot = u32(0x164), csz = u32(0x168);
    if (dsz != nf * 24 || 0x800ull + dsz > d.size()) { err = "corrupt str2 directory"; return false; }
    unsigned namesOff = align(0x800 + dsz);
    if ((size_t)namesOff + nsz > d.size()) { err = "corrupt str2 name block"; return false; }
    s.base = align(namesOff + nsz);
    s.readSize = (flags & 1) ? csz : dtot;
    s.sizes.clear();
    s.files.clear();
    for (unsigned i = 0; i < nf; i++)
    {
        unsigned noff = u32(0x800 + i * 24), size = u32(0x800 + i * 24 + 12);
        if (noff >= nsz) { err = "corrupt str2 name offset"; return false; }
        const char* p = d.data() + namesOff + noff;
        s.files.push_back(std::string(p, strnlen(p, nsz - noff)));
        s.sizes[Lower(s.files.back())] = size;
    }
    return true;
}

std::string ContainerStr2Name(const std::string& container)
{
    size_t dot = container.rfind('.');
    return Lower(dot == std::string::npos ? container : container.substr(0, dot)) + ".str2_pc";
}

SyncResult SyncContainer(AsmContainer& c, const Str2Info& s)
{
    if (c.prims.empty() || c.sizes.size() != c.prims.size()) return SYNC_NOT_APPLICABLE;
    std::vector<std::pair<unsigned, unsigned>> sz;
    for (auto& p : c.prims)
    {
        std::string n = Lower(p.name);
        auto cpu = s.sizes.find(n);
        if (cpu == s.sizes.end()) return SYNC_NOT_APPLICABLE;
        // GPU half of a primitive is the file with the extension's leading 'c'
        // swapped for 'g' (cvbm_pc/gvbm_pc, ccar_pc/gcar_pc, cpeg_pc/gpeg_pc ...).
        size_t dot = n.rfind('.');
        unsigned gpu = 0;
        if (dot != std::string::npos && dot + 1 < n.size() && n[dot + 1] == 'c')
        {
            std::string g = n; g[dot + 1] = 'g';
            auto it = s.sizes.find(g);
            if (it != s.sizes.end()) gpu = it->second;
        }
        sz.push_back({cpu->second, gpu});
    }
    // A few containers (mission "_modal" ones) store base/total_read as 0; keep that.
    bool zeroBase = c.base == 0 && c.totalRead == 0;
    unsigned base = zeroBase ? 0 : s.base;
    int read = zeroBase ? 0 : (int)s.readSize;
    if (base == c.base && read == c.totalRead && sz == c.sizes) return SYNC_UNCHANGED;
    c.base = base;
    c.totalRead = read;
    c.sizes = sz;
    for (size_t i = 0; i < c.prims.size(); i++) { c.prims[i].cpu = sz[i].first; c.prims[i].gpu = sz[i].second; }
    return SYNC_UPDATED;
}
