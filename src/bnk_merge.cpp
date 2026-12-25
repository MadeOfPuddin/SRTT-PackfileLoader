// bnk_merge.cpp -- see bnk_merge.h
#include "bnk_merge.h"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <functional>
#include <map>
#include <set>

static unsigned U32(const std::string& d, size_t o)
{
    unsigned v;
    memcpy(&v, d.data() + o, 4);
    return v;
}

static void Put32(std::string& s, unsigned v) { s.append((const char*)&v, 4); }

static std::string Dec(unsigned v) { return std::to_string(v); }

static std::string HexId(unsigned v)
{
    char b[16];
    sprintf(b, "0x%08X", v);
    return b;
}

bool ParseBnk(const std::string& d, BnkFile& b, std::string& err)
{
    b = BnkFile();
    std::set<std::string> tags;
    for (size_t o = 0; o < d.size();)
    {
        if (o + 8 > d.size()) { err = "truncated chunk header"; return false; }
        std::string tag = d.substr(o, 4);
        unsigned sz = U32(d, o + 4);
        if (sz > d.size() - o - 8) { err = "chunk " + tag + " runs past the end"; return false; }
        if (!tags.insert(tag).second) { err = "chunk " + tag + " repeats"; return false; }
        b.chunks.push_back({tag, d.substr(o + 8, sz)});
        o += 8 + sz;
    }
    if (b.chunks.empty() || b.chunks[0].first != "BKHD" || b.chunks[0].second.size() < 8) { err = "not a BKHD sound bank"; return false; }
    unsigned ver = U32(b.chunks[0].second, 0);
    if (ver != 53) { err = "bank version " + Dec(ver) + " (only SR3's version 53 is merged)"; return false; }
    for (size_t c = 0; c < b.chunks.size(); c++)
    {
        if (b.chunks[c].first != "HIRC") continue;
        const std::string& h = b.chunks[c].second;
        if (h.size() < 4) { err = "HIRC too small"; return false; }
        unsigned n = U32(h, 0);
        size_t p = 4;
        std::set<unsigned> ids;
        for (unsigned i = 0; i < n; i++)
        {
            if (p + 9 > h.size()) { err = "HIRC object count past the chunk end"; return false; }
            unsigned sz = U32(h, p + 1);
            if (sz < 4 || sz > h.size() - p - 5) { err = "HIRC object size past the chunk end"; return false; }
            BnkObject ob;
            ob.type = (unsigned char)h[p];
            ob.id = U32(h, p + 5);
            ob.body = h.substr(p + 9, sz - 4);
            if (!ids.insert(ob.id).second) { err = "HIRC object id " + Dec(ob.id) + " repeats"; return false; }
            b.objects.push_back(std::move(ob));
            p += 5 + sz;
        }
        if (p != h.size()) { err = "HIRC objects don't fill the chunk"; return false; }
        b.hirc = (int)c;
        b.chunks[c].second.clear();
    }
    return true;
}

static std::string BuildHirc(const std::vector<BnkObject>& objs)
{
    std::string h;
    Put32(h, (unsigned)objs.size());
    for (const BnkObject& o : objs)
    {
        h += (char)o.type;
        Put32(h, (unsigned)o.body.size() + 4);
        Put32(h, o.id);
        h += o.body;
    }
    return h;
}

std::string BuildBnk(const BnkFile& b)
{
    std::string out;
    for (size_t c = 0; c < b.chunks.size(); c++)
    {
        std::string hirc;
        const std::string& data = (int)c == b.hirc ? (hirc = BuildHirc(b.objects)) : b.chunks[c].second;
        out += b.chunks[c].first;
        Put32(out, (unsigned)data.size());
        out += data;
    }
    return out;
}

