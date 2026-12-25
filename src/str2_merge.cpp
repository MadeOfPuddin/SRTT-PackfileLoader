// str2_merge.cpp -- see str2_merge.h
#include "str2_merge.h"
#include "deflate.h"
#include "inflate.h"
#include "xtbl_merge.h"
#include "peg_merge.h"
#include "bnk_merge.h"
#include <cstring>
#include <map>
#include <set>
#include <algorithm>

namespace
{
const unsigned VPP_MAGIC = 0x51890ACE;
const unsigned ALIGN = 0x800;

unsigned Align(unsigned x) { return (x + ALIGN - 1) & ~(ALIGN - 1); }

std::string Lower(std::string s)
{
    for (char& c : s) c = (char)tolower((unsigned char)c);
    return s;
}

bool EndsWithI(const std::string& s, const char* suffix)
{
    size_t n = strlen(suffix);
    return s.size() >= n && _stricmp(s.c_str() + s.size() - n, suffix) == 0;
}

// ---- line diff (Myers, divide and conquer on the middle snake) -------------
struct Differ
{
    const std::vector<int>& A;
    const std::vector<int>& B;
    std::vector<int>& match; // A index -> B index or -1

    void Run(int a0, int a1, int b0, int b1)
    {
        while (a0 < a1 && b0 < b1 && A[a0] == B[b0]) match[a0++] = b0++;
        while (a0 < a1 && b0 < b1 && A[a1 - 1] == B[b1 - 1]) match[--a1] = --b1;
        if (a0 == a1 || b0 == b1) return;
        int x, y;
        if (!Bisect(a0, a1, b0, b1, x, y)) return; // nothing in common
        Run(a0, a0 + x, b0, b0 + y);
        Run(a0 + x, a1, b0 + y, b1);
    }

    // Middle snake split point (x, y) relative to (a0, b0); false if none.
    bool Bisect(int a0, int a1, int b0, int b1, int& sx, int& sy)
    {
        int n = a1 - a0, m = b1 - b0;
        int maxD = (n + m + 1) / 2, off = maxD, vlen = 2 * maxD + 2;
        std::vector<int> v1(vlen, -1), v2(vlen, -1);
        v1[off + 1] = 0;
        v2[off + 1] = 0;
        int delta = n - m;
        bool front = (delta & 1) != 0;
        int k1s = 0, k1e = 0, k2s = 0, k2e = 0;
        for (int d = 0; d < maxD; d++)
        {
            for (int k1 = -d + k1s; k1 <= d - k1e; k1 += 2)
            {
                int k1o = off + k1, x1;
                if (k1 == -d || (k1 != d && v1[k1o - 1] < v1[k1o + 1])) x1 = v1[k1o + 1];
                else x1 = v1[k1o - 1] + 1;
                int y1 = x1 - k1;
                while (x1 < n && y1 < m && A[a0 + x1] == B[b0 + y1]) { x1++; y1++; }
                v1[k1o] = x1;
                if (x1 > n) k1e += 2;
                else if (y1 > m) k1s += 2;
                else if (front)
                {
                    int k2o = off + delta - k1;
                    if (k2o >= 0 && k2o < vlen && v2[k2o] != -1 && x1 >= n - v2[k2o])
                        return Split(n, m, x1, y1, sx, sy);
                }
            }
            for (int k2 = -d + k2s; k2 <= d - k2e; k2 += 2)
            {
                int k2o = off + k2, x2;
                if (k2 == -d || (k2 != d && v2[k2o - 1] < v2[k2o + 1])) x2 = v2[k2o + 1];
                else x2 = v2[k2o - 1] + 1;
                int y2 = x2 - k2;
                while (x2 < n && y2 < m && A[a0 + n - x2 - 1] == B[b0 + m - y2 - 1]) { x2++; y2++; }
                v2[k2o] = x2;
                if (x2 > n) k2e += 2;
                else if (y2 > m) k2s += 2;
                else if (!front)
                {
                    int k1o = off + delta - k2;
                    if (k1o >= 0 && k1o < vlen && v1[k1o] != -1)
                    {
                        int x1 = v1[k1o], y1 = off + x1 - k1o;
                        if (x1 >= n - x2) return Split(n, m, x1, y1, sx, sy);
                    }
                }
            }
        }
        return false;
    }

