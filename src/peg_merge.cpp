// Texture-level peg merging -- rules in peg_merge.h.
#include "peg_merge.h"
#include <algorithm>
#include <cstring>
#include <map>

static const size_t HDR = 0x18, ENT = 0x48;

static unsigned U16(const std::string& s, size_t o) { return (unsigned char)s[o] | (unsigned char)s[o + 1] << 8; }
static unsigned U32(const std::string& s, size_t o) { return U16(s, o) | U16(s, o + 2) << 16; }
static void Put16(std::string& s, size_t o, unsigned v) { s[o] = (char)v; s[o + 1] = (char)(v >> 8); }
static void Put32(std::string& s, size_t o, unsigned v) { Put16(s, o, v & 0xFFFF); Put16(s, o + 2, v >> 16); }

static std::string Lower(std::string s)
{
    for (char& c : s) c = (char)tolower((unsigned char)c);
    return s;
}

bool ParsePeg(const std::string& c, const std::string& g, PegFile& out, std::string& err)
{
    if (c.size() < HDR || memcmp(c.data(), "GEKV", 4) != 0 || U16(c, 4) != 13)
    {
        err = "not a version 13 peg";
        return false;
    }
    unsigned n = U16(c, 0x10), total = U16(c, 0x14);
    if (n != total) { err = "multi-frame textures"; return false; }
    if (HDR + n * ENT > c.size()) { err = "cpeg truncated"; return false; }
    if (U32(c, 0x0C) != g.size()) { err = "gpeg size doesn't match the cpeg header"; return false; }
    out.header = c.substr(0, HDR);
    out.textures.clear();
    size_t names = HDR + n * ENT;
    std::vector<unsigned> offs;
    for (unsigned i = 0; i < n; i++)
    {
        PegTexture t;
        t.entry = c.substr(HDR + i * ENT, ENT);
        size_t end = c.find('\0', names);
        if (end == std::string::npos) { err = "names truncated"; return false; }
        t.name = c.substr(names, end - names);
        names = end + 1;
        offs.push_back(U32(t.entry, 0));
        out.textures.push_back(std::move(t));
    }
    // data size: the entry's when it fits before the next texture, else up to the next texture
    std::vector<unsigned> sorted = offs;
    std::sort(sorted.begin(), sorted.end());
    for (unsigned i = 0; i < n; i++)
    {
        unsigned off = offs[i];
        auto it = std::upper_bound(sorted.begin(), sorted.end(), off);
        unsigned limit = it == sorted.end() ? (unsigned)g.size() : *it;
        if (off > g.size() || limit < off) { err = "texture data outside the gpeg"; return false; }
        unsigned size = U32(out.textures[i].entry, 0x24);
        if (!size || size > limit - off) size = limit - off;
        out.textures[i].data = g.substr(off, size);
    }
    return true;
}

void BuildPeg(const PegFile& p, std::string& c, std::string& g)
{
    unsigned align = U16(p.header, 0x16);
    if (align < 16) align = 16;
    std::string ents, names;
    g.clear();
    for (const PegTexture& t : p.textures)
    {
        g.append((align - g.size() % align) % align, '\0');
        std::string e = t.entry;
        Put32(e, 0, (unsigned)g.size());
        ents += e;
        names += t.name;
        names += '\0';
        g += t.data;
    }
    g.append((align - g.size() % align) % align, '\0');
    c = p.header + ents + names;
    Put32(c, 0x08, (unsigned)c.size());
    Put32(c, 0x0C, (unsigned)g.size());
    Put16(c, 0x10, (unsigned)p.textures.size());
    Put16(c, 0x14, (unsigned)p.textures.size());
}

// same texture: entry without its offset, and data
static bool Same(const PegTexture& a, const PegTexture& b)
{
    return a.data == b.data && a.entry.compare(4, ENT - 4, b.entry, 4, ENT - 4) == 0;
}

bool MergePeg(const std::string& baseC, const std::string& baseG, const std::vector<PegSource>& mods,
              std::string& outC, std::string& outG, std::vector<std::string>& report, std::string& err)
{
    PegFile base;
    if (!ParsePeg(baseC, baseG, base, err)) { err = "game's copy: " + err; return false; }
    std::vector<PegFile> files(mods.size());
    for (size_t k = 0; k < mods.size(); k++)
        if (!ParsePeg(*mods[k].cpeg, *mods[k].gpeg, files[k], err)) { err = mods[k].label + "'s copy: " + err; return false; }

    std::map<std::string, size_t> index;   // lower name -> position in result (game's textures keep theirs)
    PegFile out = base;
    for (size_t i = 0; i < out.textures.size(); i++) index[Lower(out.textures[i].name)] = i;
    const size_t gameCount = base.textures.size();
    std::map<std::string, std::string> takenFrom;   // lower name -> label of the mod whose change is used

    for (size_t k = 0; k < mods.size(); k++)        // highest priority first
    {
        int changed = 0, added = 0, same = 0;
        for (const PegTexture& t : files[k].textures)
        {
            std::string key = Lower(t.name);
            auto it = index.find(key);
            if (it != index.end() && it->second < gameCount && Same(base.textures[it->second], t))
            {
                same++;                               // left as the game's: doesn't count
                continue;
            }
            auto taken = takenFrom.find(key);
            if (taken != takenFrom.end())
            {
                // a higher-priority mod already changed / added it
                if (!Same(out.textures[it->second], t))
                    report.push_back("    CONFLICT " + t.name + ": " + taken->second + " and " + mods[k].label +
                                     " both change it, using " + taken->second + "'s");
                continue;
            }
            if (it != index.end()) { out.textures[it->second] = t; changed++; }
            else { index[key] = out.textures.size(); out.textures.push_back(t); added++; }
            takenFrom[key] = mods[k].label;
        }
        report.push_back("    " + mods[k].label + ": " + std::to_string(changed) + " changed, " + std::to_string(added) +
                         " added" + (same ? ", " + std::to_string(same) + " left as the game's" : ""));
    }
    BuildPeg(out, outC, outG);
    return true;
}