// ---- switch containers ----------------------------------------------------
// v53 switch container: node part, then u32 group, u32 default switch,
// u8 continuous validation, u32 n + children, u32 n + {u32 value, u32 n +
// child ids}, u32 n + 18-byte child parameters. The node part's length
// varies (positioning, states, RTPCs), so the tables are found from the end:
// the one offset where they parse exactly up to the end of the body (unique
// in 1301 of the game's 1311 switch containers; the rest aren't merged).
static bool ParseTables(const std::string& b, size_t g, BnkSwitch* out)
{
    size_t n = b.size(), p = g;
    if (p + 13 > n) return false;
    unsigned group = U32(b, p), def = U32(b, p + 4);
    unsigned char cont = (unsigned char)b[p + 8];
    if (cont > 1) return false;
    p += 9;
    unsigned nk = U32(b, p); p += 4;
    if (nk > (n - p) / 4) return false;
    std::vector<unsigned> kids(nk);
    for (unsigned i = 0; i < nk; i++) kids[i] = U32(b, p + 4 * i);
    p += 4 * (size_t)nk;
    if (p + 4 > n) return false;
    unsigned ns = U32(b, p); p += 4;
    if (ns > (n - p) / 8) return false;
    std::vector<std::pair<unsigned, std::vector<unsigned>>> values(ns);
    for (unsigned i = 0; i < ns; i++)
    {
        if (p + 8 > n) return false;
        values[i].first = U32(b, p);
        unsigned ni = U32(b, p + 4); p += 8;
        if (ni > (n - p) / 4) return false;
        for (unsigned k = 0; k < ni; k++) values[i].second.push_back(U32(b, p + 4 * k));
        p += 4 * (size_t)ni;
    }
    if (p + 4 > n) return false;
    unsigned np = U32(b, p); p += 4;
    if (np > (n - p) / 18 || p + 18 * (size_t)np != n) return false;
    if (out)
    {
        out->head = b.substr(0, g);
        out->group = group;
        out->def = def;
        out->cont = cont;
        out->kids = std::move(kids);
        out->values = std::move(values);
        out->params.clear();
        for (unsigned i = 0; i < np; i++) out->params.push_back(b.substr(p + 18 * i, 18));
    }
    return true;
}

int FindSwitchTables(const std::string& body)
{
    int found = -1;
    for (size_t g = 0; g + 21 <= body.size(); g++)
        if (ParseTables(body, g, nullptr))
        {
            if (found >= 0) return -1;
            found = (int)g;
        }
    return found;
}

bool ParseSwitch(const std::string& body, int headLen, BnkSwitch& s)
{
    if (headLen < 0 || !ParseTables(body, (size_t)headLen, &s)) return false;
    std::set<unsigned> seen;
    for (const std::string& p : s.params)
        if (!seen.insert(U32(p, 0)).second) return false;
    return true;
}

std::string BuildSwitch(const BnkSwitch& s)
{
    std::string out = s.head;
    Put32(out, s.group);
    Put32(out, s.def);
    out += (char)s.cont;
    Put32(out, (unsigned)s.kids.size());
    for (unsigned k : s.kids) Put32(out, k);
    Put32(out, (unsigned)s.values.size());
    for (auto& v : s.values)
    {
        Put32(out, v.first);
        Put32(out, (unsigned)v.second.size());
        for (unsigned k : v.second) Put32(out, k);
    }
    Put32(out, (unsigned)s.params.size());
    for (const std::string& p : s.params) out += p;
    return out;
}

// ---- keyed 3-way merge ------------------------------------------------------
// One version of a keyed list: keys in order + a payload per key.
struct KList
{
    std::vector<unsigned> keys;
    std::map<unsigned, std::string> pay;
    void Add(unsigned k, std::string p) { keys.push_back(k); pay[k] = std::move(p); }
};

// Merges payloads two or more mods changed differently. vers: per mod, null
// when that mod didn't change the item. false = can't, report a conflict.
typedef std::function<bool(unsigned key, const std::string* base, const std::vector<const std::string*>& vers, std::string& out)> PayMerge;

struct MergeCtx
{
    const std::vector<BnkSource>& mods;
    std::vector<std::string>& report;
};

// Base order; an item a mod adds goes right after the item preceding it in
// that mod's list, behind additions of higher-priority mods already there.
static std::vector<unsigned> MergeOrder(const KList& base, const std::vector<const KList*>& vers)
{
    std::vector<unsigned> order = base.keys;
    std::set<unsigned> have(base.keys.begin(), base.keys.end());
    for (const KList* v : vers)
    {
        if (!v) continue;
        bool hasPrev = false;
        unsigned prev = 0;
        for (unsigned k : v->keys)
        {
            if (have.insert(k).second)
            {
                size_t pos = hasPrev ? (size_t)(std::find(order.begin(), order.end(), prev) - order.begin()) + 1 : 0;
                while (pos < order.size() && !base.pay.count(order[pos])) pos++;
                order.insert(order.begin() + pos, k);
            }
            prev = k;
            hasPrev = true;
        }
    }
    return order;
}