    static bool Split(int n, int m, int x, int y, int& sx, int& sy)
    {
        if ((x == 0 && y == 0) || (x == n && y == m)) return false; // no progress possible
        sx = x;
        sy = y;
        return true;
    }
};

std::vector<std::string> SplitLines(const std::string& t)
{
    std::vector<std::string> lines;
    size_t p = 0;
    for (;;)
    {
        size_t e = t.find('\n', p);
        if (e == std::string::npos) { lines.push_back(t.substr(p)); return lines; }
        lines.push_back(t.substr(p, e - p));
        p = e + 1;
    }
}

struct LineIds
{
    std::map<std::string, int> ids;
    std::vector<int> Of(const std::vector<std::string>& lines)
    {
        std::vector<int> v;
        for (const std::string& l : lines)
        {
            std::string k = !l.empty() && l.back() == '\r' ? l.substr(0, l.size() - 1) : l; // CRLF == LF
            v.push_back(ids.emplace(k, (int)ids.size()).first->second);
        }
        return v;
    }
};

std::vector<int> Match(const std::vector<int>& a, const std::vector<int>& b)
{
    std::vector<int> m(a.size(), -1);
    Differ d{a, b, m};
    d.Run(0, (int)a.size(), 0, (int)b.size());
    return m;
}

bool RangeEq(const std::vector<int>& x, int x0, int x1, const std::vector<int>& y, int y0, int y1)
{
    if (x1 - x0 != y1 - y0) return false;
    for (int i = 0; i < x1 - x0; i++) if (x[x0 + i] != y[y0 + i]) return false;
    return true;
}

std::string Joined(const std::vector<std::string>& lines)
{
    std::string s;
    for (size_t i = 0; i < lines.size(); i++) { if (i) s += '\n'; s += lines[i]; }
    return s;
}
} // namespace

// ---- 3-way text merge -------------------------------------------------------
// A mod's file may be built on another mod's (e.g. a store_weapon.lua
// that adds to and edits lines the other mod added). Merged against the
// game's file both would change the same hunk and one would lose; so a copy X
// that is closer to another copy Y than to the game (d(Y, X) < d(game, X)),
// with Y itself closer to the game than X, is merged against the nearest such
// Y (its "ancestor"), after it. (Until 2026-10-11 this required d(game, Y) +
// d(Y, X) == d(game, X), which fails as soon as X changes a line Y added.)
//
// Pure insertions at the same spot (both sides add lines, neither deletes or
// changes a line of the base there -- e.g. two mods appending functions at the
// end of a file) are both kept, higher priority
// first; only hunks that delete or change base lines are conflicts.
namespace
{
int Distance(const std::vector<int>& a, const std::vector<int>& b)
{
    std::vector<int> m = Match(a, b);
    int common = 0;
    for (int v : m) common += v >= 0;
    return (int)a.size() + (int)b.size() - 2 * common;
}

int Hunks(const std::vector<int>& a, const std::vector<int>& b)
{
    std::vector<int> m = Match(a, b);
    int count = 0, i = 0, j = 0, na = (int)a.size(), nb = (int)b.size();
    while (i < na || j < nb)
    {
        if (i < na && m[i] == j) { i++; j++; continue; }
        count++;
        while (i < na && m[i] < 0) i++;
        j = i < na ? m[i] : nb;
    }
    return count;
}
} // namespace

