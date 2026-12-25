// media_limit_test.cpp -- PlanMedia at the ends of 128 MB and 2 GB, with sounds that exist only as numbers.
// Built by `build.bat selftest`; run build\media_limit_test.exe.
#include "media_merge.h"
#include <cstdio>

static int g_Bad;
static void Check(bool ok, const char* what) { printf("%s %s\n", ok ? "ok    " : "FAILED", what); g_Bad += !ok; }

// a mod's bank of sounds of these sizes; how many of them the merged bank keeps
static size_t Kept(const std::vector<uint32_t>& sizes, MediaPlan& plan)
{
    MediaSource m;
    m.label = "mod";
    for (size_t i = 0; i < sizes.size(); i++) m.bank.sounds.push_back({(uint32_t)i + 1, (uint32_t)((i + 1) * 0x800), i % 2 ? 0x4000u : 0u, sizes[i]});
    m.read = [](uint32_t, size_t, char*, std::string&) { return false; };
    std::vector<std::string> report;
    std::string err;
    m.bank.aligned = false;
    if (!PlanMedia(nullptr, {m}, plan, report, err)) return (size_t)-1;
    for (auto& s : plan.bank.sounds)
        if (s.offset % 0x800 || s.offset / 0x800 >= g_MediaSectors || (uint64_t)s.offset + s.lead + s.size > 0x80000000ull) return (size_t)-2;
    return plan.bank.sounds.size();
}

int main()
{
    MediaPlan p;
    const uint32_t MB = 1 << 20;
    // the table of 2 sounds takes the first 0x800; the first sound ends right where the second one must start
    Check(Kept({128 * MB - 0x800 - 0x800, 5}, p) == 2 && p.bank.sounds[1].offset == 128 * MB - 0x800, "128 MB: a sound at the last place");
    Check(Kept({128 * MB - 0x800, 5}, p) == 1, "128 MB: a sound one place too far");
    Check(Kept({200 * MB}, p) == 1, "128 MB: a sound that starts in time and reaches further");
    g_MediaSectors = MEDIA_SECTORS_MAX;
    Check(Kept({128 * MB - 0x800, 5}, p) == 2 && p.bank.sounds[1].offset == 128 * MB, "2 GB: a sound at 128 MB");
    Check(Kept({2048u * MB - 0x800 - 0x4800, 0x800}, p) == 2 && p.size == 2048u * MB, "2 GB: filled to the last byte");
    Check(Kept({2048u * MB - 0x800 - 0x4800, 0x801}, p) == 1, "2 GB: one byte too many");
    Check(Kept({1500u * MB, 700u * MB, 1000u * MB}, p) == 1, "2 GB: sums of more than 4 GB don't wrap");
    MediaBank b;
    std::string err;
    MediaBank one;
    one.sounds = {{1, 0x08000000, 0, 100}};
    Check(ParseMediaHead(BuildMediaHead(one), 0x08000800, b, err) && b.aligned, "2 GB: bank with a sound at 128 MB is fine as it is");
    g_MediaSectors = MEDIA_SECTORS_GAME;
    Check(ParseMediaHead(BuildMediaHead(one), 0x08000800, b, err) && !b.aligned, "128 MB: it is not");
    printf(g_Bad ? "FAILED\n" : "all ok\n");
    return g_Bad;
}