// vers: per mod (priority order), null when the mod didn't change the list's
// owner. omitKeeps: an item a mod's version lacks is unchanged (objects,
// chunks) instead of removed (items inside a switch container).
static KList MergeKeyed(const KList& base, const std::vector<const KList*>& vers, bool omitKeeps,
                        const std::function<std::string(unsigned)>& name, const PayMerge& merge, MergeCtx& ctx)
{
    KList out;
    for (unsigned k : MergeOrder(base, vers))
    {
        auto b = base.pay.find(k);
        const std::string* bp = b != base.pay.end() ? &b->second : nullptr;
        std::vector<size_t> who;
        std::vector<const std::string*> said; // nullptr = removed
        for (size_t m = 0; m < vers.size(); m++)
        {
            if (!vers[m]) continue;
            auto f = vers[m]->pay.find(k);
            const std::string* p = f != vers[m]->pay.end() ? &f->second : nullptr;
            if (!p && (omitKeeps || !bp)) continue;
            if (p && bp && *p == *bp) continue;
            who.push_back(m);
            said.push_back(p);
        }
        const std::string* result = bp;
        std::string merged;
        if (!who.empty())
        {
            bool same = true, anyRemove = false;
            for (const std::string* s : said)
            {
                anyRemove = anyRemove || !s;
                same = same && (s && said[0] ? *s == *said[0] : s == said[0]);
            }
            result = said[0];
            if (!same)
            {
                std::vector<const std::string*> pv(vers.size(), nullptr);
                for (size_t i = 0; i < who.size(); i++) pv[who[i]] = said[i];
                if (!anyRemove && merge && merge(k, bp, pv, merged))
                    result = &merged;
                else
                {
                    std::string losers;
                    for (size_t i = 1; i < who.size(); i++)
                        if (said[i] && said[0] ? *said[i] != *said[0] : said[i] != said[0])
                            losers += (losers.empty() ? "" : ", ") + ctx.mods[who[i]].label;
                    ctx.report.push_back("    CONFLICT " + name(k) + ": " + ctx.mods[who[0]].label +
                                         (said[0] ? "" : " (removes it)") + " wins over " + losers);
                }
            }
        }
        if (result) out.Add(k, *result);
    }
    return out;
}

static std::string PackIds(const std::vector<unsigned>& ids)
{
    std::string s;
    for (unsigned k : ids) Put32(s, k);
    return s;
}

static KList IdList(const std::vector<unsigned>& ids)
{
    KList l;
    for (unsigned k : ids) l.Add(k, "");
    return l;
}

static KList IdList(const std::string& packed)
{
    KList l;
    for (size_t o = 0; o + 4 <= packed.size(); o += 4) l.Add(U32(packed, o), "");
    return l;
}

// Two or more mods changed one switch container differently (bodies without
// the type byte). Their node parts must equal the game's; then the tables
// are merged.
// The game's copy alone may parse at two offsets (switch 889311512, the weapon fire tail, in every
// wep_*.bnk_pc: at 4 and 80). Then the offset where the game's copy AND every mod's copy parse, with
// the same node part, decides -- when exactly one does (2026-10-12: two weapon packs both adding
// WEAPON_MODEL values to the fire tail were reported as a CONFLICT and one pack's values were lost).
static int FindSwitchTablesAll(const std::string& baseBody, const std::vector<const std::string*>& vers)
{
    int g = FindSwitchTables(baseBody);
    if (g >= 0) return g;
    int found = -1;
    for (size_t o = 0; o + 21 <= baseBody.size(); o++)
    {
        if (!ParseTables(baseBody, o, nullptr)) continue;
        bool all = true;
        for (const std::string* v : vers)
            if (v && (v->size() < o + 4 || v->compare(0, o + 4, baseBody, 0, o + 4) != 0 || !ParseTables(*v, o, nullptr)))
            { all = false; break; }
        if (!all) continue;
        if (found >= 0) return -1;
        found = (int)o;
    }
    return found;
}