std::string MergeText(const std::string& base, const std::vector<TextSource>& mods, const std::string& what,
                      std::vector<std::string>& report)
{
    LineIds ids;
    std::vector<std::string> O = SplitLines(base);
    std::vector<int> o = ids.Of(O);
    int n = (int)mods.size();
    std::vector<std::vector<std::string>> L(n);
    std::vector<std::vector<int>> x(n);
    std::vector<int> dO(n), anc(n, -1), best(n, 0), depth(n, 0), edits(n, 0);
    for (int k = 0; k < n; k++) { L[k] = SplitLines(*mods[k].text); x[k] = ids.Of(L[k]); dO[k] = Distance(o, x[k]); }
    for (int k = 0; k < n; k++)
        for (int j = 0; j < n; j++)
        {
            if (j == k || x[j] == x[k] || dO[j] == 0 || dO[j] >= dO[k]) continue; // ancestors are strictly closer to the game: no cycles
            int d = Distance(x[j], x[k]);
            if (d < dO[k] && (anc[k] < 0 || d < best[k])) { anc[k] = j; best[k] = d; }
        }
    for (int k = 0; k < n; k++)
        for (int a = anc[k]; a >= 0; a = anc[a]) depth[k]++; // ancestors are strictly closer to the game's: no cycles
    std::vector<int> order;
    for (int k = 0; k < n; k++) order.push_back(k);
    std::stable_sort(order.begin(), order.end(), [&](int a, int b) { return depth[a] < depth[b]; });

    // running result + which mod each line came from (-1 = the game's)
    int first = order[0];
    std::vector<std::string> R = L[first];
    std::vector<int> owner(R.size(), first);
    {
        std::vector<int> m = Match(o, x[first]);
        for (int v : m) if (v >= 0) owner[v] = -1;
    }
    edits[first] = Hunks(o, x[first]);
    int topFolded = first; // highest priority folded so far
    for (size_t idx = 1; idx < order.size(); idx++)
    {
        int k = order[idx];
        const std::vector<int>& b = anc[k] >= 0 ? x[anc[k]] : o;
        std::string where = anc[k] >= 0 ? " of " + mods[anc[k]].label + "'s copy" : " of the game's copy";
        if (anc[k] >= 0)
            report.push_back("    " + what + ": " + mods[k].label + "'s copy is built on " + mods[anc[k]].label +
                             "'s, merged against that");
        std::vector<int> r = ids.Of(R);
        std::vector<int> mr = Match(b, r), mt = Match(b, x[k]);
        std::vector<std::string> out;
        std::vector<int> outOwner;
        int i = 0, jr = 0, jt = 0, nbl = (int)b.size();
        for (;;)
        {
            int i2 = i;
            while (i2 < nbl && !(mr[i2] >= 0 && mt[i2] >= 0)) i2++;
            int er = i2 < nbl ? mr[i2] : (int)r.size(), et = i2 < nbl ? mt[i2] : (int)x[k].size();
            if (i2 == i && er == jr && et == jt)
            {
                if (i == nbl) break;
                out.push_back(R[jr]); // stable line
                outOwner.push_back(owner[jr]);
                i++; jr++; jt++;
                continue;
            }
            bool rSame = RangeEq(r, jr, er, b, i, i2), tSame = RangeEq(x[k], jt, et, b, i, i2), same = RangeEq(r, jr, er, x[k], jt, et);
            bool takeT = rSame && !tSame;
            if (!rSame && !tSame && !same)
            {
                int rOwner = n;
                for (int q = jr; q < er; q++) if (owner[q] >= 0 && owner[q] < rOwner) rOwner = owner[q];
                if (rOwner == n) rOwner = topFolded; // a deletion: whoever made it isn't recorded
                if (i2 == i) // both only insert here: keep both blocks, higher priority first
                {
                    bool tFirst = k < rOwner;
                    for (int pass = 0; pass < 2; pass++)
                        if ((pass == 0) == tFirst)
                        {
                            out.insert(out.end(), L[k].begin() + jt, L[k].begin() + et);
                            outOwner.insert(outOwner.end(), et - jt, k);
                        }
                        else
                        {
                            out.insert(out.end(), R.begin() + jr, R.begin() + er);
                            outOwner.insert(outOwner.end(), owner.begin() + jr, owner.begin() + er);
                        }
                    edits[k]++;
                    report.push_back("    " + what + " after line " + std::to_string(i) + where + ": lines added by " +
                                     mods[tFirst ? k : rOwner].label + " and " + mods[tFirst ? rOwner : k].label + " both kept, in that order");
                    i = i2; jr = er; jt = et;
                    continue;
                }
                takeT = k < rOwner;
                report.push_back("    CONFLICT " + what + " " + (i2 > i + 1 ? "lines " + std::to_string(i + 1) + "-" + std::to_string(i2)
                                 : i2 == i + 1 ? "line " + std::to_string(i2) : "after line " + std::to_string(i)) + where + ": " +
                                 (takeT ? mods[k].label : mods[rOwner].label) + " wins over " + (takeT ? mods[rOwner].label : mods[k].label));
            }
            if (takeT)
            {
                out.insert(out.end(), L[k].begin() + jt, L[k].begin() + et);
                outOwner.insert(outOwner.end(), et - jt, k);
                edits[k]++;
            }
            else
            {
                out.insert(out.end(), R.begin() + jr, R.begin() + er);
                outOwner.insert(outOwner.end(), owner.begin() + jr, owner.begin() + er);
            }
            i = i2; jr = er; jt = et;
        }
        R.swap(out);
        owner.swap(outOwner);
        if (k < topFolded) topFolded = k;
    }
    std::string counts;
    for (int k = 0; k < n; k++)
        counts += (k ? ", " : "") + std::to_string(edits[k]) + " from " + mods[k].label;
    report.push_back("    " + what + ": lines merged (hunks: " + counts + ")");
    return Joined(R);
}

