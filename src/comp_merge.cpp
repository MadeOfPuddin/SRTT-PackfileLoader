// Record-level externalized_components merging -- rules in comp_merge.h.
// The parser / writer covers the ccar mesh block and
// the cvcomp around it; RoundTripComp must give the
// game's file back byte for byte (selftest comp-check).
#include "comp_merge.h"
#include <cstring>
#include <cstdint>
#include <map>
#include <stdexcept>

namespace {

const uint32_t MESH_MAGIC = 0x424BD00D, REC0 = 0x30, REC = 0xE0, NONE = 0xFFFF, MAX_VERTS = 0x10000;
const uint32_t NULL_OFFSETS[] = {0x54, 0xA0, 0xA4, 0xAC, 0xB4, 0xD0};

struct Fail : std::runtime_error { using std::runtime_error::runtime_error; };

uint32_t U16(const std::string& s, size_t o) { if (o + 2 > s.size()) throw Fail("truncated"); return (uint8_t)s[o] | (uint8_t)s[o + 1] << 8; }
uint32_t U32(const std::string& s, size_t o) { return U16(s, o) | U16(s, o + 2) << 16; }
int32_t S32(const std::string& s, size_t o) { return (int32_t)U32(s, o); }
int16_t S16(const std::string& s, size_t o) { return (int16_t)U16(s, o); }
void Put16(std::string& s, size_t o, uint32_t v) { s[o] = (char)v; s[o + 1] = (char)(v >> 8); }
void Put32(std::string& s, size_t o, uint32_t v) { Put16(s, o, v & 0xFFFF); Put16(s, o + 2, v >> 16); }
std::string Sub(const std::string& s, size_t o, size_t n) { if (o + n > s.size()) throw Fail("truncated"); return s.substr(o, n); }
size_t Al(size_t x, size_t a) { return (x + a - 1) / a * a; }
std::string Lower(std::string s) { for (char& c : s) c = (char)tolower((unsigned char)c); return s; }
std::string P32(uint32_t v) { std::string s(4, '\0'); Put32(s, 0, v); return s; }
std::string CStr(const std::string& s, size_t o)
{
    size_t e = s.find('\0', o);
    if (o >= s.size() || e == std::string::npos) throw Fail("name outside the file");
    return s.substr(o, e - o);
}

struct Tex { std::string name; uint32_t var; uint32_t slot, flags; };
struct Material { std::string head; std::vector<Tex> tex; std::vector<uint32_t> consts; std::string values; };
struct Surface { uint32_t slot, vb, first, count, vmin, vmax; };
struct Submesh { std::string raw; std::vector<Surface> surfaces; };
struct VB { std::string desc, data; uint32_t Stride() const { return (uint8_t)desc[4] + (uint8_t)desc[7]; } };
struct Group { uint32_t vid; std::vector<int> lods; };   // submesh index or -1
struct Record { std::string rec, name, vids, structs; uint32_t key; };

struct Model
{
    // cvcomp around the mesh block
    std::string head;          // +0x00..+0x30
    std::string hkcm;          // 0x20
    std::vector<Record> recs;
    // mesh block
    std::string mbHead;        // 0x88
    std::string namesRaw, mapPtrs;
    std::vector<Material> materials;
    std::vector<std::string> mapHeads;
    std::vector<std::vector<uint32_t>> maps;
    std::vector<uint32_t> extraVids;
    int nlod = 0;
    bool hasVid = false, hasLod = false;
    // render mesh
    uint32_t meshU2 = 0, crc = 0, meshSize = 0, gpuSize = 0;
    std::string meshHdr;       // 0x70
    std::vector<uint16_t> indices;
    std::vector<VB> vbs;
    std::vector<Submesh> submeshes;
    std::vector<Group> groups;
};

// ---------------------------------------------------------------- parsing
void ParseMesh(Model& m, const std::string& d, const std::string& g, size_t at)
{
    if (U16(d, at) != 9) throw Fail("render mesh version " + std::to_string(U16(d, at)));
    m.meshU2 = U16(d, at + 2);
    m.crc = U32(d, at + 4);
    m.meshSize = U32(d, at + 8);
    m.gpuSize = U32(d, at + 12);
    if (U32(g, 0) != m.crc) throw Fail("gvcomp doesn't belong to this cvcomp (crc)");
    size_t hdr = at + 0x10;
    m.meshHdr = Sub(d, hdr, 0x70);
    uint32_t nsub = U32(d, hdr + 4), suboff = U32(d, hdr + 8);
    uint32_t nvb = U32(d, hdr + 0x10), vboff = U32(d, hdr + 0x18);
    uint32_t nidx = U32(d, hdr + 0x20), idxoff = U32(d, hdr + 0x28);
    if ((uint8_t)d[hdr + 0x30] != 2) throw Fail("index size");
    std::string ib = Sub(g, idxoff, 2 * (size_t)nidx);
    m.indices.resize(nidx);
    if (nidx) memcpy(m.indices.data(), ib.data(), 2 * (size_t)nidx);
    size_t off = idxoff + 2 * (size_t)nidx;   // the game lays the buffers out itself: indices, then each VB 16-aligned
    for (uint32_t k = 0; k < nvb; k++)
    {
        VB vb;
        vb.desc = Sub(d, at + vboff + 0x18 * k, 0x18);
        off = Al(off, 16);
        vb.data = Sub(g, off, (size_t)U32(vb.desc, 0) * vb.Stride());
        off += vb.data.size();
        m.vbs.push_back(std::move(vb));
    }
    size_t s = at + suboff + 0x30 * (size_t)nsub;
    for (uint32_t k = 0; k < nsub; k++)
    {
        Submesh sm;
        sm.raw = Sub(d, at + suboff + 0x30 * k, 0x30);
        for (uint32_t j = 0, n = U32(sm.raw, 0); j < n; j++, s += 0x14)
            sm.surfaces.push_back({U16(d, s), U16(d, s + 2), U32(d, s + 4), U32(d, s + 8), U32(d, s + 12), U32(d, s + 16)});
        m.submeshes.push_back(std::move(sm));
    }
    if (s + 4 != at + m.meshSize || U32(d, s) != m.crc) throw Fail("render mesh tail");
    for (auto& sm : m.submeshes)
        for (auto& sf : sm.surfaces)
            if (sf.vb >= m.vbs.size() || (uint64_t)sf.first + sf.count > m.indices.size() || sf.vmax < sf.vmin ||
                sf.vmax >= U32(m.vbs[sf.vb].desc, 0))
                throw Fail("surface outside its buffers");
}

void ParseBlock(Model& m, const std::string& d, const std::string& g, size_t mm)
{
    if (U32(d, mm) != MESH_MAGIC || U16(d, mm + 4) != 0x2A) throw Fail("mesh block magic / version");
    m.mbHead = Sub(d, mm, 0x88);
    for (size_t k : {0x8, 0xA, 0x38, 0x3A})
        if (S16(d, mm + k) > 0) throw Fail("unhandled mesh block section");
    uint32_t nmat = U16(d, mm + 0xC), nmaps = U16(d, mm + 0xE), nvid = U16(d, mm + 0x12);
    m.nlod = S16(d, mm + 0x10);
    uint32_t ngroups = U32(d, mm + 0x70);
    m.hasVid = S32(d, mm + 0x78) != -1;
    m.hasLod = S32(d, mm + 0x7C) != -1;
    size_t c = mm + 0x88;
    uint32_t nsz = U32(d, c);
    c = Al(c + 4, 16);
    size_t nb = c + 1;
    m.namesRaw = Sub(d, nb, nsz);
    std::map<uint32_t, std::string> names;
    for (size_t o = 0; o < m.namesRaw.size();)
    {
        size_t e = m.namesRaw.find('\0', o);
        if (e == std::string::npos) break;
        names[(uint32_t)o] = m.namesRaw.substr(o, e - o);
        o = e + 1;
    }
    c = Al(nb + nsz, 8);
    ParseMesh(m, d, g, c);
    c = Al(c + m.meshSize, 8);
    m.mapPtrs = Sub(d, c, nmaps * 12); c += nmaps * 12;
    c = Al(c, 8);
    c += nmat * 8;
    for (uint32_t i = 0; i < nmat; i++)
    {
        size_t start = c, size = U32(d, c), body = Al(c + 4, 8);
        Material mat;
        mat.head = Sub(d, body, 0x30);
        uint32_t nt = U16(d, body + 0xC), nc = (uint8_t)d[body + 0xE], mc = (uint8_t)d[body + 0xF];
        size_t t = body + 0x30;
        for (uint32_t k = 0; k < nt; k++)
        {
            uint32_t off = U32(d, t + 12 * k);
            auto it = names.find(off);
            if (it == names.end()) throw Fail("material texture name offset");
            mat.tex.push_back({it->second, U32(d, t + 12 * k + 4), U16(d, t + 12 * k + 8), U16(d, t + 12 * k + 10)});
        }
        for (uint32_t k = 0; k < nc; k++) mat.consts.push_back(U32(d, t + 12 * nt + 4 * k));
        size_t cv = Al(t + 12 * nt + 4 * nc, 16);
        mat.values = Sub(d, cv, 16 * (size_t)mc);
        if (start + size != cv + 16 * (size_t)mc) throw Fail("material size");
        m.materials.push_back(std::move(mat));
        c = start + size;
    }
    for (uint32_t i = 0; i < nmaps; i++)
    {
        c = Al(c, 8);
        uint32_t n = U32(d, c + 8);
        m.mapHeads.push_back(Sub(d, c, 0x10));
        std::vector<uint32_t> mp;
        for (uint32_t k = 0; k < n; k++)
        {
            mp.push_back(U32(d, c + 0x10 + 4 * k));
            if (mp.back() >= nmat) throw Fail("material map index");
        }
        m.maps.push_back(std::move(mp));
        c += 0x10 + 4 * (size_t)n;
    }
    std::vector<uint32_t> vids;
    if (m.hasVid)
    {
        c = Al(c, 4);
        for (uint32_t k = 0; k < nvid; k++) vids.push_back(U32(d, c + 4 * k));
        c += 4 * (size_t)nvid;
    }
    std::vector<std::vector<int>> lods;
    if (m.hasLod)
    {
        c = Al(c, 2);
        for (uint32_t i = 0; i < ngroups; i++)
        {
            std::vector<int> row;
            for (int l = 0; l < m.nlod; l++)
            {
                uint32_t s = U16(d, c + 2 * ((size_t)i * m.nlod + l));
                if (s != NONE && s >= m.submeshes.size()) throw Fail("LOD table submesh index");
                row.push_back(s == NONE ? -1 : (int)s);
            }
            lods.push_back(row);
        }
    }
    else
    {
        ngroups = (uint32_t)m.submeshes.size();
        for (uint32_t i = 0; i < ngroups; i++)
        {
            std::vector<int> row(m.nlod > 1 ? m.nlod : 1, -1);
            row[0] = (int)i;
            lods.push_back(row);
        }
    }
    if (vids.size() > ngroups) m.extraVids.assign(vids.begin() + ngroups, vids.end());
    for (uint32_t i = 0; i < ngroups; i++)
        m.groups.push_back({i < vids.size() ? vids[i] : 0, lods[i]});
    for (auto& sm : m.submeshes)
        for (auto& sf : sm.surfaces)
            for (auto& mp : m.maps)
                if (sf.slot >= mp.size()) throw Fail("surface material slot");
}

void Parse(Model& m, const std::string& c, const std::string& g)
{
    if (U32(c, 0) != 0xF) throw Fail("cvcomp version " + std::to_string(U32(c, 0)) + " (expected 15)");
    if (S32(c, 8) != -1) throw Fail("cvcomp with damage morph data");
    m.head = Sub(c, 0, REC0);
    uint32_t n = U32(c, 0x24), ko = U32(c, 0x1C), ho = U32(c, 0x20);
    m.hkcm = Sub(c, ho, 0x20);
    for (uint32_t i = 0; i < n; i++)
    {
        Record r;
        r.rec = Sub(c, REC0 + REC * i, REC);
        r.name = CStr(c, U32(r.rec, 0x40));
        r.vids = Sub(c, U32(r.rec, 0xBC), 4 * (size_t)U32(r.rec, 0xB8));
        r.structs = Sub(c, U32(r.rec, 0xC4), 0x40 * (size_t)U32(r.rec, 0xC0));
        r.key = U32(c, ko + 4 * i);
        m.recs.push_back(std::move(r));
    }
    ParseBlock(m, c, g, U32(c, 4));
    for (auto& r : m.recs)
        if ((uint64_t)U32(r.rec, 0x5C) + U32(r.rec, 0x58) > m.groups.size()) throw Fail(r.name + ": mesh groups out of range");
    // data after the mesh's gpu blob: none in the game's file, and it wouldn't be kept
    if (g.size() > Al(m.gpuSize, 16)) throw Fail("data after the render mesh in the gvcomp");
}

// ---------------------------------------------------------------- writing
struct Out
{
    std::string s;
    size_t base;
    size_t Pos() const { return base + s.size(); }
    void Pad(size_t a) { s.append(Al(Pos(), a) - Pos(), '\0'); }
};

std::string BuildMesh(Model& m, Out& out, const std::vector<int>& subs)
{
    size_t at = out.Pos(), start = out.s.size();
    out.s += std::string("\x09\0", 2);
    std::string t(14, '\0');
    Put16(t, 0, m.meshU2); Put32(t, 2, m.crc);
    out.s += t;
    std::string hdr = m.meshHdr;
    uint32_t nvb = (uint32_t)m.vbs.size(), vboff = 0x80;
    uint32_t suboff = (uint32_t)(Al(at + vboff + 0x18 * nvb, 16) - at);
    Put32(hdr, 4, (uint32_t)subs.size()); Put32(hdr, 8, suboff);
    Put32(hdr, 0x10, nvb); Put32(hdr, 0x18, vboff);
    Put32(hdr, 0x20, (uint32_t)m.indices.size()); Put32(hdr, 0x28, 0x10);
    out.s += hdr;
    std::string gpu = P32(m.crc) + std::string(12, '\0');
    gpu.append((const char*)m.indices.data(), 2 * m.indices.size());
    for (auto& vb : m.vbs)
    {
        gpu.append(Al(gpu.size(), 16) - gpu.size(), '\0');
        Put32(vb.desc, 0, (uint32_t)(vb.data.size() / vb.Stride()));
        Put32(vb.desc, 0x10, (uint32_t)gpu.size());
        gpu += vb.data;
    }
    gpu.append(Al(gpu.size(), 4) - gpu.size(), '\0');
    gpu += P32(m.crc);
    for (auto& vb : m.vbs) out.s += vb.desc;
    out.Pad(16);
    for (int i : subs)
    {
        std::string raw = m.submeshes[i].raw;
        Put32(raw, 0, (uint32_t)m.submeshes[i].surfaces.size());
        out.s += raw;
    }
    for (int i : subs)
        for (auto& sf : m.submeshes[i].surfaces)
        {
            std::string e(0x14, '\0');
            Put16(e, 0, sf.slot); Put16(e, 2, sf.vb); Put32(e, 4, sf.first); Put32(e, 8, sf.count);
            Put32(e, 12, sf.vmin); Put32(e, 16, sf.vmax);
            out.s += e;
        }
    out.s += P32(m.crc);
    Put32(out.s, start + 8, (uint32_t)(out.s.size() - start));
    Put32(out.s, start + 12, (uint32_t)gpu.size());
    return gpu;
}

std::string BuildBlock(Model& m, size_t base, std::string& gpu)
{
    Out out{std::string(), base};
    std::string head = m.mbHead;
    std::vector<uint32_t> vids;
    for (auto& gr : m.groups) vids.push_back(gr.vid);
    vids.insert(vids.end(), m.extraVids.begin(), m.extraVids.end());
    Put16(head, 0xC, (uint32_t)m.materials.size()); Put16(head, 0xE, (uint32_t)m.maps.size());
    if (m.hasVid) Put16(head, 0x12, (uint32_t)vids.size());
    if (m.hasLod) Put32(head, 0x70, (uint32_t)m.groups.size());
    out.s += head;
    // texture names: the original table (and its offsets) kept, new names appended
    std::string names = m.namesRaw;
    std::map<std::string, uint32_t> offs;
    for (size_t o = 0; o < names.size();)
    {
        size_t e = names.find('\0', o);
        if (e == std::string::npos) break;
        offs.emplace(Lower(names.substr(o, e - o)), (uint32_t)o);
        o = e + 1;
    }
    for (auto& mat : m.materials)
        for (auto& t : mat.tex)
            if (!offs.count(Lower(t.name)))
            {
                offs[Lower(t.name)] = (uint32_t)names.size();
                names += t.name;
                names += '\0';
            }
    out.s += P32((uint32_t)names.size());
    out.Pad(16);
    out.s += '\0';
    out.s += names;
    out.Pad(8);
    std::vector<int> subs;
    std::vector<std::vector<uint32_t>> lodtab;
    for (auto& gr : m.groups)
    {
        std::vector<uint32_t> row;
        for (int s : gr.lods)
        {
            if (s < 0) row.push_back(NONE);
            else { row.push_back((uint32_t)subs.size()); subs.push_back(s); }
            if (!m.hasLod) break;
        }
        lodtab.push_back(row);
    }
    gpu = BuildMesh(m, out, subs);
    out.Pad(8);
    std::string mp = m.mapPtrs.substr(0, m.maps.size() * 12);
    mp.resize(m.maps.size() * 12, '\0');
    out.s += mp;
    out.Pad(8);
    out.s.append(m.materials.size() * 8, '\0');
    for (auto& mat : m.materials)
    {
        size_t start = out.s.size();
        out.s.append(4, '\0');
        out.Pad(8);
        std::string h = mat.head;
        Put16(h, 0xC, (uint32_t)mat.tex.size());
        h[0xE] = (char)mat.consts.size();
        h[0xF] = (char)(mat.values.size() / 16);
        out.s += h;
        for (auto& t : mat.tex)
        {
            std::string e(12, '\0');
            Put32(e, 0, offs[Lower(t.name)]); Put32(e, 4, t.var); Put16(e, 8, t.slot); Put16(e, 10, t.flags);
            out.s += e;
        }
        for (uint32_t v : mat.consts) out.s += P32(v);
        out.Pad(16);
        out.s += mat.values;
        Put32(out.s, start, (uint32_t)(out.s.size() - start));
    }
    for (size_t i = 0; i < m.maps.size(); i++)
    {
        out.Pad(8);
        std::string h = m.mapHeads[i];
        Put32(h, 8, (uint32_t)m.maps[i].size());
        out.s += h;
        for (uint32_t v : m.maps[i]) out.s += P32(v);
    }
    if (m.hasVid)
    {
        out.Pad(4);
        for (uint32_t v : vids) out.s += P32(v);
    }
    if (m.hasLod)
    {
        out.Pad(2);
        for (auto& row : lodtab)
            for (uint32_t v : row) { std::string e(2, '\0'); Put16(e, 0, v); out.s += e; }
    }
    return out.s;
}

uint32_t Mix(uint32_t k)
{
    uint32_t e = k * 0x1001, a = (e >> 22) ^ e;
    e = a * 17; a = (e >> 9) ^ e;
    a = a * 0x401; e = (a >> 2) ^ a;
    e = e * 0x81;
    return (e >> 12) ^ e;
}

bool Buckets(const std::vector<uint32_t>& keys, uint32_t nb, uint32_t probes, std::vector<uint32_t>& bk)
{
    bk.assign(nb, 0xFFFF);
    for (size_t i = 0; i < keys.size(); i++)
    {
        uint32_t b = Mix(keys[i]) % nb, p = 0;
        for (; p < probes; p++, b = (b + 1) % nb)
            if (bk[b] == 0xFFFF) { bk[b] = (uint32_t)i; break; }
        if (p == probes) return false;
    }
    return true;
}

// cvcomp in the game's order: header, records, mesh block (0x80-aligned), VID lists, structs,
// HKCM, keys, buckets, names. buckets: the given table, or (empty) rebuilt from the keys.
void Layout(Model& m, std::vector<uint32_t> bk, std::string& c, std::string& g)
{
    std::vector<uint32_t> keys;
    for (auto& r : m.recs) keys.push_back(r.key);
    uint32_t nb = U32(m.head, 0x10), probes = U32(m.head, 0x14);
    if (bk.empty())
    {
        if (m.recs.size() >= 0xFFFF) throw Fail("too many records");
        for (nb = (uint32_t)(2 * keys.size()); !Buckets(keys, nb, probes, bk); nb++) {}
    }
    c = m.head + std::string(REC * m.recs.size(), '\0');
    c.append(Al(c.size(), 0x80) - c.size(), '\0');
    size_t mm = c.size();
    c += BuildBlock(m, mm, g);
    auto put = [&](const std::string& blob, size_t a) { c.append(Al(c.size(), a) - c.size(), '\0'); size_t o = c.size(); c += blob; return (uint32_t)o; };
    std::vector<uint32_t> vo, so, no;
    for (auto& r : m.recs) vo.push_back(put(r.vids, 4));
    for (auto& r : m.recs) so.push_back(put(r.structs, 8));
    uint32_t ho = put(m.hkcm, 16);
    std::string kb, bb;
    for (uint32_t k : keys) kb += P32(k);
    for (uint32_t b : bk) { std::string e(2, '\0'); Put16(e, 0, b); bb += e; }
    uint32_t ko = put(kb, 4), bo = put(bb, 2);
    for (auto& r : m.recs) no.push_back(put(r.name + '\0', 1));
    for (size_t i = 0; i < m.recs.size(); i++)
    {
        std::string rec = m.recs[i].rec;
        Put32(rec, 0x40, no[i]); Put32(rec, 0xBC, vo[i]); Put32(rec, 0xC4, so[i]);
        c.replace(REC0 + REC * i, REC, rec);
    }
    Put32(c, 4, (uint32_t)mm);
    Put32(c, 0x10, nb);
    Put32(c, 0x18, bo); Put32(c, 0x1C, ko); Put32(c, 0x20, ho);
    Put32(c, 0x24, (uint32_t)m.recs.size());
}

std::vector<uint32_t> GameBuckets(const std::string& c)
{
    std::vector<uint32_t> bk;
    for (uint32_t i = 0, nb = U32(c, 0x10), bo = U32(c, 0x18); i < nb; i++) bk.push_back(U16(c, bo + 2 * i));
    return bk;
}

// ---------------------------------------------------------------- comparing + copying
std::string CanonMaterial(const Material& mat)
{
    std::string s = mat.head;
    for (auto& t : mat.tex) s += Lower(t.name) + '\0' + P32(t.var) + P32(t.slot) + P32(t.flags);
    s += '|';
    for (uint32_t v : mat.consts) s += P32(v);
    return s + '|' + mat.values;
}

// everything a record means, without file offsets
std::string CanonRecord(const Model& m, const Record& r)
{
    std::string rec = r.rec;
    for (size_t o : {0x40, 0x5C, 0xBC, 0xC4}) Put32(rec, o, 0);
    std::string s = rec + r.vids + '|' + r.structs + '|';
    uint32_t n = U32(r.rec, 0x58), first = U32(r.rec, 0x5C);
    for (uint32_t gi = first; gi < first + n; gi++)
    {
        const Group& gr = m.groups[gi];
        s += 'G' + P32(gr.vid);
        for (int si : gr.lods)
        {
            if (si < 0) { s += 'N'; continue; }
            const Submesh& sm = m.submeshes[si];
            s += 'S' + sm.raw.substr(4);
            for (auto& sf : sm.surfaces)
            {
                for (auto& mp : m.maps) s += CanonMaterial(m.materials[mp[sf.slot]]);
                const VB& vb = m.vbs[sf.vb];
                s += vb.desc.substr(4, 4) + P32(sf.count) + P32(sf.vmax - sf.vmin);
                for (uint32_t k = 0; k < sf.count; k++) { std::string e(2, '\0'); Put16(e, 0, m.indices[sf.first + k] - sf.vmin); s += e; }
                s += vb.data.substr((size_t)sf.vmin * vb.Stride(), (size_t)(sf.vmax - sf.vmin + 1) * vb.Stride());
            }
        }
    }
    return s;
}

// appends a mod model's groups (with their vertices, indices and materials) to the output model
struct Copier
{
    Model& dst;
    const Model& src;
    std::map<uint32_t, uint32_t> slots;                                   // src slot -> dst slot
    std::map<std::pair<uint32_t, std::pair<uint32_t, uint32_t>>, std::pair<uint32_t, uint32_t>> ranges;   // (vb, lo, hi) -> (dst vb, base)