static bool MergeSwitch(unsigned id, const std::string& baseBody, const std::vector<const std::string*>& vers,
                        std::string& out, MergeCtx& ctx)
{
    int g = FindSwitchTablesAll(baseBody, vers);
    BnkSwitch b;
    if (g < 0 || !ParseSwitch(baseBody, g, b)) return false;
    std::vector<BnkSwitch> v(vers.size());
    for (size_t m = 0; m < vers.size(); m++)
        if (vers[m] && (vers[m]->compare(0, g + 4, baseBody, 0, g + 4) != 0 || !ParseSwitch(*vers[m], g, v[m])))
            return false;
    std::string what = "switch container " + Dec(id);

    BnkSwitch r = b;
    // default switch / continuous validation: plain values
    auto scalar = [&](auto get, auto set, const char* field) {
        int first = -1;
        for (size_t m = 0; m < vers.size(); m++)
        {
            if (!vers[m] || get(v[m]) == get(b)) continue;
            if (first < 0) { first = (int)m; set(r, get(v[m])); }
            else if (get(v[m]) != get(v[first]))
                ctx.report.push_back("    CONFLICT " + what + " " + field + ": " + ctx.mods[first].label + " wins over " + ctx.mods[m].label);
        }
    };
    scalar([](const BnkSwitch& s) { return s.def; }, [](BnkSwitch& s, unsigned x) { s.def = x; }, "default switch");
    scalar([](const BnkSwitch& s) { return (unsigned)s.cont; }, [](BnkSwitch& s, unsigned x) { s.cont = (unsigned char)x; }, "continuous validation");

    std::vector<KList> kv(vers.size()), vv(vers.size()), pv(vers.size());
    std::vector<const KList*> kp(vers.size(), nullptr), vp(vers.size(), nullptr), pp(vers.size(), nullptr);
    auto values = [](const BnkSwitch& s) { KList l; for (auto& x : s.values) l.Add(x.first, PackIds(x.second)); return l; };
    auto params = [](const BnkSwitch& s) { KList l; for (auto& x : s.params) l.Add(U32(x, 0), x); return l; };
    for (size_t m = 0; m < vers.size(); m++)
    {
        if (!vers[m]) continue;
        kv[m] = IdList(v[m].kids);  kp[m] = &kv[m];
        vv[m] = values(v[m]);       vp[m] = &vv[m];
        pv[m] = params(v[m]);       pp[m] = &pv[m];
    }

    r.kids = MergeKeyed(IdList(b.kids), kp, false, [&](unsigned k) { return what + " child " + Dec(k); }, nullptr, ctx).keys;
    // ascending in every switch container of the game, and Wwise is said to search the list by halves; two mods' ids
    // between the same two children can interleave
    if (std::is_sorted(b.kids.begin(), b.kids.end())) std::sort(r.kids.begin(), r.kids.end());

    // a value's child list changed differently by several mods: merged id by id
    PayMerge idMerge = [&](unsigned, const std::string* bp, const std::vector<const std::string*>& ver, std::string& o) {
        std::vector<KList> l(ver.size());
        std::vector<const KList*> lp(ver.size(), nullptr);
        for (size_t m = 0; m < ver.size(); m++)
            if (ver[m]) { l[m] = IdList(*ver[m]); lp[m] = &l[m]; }
        o = PackIds(MergeKeyed(bp ? IdList(*bp) : KList(), lp, false, [](unsigned) { return std::string(); }, nullptr, ctx).keys);
        return true;
    };
    KList rv = MergeKeyed(values(b), vp, false, [&](unsigned k) { return what + " value " + HexId(k); }, idMerge, ctx);
    r.values.clear();
    for (unsigned k : rv.keys)
    {
        KList ids = IdList(rv.pay[k]);
        r.values.push_back({k, ids.keys});
    }

    KList rp = MergeKeyed(params(b), pp, false, [&](unsigned k) { return what + " child " + Dec(k) + " parameters"; }, nullptr, ctx);
    r.params.clear();
    for (unsigned k : rp.keys) r.params.push_back(rp.pay[k]);

    out = BuildSwitch(r);
    return true;
}

// ---- whole bank ---------------------------------------------------------------
static unsigned Tag(const std::string& t)
{
    return U32(t == "DATA" ? std::string("DIDX") : t, 0); // DIDX + DATA are one unit
}