// ---- str2 read / write ------------------------------------------------------
bool UnpackStr2(const std::string& d, Str2Pack& p, std::string& err)
{
    auto u32 = [&](size_t o) { unsigned v = 0; if (o + 4 <= d.size()) memcpy(&v, d.data() + o, 4); return v; };
    if (d.size() < ALIGN || u32(0) != VPP_MAGIC || u32(4) != 6) { err = "not a VPP v6 str2"; return false; }
    p.flags = u32(0x14C);
    unsigned nf = u32(0x154), dsz = u32(0x15C), nsz = u32(0x160), dtot = u32(0x164), csz = u32(0x168);
    if (dsz != nf * 24 || (size_t)ALIGN + dsz > d.size()) { err = "corrupt str2 directory"; return false; }
    unsigned namesOff = Align(ALIGN + dsz), dataOff = Align(namesOff + nsz);
    if ((size_t)namesOff + nsz > d.size() || dataOff > d.size()) { err = "corrupt str2 name block"; return false; }
    std::string whole;
    if ((p.flags & 3) == 3 && nf > 0) // the game has empty str2s: no files, odd data sizes
    {
        if ((size_t)dataOff + csz > d.size() || dtot > 0x10000000) { err = "truncated str2 data"; return false; }
        whole.assign(dtot, '\0');
        if (dtot && !ZlibInflate((const unsigned char*)d.data() + dataOff, csz, (unsigned char*)&whole[0], dtot))
        { err = "can't decompress the str2 data"; return false; }
    }
    p.files.clear();
    unsigned cpos = dataOff;
    for (unsigned i = 0; i < nf; i++)
    {
        unsigned noff = u32(ALIGN + i * 24), off = u32(ALIGN + i * 24 + 8), size = u32(ALIGN + i * 24 + 12), cs = u32(ALIGN + i * 24 + 16);
        if (noff >= nsz) { err = "corrupt str2 name offset"; return false; }
        const char* n = d.data() + namesOff + noff;
        Str2File f;
        f.name.assign(n, strnlen(n, nsz - noff));
        if ((p.flags & 3) == 3)
        {
            if ((size_t)off + size > whole.size()) { err = f.name + " lies outside the str2 data"; return false; }
            f.data = whole.substr(off, size);
        }
        else if (p.flags & 1)
        {
            if ((size_t)cpos + cs > d.size()) { err = "truncated str2 data"; return false; }
            f.data.assign(size, '\0');
            if (size && !ZlibInflate((const unsigned char*)d.data() + cpos, cs, (unsigned char*)&f.data[0], size))
            { err = "can't decompress " + f.name; return false; }
            cpos = Align(cpos + cs);
        }
        else
        {
            if ((size_t)dataOff + off + size > d.size()) { err = "truncated str2 data"; return false; }
            f.data = d.substr(dataOff + off, size);
        }
        p.files.push_back(std::move(f));
    }
    return true;
}