    uint32_t Slot(uint32_t s)
    {
        auto it = slots.find(s);
        if (it != slots.end()) return it->second;
        uint32_t t = (uint32_t)dst.maps[0].size();
        for (size_t k = 0; k < dst.maps.size(); k++)
        {
            dst.materials.push_back(src.materials[src.maps[k][s]]);
            dst.maps[k].push_back((uint32_t)dst.materials.size() - 1);
        }
        return slots[s] = t;
    }

    std::pair<uint32_t, uint32_t> Vertices(uint32_t svb, uint32_t lo, uint32_t hi)
    {
        auto key = std::make_pair(svb, std::make_pair(lo, hi));
        auto it = ranges.find(key);
        if (it != ranges.end()) return it->second;
        const VB& s = src.vbs[svb];
        uint32_t n = hi - lo + 1;
        int k = -1;
        auto fits = [&](size_t i) { return dst.vbs[i].desc.compare(4, 4, s.desc, 4, 4) == 0 && dst.vbs[i].data.size() / dst.vbs[i].Stride() + n <= MAX_VERTS; };
        if (svb < dst.vbs.size() && fits(svb)) k = (int)svb;
        for (size_t i = 0; k < 0 && i < dst.vbs.size(); i++) if (fits(i)) k = (int)i;
        if (k < 0)                                           // a new buffer of the source's layout
        {
            VB vb;
            vb.desc = s.desc;
            dst.vbs.push_back(vb);
            k = (int)dst.vbs.size() - 1;
        }
        VB& d = dst.vbs[k];
        uint32_t base = (uint32_t)(d.data.size() / d.Stride());
        d.data += s.data.substr((size_t)lo * s.Stride(), (size_t)n * s.Stride());
        return ranges[key] = {(uint32_t)k, base};
    }

