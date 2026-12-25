// media_merge.cpp -- see media_merge.h

#include "media_merge.h"
#include "merge_cache.h"
#include <algorithm>
#include <cstring>
#include <unordered_map>
#include <unordered_set>

uint32_t g_MediaSectors = MEDIA_SECTORS_GAME;
static const uint32_t SECTOR = 0x800, MAX_COUNT = 0xFFFF, MAX_LEAD = 0xF * SECTOR;
static const uint64_t MAX_END = 0x80000000;     // the game can't seek to 2 GB and beyond in a file
static const char MAGIC[] = "VWSBPC  ";

static uint32_t U32(const char* p) { uint32_t v; memcpy(&v, p, 4); return v; }
static uint64_t Align(uint64_t x) { return (x + SECTOR - 1) & ~(uint64_t)(SECTOR - 1); }

size_t MediaHeadSize(const std::string& start)
{
    if (start.size() < MEDIA_HEAD || memcmp(start.data(), MAGIC, 8) != 0) return 0;
    uint32_t n = U32(start.data() + 0x18);
    return n > MAX_COUNT ? 0 : MEDIA_HEAD + 16 * (size_t)n;
}

bool ParseMediaHead(const std::string& head, uint32_t fileSize, MediaBank& out, std::string& err)
{
    out = MediaBank();
    size_t len = MediaHeadSize(head);
    if (!len) { err = "not a media bank"; return false; }
    if (len > fileSize || head.size() < len) { err = "the list of sounds is cut off"; return false; }
    out.bankId = U32(head.data() + 0x10);
    std::unordered_set<uint32_t> ids;
    for (size_t p = MEDIA_HEAD; p < len; p += 16)
    {
        MediaSound s;
        memcpy(&s, head.data() + p, 16);
        std::string name = "sound " + std::to_string(s.id);
        if (!ids.insert(s.id).second) { err = name + " is in it twice"; return false; }
        if ((uint64_t)s.offset + s.lead + s.size > fileSize) { err = name + " reaches past the end of the file"; return false; }
        if (s.lead % SECTOR || s.lead > MAX_LEAD) { err = name + " has a bad lead size"; return false; }
        if (s.offset % SECTOR || s.offset / SECTOR >= g_MediaSectors || (uint64_t)s.offset + s.lead + s.size > MAX_END) out.aligned = false;
        out.sounds.push_back(s);
    }
    return true;
}

std::string BuildMediaHead(const MediaBank& b)
{
    uint32_t n = (uint32_t)b.sounds.size(), h[5] = {0, 0x10002, b.bankId, 0x2C + 16 * n, n};
    std::string s(MAGIC, 8);
    s.append((const char*)h, sizeof(h));
    if (n) s.append((const char*)b.sounds.data(), 16 * (size_t)n);
    return s;
}

static const size_t PIECE = 1 << 20;

static bool ReadPieces(const MediaSource& s, const MediaSound& m, std::string& err, const std::function<bool(const char*, size_t)>& to)
{
    std::vector<char> buf((std::min)(PIECE, (size_t)m.lead + m.size));
    for (uint64_t at = 0, all = (uint64_t)m.lead + m.size; at < all;)
    {
        size_t n = (size_t)(std::min<uint64_t>)(PIECE, all - at);
        if (!s.read((uint32_t)(m.offset + at), n, buf.data(), err)) return false;
        if (!to(buf.data(), n)) { err = "could not write"; return false; }
        at += n;
    }
    return true;
}