std::string PackStr2(const Str2Pack& p)
{
    std::string names;
    std::vector<unsigned> nameOffs;
    std::vector<const std::string*> pieces;
    for (auto& f : p.files)
    {
        nameOffs.push_back((unsigned)names.size());
        names += f.name;
        names += '\0';
        pieces.push_back(&f.data);
    }
    std::vector<unsigned> csizes;
    std::string comp = ZlibDeflateSync(pieces, csizes);
    unsigned dsz = (unsigned)p.files.size() * 24, namesOff = Align(ALIGN + dsz), dataOff = Align(namesOff + (unsigned)names.size());
    std::string out(ALIGN, '\0');
    unsigned hdr[2] = {VPP_MAGIC, 6};
    memcpy(&out[0], hdr, sizeof(hdr));
    unsigned off = 0;
    std::string dir;
    for (size_t i = 0; i < p.files.size(); i++)
    {
        unsigned e[6] = {nameOffs[i], 0, off, (unsigned)p.files[i].data.size(), csizes[i], 0};
        dir.append((const char*)e, sizeof(e));
        off += (unsigned)p.files[i].data.size();
    }
    unsigned info[8] = {p.flags | 3, 0, (unsigned)p.files.size(), dataOff + (unsigned)comp.size(), dsz, (unsigned)names.size(), off, (unsigned)comp.size()};
    memcpy(&out[0x14C], info, sizeof(info));
    out += dir;
    out.resize(namesOff, '\0');
    out += names;
    out.resize(dataOff, '\0');
    out += comp;
    return out;
}

std::string PackStr2Splice(const std::string& orig, const Str2Pack& op, const Str2Pack& p)
{
    auto u32 = [&](size_t o) { unsigned v = 0; if (o + 4 <= orig.size()) memcpy(&v, orig.data() + o, 4); return v; };
    size_t n = p.files.size();
    bool layout = op.files.size() == n && (u32(0x14C) & 3) == 3 && u32(0x154) == n && n > 0;
    for (size_t i = 0; layout && i < n; i++)
        layout = _stricmp(op.files[i].name.c_str(), p.files[i].name.c_str()) == 0;
    if (!layout) return PackStr2(p);
    unsigned dsz = u32(0x15C), nsz = u32(0x160), csz = u32(0x168);
    unsigned namesOff = Align(ALIGN + dsz), dataOff = Align(namesOff + nsz);
    if ((size_t)dataOff + csz > orig.size()) return PackStr2(p);
    std::vector<unsigned> pieceOff(n + 1), start(n + 1);
    unsigned co = 0, uo = 0;
    for (size_t i = 0; i < n; i++)
    {
        pieceOff[i] = co; start[i] = uo;
        co += u32(ALIGN + i * 24 + 16);
        uo += (unsigned)op.files[i].data.size();
    }
    pieceOff[n] = co; start[n] = uo;
    if (co != csz) return PackStr2(p);
    size_t k = n, last = 0;
    for (size_t i = 0; i < n; i++)
        if (op.files[i].data != p.files[i].data) { if (k == n) k = i; last = i; }
    if (k == n) return orig;
    // reused pieces must not reach (32 KB back) into the recompressed region
    size_t m = last;
    while (m + 1 < n && start[m + 1] < start[last + 1] + 32768) m++;
    std::vector<const std::string*> seg;
    for (size_t i = k; i <= m; i++) seg.push_back(&p.files[i].data);
    std::vector<unsigned> segSizes;
    std::string segComp = ZlibDeflateSync(seg, segSizes);
    if (k > 0) { segComp.erase(0, 2); segSizes[0] -= 2; } // zlib header only once, at the start
    std::vector<unsigned> csizes(n);
    for (size_t i = 0; i < n; i++)
        csizes[i] = (i < k || i > m) ? pieceOff[i + 1] - pieceOff[i] : segSizes[i - k];
    const char* oc = orig.data() + dataOff;
    std::string comp(oc, pieceOff[k]);
    comp += segComp;
    comp.append(oc + pieceOff[m + 1], csz - pieceOff[m + 1]);

    std::string out = orig.substr(0, dataOff); // header, directory, names (names unchanged)
    unsigned off = 0;
    for (size_t i = 0; i < n; i++)
    {
        unsigned e[3] = {off, (unsigned)p.files[i].data.size(), csizes[i]};
        memcpy(&out[ALIGN + i * 24 + 8], e, sizeof(e));
        off += (unsigned)p.files[i].data.size();
    }
    unsigned total = dataOff + (unsigned)comp.size(), csize = (unsigned)comp.size();
    memcpy(&out[0x158], &total, 4);
    memcpy(&out[0x164], &off, 4);
    memcpy(&out[0x168], &csize, 4);
    out += comp;
    return out;
}

