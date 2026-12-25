// mod_files.cpp -- reads files of the mounted mod packfiles that the game doesn't pick up from packfiles by itself:
// .anim_pc animations for mod_anims.cpp, .sim_pc cloth physics for mod_sims.cpp.

#include "content.h"
#include "vpp.h"

static bool EndsWithI(const std::string& s, const char* suffix)
{
    size_t n = strlen(suffix);
    return s.size() >= n && _stricmp(s.c_str() + s.size() - n, suffix) == 0;
}

// every file with this extension, in mod priority order; loose mod folders and compressed packs included
void __cdecl ForEachModFile(const char* ext, ModFileFn each, void* ctx)
{
    std::vector<std::pair<std::string, std::string>> packs;
    ContentModPacks(packs);
    for (auto& pk : packs)
    {
        VppPack pack;
        std::string err;
        if (!pack.Open(pk.second, err)) continue;
        for (int e = 0; e < (int)pack.entries.size(); e++)
        {
            const std::string& n = pack.entries[e].name;
            if (!EndsWithI(n, ext)) continue;
            std::string source = pk.first + ":" + n, data;
            if (pack.Read(e, data, err)) each(ctx, n.c_str(), source.c_str(), data.data(), (DWORD)data.size());
            else Log("  %s: can't read it (%s) -- skipped", source.c_str(), err.c_str());
        }
    }
}