    uint32_t Group(const ::Group& gr)
    {
        ::Group out{gr.vid, {}};
        for (int l = 0; l < dst.nlod || (l == 0 && dst.nlod <= 0); l++)
        {
            int si = l < (int)gr.lods.size() ? gr.lods[l] : -1;
            if (si < 0) { out.lods.push_back(-1); continue; }
            const Submesh& sm = src.submeshes[si];
            Submesh nsm{sm.raw, {}};
            for (auto& sf : sm.surfaces)
            {
                auto vb = Vertices(sf.vb, sf.vmin, sf.vmax);
                uint32_t first = (uint32_t)dst.indices.size();
                for (uint32_t k = 0; k < sf.count; k++)
                    dst.indices.push_back((uint16_t)(src.indices[sf.first + k] - sf.vmin + vb.second));
                nsm.surfaces.push_back({Slot(sf.slot), vb.first, first, sf.count, vb.second, vb.second + sf.vmax - sf.vmin});
            }
            dst.submeshes.push_back(std::move(nsm));
            out.lods.push_back((int)dst.submeshes.size() - 1);
        }
        dst.groups.push_back(std::move(out));
        return (uint32_t)dst.groups.size() - 1;
    }

    // the record with its groups copied; HKCM indices of its structs dropped unless the HKCM blocks match
    Record Copy(const Record& r)
    {
        for (uint32_t o : NULL_OFFSETS)
            if (S32(r.rec, o) != -1) throw Fail(r.name + ": record +0x" + std::to_string(o) + " is set (unsupported)");
        uint32_t n = U32(r.rec, 0x58), first = U32(r.rec, 0x5C), at = (uint32_t)dst.groups.size();
        for (uint32_t gi = first; gi < first + n; gi++) Group(src.groups[gi]);
        Record out = r;
        Put32(out.rec, 0x5C, n ? at : 0);
        if (src.hkcm != dst.hkcm)
            for (size_t k = 0; k + 0x40 <= out.structs.size(); k += 0x40) Put32(out.structs, k + 4, 0xFFFFFFFF);
        return out;
    }
};

} // namespace