// ---- merge ----------------------------------------------------------------------
bool MergeStr2(const std::string* base, const std::vector<Str2Source>& mods, const std::string& str2Name,
               std::string& out, bool& same, std::vector<std::string>& report, std::string& err)
{
    same = false;
    Str2Pack basePack;
    if (base && !UnpackStr2(*base, basePack, err)) { err = "game's copy: " + err; return false; }
    std::vector<Str2Pack> mp(mods.size());
    for (size_t k = 0; k < mods.size(); k++)
        if (!UnpackStr2(*mods[k].data, mp[k], err)) { err = mods[k].label + ": " + err; return false; }

    // result order: the game's files, then each mod's new ones after their predecessor
    std::vector<std::string> order; // lower names
    std::map<std::string, std::string> spelled;
    std::map<std::string, const std::string*> baseData;
    for (auto& f : basePack.files)
        if (!baseData.count(Lower(f.name))) { order.push_back(Lower(f.name)); spelled[Lower(f.name)] = f.name; baseData[Lower(f.name)] = &f.data; }
    std::vector<std::map<std::string, const std::string*>> modData(mods.size());
    for (size_t k = 0; k < mods.size(); k++)
    {
        std::string pred;
        for (auto& f : mp[k].files)
        {
            std::string key = Lower(f.name);
            if (modData[k].count(key)) continue; // a repeated name inside one str2: the first counts
            modData[k][key] = &f.data;
            if (!spelled.count(key))
            {
                auto at = pred.empty() ? order.begin() : std::find(order.begin(), order.end(), pred) + 1;
                order.insert(at, key);
                spelled[key] = f.name;
            }
            pred = key;
        }
    }

    std::map<std::string, std::string> result;
    std::set<std::string> done;
    int fromMods = 0, merges = 0;
    auto changedCopies = [&](const std::string& key) {
        std::vector<size_t> ch;
        auto b = baseData.find(key);
        for (size_t k = 0; k < mods.size(); k++)
        {
            auto m = modData[k].find(key);
            if (m != modData[k].end() && (b == baseData.end() || *m->second != *b->second)) ch.push_back(k);
        }
        return ch;
    };
    auto labels = [&](const std::vector<size_t>& ks, size_t from) {
        std::string s;
        for (size_t i = from; i < ks.size(); i++) s += (s.empty() ? "" : ", ") + mods[ks[i]].label;
        return s;
    };

    // peg pairs first (both halves decided together)
    for (const std::string& key : order)
    {
        if (!EndsWithI(key, ".cpeg_pc")) continue;
        std::string gkey = key.substr(0, key.size() - 7) + "gpeg_pc";
        if (!spelled.count(gkey)) continue;
        std::vector<size_t> ch, chc = changedCopies(key), chg = changedCopies(gkey);
        for (size_t k = 0; k < mods.size(); k++)
            if (std::count(chc.begin(), chc.end(), k) || std::count(chg.begin(), chg.end(), k)) ch.push_back(k);
        if (ch.empty()) continue;
        auto half = [&](size_t k, const std::string& h) { auto m = modData[k].find(h); return m != modData[k].end() ? m->second : baseData.count(h) ? baseData[h] : nullptr; };
        bool distinct = false;
        for (size_t i = 1; i < ch.size(); i++)
        {
            const std::string *c0 = half(ch[0], key), *g0 = half(ch[0], gkey), *ci = half(ch[i], key), *gi = half(ch[i], gkey);
            distinct = distinct || !c0 || !ci || !g0 || !gi || *c0 != *ci || *g0 != *gi;
        }
        done.insert(key);
        done.insert(gkey);
        fromMods += 2;
        if (!distinct)
        {
            if (half(ch[0], key)) result[key] = *half(ch[0], key);
            if (half(ch[0], gkey)) result[gkey] = *half(ch[0], gkey);
            report.push_back("    " + spelled[key] + " + .gpeg_pc from " + labels(ch, 0));
            continue;
        }
        std::string oc, og, perr;
        std::vector<PegSource> ps;
        bool ok = baseData.count(key) && baseData.count(gkey);
        for (size_t k : ch)
        {
            const std::string *c = half(k, key), *g = half(k, gkey);
            if (!c || !g) ok = false;
            else ps.push_back({mods[k].label, c, g});
        }
        std::vector<std::string> rep;
        if (ok && MergePeg(*baseData[key], *baseData[gkey], ps, oc, og, rep, perr))
        {
            result[key] = oc;
            result[gkey] = og;
            merges++;
            report.push_back("    " + spelled[key] + " + .gpeg_pc: textures merged from " + labels(ch, 0) + ":");
            for (auto& l : rep) report.push_back("    " + l);
            continue;
        }
        if (half(ch[0], key)) result[key] = *half(ch[0], key);
        if (half(ch[0], gkey)) result[gkey] = *half(ch[0], gkey);
        report.push_back("    CONFLICT " + spelled[key] + " + .gpeg_pc" + (perr.empty() ? "" : " (can't merge: " + perr + ")") +
                         ": " + mods[ch[0]].label + " wins over " + labels(ch, 1));
    }

    for (const std::string& key : order)
    {
        if (done.count(key)) continue;
        std::vector<size_t> ch = changedCopies(key);
        auto b = baseData.find(key);
        if (ch.empty()) { result[key] = *b->second; continue; }
        fromMods++;
        const std::string& name = spelled[key];
        bool distinct = false;
        for (size_t i = 1; i < ch.size(); i++) distinct = distinct || *modData[ch[i]][key] != *modData[ch[0]][key];
        const std::string& top = *modData[ch[0]][key];
        if (!distinct)
        {
            result[key] = top;
            if (base || ch.size() == 1) // without a game copy, files all mods ship alike aren't news
                report.push_back("    " + name + (b == baseData.end() ? " (new)" : "") + " from " + labels(ch, 0));
            continue;
        }
        std::string merged, merr;
        std::vector<std::string> rep;
        bool ok = false;
        if (EndsWithI(key, ".xtbl"))
        {
            std::vector<XtblSource> xs;
            for (size_t k : ch) xs.push_back({mods[k].label, modData[k][key]});
            ok = MergeXtbl(b != baseData.end() ? b->second : nullptr, xs, merged, rep, merr);
            if (ok) report.push_back("    " + name + ": table merged from " + labels(ch, 0) + ":");
        }
        else if (b != baseData.end() && (EndsWithI(key, ".lua") || EndsWithI(key, ".txt")))
        {
            std::vector<TextSource> ts;
            for (size_t k : ch) ts.push_back({mods[k].label, modData[k][key]});
            merged = MergeText(*b->second, ts, name, rep);
            ok = true;
        }
        else if (b != baseData.end() && EndsWithI(key, ".bnk_pc"))
        {
            std::vector<BnkSource> bs;
            for (size_t k : ch) bs.push_back({mods[k].label, modData[k][key]});
            ok = MergeBnk(*b->second, bs, merged, rep, merr);
            if (ok) report.push_back("    " + name + ": bank merged from " + labels(ch, 0) + ":");
        }
        if (ok)
        {
            for (auto& l : rep) report.push_back(EndsWithI(key, ".lua") || EndsWithI(key, ".txt") ? l : "    " + l);
            result[key] = merged;
            merges++;
            continue;
        }
        result[key] = top;
        report.push_back("    CONFLICT " + name + (merr.empty() ? "" : " (can't merge: " + merr + ")") + ": " +
                         mods[ch[0]].label + " wins over " + labels(ch, 1));
    }

    Str2Pack outPack;
    outPack.flags = base ? basePack.flags : mp[0].flags;
    for (const std::string& key : order) outPack.files.push_back({spelled[key], result[key]});

    // contents identical to the top mod's copy (same names, order, bytes) -> its bytes as they are
    same = mp[0].files.size() == outPack.files.size();
    for (size_t i = 0; same && i < outPack.files.size(); i++)
        same = mp[0].files[i].name == outPack.files[i].name && mp[0].files[i].data == outPack.files[i].data;
    out = same ? *mods[0].data : PackStr2(outPack);
    report.insert(report.begin(), "    " + std::to_string(fromMods) + " of " + std::to_string(order.size()) + " file(s) in " + str2Name +
                  " from mods, " + std::to_string(merges) + " merged");
    return true;
}