bool PlanMedia(const MediaSource* game, const std::vector<MediaSource>& mods, MediaPlan& plan, std::vector<std::string>& report,
               std::string& err)
{
    plan = MediaPlan();
    struct Pick { int source, at; bool changed; };
    std::vector<Pick> picks;
    std::unordered_map<uint32_t, size_t> byId;
    auto source = [&](int s) -> const MediaSource& { return s < 0 ? *game : mods[s]; };
    auto sound = [&](const Pick& p) -> const MediaSound& { return source(p.source).bank.sounds[p.at]; };

    std::unordered_map<uint64_t, Hash> hashes;
    bool ok = true;
    auto hash = [&](const Pick& p) {
        Hash& h = hashes[(uint64_t)(uint32_t)p.source << 32 | (uint32_t)p.at];
        if (!h && ok)
        {
            Hasher x;
            ok = ReadPieces(source(p.source), sound(p), err, [&](const char* d, size_t n) { x.Add(d, n); return true; });
            h = x.Done();
        }
        return h;
    };
    auto same = [&](const Pick& a, const Pick& b) {
        const MediaSound &x = sound(a), &y = sound(b);
        return x.lead == y.lead && x.size == y.size && hash(a) == hash(b);
    };

    if (game)
        for (int i = 0; i < (int)game->bank.sounds.size(); i++)
        {
            byId[game->bank.sounds[i].id] = picks.size();
            picks.push_back({-1, i, false});
        }
    size_t nGame = picks.size(), topAsGame = 0;
    for (int m = 0; m < (int)mods.size(); m++)
    {
        unsigned added = 0, changed = 0, kept = 0;
        std::vector<std::string> conflicts;
        for (int i = 0; i < (int)mods[m].bank.sounds.size(); i++)
        {
            Pick p = {m, i, true};
            auto at = byId.emplace(sound(p).id, picks.size());
            if (at.second) { picks.push_back(p); added++; continue; }
            size_t k = at.first->second;
            Pick game1 = {-1, (int)k, false};
            if (k < nGame && same(p, game1)) { kept++; topAsGame += m == 0; continue; }
            if (k < nGame) changed++;
            else added++;
            if (!picks[k].changed) picks[k] = p;
            else if (!same(p, picks[k]))
                conflicts.push_back("    CONFLICT sound " + std::to_string(sound(p).id) + ": " + mods[picks[k].source].label + " and " +
                                    mods[m].label + " have different audio, using " + mods[picks[k].source].label + "'s");
            if (!ok) return false;
        }
        if (!ok) return false;
        std::string line = "    " + mods[m].label + ": ";
        if (game) line += std::to_string(changed) + " sound(s) changed, " + std::to_string(added) + " added, " + std::to_string(kept) + " as in the game";
        else line += std::to_string(added) + " sound(s)";
        report.push_back(line);
        report.insert(report.end(), conflicts.begin(), conflicts.end());
    }

    // where each sound goes; what the game couldn't address is left out, from the end (the mods' new sounds, lowest
    // priority last)
    std::vector<std::string> out;
    for (;;)
    {
        uint64_t pos = MEDIA_HEAD + 16 * (uint64_t)picks.size();
        size_t fit = 0;
        plan.bank.sounds.clear();
        plan.from.clear();
        for (auto& p : picks)
        {
            const MediaSound& s = sound(p);
            uint64_t start = Align(pos);
            if (start / SECTOR >= g_MediaSectors || start + s.lead + s.size > MAX_END || fit >= MAX_COUNT) break;
            plan.bank.sounds.push_back({s.id, (uint32_t)start, s.lead, s.size});
            plan.from.push_back({p.source, s.offset});
            pos = start + s.lead + s.size;
            fit++;
        }
        plan.size = (uint32_t)Align(pos);
        if (fit == picks.size()) break;
        for (size_t i = fit; i < picks.size(); i++) out.push_back(std::to_string(sound(picks[i]).id) + " (" + (picks[i].source < 0 ? "the game" : mods[picks[i].source].label) + ")");
        picks.resize(fit);
    }
    if (!out.empty())
    {
        report.push_back("    WARNING: " + std::to_string(out.size()) + " sound(s) LEFT OUT: the game can't find audio past " + std::to_string(g_MediaSectors / 512) + " MB in a bank, or more than 65535 sounds"
                         + (g_MediaSectors == MEDIA_SECTORS_GAME ? " (LimitAdjuster.asi, in its newest version, raises the 128 MB)" : ""));
        for (size_t i = 0; i < out.size() && i < 10; i++) report.push_back("      " + out[i]);
        if (out.size() > 10) report.push_back("      ... and " + std::to_string(out.size() - 10) + " more");
    }
    plan.bank.bankId = source(game ? -1 : 0).bank.bankId;
    size_t fromTop = 0;
    for (auto& p : picks) fromTop += p.source == 0;
    plan.sameAsTop = out.empty() && mods[0].bank.aligned
                     && fromTop + topAsGame == picks.size() && mods[0].bank.sounds.size() == picks.size();
    // a sound the top mod has as in the game may still come from another mod
    for (auto& p : picks) plan.sameAsTop = plan.sameAsTop && p.source <= 0;
    return true;
}

bool WriteMedia(const MediaPlan& plan, const MediaSource* game, const std::vector<MediaSource>& mods,
                const std::function<bool(const char* data, size_t len)>& put, std::string& err)
{
    static const char zeros[SECTOR] = {};
    std::string head = BuildMediaHead(plan.bank);
    uint64_t pos = head.size();
    err = "could not write";
    if (!put(head.data(), head.size())) return false;
    for (size_t i = 0; i < plan.from.size(); i++)
    {
        MediaSound s = plan.bank.sounds[i];
        if (!put(zeros, (size_t)(s.offset - pos))) return false;
        pos = (uint64_t)s.offset + s.lead + s.size;
        s.offset = plan.from[i].offset;
        if (!ReadPieces(plan.from[i].source < 0 ? *game : mods[plan.from[i].source], s, err, put)) return false;
        err = "could not write";
    }
    return put(zeros, (size_t)(plan.size - pos));
}