// Chunk units of a bank: key = tag (DIDX + DATA together), payload = the
// unit's chunks as written (HIRC: empty, its objects are merged separately).
static KList Units(const BnkFile& b)
{
    KList l;
    for (size_t c = 0; c < b.chunks.size(); c++)
    {
        unsigned k = Tag(b.chunks[c].first);
        std::string bytes;
        if ((int)c != b.hirc)
        {
            bytes = b.chunks[c].first;
            Put32(bytes, (unsigned)b.chunks[c].second.size());
            bytes += b.chunks[c].second;
        }
        if (l.pay.count(k)) l.pay[k] += bytes;
        else l.Add(k, bytes);
    }
    return l;
}

bool MergeBnk(const std::string& base, const std::vector<BnkSource>& mods,
              std::string& out, std::vector<std::string>& report, std::string& err)
{
    BnkFile b;
    if (!ParseBnk(base, b, err)) { err = "game's copy: " + err; return false; }
    std::vector<BnkFile> m(mods.size());
    for (size_t i = 0; i < mods.size(); i++)
        if (!ParseBnk(*mods[i].data, m[i], err)) { err = mods[i].label + ": " + err; return false; }
    MergeCtx ctx{mods, report};

    // HIRC objects (payload = type byte + body)
    auto objList = [](const BnkFile& f) {
        KList l;
        for (const BnkObject& o : f.objects) l.Add(o.id, std::string(1, (char)o.type) + o.body);
        return l;
    };
    KList bo = objList(b);
    std::vector<KList> mo(mods.size());
    std::vector<const KList*> mop(mods.size());
    for (size_t i = 0; i < mods.size(); i++) { mo[i] = objList(m[i]); mop[i] = &mo[i]; }
    for (size_t i = 0; i < mods.size(); i++)
    {
        int changed = 0, added = 0;
        for (unsigned k : mo[i].keys)
        {
            auto f = bo.pay.find(k);
            if (f == bo.pay.end()) added++;
            else if (f->second != mo[i].pay[k]) changed++;
        }
        report.push_back("    " + mods[i].label + ": " + Dec(changed) + " object(s) changed, " + Dec(added) + " added");
    }
    PayMerge switchMerge = [&](unsigned id, const std::string* bp, const std::vector<const std::string*>& vers, std::string& o) {
        if (!bp || (*bp)[0] != 6) return false;
        std::vector<std::string> bodies(vers.size());
        std::vector<const std::string*> vp(vers.size(), nullptr);
        for (size_t i = 0; i < vers.size(); i++)
        {
            if (!vers[i]) continue;
            if ((*vers[i])[0] != 6) return false;
            bodies[i] = vers[i]->substr(1);
            vp[i] = &bodies[i];
        }
        std::string body;
        if (!MergeSwitch(id, bp->substr(1), vp, body, ctx)) return false;
        o = std::string(1, (char)6) + body;
        return true;
    };
    KList ro = MergeKeyed(bo, mop, true, [](unsigned k) { return "object " + Dec(k); }, switchMerge, ctx);

    // other chunks
    KList bu = Units(b);
    std::vector<KList> mu(mods.size());
    std::vector<const KList*> mup(mods.size());
    for (size_t i = 0; i < mods.size(); i++) { mu[i] = Units(m[i]); mup[i] = &mu[i]; }
    KList ru = MergeKeyed(bu, mup, true, [](unsigned k) {
        std::string t((const char*)&k, 4);
        return "chunk " + (t == "DIDX" ? std::string("DIDX+DATA") : t); }, nullptr, ctx);

    BnkFile r;
    for (unsigned k : ru.keys)
    {
        const std::string& u = ru.pay[k];
        if (u.empty()) // HIRC
        {
            r.hirc = (int)r.chunks.size();
            r.chunks.push_back({"HIRC", ""});
            continue;
        }
        for (size_t o = 0; o + 8 <= u.size();)
        {
            unsigned sz = U32(u, o + 4);
            r.chunks.push_back({u.substr(o, 4), u.substr(o + 8, sz)});
            o += 8 + sz;
        }
    }
    if (r.hirc < 0 && !ro.keys.empty()) { err = "merged objects but no HIRC chunk"; return false; }
    for (unsigned k : ro.keys)
    {
        const std::string& p = ro.pay[k];
        r.objects.push_back({(unsigned char)p[0], k, p.substr(1)});
    }
    out = BuildBnk(r);
    return true;
}