bool RoundTripComp(const std::string& c, const std::string& g, std::string& outC, std::string& outG, std::string& err)
{
    try
    {
        Model m;
        Parse(m, c, g);
        Layout(m, GameBuckets(c), outC, outG);
        return true;
    }
    catch (const Fail& e) { err = e.what(); return false; }
}

bool ListComp(const std::string& c, const std::string& g, std::vector<std::string>& lines, std::string& err)
{
    try
    {
        Model m;
        Parse(m, c, g);
        for (auto& r : m.recs)
            lines.push_back(r.name + " groups " + std::to_string(U32(r.rec, 0x5C)) + "+" + std::to_string(U32(r.rec, 0x58)));
        lines.push_back(std::to_string(m.recs.size()) + " records, " + std::to_string(m.groups.size()) + " groups, " +
                        std::to_string(m.materials.size()) + " materials, " + std::to_string(m.vbs.size()) + " vertex buffers");
        return true;
    }
    catch (const Fail& e) { err = e.what(); return false; }
}

bool MergeComp(const std::string& baseC, const std::string& baseG, const std::vector<CompSource>& mods,
               std::string& outC, std::string& outG, std::vector<std::string>& report, std::string& err)
{
    Model base;
    try { Parse(base, baseC, baseG); }
    catch (const Fail& e) { err = std::string("game's copy: ") + e.what(); return false; }
    std::vector<Model> files(mods.size());
    for (size_t k = 0; k < mods.size(); k++)
    {
        try
        {
            Parse(files[k], *mods[k].cpu, *mods[k].gpu);
            if (files[k].maps.size() != base.maps.size() || files[k].nlod != base.nlod)
                throw Fail("material map / LOD count differs from the game's");
        }
        catch (const Fail& e) { err = mods[k].label + "'s copy: " + e.what(); return false; }
    }
    try
    {
        // records are matched by lower name + occurrence: the game's file has two R251 records
        auto keys = [](const Model& m) {
            std::map<std::string, int> seen;
            std::vector<std::string> out;
            for (auto& r : m.recs) { std::string n = Lower(r.name); out.push_back(n + "#" + std::to_string(seen[n]++)); }
            return out;
        };
        std::map<std::string, size_t> index;                 // key -> record in base / out
        std::vector<std::string> baseKeys = keys(base);
        for (size_t i = 0; i < base.recs.size(); i++) index.emplace(baseKeys[i], i);
        std::map<std::string, std::string> canonBase;
        Model out = base;
        std::map<std::string, std::pair<std::string, std::string>> taken;   // key -> (label, canon)
        for (size_t k = 0; k < mods.size(); k++)             // highest priority first
        {
            const Model& mod = files[k];
            Copier cop{out, mod};
            int changed = 0, added = 0, same = 0;
            std::string addedNames;
            std::vector<std::string> modKeys = keys(mod);
            for (size_t ri = 0; ri < mod.recs.size(); ri++)
            {
                const Record& r = mod.recs[ri];
                std::string key = modKeys[ri], canon = CanonRecord(mod, r);
                auto it = index.find(key);
                bool inGame = it != index.end() && it->second < base.recs.size();
                if (inGame)
                {
                    auto cb = canonBase.find(key);
                    if (cb == canonBase.end()) cb = canonBase.emplace(key, CanonRecord(base, base.recs[it->second])).first;
                    if (cb->second == canon) { same++; continue; }   // left as the game's: doesn't count
                }
                auto t = taken.find(key);
                if (t != taken.end())
                {
                    if (t->second.second != canon)
                        report.push_back("    CONFLICT " + r.name + ": " + t->second.first + " and " + mods[k].label +
                                         " both change it, using " + t->second.first + "'s");
                    continue;
                }
                Record nr = cop.Copy(r);
                if (inGame)
                {
                    nr.key = out.recs[it->second].key;       // keeps its slot and key
                    nr.name = out.recs[it->second].name;
                    out.recs[it->second] = nr;
                    changed++;
                }
                else
                {
                    index[key] = out.recs.size();
                    out.recs.push_back(nr);
                    added++;
                    addedNames += (addedNames.empty() ? " (" : ", ") + r.name;
                }
                taken[key] = {mods[k].label, canon};
            }
            report.push_back("    " + mods[k].label + ": " + std::to_string(changed) + " changed, " + std::to_string(added) +
                             " added" + (addedNames.empty() ? "" : addedNames + ")") +
                             (same ? ", " + std::to_string(same) + " left as the game's" : ""));
        }
        if (taken.empty())
            Layout(out, GameBuckets(baseC), outC, outG);     // nothing changed: the game's file as is
        else
            Layout(out, {}, outC, outG);
        report.push_back("    " + std::to_string(out.recs.size()) + " records, " + std::to_string(out.groups.size()) + " mesh groups, " +
                         std::to_string(outC.size()) + " + " + std::to_string(outG.size()) + " bytes");
        return true;
    }
    catch (const Fail& e) { err = e.what(); return false; }
}
