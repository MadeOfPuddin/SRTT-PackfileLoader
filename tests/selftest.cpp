// selftest.cpp -- offline checks for vpp.cpp / inflate.cpp / xtbl_merge.cpp /
// asm_merge.cpp / bnk_merge.cpp. Not part of the ASI. Build: build_selftest.bat
// Usage:
//   selftest extract-check <pack.vpp_pc> <dir with the same files extracted by vpp_tool.py>
//   selftest merge-all <dir of .xtbl files>
//   selftest merge <out> <base or -> <mod1> [mod2 ...]
//   selftest asm-check <game dir>      (every game asm_pc: round trip, self merge, size sync)
//   selftest asm-guess <game dir>      (every game container that has a str2: what the loader would make of the str2
//                                       alone, and of an .asm.xml entry with just its name and type)
//   selftest asm-xml <in.asm.xml> <base.asm_pc> <out.asm_pc>   (the entries of an XML; no str2 or tables to look into)
//   selftest asm-merge <out> <base or -> <mod1> [mod2 ...]
//   selftest bnk-check <game dir>      (every game .bnk_pc: round trip, self / partial / reordered merge, switch tables)
//   selftest bnk-merge <out> <base> <mod1> [mod2 ...]
//   selftest peg-check <game dir>      (every loose game peg pair: round trip, self / partial merge, add + change)
//   selftest peg-merge <outC> <outG> <baseC> <baseG> <modC> <modG> [...]
//   selftest comp-check <game dir>     (externalized_components: round trip, self merge)
//   selftest comp-merge <outC> <outG> <baseC> <baseG> <modC> <modG> [...]
//   selftest comp-list <cvcomp> <gvcomp>
//   selftest strings-check <game dir>  (every game .le_strings round trip, key hash, text parser)
//   selftest str2-check <game dir> [dump dir]   (every game .str2_pc: unpack, repack, re-read, self merge;
//                                       dump dir gets <n>_<name>.orig/.repack pairs of a sample for a zlib cross-check)
//                                       STR2_SHARD=k/m in the environment checks only every m-th package, from
//                                       the k-th (0-based): run k = 0..m-1 side by side to cover them all
//   selftest str2-merge <out> <base or -> <mod1> [mod2 ...]
//   selftest text-merge <out> <base> <mod1> [mod2 ...]
//   selftest exe-check <dll> <game exe> <log>   (would the loader run on this exe? same byte check as in-game)
//   selftest loader-dry-run<dll> <game dir> <out dir> <log>   (the real loader's merge step, offline)
//   selftest boot-check <game dir> <run dir> <plugin.asi> [...]   (the patches in a suspended copy of the game)
//   selftest loader-alone <dll> <game dir> <out dir> <log>   (the same without the SRTT Limit Adjuster: only what fits)

#include "vpp.h"
#include "xtbl_merge.h"
#include "asm_merge.h"
#include "asm_xml.h"
#include "bnk_merge.h"
#include "media_merge.h"
#include "peg_merge.h"
#include "comp_merge.h"
#include "strings_merge.h"
#include "str2_merge.h"
#include <set>
#include <algorithm>
#include <map>
#include <memory>
#include <cstring>
#include <cstdio>
#include <string>
#include <vector>
#include <windows.h>

static bool Slurp(const std::string& path, std::string& out)
{
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return false;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    out.assign(n, '\0');
    bool ok = n == 0 || fread(&out[0], 1, n, f) == (size_t)n;
    fclose(f);
    return ok;
}

int main(int argc, char** argv)
{
    std::string cmd = argc > 1 ? argv[1] : "";
    if (cmd == "extract-check" && argc == 4)
    {
        VppPack pack;
        std::string err;
        if (!pack.Open(argv[2], err)) { printf("open failed: %s\n", err.c_str()); return 1; }
        int bad = 0;
        for (int i = 0; i < (int)pack.entries.size(); i++)
        {
            std::string mine, ref;
            if (!pack.Read(i, mine, err)) { printf("read failed: %s\n", err.c_str()); bad++; continue; }
            if (!Slurp(std::string(argv[3]) + "\\" + pack.entries[i].name, ref) || mine != ref)
            {
                printf("MISMATCH %s\n", pack.entries[i].name.c_str());
                bad++;
            }
        }
        printf("%s: %zu files, flags 0x%x, %d mismatches\n", argv[2], pack.entries.size(), pack.flags, bad);
        return bad ? 1 : 0;
    }
    if (cmd == "merge-all" && argc == 3)
    {
        // Merge every table with itself as the only mod: must succeed for
        // mergeable tables and reproduce every entry unchanged.
        WIN32_FIND_DATAA fd;
        HANDLE h = FindFirstFileA((std::string(argv[2]) + "\\*.xtbl").c_str(), &fd);
        int ok = 0, unmergeable = 0, broken = 0;
        do
        {
            std::string text, out, err;
            Slurp(std::string(argv[2]) + "\\" + fd.cFileName, text);
            std::vector<std::string> report;
            if (!MergeXtbl(&text, {{"self", &text}}, out, report, err)) { unmergeable++; continue; }
            // Round trip: merging the output against the original must find nothing changed or added.
            std::vector<std::string> report2;
            std::string out2;
            if (!MergeXtbl(&text, {{"self", &out}}, out2, report2, err) ||
                report2.back().find(": 0 entries changed, 0 added") == std::string::npos)
            {
                printf("ROUND TRIP FAILED %s: %s\n", fd.cFileName, report2.empty() ? err.c_str() : report2.back().c_str());
                broken++;
                continue;
            }
            ok++;
        } while (FindNextFileA(h, &fd));
        printf("mergeable+round-trip ok: %d, not mergeable (whole-file fallback): %d, BROKEN: %d\n", ok, unmergeable, broken);
        return broken ? 1 : 0;
    }
    if (cmd == "merge" && argc >= 5)
    {
        std::string base, err, out;
        bool haveBase = std::string(argv[3]) != "-";
        if (haveBase) Slurp(argv[3], base);
        std::vector<std::string> texts(argc - 4);
        std::vector<XtblSource> mods;
        for (int i = 4; i < argc; i++) Slurp(argv[i], texts[i - 4]);
        for (int i = 4; i < argc; i++) mods.push_back({argv[i], &texts[i - 4]});
        std::vector<std::string> report;
        if (!MergeXtbl(haveBase ? &base : nullptr, mods, out, report, err)) { printf("merge failed: %s\n", err.c_str()); return 1; }
        for (auto& r : report) printf("%s\n", r.c_str());
        FILE* f = fopen(argv[2], "wb");
        fwrite(out.data(), 1, out.size(), f);
        fclose(f);
        return 0;
    }
    if (cmd == "asm-check" && argc == 3)
    {
        // Every asm_pc in the game's packfiles: parse/build must round-trip,
        // merging a copy with itself must change nothing, and SyncContainer
        // against the str2 the game would use (DLC > patch_* > base) must
        // leave the container as it is.
        WIN32_FIND_DATAA fd;
        std::string dir = std::string(argv[2]) + "\\packfiles\\pc\\cache\\";
        std::vector<VppPack> packs;
        HANDLE h = FindFirstFileA((dir + "*.vpp_pc").c_str(), &fd);
        do { VppPack p; std::string err; if (p.Open(dir + fd.cFileName, err)) packs.push_back(std::move(p)); } while (FindNextFileA(h, &fd));
        FindClose(h);
        auto rank = [](const VppPack& p) {
            const char* b = strrchr(p.path.c_str(), '\\') + 1;
            return _stricmp(b, "patch_uncompressed.vpp_pc") == 0 ? 3 : _strnicmp(b, "patch_", 6) == 0 ? 2 : _strnicmp(b, "dlc", 3) == 0 ? 1 : 0;
        };
        std::map<std::string, std::pair<const VppPack*, int>> str2;
        for (auto& p : packs)
            for (int i = 0; i < (int)p.entries.size(); i++)
            {
                std::string n = p.entries[i].name;
                for (char& c : n) c = (char)tolower((unsigned char)c);
                if (n.size() < 8 || n.compare(n.size() - 8, 8, ".str2_pc") != 0) continue;
                auto it = str2.find(n);
                if (it == str2.end() || rank(p) > rank(*it->second.first)) str2[n] = {&p, i};
            }
        int files = 0, rtBad = 0, mergeBad = 0, same = 0, upd = 0, na = 0, nostr2 = 0;
        DWORD t0 = GetTickCount();
        for (auto& p : packs)
            for (int i = 0; i < (int)p.entries.size(); i++)
            {
                const std::string& n = p.entries[i].name;
                if (n.size() < 7 || _stricmp(n.c_str() + n.size() - 7, ".asm_pc") != 0) continue;
                std::string data, err;
                p.Read(i, data, err);
                files++;
                AsmFile a;
                if (!ParseAsm(data, a, err) || BuildAsm(a) != data) { printf("ROUND TRIP FAILED %s (%s)\n", n.c_str(), err.c_str()); rtBad++; continue; }
                AsmFile m; std::vector<std::string> rep;
                if (!MergeAsm(&data, {{"self", &data}}, m, rep, err) || BuildAsm(m) != data ||
                    rep.back().find(": 0 container(s) changed, 0 added") == std::string::npos)
                { printf("SELF MERGE FAILED %s (%s)\n", n.c_str(), err.c_str()); mergeBad++; }
                for (auto& c : a.containers)
                {
                    auto it = str2.find(ContainerStr2Name(c.name));
                    if (it == str2.end()) { nostr2++; continue; }
                    std::string s2; Str2Info info;
                    it->second.first->Read(it->second.second, s2, err);
                    if (!ParseStr2Info(s2, info, err)) { printf("bad str2 %s: %s\n", it->first.c_str(), err.c_str()); continue; }
                    SyncResult r = SyncContainer(c, info);
                    if (r == SYNC_UNCHANGED) same++;
                    else if (r == SYNC_NOT_APPLICABLE) na++;
                    else { upd++; printf("  would update %s : %s\n", n.c_str(), c.name.c_str()); }
                }
            }
        printf("%d asm files, %u ms: round-trip failures %d, self-merge failures %d; containers: in sync %d, would update %d, not applicable %d, no str2 %d\n",
               files, GetTickCount() - t0, rtBad, mergeBad, same, upd, na, nostr2);
        return rtBad || mergeBad ? 1 : 0;
    }
    if (cmd == "asm-xml" && argc == 5)
    {
        std::string text, data, err;
        AsmFile base;
        AsmXml x;
        AsmFacts facts;
        facts.str2 = [](const std::string&) { return (const Str2Info*)nullptr; };
        facts.table = [](const std::string&, std::string&) { return false; };
        if (!Slurp(argv[2], text) || !Slurp(argv[3], data) || !ParseAsm(data, base, err)) { printf("can't read the files %s\n", err.c_str()); return 2; }
        base.containers.clear();
        if (!ParseAsmXml(text, x, err)) { printf("refused: %s\n", err.c_str()); return 1; }
        std::vector<std::string> notes;
        AsmFile a = CompleteAsm(x, base, facts, notes);
        for (auto& n : notes) printf("%s\n", n.c_str());
        std::string out = BuildAsm(a);
        FILE* f = fopen(argv[4], "wb");
        if (!f) return 2;
        fwrite(out.data(), 1, out.size(), f);
        fclose(f);
        return 0;
    }
    if (cmd == "asm-guess" && argc == 3)
    {
        std::vector<VppPack> packs;
        std::string dir = std::string(argv[2]) + "\\packfiles\\pc\\cache\\";
        WIN32_FIND_DATAA fd;
        HANDLE h = FindFirstFileA((dir + "*.vpp_pc").c_str(), &fd);
        do { VppPack p; std::string err; if (p.Open(dir + fd.cFileName, err)) packs.push_back(std::move(p)); } while (FindNextFileA(h, &fd));
        FindClose(h);
        auto lower = [](std::string s) { for (char& c : s) c = (char)tolower((unsigned char)c); return s; };
        auto rank = [](const VppPack& p) {
            const char* b = strrchr(p.path.c_str(), '\\') + 1;
            return _stricmp(b, "patch_uncompressed.vpp_pc") == 0 ? 3 : _strnicmp(b, "patch_", 6) == 0 ? 2 : _strnicmp(b, "dlc", 3) == 0 ? 1 : 0;
        };
        std::map<std::string, std::pair<const VppPack*, int>> at;
        for (auto& p : packs)
            for (int i = 0; i < (int)p.entries.size(); i++)
            {
                auto r = at.emplace(lower(p.entries[i].name), std::make_pair(&p, i));
                if (!r.second && rank(p) > rank(*r.first->second.first)) r.first->second = {&p, i};
            }
        std::map<std::string, std::unique_ptr<Str2Info>> infos;
        AsmFacts facts;
        facts.str2 = [&](const std::string& n) -> const Str2Info* {
            auto i = infos.find(n);
            if (i != infos.end()) return i->second.get();
            auto& info = infos[n];
            auto a = at.find(n);
            std::string d, err;
            if (a == at.end() || !a->second.first->Read(a->second.second, d, err)) return nullptr;
            info = std::make_unique<Str2Info>();
            if (!ParseStr2Info(d, *info, err)) info.reset();
            return info.get();
        };
        facts.table = [&](const std::string& n, std::string& d) {
            auto a = at.find(n);
            std::string err;
            return a != at.end() && a->second.first->Read(a->second.second, d, err);
        };
        auto alone = [](const AsmFile& tables, const AsmContainer& c) {
            AsmFile one;
            for (int t = 0; t < 3; t++) one.tables[t] = tables.tables[t];
            one.containers.push_back(c);
            return BuildAsm(one);
        };
        std::map<std::string, std::map<std::string, int>> guessed, typed;
        int wrong = 0;
        for (auto& p : packs)
            for (int i = 0; i < (int)p.entries.size(); i++)
            {
                const std::string n = lower(p.entries[i].name);
                if (n.size() < 7 || n.compare(n.size() - 7, 7, ".asm_pc") != 0) continue;
                std::string data, err;
                AsmFile a;
                p.Read(i, data, err);
                if (!ParseAsm(data, a, err)) continue;
                AsmFile tables = a;
                tables.containers.clear();
                for (auto& c : a.containers)
                {
                    const std::string s2 = ContainerStr2Name(c.name);
                    if (!facts.str2(s2)) continue;
                    std::string type;
                    for (auto& t : a.tables[2]) if (t.second == c.type) type = t.first;
                    AsmXmlContainer x;
                    AsmContainer got;
                    x.name = c.name;
                    x.type = type;
                    bool ok = CompleteContainer(x, nullptr, tables, facts, got, err);
                    typed[type][!ok ? "refused" : alone(tables, got) == alone(tables, c) ? "exact" : lower(alone(tables, got)) == lower(alone(tables, c)) ? "exact but for upper/lower case" : "DIFFERS"]++;
                    ContainerGuess g = GuessContainer(s2, facts);
                    std::string target = n.compare(0, 3, "dlc") == 0 ? n.substr(5) : n.compare(0, 6, "patch_") == 0 ? n.substr(6) : n;
                    bool right = g.type == type && lower(g.name) == lower(c.name) && g.asmName == target;
                    guessed[type][g.type.empty() ? "not sure" : right ? "right" : "WRONG"]++;
                    if (!g.type.empty() && !right)
                    {
                        wrong++;
                        printf("WRONG %s in %s: is %s, taken for %s (%s) in %s\n", c.name.c_str(), n.c_str(), type.c_str(), g.name.c_str(), g.type.c_str(), g.asmName.c_str());
                    }
                }
            }
        for (auto& t : typed)
        {
            printf("%-30s given the type:", t.first.c_str());
            for (auto& r : t.second) printf(" %d %s", r.second, r.first.c_str());
            printf("; str2 alone:");
            for (auto& r : guessed[t.first]) printf(" %d %s", r.second, r.first.c_str());
            printf("\n");
        }
        return wrong ? 1 : 0;
    }
    if (cmd == "asm-merge" && argc >= 5)
    {
        std::string base, err;
        bool haveBase = std::string(argv[3]) != "-";
        if (haveBase) Slurp(argv[3], base);
        std::vector<std::string> data(argc - 4);
        std::vector<AsmSource> mods;
        for (int i = 4; i < argc; i++) Slurp(argv[i], data[i - 4]);
        for (int i = 4; i < argc; i++) mods.push_back({argv[i], &data[i - 4]});
        AsmFile out; std::vector<std::string> report;
        if (!MergeAsm(haveBase ? &base : nullptr, mods, out, report, err)) { printf("merge failed: %s\n", err.c_str()); return 1; }
        for (auto& r : report) printf("%s\n", r.c_str());
        std::string bytes = BuildAsm(out);
        FILE* f = fopen(argv[2], "wb");
        fwrite(bytes.data(), 1, bytes.size(), f);
        fclose(f);
        return 0;
    }
    if (cmd == "peg-check" && argc == 3)
    {
        // Every distinct peg pair stored loose in the game's packfiles: parse +
        // build must round-trip byte for byte; merging it with itself and with a
        // partial copy (every other texture) must give it back unchanged; a mod
        // adding one texture and changing another must give exactly that.
        WIN32_FIND_DATAA fd;
        std::string dir = std::string(argv[2]) + "\\packfiles\\pc\\cache\\";
        std::vector<VppPack> packs;
        HANDLE h = FindFirstFileA((dir + "*.vpp_pc").c_str(), &fd);
        do { VppPack p; std::string err; if (p.Open(dir + fd.cFileName, err)) packs.push_back(std::move(p)); } while (FindNextFileA(h, &fd));
        FindClose(h);
        std::set<std::string> seen;
        std::map<std::string, int> skipped;
        int pegs = 0, bad = 0;
        for (auto& p : packs)
            for (int i = 0; i < (int)p.entries.size(); i++)
            {
                std::string n = p.entries[i].name, low = n;
                for (char& c : low) c = (char)tolower((unsigned char)c);
                if (low.size() < 8 || low.compare(low.size() - 8, 8, ".cpeg_pc") != 0 || !seen.insert(low).second) continue;
                int gi = p.Find(n.substr(0, n.size() - 7) + "gpeg_pc");
                std::string c, g, err;
                if (gi < 0 || !p.Read(i, c, err) || !p.Read(gi, g, err)) { skipped["no gpeg / unreadable"]++; continue; }
                PegFile pf;
                if (!ParsePeg(c, g, pf, err)) { skipped[err]++; continue; }
                pegs++;
                std::string c2, g2;
                BuildPeg(pf, c2, g2);
                if (c2 != c || g2 != g) { printf("ROUND TRIP %s (%s): cpeg %s gpeg %s\n", n.c_str(), p.path.c_str(), c2 == c ? "ok" : "DIFF", g2 == g ? "ok" : "DIFF"); bad++; continue; }
                std::vector<std::string> rep;
                std::string oc, og;
                // self merge
                if (!MergePeg(c, g, {{"self", &c, &g}}, oc, og, rep, err) || oc != c || og != g) { printf("SELF MERGE %s\n", n.c_str()); bad++; continue; }
                // partial copy: every other texture
                PegFile part = pf; part.textures.clear();
                for (size_t k = 0; k < pf.textures.size(); k += 2) part.textures.push_back(pf.textures[k]);
                std::string pc, pg; BuildPeg(part, pc, pg);
                if (!MergePeg(c, g, {{"partial", &pc, &pg}}, oc, og, rep, err) || oc != c || og != g) { printf("PARTIAL MERGE %s\n", n.c_str()); bad++; continue; }
                // mod A adds a texture, mod B changes the first one; expected = game + change + addition
                PegFile a; a.header = pf.header; PegTexture t = pf.textures[0]; t.name = "selftest_added.tga"; a.textures.push_back(t);
                PegFile b; b.header = pf.header; t = pf.textures[0]; if (!t.data.empty()) t.data[0] ^= 0x5A; else t.entry[8] ^= 1; b.textures.push_back(t);
                std::string ac, ag, bc, bg; BuildPeg(a, ac, ag); BuildPeg(b, bc, bg);
                PegFile want = pf; want.textures[0] = t; want.textures.push_back(a.textures[0]);
                std::string wc, wg; BuildPeg(want, wc, wg);
                if (!MergePeg(c, g, {{"B", &bc, &bg}, {"A", &ac, &ag}}, oc, og, rep, err) || oc != wc || og != wg) { printf("ADD+CHANGE MERGE %s\n", n.c_str()); bad++; continue; }
            }
        printf("%d peg pairs checked, %d bad\n", pegs, bad);
        for (auto& kv : skipped) printf("  skipped %d: %s\n", kv.second, kv.first.c_str());
        return bad ? 1 : 0;
    }
    if (cmd == "peg-merge" && argc >= 8 && argc % 2 == 0)
    {
        std::string bc, bg, err;
        if (!Slurp(argv[4], bc) || !Slurp(argv[5], bg)) { printf("can't read the base\n"); return 1; }
        std::vector<std::string> cs, gs; cs.reserve(argc); gs.reserve(argc);
        std::vector<PegSource> mods;
        for (int k = 6; k + 1 < argc; k += 2)
        {
            cs.emplace_back(); gs.emplace_back();
            if (!Slurp(argv[k], cs.back()) || !Slurp(argv[k + 1], gs.back())) { printf("can't read %s\n", argv[k]); return 1; }
            mods.push_back({argv[k], &cs.back(), &gs.back()});
        }
        std::string oc, og;
        std::vector<std::string> rep;
        if (!MergePeg(bc, bg, mods, oc, og, rep, err)) { printf("merge failed: %s\n", err.c_str()); return 1; }
        for (auto& l : rep) printf("%s\n", l.c_str());
        FILE* f = fopen(argv[2], "wb"); fwrite(oc.data(), 1, oc.size(), f); fclose(f);
        f = fopen(argv[3], "wb"); fwrite(og.data(), 1, og.size(), f); fclose(f);
        return 0;
    }
    if (cmd == "comp-check" && argc == 3)
    {
        // the game's externalized_components (vehicles_preload): parse + rebuild must give it back
        // byte for byte, and merging it with itself must change nothing
        VppPack p;
        std::string err, c, g;
        if (!p.Open(std::string(argv[2]) + "\\packfiles\\pc\\cache\\vehicles_preload.vpp_pc", err)) { printf("open: %s\n", err.c_str()); return 1; }
        int ci = p.Find("externalized_components.cvcomp_pc"), gi = p.Find("externalized_components.gvcomp_pc");
        if (ci < 0 || gi < 0 || !p.Read(ci, c, err) || !p.Read(gi, g, err)) { printf("read failed %s\n", err.c_str()); return 1; }
        std::string c2, g2;
        if (!RoundTripComp(c, g, c2, g2, err)) { printf("round trip failed: %s\n", err.c_str()); return 1; }
        printf("round trip: cvcomp %s (%u / %u), gvcomp %s (%u / %u)\n", c2 == c ? "identical" : "DIFF", (unsigned)c2.size(), (unsigned)c.size(),
            g2 == g ? "identical" : "DIFF", (unsigned)g2.size(), (unsigned)g.size());
        std::vector<CompSource> mods = {{"self", &c, &g}};
        std::vector<std::string> rep;
        if (!MergeComp(c, g, mods, c2, g2, rep, err)) { printf("self merge failed: %s\n", err.c_str()); return 1; }
        for (auto& l : rep) printf("%s\n", l.c_str());
        printf("self merge: %s\n", c2 == c && g2 == g ? "identical" : "DIFF");
        return c2 == c && g2 == g ? 0 : 1;
    }
    if (cmd == "comp-merge" && argc >= 8 && argc % 2 == 0)
    {
        std::string bc, bg, err;
        if (!Slurp(argv[4], bc) || !Slurp(argv[5], bg)) { printf("can't read the base\n"); return 1; }
        std::vector<std::string> cs, gs; cs.reserve(argc); gs.reserve(argc);
        std::vector<CompSource> mods;
        for (int k = 6; k + 1 < argc; k += 2)
        {
            cs.emplace_back(); gs.emplace_back();
            if (!Slurp(argv[k], cs.back()) || !Slurp(argv[k + 1], gs.back())) { printf("can't read %s\n", argv[k]); return 1; }
            mods.push_back({argv[k], &cs.back(), &gs.back()});
        }
        std::string oc, og;
        std::vector<std::string> rep;
        if (!MergeComp(bc, bg, mods, oc, og, rep, err)) { printf("merge failed: %s\n", err.c_str()); return 1; }
        for (auto& l : rep) printf("%s\n", l.c_str());
        FILE* f = fopen(argv[2], "wb"); fwrite(oc.data(), 1, oc.size(), f); fclose(f);
        f = fopen(argv[3], "wb"); fwrite(og.data(), 1, og.size(), f); fclose(f);
        return 0;
    }
    if (cmd == "comp-list" && argc == 4)
    {
        std::string c, g, err;
        std::vector<std::string> lines;
        if (!Slurp(argv[2], c) || !Slurp(argv[3], g) || !ListComp(c, g, lines, err)) { printf("failed: %s\n", err.c_str()); return 1; }
        for (auto& l : lines) printf("%s\n", l.c_str());
        return 0;
    }
    if (cmd == "bnk-check" && argc == 3)
    {
        // Every distinct .bnk_pc in the game's packfiles (duplicates across
        // packs are byte-identical): parse/build must round-trip; merging it
        // with itself, with a partial copy (every other object, no STID) and
        // with a copy whose objects are reversed must give it back unchanged;
        // every switch container whose tables are found must rebuild exactly;
        // two mods adding children whose ids interleave: all there, ascending, the rest as in the game.
        WIN32_FIND_DATAA fd;
        std::string dir = std::string(argv[2]) + "\\packfiles\\pc\\cache\\";
        std::vector<VppPack> packs;
        HANDLE h = FindFirstFileA((dir + "*.vpp_pc").c_str(), &fd);
        do { VppPack p; std::string err; if (p.Open(dir + fd.cFileName, err)) packs.push_back(std::move(p)); } while (FindNextFileA(h, &fd));
        FindClose(h);
        std::set<std::string> seen;
        std::map<std::string, int> skipped;
        int files = 0, merged = 0, bad = 0, sw = 0, swFound = 0, swBad = 0, interleaved = 0;
        DWORD t0 = GetTickCount();
        for (auto& p : packs)
            for (int i = 0; i < (int)p.entries.size(); i++)
            {
                std::string n = p.entries[i].name;
                for (char& c : n) c = (char)tolower((unsigned char)c);
                if (n.size() < 7 || n.compare(n.size() - 7, 7, ".bnk_pc") != 0 || !seen.insert(n).second) continue;
                std::string data, err;
                p.Read(i, data, err);
                files++;
                BnkFile b;
                if (!ParseBnk(data, b, err))
                {
                    std::string why = data.compare(0, 4, "VWSB") == 0 ? "VWSB media bank" : err.substr(0, err.find(" ("));
                    skipped[why]++;
                    continue;
                }
                if (BuildBnk(b) != data) { printf("ROUND TRIP FAILED %s\n", n.c_str()); bad++; continue; }
                merged++;
                BnkFile part = b, rev = b;
                part.objects.clear();
                for (size_t k = 0; k < b.objects.size(); k += 2) part.objects.push_back(b.objects[k]);
                for (size_t k = 0; k < part.chunks.size(); k++)
                    if (part.chunks[k].first == "STID") { part.chunks.erase(part.chunks.begin() + k); if (part.hirc > (int)k) part.hirc--; break; }
                std::reverse(rev.objects.begin(), rev.objects.end());
                std::string partData = BuildBnk(part), revData = BuildBnk(rev);
                struct Case { const char* what; std::vector<BnkSource> mods; } cases[] = {
                    {"self", {{"self", &data}}},
                    {"partial", {{"partial", &partData}}},
                    {"reversed", {{"reversed", &revData}}},
                    {"self+partial+reversed", {{"self", &data}, {"partial", &partData}, {"reversed", &revData}}},
                };
                for (auto& c : cases)
                {
                    std::string out; std::vector<std::string> rep;
                    bool ok = MergeBnk(data, c.mods, out, rep, err) && out == data;
                    for (auto& r : rep) ok = ok && r.find(" 0 object(s) changed, 0 added") != std::string::npos;
                    if (!ok) { printf("%s MERGE FAILED %s (%s)\n", c.what, n.c_str(), err.c_str()); for (auto& r : rep) printf("%s\n", r.c_str()); bad++; }
                }
                BnkFile two[2] = {b, b};
                std::map<unsigned, BnkSwitch> want;
                for (size_t k = 0; k < b.objects.size(); k++)
                {
                    BnkSwitch s;
                    if (b.objects[k].type != 6 || !ParseSwitch(b.objects[k].body, FindSwitchTables(b.objects[k].body), s)) continue;
                    size_t at = 0;      // a gap for four ids; none = after the last child
                    while (at + 1 < s.kids.size() && s.kids[at + 1] - s.kids[at] < 5) at++;
                    if (s.kids.empty() || s.kids[at] > 0xFFFFFFF0) continue;
                    unsigned id = s.kids[at];
                    for (int m = 0; m < 2; m++)
                    {
                        BnkSwitch x = s;
                        x.kids.insert(x.kids.begin() + at + 1, {id + 1 + m, id + 3 + m});
                        two[m].objects[k].body = BuildSwitch(x);
                    }
                    s.kids.insert(s.kids.begin() + at + 1, {id + 1, id + 2, id + 3, id + 4});
                    want[b.objects[k].id] = s;
                }
                std::string one = BuildBnk(two[0]), other = BuildBnk(two[1]), both;
                std::vector<std::string> rep;
                BnkFile r;
                bool ok = MergeBnk(data, {{"A", &one}, {"B", &other}}, both, rep, err) && ParseBnk(both, r, err) && r.objects.size() == b.objects.size();
                for (size_t k = 0; ok && k < b.objects.size(); k++)
                {
                    auto w = want.find(b.objects[k].id);
                    ok = r.objects[k].body == (w != want.end() ? BuildSwitch(w->second) : b.objects[k].body);
                }
                if (!ok) { printf("INTERLEAVED CHILDREN FAILED %s\n", n.c_str()); bad++; }
                interleaved += (int)want.size();
                for (auto& o : b.objects)
                {
                    if (o.type != 6) continue;
                    sw++;
                    int g = FindSwitchTables(o.body);
                    if (g < 0) continue;
                    swFound++;
                    BnkSwitch s;
                    if (!ParseSwitch(o.body, g, s) || BuildSwitch(s) != o.body) { printf("SWITCH REBUILD FAILED %s object %u\n", n.c_str(), o.id); swBad++; }
                }
            }
        printf("%d banks, %u ms: %d mergeable (all checks), %d FAILED; switch containers %d, tables found %d, rebuild failures %d, with two mods' children %d\n",
               files, GetTickCount() - t0, merged, bad, sw, swFound, swBad, interleaved);
        for (auto& s : skipped) printf("  not merged (whole-file fallback): %d x %s\n", s.second, s.first.c_str());
        return bad || swBad ? 1 : 0;
    }
    if (cmd == "media-check" && argc == 3)
    {
        // Every bank with audio in the game's packfiles: the table must rebuild exactly, and merging a mod's copy with every
        // other sound, or two halves of it onto nothing, must give the same sounds (the partial one: the game's bytes).
        WIN32_FIND_DATAA fd;
        std::string dir = std::string(argv[2]) + "\\packfiles\\pc\\cache\\", err;
        int files = 0, bad = 0;
        size_t sounds = 0;
        HANDLE h = FindFirstFileA((dir + "*.vpp_pc").c_str(), &fd);
        do
        {
            VppPack p;
            if (!p.Open(dir + fd.cFileName, err)) continue;
            for (int i = 0; i < (int)p.entries.size(); i++)
            {
                std::string head;
                const std::string& n = p.entries[i].name;
                if (n.size() < 13 || _stricmp(n.c_str() + n.size() - 7, ".bnk_pc") != 0 || !p.ReadHead(i, MEDIA_HEAD, head, err)) continue;
                size_t len = MediaHeadSize(head);
                bool named = _stricmp(n.c_str() + n.size() - 13, "_media.bnk_pc") == 0;
                if (named != (len != 0)) { printf("NAME AND CONTENT DIFFER %s\n", n.c_str()); bad++; }
                if (!len) continue;
                files++;
                MediaSource game;
                game.label = "game";
                game.read = [&p, i](uint32_t o, size_t l, char* to, std::string& e) { return p.ReadPart(i, o, l, to, e); };
                if (!p.ReadHead(i, len, head, err) || !ParseMediaHead(head, p.entries[i].size, game.bank, err) || !game.bank.aligned
                    || BuildMediaHead(game.bank) != head) { printf("TABLE FAILED %s (%s)\n", n.c_str(), err.c_str()); bad++; continue; }
                sounds += game.bank.sounds.size();
                MediaSource even = game, odd = game;
                even.bank.sounds.clear(); odd.bank.sounds.clear();
                for (size_t k = 0; k < game.bank.sounds.size(); k++) (k % 2 ? odd : even).bank.sounds.push_back(game.bank.sounds[k]);
                for (int c = 0; c < 2; c++)
                {
                    const MediaSource* g = c ? nullptr : &game;
                    std::vector<MediaSource> mods = {even};
                    if (c) mods.push_back(odd);
                    MediaPlan plan;
                    std::vector<std::string> report;
                    std::string piece;
                    uint32_t at = 0;
                    bool ok = PlanMedia(g, mods, plan, report, err) && plan.bank.sounds.size() == game.bank.sounds.size() && plan.size == p.entries[i].size;
                    ok = ok && WriteMedia(plan, g, mods, [&](const char* d, size_t l) {
                        piece.resize(l);
                        bool same = c || (p.ReadPart(i, at, l, &piece[0], err) && memcmp(piece.data(), d, l) == 0);
                        at += (uint32_t)l;
                        return same;
                    }, err) && at == p.entries[i].size;
                    if (!ok) { printf("MERGE %d FAILED %s (%s)\n", c, n.c_str(), err.c_str()); bad++; }
                }
            }
        } while (FindNextFileA(h, &fd));
        FindClose(h);
        printf("%d media banks, %u sounds, %d FAILED\n", files, (unsigned)sounds, bad);
        return bad ? 1 : 0;
    }
    if (cmd == "bnk-merge" && argc >= 5)
    {
        std::string base, err, out;
        Slurp(argv[3], base);
        std::vector<std::string> data(argc - 4);
        std::vector<BnkSource> mods;
        for (int i = 4; i < argc; i++) Slurp(argv[i], data[i - 4]);
        for (int i = 4; i < argc; i++) mods.push_back({argv[i], &data[i - 4]});
        std::vector<std::string> report;
        if (!MergeBnk(base, mods, out, report, err)) { printf("merge failed: %s\n", err.c_str()); return 1; }
        for (auto& r : report) printf("%s\n", r.c_str());
        FILE* f = fopen(argv[2], "wb");
        fwrite(out.data(), 1, out.size(), f);
        fclose(f);
        return 0;
    }
    if (cmd == "strings-check" && argc == 3)
    {
        // selftest strings-check <game dir>: every game .le_strings parses and rebuilds
        // (byte-exact, or same content where the game's bucket order differs), known keys
        // resolve, and the text parser handles sections / escapes / bad lines.
        int n = 0, exact = 0, bad = 0;
        std::map<std::string, LeStrings> us;
        WIN32_FIND_DATAA fd;
        std::string dir = std::string(argv[2]) + "\\packfiles\\pc\\cache\\";
        HANDLE h = FindFirstFileA((dir + "*.vpp_pc").c_str(), &fd);
        while (h != INVALID_HANDLE_VALUE)
        {
            VppPack p; std::string err;
            if (p.Open(dir + fd.cFileName, err))
                for (int i = 0; i < (int)p.entries.size(); i++)
                {
                    std::string name = p.entries[i].name, data;
                    if (name.size() < 11 || _stricmp(name.c_str() + name.size() - 11, ".le_strings")) continue;
                    LeStrings t, t2;
                    n++;
                    if (!p.Read(i, data, err) || !ParseLeStrings(data, t, err)) { printf("PARSE FAIL %s: %s\n", name.c_str(), err.c_str()); bad++; continue; }
                    std::string b = BuildLeStrings(t);
                    if (b == data) exact++;
                    else if (!ParseLeStrings(b, t2, err) || t2.entries != t.entries) { printf("MISMATCH %s\n", name.c_str()); bad++; }
                    else printf("same content, bucket order differs: %s\n", name.c_str());
                    for (char& c : name) c = (char)tolower((unsigned char)c);
                    us[name] = t;
                }
            if (!FindNextFileA(h, &fd)) { FindClose(h); break; }
        }
        printf("%d .le_strings files, %d byte-exact, %d bad\n", n, exact, bad);
        auto look = [&](const char* table, const char* key) -> std::string {
            for (auto& e : us[table].entries) if (e.first == StringKeyHash(key)) return Utf16ToUtf8(e.second);
            return "(missing)"; };
        std::string a = look("static_us.le_strings", "DROP_FIVE0"), b = look("dlc3_us.le_strings", "unl_dlc3_cust02_vehicles");
        printf("DROP_FIVE0 -> %s\nunl_dlc3_cust02_vehicles -> %s\n", a.c_str(), b.c_str());
        bad += a != "GIVE PEACEMAKER" || b != "VEHICLE - THE SALEM";
        std::vector<StringDef> defs; std::vector<std::string> warn;
        ParseStringsText("\xEF\xBB\xBF# c\r\nA_KEY = one\\ntwo \\\\ x\r\n[de]\r\nA_KEY=Gr\xC3\xBC\xC3\x9F""e\r\n[bad section\r\nB = skipped\r\n[default]\r\nnot a line\r\nC_KEY = =eq=\r\n",
                         "t.txt", "", defs, warn);
        bool ok = defs.size() == 3 && defs[0].text == u"one\ntwo \\ x" && defs[1].lang == "de" && defs[1].text == std::u16string(u"Gr") + (char16_t)0xFC + (char16_t)0xDF + u"e"
                  && defs[2].key == "C_KEY" && defs[2].text == u"=eq=" && warn.size() == 2;
        std::vector<StringDef> de;
        ParseStringsText("A = 1\n[en]\nA = 2\n[default]\nB = 3\n", "t_de.txt", "de", de, warn);
        ok = ok && de.size() == 3 && de[0].lang == "de" && de[1].lang == "us" && de[2].lang == "de";
        printf("text parser: %zu defs, %zu warnings -> %s\n", defs.size(), warn.size(), ok ? "OK" : "WRONG");
        for (auto& w : warn) printf("%s\n", w.c_str());
        for (auto& d : defs) printf("    [%s] %s = '%s'\n", d.lang.c_str(), d.key.c_str(), Utf16ToUtf8(d.text).c_str());
        return bad || !ok ? 1 : 0;
    }
    if (cmd == "str2-check" && (argc == 3 || argc == 4))
    {
        // Every str2 in the game's packfiles (all copies): UnpackStr2, PackStr2,
        // UnpackStr2 again must give the same names / order / bytes; header and
        // directory must equal the game's except the compressed sizes; the asm
        // view (ParseStr2Info) must agree except total_read; merging a copy with
        // itself must be "same"; a one-file change must come through as is.
        WIN32_FIND_DATAA fd;
        std::string dir = std::string(argv[2]) + "\\packfiles\\pc\\cache\\";
        std::vector<VppPack> packs;
        HANDLE h = FindFirstFileA((dir + "*.vpp_pc").c_str(), &fd);
        do { VppPack p; std::string err; if (p.Open(dir + fd.cFileName, err)) packs.push_back(std::move(p)); } while (FindNextFileA(h, &fd));
        FindClose(h);
        int n = 0, bad = 0, dumped = 0, seen = 0, shard = 0, shards = 1;
        if (const char* sh = getenv("STR2_SHARD"))
            if (sscanf(sh, "%d/%d", &shard, &shards) != 2 || shards < 1 || shard < 0 || shard >= shards) { printf("bad STR2_SHARD\n"); return 2; }
        unsigned long long gameBytes = 0, ourBytes = 0;
        std::map<unsigned, int> flagsSeen;
        DWORD t0 = GetTickCount(), tPack = 0;
        auto u32 = [](const std::string& s, size_t o) { unsigned v = 0; if (o + 4 <= s.size()) memcpy(&v, s.data() + o, 4); return v; };
        for (auto& p : packs)
            for (int i = 0; i < (int)p.entries.size(); i++)
            {
                const std::string& name = p.entries[i].name;
                if (name.size() < 8 || _stricmp(name.c_str() + name.size() - 8, ".str2_pc") != 0) continue;
                if (seen++ % shards != shard) continue;
                std::string d, err;
                if (!p.Read(i, d, err)) { printf("READ FAILED %s (%s)\n", name.c_str(), err.c_str()); bad++; continue; }
                n++;
                Str2Pack a, b;
                if (!UnpackStr2(d, a, err)) { printf("UNPACK FAILED %s: %s\n", name.c_str(), err.c_str()); bad++; continue; }
                flagsSeen[a.flags]++;
                DWORD tp = GetTickCount();
                std::string r = PackStr2(a);
                tPack += GetTickCount() - tp;
                bool ok = UnpackStr2(r, b, err) && a.files.size() == b.files.size() && a.flags == b.flags;
                for (size_t k = 0; ok && k < a.files.size(); k++) ok = a.files[k].name == b.files[k].name && a.files[k].data == b.files[k].data;
                if (ok && (a.flags & 3) == 3 && !a.files.empty()) // the game's empty str2s have odd size fields; the loader never repacks them
                {
                    for (size_t o : {0x14Cu, 0x150u, 0x154u, 0x15Cu, 0x160u, 0x164u}) ok = ok && u32(d, o) == u32(r, o);
                    unsigned nf = u32(d, 0x154), nameOff = (0x800 + nf * 24 + 0x7FF) & ~0x7FFu;
                    for (unsigned k = 0; ok && k < nf; k++)
                        for (unsigned w : {0u, 4u, 8u, 12u, 20u}) ok = ok && u32(d, 0x800 + k * 24 + w) == u32(r, 0x800 + k * 24 + w);
                    ok = ok && d.compare(nameOff, u32(d, 0x160), r, nameOff, u32(d, 0x160)) == 0;
                    Str2Info ia, ib;
                    ok = ok && ParseStr2Info(d, ia, err) && ParseStr2Info(r, ib, err) && ia.base == ib.base && ia.sizes == ib.sizes &&
                         ib.readSize == u32(r, 0x168) && u32(r, 0x158) == r.size();
                }
                if (!ok) { printf("REPACK MISMATCH %s in %s (flags %X)\n", name.c_str(), strrchr(p.path.c_str(), '\\') + 1, a.flags); bad++; continue; }
                gameBytes += d.size(); ourBytes += r.size();
                std::string out; bool same = false; std::vector<std::string> rep;
                if (!MergeStr2(&d, {{"self", &d}}, name, out, same, rep, err) || !same || out != d)
                { printf("SELF MERGE FAILED %s (%s)\n", name.c_str(), err.c_str()); bad++; }
                if (!a.files.empty())
                {
                    Str2Pack c = a;
                    c.files.back().data += "-- changed\n";
                    std::string cd = PackStr2(c);
                    rep.clear();
                    if (!MergeStr2(&d, {{"one", &cd}}, name, out, same, rep, err) || !same || out != cd)
                    { printf("ONE-CHANGE MERGE FAILED %s (%s)\n", name.c_str(), err.c_str()); bad++; }
                }
                if (argc == 4 && (dumped < 40 || (r.size() > 1000000 && dumped < 60)))
                {
                    std::string base = std::string(argv[3]) + "\\" + std::to_string(dumped++) + "_" + name;
                    FILE* f = fopen((base + ".orig").c_str(), "wb"); fwrite(d.data(), 1, d.size(), f); fclose(f);
                    f = fopen((base + ".repack").c_str(), "wb"); fwrite(r.data(), 1, r.size(), f); fclose(f);
                }
            }
        printf("%d str2 copies, %u ms (packing %u ms): failures %d; size game %llu, repacked %llu (%.1f%%); flags:", n,
               GetTickCount() - t0, tPack, bad, gameBytes, ourBytes, gameBytes ? 100.0 * ourBytes / gameBytes : 0.0);
        for (auto& f : flagsSeen) printf(" %X x%d", f.first, f.second);
        printf("\n");
        return bad ? 1 : 0;
    }
    if (cmd == "str2-merge" && argc >= 5)
    {
        std::string base, err;
        bool haveBase = std::string(argv[3]) != "-";
        if (haveBase) Slurp(argv[3], base);
        std::vector<std::string> data(argc - 4);
        std::vector<Str2Source> mods;
        for (int i = 4; i < argc; i++) Slurp(argv[i], data[i - 4]);
        for (int i = 4; i < argc; i++) mods.push_back({argv[i], &data[i - 4]});
        std::string out; bool same = false; std::vector<std::string> report;
        if (!MergeStr2(haveBase ? &base : nullptr, mods, argv[2], out, same, report, err)) { printf("merge failed: %s\n", err.c_str()); return 1; }
        for (auto& r : report) printf("%s\n", r.c_str());
        if (same) printf("    (same as %s)\n", argv[4]);
        FILE* f = fopen(argv[2], "wb");
        fwrite(out.data(), 1, out.size(), f);
        fclose(f);
        return 0;
    }
    if (cmd == "text-merge" && argc >= 5)
    {
        std::string base;
        Slurp(argv[3], base);
        std::vector<std::string> data(argc - 4);
        std::vector<TextSource> mods;
        for (int i = 4; i < argc; i++) Slurp(argv[i], data[i - 4]);
        for (int i = 4; i < argc; i++) mods.push_back({argv[i], &data[i - 4]});
        std::vector<std::string> report;
        std::string out = MergeText(base, mods, argv[2], report);
        for (auto& r : report) printf("%s\n", r.c_str());
        FILE* f = fopen(argv[2], "wb");
        fwrite(out.data(), 1, out.size(), f);
        fclose(f);
        return 0;
    }
    if ((cmd == "loader-dry-run" || cmd == "loader-alone") && argc == 6)
    {
        // selftest loader-dry-run <PackfileLoader.dll> <game dir> <out dir> <log>
        const char* entry = cmd == "loader-alone" ? "OfflineFallbackTest" : "OfflineMergeTest";
        HMODULE m = LoadLibraryA(argv[2]);
        auto fn = m ? (void(__cdecl*)(const char*, const char*, const char*))GetProcAddress(m, entry) : nullptr;
        if (!fn) { printf("can't load %s from %s\n", entry, argv[2]); return 1; }
        CreateDirectoryA(argv[4], NULL);
        fn(argv[3], argv[4], argv[5]);
        return 0;
    }
    if (cmd == "boot-check" && argc >= 5)
    {
        // selftest boot-check <game dir> <run dir> <plugin.asi> [more.asi ...]: starts a suspended copy of the game exe in
        // <run dir>, loads the plugins from there in it (their DllMain does all the patching) and prints the packfile limits,
        // the interface pool size and whether the hooks are in. The game's own code never runs.
        const char* files[] = {"SaintsRowTheThird_DX11.exe", "binkw32.dll", "steam_api.dll"};
        std::string run = argv[3], exe = run + "\\" + files[0];
        for (const char* f : files)
            if (!CopyFileA((std::string(argv[2]) + "\\" + f).c_str(), (run + "\\" + f).c_str(), FALSE)) { printf("can't copy %s\n", f); return 1; }
        STARTUPINFOA si = {sizeof si};
        PROCESS_INFORMATION pi;
        if (!CreateProcessA(exe.c_str(), nullptr, nullptr, nullptr, FALSE, CREATE_SUSPENDED, nullptr, run.c_str(), &si, &pi))
        { printf("can't start the copy (%lu)\n", GetLastError()); return 1; }
        int bad = 0;
        void* remote = VirtualAllocEx(pi.hProcess, nullptr, MAX_PATH, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        for (int i = 4; i < argc && !bad; i++)
        {
            std::string path = run + "\\" + argv[i];
            WriteProcessMemory(pi.hProcess, remote, path.c_str(), path.size() + 1, nullptr);
            HANDLE t = CreateRemoteThread(pi.hProcess, nullptr, 0,
                (LPTHREAD_START_ROUTINE)GetProcAddress(GetModuleHandleA("kernel32.dll"), "LoadLibraryA"), remote, 0, nullptr);
            DWORD code = 0;
            if (!t || WaitForSingleObject(t, 90000) != WAIT_OBJECT_0 || !GetExitCodeThread(t, &code) || !code) { printf("%s not loaded\n", argv[i]); bad = 1; }
            if (t) CloseHandle(t);
        }
        auto read = [&](DWORD at, int n) { DWORD v = 0; ReadProcessMemory(pi.hProcess, (void*)(uintptr_t)at, &v, n, nullptr); return v; };
        printf("files=%u packs=%u pool=%u gpu=%u gpu2=%u mount_hook=%d soundboot_hook=%d peg_hook=%d disk_hook=%d\n", read(0x005D075E, 4), read(0x005D0766, 4),
               read(0x005D0776, 4), read(0x005D5B24, 4), read(0x005D5BC1, 4), read(0x005D0904, 1) == 0xE9, read(0x0049510E, 1) == 0xE9,
               read(0x005D0F4B, 4) != 0x005D6080 - 0x005D0F4F, read(0x00DE4CF0, 1) == 0xE9);
        TerminateProcess(pi.hProcess, 0);
        WaitForSingleObject(pi.hProcess, 5000);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        return bad;
    }
    if (cmd == "exe-check" && argc == 5)
    {
        // selftest exe-check <PackfileLoader.dll> <game exe> <log>: would the loader run on this exe?
        HMODULE m = LoadLibraryA(argv[2]);
        auto fn = m ? (int(__cdecl*)(const char*, const char*))GetProcAddress(m, "OfflineExeCheck") : nullptr;
        if (!fn) { printf("can't load OfflineExeCheck from %s\n", argv[2]); return 1; }
        int r = fn(argv[3], argv[4]);
        printf("%s: %s\n", argv[3], r == 1 ? "supported" : r == 0 ? "UNSUPPORTED" : "not a readable exe");
        return r == 1 ? 0 : 1;
    }
    printf("see header comment for usage\n");
    return 2;
}
