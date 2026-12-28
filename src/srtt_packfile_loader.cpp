// srtt_packfile_loader.cpp
//
// Saints Row: The Third (SaintsRowTheThird_DX11.exe, no-ASLR retail build) --
// mounts standalone mod packfiles: every *.vpp_pc found in a mods folder
// (<game>\mods) is mounted alongside the base
// game's own packfiles, and files inside them override the game's own.
// When several mods ship the same .xtbl table, their entries are merged
// (see xtbl_merge.h) instead of one mod's copy hiding the others; .asm_pc
// files are merged by container, and containers of str2_pc packages a mod
// ships get their sizes recomputed (see asm_merge.h). Loaded by the
// Ultimate ASI Loader (dinput8.dll).
//
// How the vanilla game mounts packfiles: a static 35-entry table at
// 0x012F8C30 ({name, flags, extra}, count at 0x012F8DD4) walked by three
// boot phases (FUN_007085a0 / FUN_007086d0 / FUN_00708800, flag bits
// 1/2/4), each calling FUN_00708090(name,1,0,0,0), which builds
// "packfiles\pc\cache\<name>_pc" and mounts it via FUN_00ddf580 into a
// fixed-capacity "permanent" packfile list. The DLC packfiles land in the
// same list. That list's capacities come from a config struct
// FUN_005d0440 fills with plain immediates right before initializing the
// packfile system (FUN_00dae5f0 -> FUN_00ddf180):
//   0x8000   max registered files     (imm32 @ 0x005d075e) -- ~12.7k used
//   0x1B     max permanent packfiles  (imm32 @ 0x005d0766) -- all 27 used
//            (24 base + 3 DLC), so vanilla has NO room for even one more
//   0xB8000  "packfile_pool" bytes    (imm32 @ 0x005d0776) -- ~600KB used
//            (holds every mounted packfile's directory + name block)
// LimitAdjuster raises each by exactly what the mods need (the loader
// sends the numbers), so vanilla headroom is never eaten into. Without that
// ASI the loader raises the packfile count itself, and nothing else: the mods
// must fit into what the game leaves free of the other two and of the
// interface gpu pool, and packs that don't fit are left out (SelectMods).
//
// Mods are mounted by a mid-hook on the CALL to the earliest boot phase
// (FUN_007085a0 @ 0x005d0904). Mounting ourselves (instead of appending to
// the table) matters: the table loops abort the whole boot (FUN_00706620)
// if any single entry fails to mount, whereas a broken mod here is just
// logged and skipped.
//
// Which copy of a file wins -- the file-open path FUN_00ddf440 does two
// things in order:
//   1) Searches three "priority" packfile lists (objects at 0x05F45598 +
//      k*0x2C, k = 0..2, each {packfile** items; int capacity; int count;
//      packfile* inline[8]}), list by list, packfile by packfile; the first
//      packfile containing the name wins outright. Vanilla only uses list 1,
//      for patch_uncompressed / patch_compressed (table flag 0x80 ->
//      FUN_00ddfad0(pf, 1)). List 0 is never used.
//   2) Otherwise the global filename hash (FUN_00dded30), where the
//      LAST-registered copy wins (it walks the whole probe chain keeping
//      the last match). Vanilla relies on that ordering for the base game,
//      patches and DLC, and even the in-memory second copy of
//      misc_tables.vpp_pc (FUN_00708340) registers there.
// So mods are registered into priority list 0: searched before the patch
// packfiles' list 1, and before the hash entirely. Mods therefore beat the
// base game, the patches and the DLC, in mod priority order (first
// registered = searched first). List 0 is repointed at a larger array
// owned by this ASI first (its inline storage only holds 8); the lists'
// destructor at exit is a no-op (FUN_00778910 = RET), so nothing frees it.
//
// Loose files in the game's update\ folder are found by an earlier search
// path than any packfile (FUN_00dacf80 walks disk / packfile / memory
// sources in order), so they still override mods -- logged as a warning.
//
// Packfiles are keyed by basename only (FUN_00dac6f0 strips the directory),
// and FUN_00ddf580 silently treats an already-mounted basename as success
// without mounting anything -- so a mod named like a base packfile (e.g.
// items.vpp_pc) would make the REAL one get skipped later. Such names are
// rejected.
//
// soundboot.vpp_pc is different: FUN_00707e90 reads the whole file into RAM
// (0xB90000 buffer) at boot and FUN_00495040 indexes it (FUN_00495680 =
// stdcall lookup(name, create) -> entry {+0 data ptr, +4 size, +0x10 name}).
// Every sound bank in it (vehicles_cache.bnk_pc, ...) is then opened from
// that memory (FUN_00495350 / FUN_00495220) without asking the packfile
// system, so a mod could never replace one. A mid-hook at the end of the
// index build (0x0049510E) repoints the entry of every soundboot file a mod
// packfile also ships at a copy of the mod's file (first mod in priority
// order wins). The bank's SIZE still comes from the packfile system (audio
// init, FUN_0048c1b0), so the mod packfile and the RAM copy agree and the
// bank may change size.
//
// Sound banks (.bnk_pc): every v53 bank a mod ships is merged
// by HIRC object onto the game's copy (MergeModBank, rules in bnk_merge.h),
// so several mods can add to the same bank (each added car's engine entry
// in the 62 shared Veh_*.bnk_pc switch tables, sirens in vehicles_cache) and
// a mod may ship a partial bank. Merged banks go into the merged packfile,
// which the soundboot hook reads first.
//
// Banks with the audio itself (<bank>_media.bnk_pc): merged sound by sound
// when several mods ship one or a mod's copy lacks sounds of the game, else the
// mod's own file is used (MergeModMedia, rules in media_merge.h). Their tables
// in soundboot (.mbnk_pc) are made to fit.
//
// Texture pegs (.cpeg_pc + .gpeg_pc): every peg pair a mod ships that the game
// also has loose in a packfile is merged by texture onto the game's copy
// (MergeModPeg, rules in peg_merge.h), so several mods can add textures to one
// peg (e.g. HUD images in misc's interface-backend) and a
// mod may ship a partial peg.
//
// Vehicle components (externalized_components .cvcomp_pc + .gvcomp_pc, the
// model every car's wheel / rim components resolve to, and what mods
// add to it) are merged by record onto the game's copy (MergeModComp, rules
// in comp_merge.h), so several mods can add records to it.
//
// str2_pc packages (UI documents, meshes, effects) shipped by several mods
// are merged file by file against the game's copy (MergeModStr2, rules in
// str2_merge.h) and repacked; the asm size sync then reads the merged str2.
//
// Added content: .anim_pc animations and .sim_pc physics files in mod packs are never picked up by the game
// itself: mod_anims.cpp and mod_sims.cpp load them. Entries mods
// append to the base vehicles / weapons / items_inventory / effects tables would be overwritten by the
// DLC's fixed slots; only LimitAdjuster.asi prevents that.
//
// Localized strings: mods' string tables (.le_strings) and plain-text
// strings files (*.strings.txt in packfiles, loose mods\strings\*.txt) are
// merged text by text into the game's own .le_strings tables and written to
// the merged packfile (BuildMergedStrings; format and game facts in
// strings_merge.h).

#include <windows.h>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <map>
#include <string>
#include <vector>
#include "safetyhook.hpp"
#include "vpp.h"
#include "xtbl_merge.h"
#include "asm_merge.h"
#include "asm_xml.h"
#include "peg_merge.h"
#include "comp_merge.h"
#include "bnk_merge.h"
#include "media_merge.h"
#include "strings_merge.h"
#include "str2_merge.h"
#include "content.h"
#include "needs.h"
#include "crushers.h"
#include "added_names.h"
#include "report.h"
#include "merge_cache.h"
#include <algorithm>
#include <memory>
#include <set>
#include <unordered_set>

static const DWORD ADDR_PF_FIRST_PHASE_CALL = 0x005d0904; // CALL FUN_007085a0
static const DWORD ADDR_PF_TABLE            = 0x012f8c30; // {char* name; DWORD flags; DWORD extra}
static const DWORD ADDR_PF_TABLE_COUNT      = 0x012f8dd4;
static const DWORD ADDR_PF_CACHE_ALT_FLAG   = 0x0489ac6e; // nonzero -> prefix is "cache\" not "packfiles\pc\cache\"
static const DWORD ADDR_PF_MOUNTED_COUNT    = 0x05f45538;
static const DWORD ADDR_PRIORITY_LIST0      = 0x05f45598;
static const DWORD ADDR_SOUNDBOOT_INDEXED   = 0x0049510e; // end of FUN_00495040 (soundboot RAM index built)
typedef DWORD* (__stdcall* SoundbootLookupFn)(const char* name, char create);
static const SoundbootLookupFn SoundbootLookup = (SoundbootLookupFn)0x00495680;

struct PriorityList
{
    DWORD* items;
    int capacity;
    int count;
};

typedef char (__cdecl* MountPackfileFn)(const char* name, int, char, int, int);
static const MountPackfileFn MountPackfile = (MountPackfileFn)0x00708090;
typedef void (__cdecl* VoidFn)();
static const VoidFn PackfileBatchBegin = (VoidFn)0x005cffc0; // FUN_007085a0 brackets its mounts with these
static const VoidFn PackfileBatchEnd   = (VoidFn)0x005d0000;
typedef DWORD (__cdecl* FindPermanentFn)(const char* baseName);
static const FindPermanentFn FindPermanentPackfile = (FindPermanentFn)0x00ddea40;
typedef void (__cdecl* AddPriorityFn)(DWORD packfile, int list);
static const AddPriorityFn AddPriorityPackfile = (AddPriorityFn)0x00ddfad0;

#define LOADER_VERSION "1.0.2"
static const DWORD VPP_MAGIC = 0x51890ACE;
// The game's packfile list is allocated at boot (0x17C + 8 bytes each, FUN_00ddf180) and only as long as the
// mods found need. A mounted packfile keeps no file open, so this is just the size of the arrays below.
static const DWORD MAX_MOD_PACKFILES = 512;
// named to sit beside mods\ and like the game's own patch_compressed.vpp_pc / patch_uncompressed.vpp_pc
static const char* const MERGED_DIR = "mods_cache";
static const char* const MERGED_NAME = "patch_mods.vpp_pc";

struct ModPackfile
{
    char  baseName[64];       // "foo.vpp_pc"
    char  dir[MAX_PATH];      // folder relative to the game dir
    char  path[MAX_PATH];     // the packfile on disk
    bool  fromFolder;         // built from the loose folder mods\foo\ (BuildFolderPack)
    bool  merged;             // the loader's own merged packfile
    char  gameName[MAX_PATH]; // what FUN_00708090 gets: path relative to the cache dir, minus "_pc"
    DWORD numFiles;
    DWORD dirBytes;
    bool  mounted;
    bool  prioritized;
};

// Index 0 may be the generated merged-tables packfile (highest priority),
// followed by the mods folder's packfiles in load order.
static ModPackfile g_ModPackfiles[MAX_MOD_PACKFILES + 1];
static DWORD g_ModPackfileCount = 0;
static const char* const MOD_FOLDER = "mods";   // in the game folder
static char  g_GameDir[MAX_PATH];   // with trailing backslash
static char  g_PluginDir[MAX_PATH]; // where this .asi is, same form
static char  g_LogPath[MAX_PATH];
static bool  g_Offline = false;     // OfflineMergeTest: no game memory, output elsewhere
static bool  g_HaveAdjuster = false; // LimitAdjuster.asi with all exports is loaded: it makes the room
// Bytes merged / replaced pegs add to the "interface gpu" pool's pegs (see InterfaceGpuPegGrowth)
static DWORD g_InterfaceGpuGrowth = 0;
// Mod interface pegs (2026-10-18): a peg pair a mod ships that the game doesn't have and whose name
// starts with "ui_bms_" is loaded into the interface gpu pool right after ui_bms_dlc_al.peg, the way
// the game loads that DLC's sheet peg: FUN_005d0db0 calls FUN_005d6080(name, &pool 0x0489E7BC) for
// interface-backend.peg and ui_bms_dlc_al.peg (CALL at 0x005D0F4A). So a mod's bitmap sheets
// (ui_bms_<x>.xtbl + a bitmap_sheets.xtbl row) carry their textures in their own peg without
// touching interface-backend. Their gpeg bytes count toward the pool raise.
static std::vector<std::string> g_ModInterfacePegs;           // "ui_bms_<x>.peg"
static const DWORD ADDR_DLC_AL_PEG_CALL = 0x005d0f4a;         // CALL FUN_005d6080 (ui_bms_dlc_al.peg)
static const DWORD ADDR_LOAD_INTERFACE_PEG = 0x005d6080;
static std::string g_MergedOutDir;  // offline tests: absolute; default <game>\mods_cache
static safetyhook::MidHook g_ModPackfileHook;
static safetyhook::MidHook g_SoundbootHook;
static safetyhook::InlineHook g_DiskFileHook;                 // see InstallLooseHook
static DWORD g_PriorityItems[MAX_MOD_PACKFILES + 1 + 8];

static bool  g_ReadTrouble = false;  // a file couldn't be read that may be readable the next time: this merge isn't kept

struct FreeRoom { DWORD files, pool, interfaceGpu; };
// the game's own limits, all of them; only asked without LimitAdjuster
static const DWORD PF_MAX_FILES_IMM = 0x005d075e;   // mov dword ptr [esp+14h], 0x8000
static const DWORD PF_MAX_PACKS_IMM = 0x005d0766;   // mov dword ptr [esp+18h], 0x1B
static const DWORD PF_POOL_IMM      = 0x005d0776;   // mov dword ptr [esp+1Ch], 0xB8000
static const DWORD INTERFACE_GPU_PUSH = 0x005d5b23; // push 0xC20000
static const DWORD INTERFACE_GPU_VANILLA = 0xC20000, INTERFACE_GPU_SPARE = 0x50000;
static FreeRoom g_MaxRoom = {0x8000, 0xB8000, INTERFACE_GPU_VANILLA};

// false = the code that sets the limits isn't the expected one (nothing may be mounted then)
static bool ReadGameLimits(FILE* log)
{
    if (g_Offline) return true;
    static const struct { DWORD at; BYTE mov[4]; } sites[] = {
        {PF_MAX_FILES_IMM - 4, {0xC7, 0x44, 0x24, 0x14}},
        {PF_MAX_PACKS_IMM - 4, {0xC7, 0x44, 0x24, 0x18}},
        {PF_POOL_IMM - 4,      {0xC7, 0x44, 0x24, 0x1C}}};
    for (auto& s : sites)
        if (!Matches(s.at, s.mov, 4))
        {
            if (log) fprintf(log, "  unexpected code at 0x%08X (packfile limits)\n  No mods are loaded.\n", s.at);
            return false;
        }
    // read, never written: another mod may have raised them
    g_MaxRoom.files = Read32(PF_MAX_FILES_IMM);
    g_MaxRoom.pool = Read32(PF_POOL_IMM);
    if (*(BYTE*)INTERFACE_GPU_PUSH == 0x68) g_MaxRoom.interfaceGpu = Read32(INTERFACE_GPU_PUSH + 1);
    return true;
}

static void WriteBytes(void* addr, const void* bytes, size_t len)
{
    DWORD oldProtect;
    VirtualProtect(addr, len, PAGE_EXECUTE_READWRITE, &oldProtect);
    memcpy(addr, bytes, len);
    DWORD tmp;
    VirtualProtect(addr, len, oldProtect, &tmp);
    FlushInstructionCache(GetCurrentProcess(), addr, len);
}

static std::string Lower(std::string s)
{
    for (char& c : s) c = (char)tolower((unsigned char)c);
    return s;
}

static bool EndsWithI(const std::string& s, const char* suffix)
{
    size_t n = strlen(suffix);
    return s.size() >= n && _stricmp(s.c_str() + s.size() - n, suffix) == 0;
}

// Returns an empty string if the packfile is usable, otherwise why not.
static const char* ValidateModPackfile(const char* fullPath, const char* baseName, ModPackfile& out)
{
    // FUN_00ddf580/FUN_00ddeea0 keep the basename in 0x40/0x3F-byte buffers.
    if (strlen(baseName) > 60)
        return "file name longer than 60 characters";
    if (_stricmp(baseName, MERGED_NAME) == 0)
        return "name is reserved for the loader's generated packfile";

    // A basename already present in the game's cache folder (base game or
    // DLC packfile) would collide with the real one -- see header comment.
    char cachePath[MAX_PATH];
    _snprintf(cachePath, sizeof(cachePath), "%spackfiles\\pc\\cache\\%s", g_GameDir, baseName);
    cachePath[MAX_PATH - 1] = '\0';
    if (GetFileAttributesA(cachePath) != INVALID_FILE_ATTRIBUTES)
        return "same name as a base game / DLC packfile, rename it";

    char nameNoSuffix[64];
    strcpy(nameNoSuffix, baseName);
    nameNoSuffix[strlen(nameNoSuffix) - 3] = '\0'; // strip "_pc"
    const char** table = (const char**)ADDR_PF_TABLE;
    int tableCount = g_Offline ? 0 : *(int*)ADDR_PF_TABLE_COUNT;
    for (int i = 0; i < tableCount; i++)
        if (_stricmp(table[i * 3], nameNoSuffix) == 0)
            return "same name as a base game packfile, rename it";
    for (DWORD i = 0; i < g_ModPackfileCount; i++)
        if (_stricmp(g_ModPackfiles[i].baseName, baseName) == 0)
            return "duplicate name";

    FILE* f = fopen(fullPath, "rb");
    if (!f)
        return "could not open";
    BYTE header[0x170];
    size_t got = fread(header, 1, sizeof(header), f);
    _fseeki64(f, 0, SEEK_END);      // packfiles go up to 4 GB
    long long fileSize = _ftelli64(f);
    fclose(f);
    if (got != sizeof(header))
        return "too small to be a packfile";

    DWORD magic, version, numFiles, packSize, dirSize, namesSize;
    memcpy(&magic, header + 0x0, 4);
    memcpy(&version, header + 0x4, 4);
    memcpy(&numFiles, header + 0x154, 4);
    memcpy(&packSize, header + 0x158, 4);
    memcpy(&dirSize, header + 0x15c, 4);
    memcpy(&namesSize, header + 0x160, 4);
    if (magic != VPP_MAGIC)
        return "not a VPP packfile (bad magic)";
    if (version != 6)
        return "wrong VPP version (SR3 uses version 6)";
    if (numFiles == 0 || numFiles > 0x10000 || dirSize != numFiles * 0x18 || namesSize > 0x1000000)
        return "corrupt header (file count / directory size)";
    if (fileSize != packSize)
        return "header size doesn't match file size (truncated or corrupt)";

    strcpy(out.baseName, baseName);
    strcpy(out.dir, MOD_FOLDER);
    strncpy(out.path, fullPath, MAX_PATH - 1);
    out.path[MAX_PATH - 1] = '\0';
    out.fromFolder = false;
    out.numFiles = numFiles;
    out.dirBytes = dirSize + namesSize;
    out.mounted = false;
    out.prioritized = false;
    return "";
}

// ---- cache folders ---------------------------------------------------------
// <game>\mods_cache holds the packs of loose mod folders, the merged packfile and
// patch_mods.cache (merge_cache.h). While a copy of the game runs from it, nothing in it is changed: a second
// copy (co-op on one PC) uses the same files when nothing is new, and else mods_cache_2 (_3, _4),
// which a later start clears away.
static const int CACHE_FOLDERS = 4;
static int g_CacheFolder = 0;               // the one in use, 0 = without a number

static std::string CacheDirName(int n) { return n ? std::string(MERGED_DIR) + "_" + std::to_string(n + 1) : std::string(MERGED_DIR); }

static std::string CacheDir(int n = g_CacheFolder)
{
    if (g_MergedOutDir.empty()) return g_GameDir + CacheDirName(n);
    return n ? g_MergedOutDir + "_" + std::to_string(n + 1) : g_MergedOutDir;
}

struct CacheFolderBusy {};                  // thrown when a file in it can't be replaced: something has it open

// where a mod packfile is: the mods folder, or the cache folder in use
static void Place(ModPackfile& mp)
{
    bool cached = mp.fromFolder || mp.merged;
    strcpy(mp.dir, cached ? CacheDirName(g_CacheFolder).c_str() : MOD_FOLDER);
    _snprintf(mp.path, MAX_PATH - 1, "%s\\%s", cached ? CacheDir().c_str() : (std::string(g_GameDir) + MOD_FOLDER).c_str(), mp.baseName);
    mp.path[MAX_PATH - 1] = '\0';
}

// ---- what is installed ------------------------------------------------------
// Everything the merge depends on, found without opening a mod: names, sizes and times of the mod packfiles, of the
// files in loose mod folders and mods\strings, and of the game's own packfiles; which game files lie loose in the game
// folder and in update\ (g_LooseGame); the adjuster, or without it the game's limits.
struct LooseFile { std::string path, shown; FileId id; };   // shown: relative to the game folder

// Game files right in the game folder or in update\, the way mods were installed before this loader. The game looks on
// disk before it looks in any packfile, so they override every mod. lower name -> path relative to the game folder.
// The merged copy of a loose .asm_pc, or of a loose .str2_pc that a mod has too, has the loose one in it and is used
// instead (MergeModAsm, MergeModStr2, InstallLooseHook); everything else stays as it is and only gets a warning.
static std::map<std::string, std::string> g_LooseGame;

// Entries for foo.asm_pc as text: foo.asm.xml in a mod (asm_xml.h), or foo.xml in mods\asm\. That folder is packed like
// a loose mod folder, but only the .xml files right in it count, and it comes before all mods, like mods\strings.
static const char* const ASM_XML = ".asm.xml";
static const char* const ASM_FOLDER = "asm";
static bool InAsmFolder(const LooseFile& f)
{
    std::string dir = std::string(MOD_FOLDER) + "\\" + ASM_FOLDER + "\\";
    return _strnicmp(f.shown.c_str(), dir.c_str(), dir.size()) == 0 && f.shown.find('\\', dir.size()) == std::string::npos;
}

// the name a file of a loose mod folder gets in its pack
static std::string PackedName(const LooseFile& f)
{
    std::string name = f.shown.substr(f.shown.rfind('\\') + 1);
    if (InAsmFolder(f) && EndsWithI(name, ".xml") && !EndsWithI(name, ASM_XML)) name.insert(name.size() - 4, ".asm");
    return name;
}

struct Candidate
{
    std::string base, folder;       // "foo.vpp_pc"; "foo" when it is a loose folder
    std::vector<LooseFile> files;   // of the folder, in pack order
};

struct Setup
{
    std::vector<Candidate> found;   // in load order
    std::vector<std::string> order; // the lines of mods\load_order.txt
    bool orderUnread = false;       // the file is there but can't be read
    std::vector<LooseFile> strings; // mods\strings\*.txt
    std::map<std::string, FileId> packIds; // InPack::key -> the file as it was before anything was read
    std::vector<std::string> inputs;
    Hash game;                      // of the game's packfiles
};
static Setup g_Setup;

static std::string GamePackKey(const std::string& name) { return "game " + Lower(name); }
static std::string ModPackKey(const std::string& name) { return "mod " + Lower(name); }

static void ListFolderFiles(const std::string& dir, const std::string& shown, std::vector<LooseFile>& files)
{
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA((dir + "\\*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    std::vector<std::string> names, subdirs;
    do
    {
        if (fd.cFileName[0] == '.' || (fd.dwFileAttributes & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM))) continue;
        (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY ? subdirs : names).push_back(fd.cFileName);
    } while (FindNextFileA(h, &fd));
    FindClose(h);
    std::sort(names.begin(), names.end());
    std::sort(subdirs.begin(), subdirs.end());
    for (auto& n : names)
    {
        LooseFile f = {dir + "\\" + n, shown + "\\" + n};
        GetFileId(f.path, f.id);
        files.push_back(f);
    }
    for (auto& d : subdirs) ListFolderFiles(dir + "\\" + d, shown + "\\" + d, files);
}

// names matching pattern in a folder of the game, in the order Windows lists them; every: folders too
static std::vector<std::string> ListNames(const std::string& folder, const char* pattern, bool every = false)
{
    std::vector<std::string> names;
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA((g_GameDir + folder + pattern).c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return names;
    do
        if (strcmp(fd.cFileName, ".") != 0 && strcmp(fd.cFileName, "..") != 0 && (every || !(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)))
            names.push_back(fd.cFileName);
    while (FindNextFileA(h, &fd));
    FindClose(h);
    std::sort(names.begin(), names.end(), [](const std::string& a, const std::string& b) {
        size_t n = (std::min)(a.size(), b.size());
        for (size_t i = 0; i < n; i++)
            if (int c = toupper((unsigned char)a[i]) - toupper((unsigned char)b[i])) return c < 0;
        return a.size() < b.size();
    });
    return names;
}

// How far banks with audio can be filled: 128 MB, more when LimitAdjuster raised it (versions that can't answer 0).
static void AskMediaSectors()
{
    auto need = (DWORD (__cdecl*)(const char*, DWORD))AdjusterFn("SrttLimits_Need");
    DWORD n = need ? need("media bank sectors", 0) : 0;
    g_MediaSectors = (std::min<DWORD>)((std::max<DWORD>)(n, MEDIA_SECTORS_GAME), MEDIA_SECTORS_MAX);
}

// ---- load order -----------------------------------------------------------
// mods\load_order.txt is the player's own list: one mod per line (a packfile's
// name, .vpp_pc may be left out, or a folder's), the first one wins. "*" stands
// for every mod that isn't listed, those are alphabetical; without it they come
// after the listed ones. Text after a ";" is a comment.
static const char* const ORDER_FILE = "load_order.txt";

static std::string OrderKey(std::string name)
{
    while (!name.empty() && (name.back() == '\\' || name.back() == '/')) name.pop_back();
    if (name.size() > 7 && EndsWithI(name, ".vpp_pc")) name.resize(name.size() - 7);
    return Lower(name);
}

// file names are in the system's code page here, a text file is mostly UTF-8 or (Notepad's "Unicode") UTF-16
static std::string ToFileNameText(const std::string& text)
{
    std::wstring w;
    if (text.compare(0, 2, "\xFF\xFE") == 0)
        for (size_t i = 2; i + 1 < text.size(); i += 2) w += (wchar_t)((BYTE)text[i] | (BYTE)text[i + 1] << 8);
    else
    {
        size_t from = text.compare(0, 3, "\xEF\xBB\xBF") == 0 ? 3 : 0;
        int len = (int)(text.size() - from), n = len ? MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data() + from, len, NULL, 0) : 0;
        if (!n) return text.substr(from);
        w.resize(n);
        MultiByteToWideChar(CP_UTF8, 0, text.data() + from, len, &w[0], n);
    }
    int n = w.empty() ? 0 : WideCharToMultiByte(CP_ACP, 0, w.data(), (int)w.size(), NULL, 0, NULL, NULL);
    std::string out(n, '\0');
    if (n) WideCharToMultiByte(CP_ACP, 0, w.data(), (int)w.size(), &out[0], n, NULL, NULL);
    return out;
}

static std::vector<std::string> ParseLoadOrder(const std::string& bytes)
{
    std::vector<std::string> names;
    std::string text = ToFileNameText(bytes);
    for (size_t at = 0; at < text.size();)
    {
        size_t end = (std::min)(text.find_first_of("\r\n", at), text.size());
        std::string line = text.substr(at, end - at);
        at = end + 1;
        for (size_t i = 0; i < line.size(); i++)        // a ";" inside a name is part of it
            if (line[i] == ';' && (i == 0 || line[i - 1] == ' ' || line[i - 1] == '\t')) line.resize(i);
        size_t a = line.find_first_not_of(" \t"), b = line.find_last_not_of(" \t");
        if (a != std::string::npos) names.push_back(line.substr(a, b - a + 1));
    }
    return names;
}

// mod (OrderKey) -> its line; "*" -> the line of all others
static std::map<std::string, size_t> OrderRanks(const std::vector<std::string>& order)
{
    std::map<std::string, size_t> ranks;
    for (size_t i = 0; i < order.size(); i++) ranks.emplace(OrderKey(order[i]), i);
    ranks.emplace("*", order.size());
    return ranks;
}

static void PrintLoadOrder(Report* log)
{
    const std::vector<std::string>& order = g_Setup.order;
    if (g_Setup.orderUnread)
    {
        Print(log, "  WARNING: can't read %s\\%s, the mods are in alphabetical order\n", MOD_FOLDER, ORDER_FILE);
        g_ReadTrouble = true;
    }
    if (order.empty()) return;
    Print(log, "  load order: from %s\\%s, the first mod wins\n", MOD_FOLDER, ORDER_FILE);
    std::set<std::string> there, named;
    for (auto& c : g_Setup.found)
        if (_stricmp(c.folder.c_str(), ASM_FOLDER) != 0) there.insert(OrderKey(c.base));
    for (auto& n : order)
    {
        std::string key = OrderKey(n);
        if (!named.insert(key).second)
            Print(log, "  WARNING: %s has %s twice, the first one counts\n", ORDER_FILE, n.c_str());
        else if (key != "*" && !there.count(key))
            Print(log, key == ASM_FOLDER || key == "strings" ? "  NOTE: %s: the folder %s always comes before all mods\n"
                                                              : "  WARNING: %s: there is no mod called %s\n", ORDER_FILE, n.c_str());
    }
}

static void ListSetup()
{
    g_Setup = Setup();
    Setup& s = g_Setup;
    s.inputs.push_back(std::string("LimitAdjuster.asi\t") + (g_HaveAdjuster ? "yes" : "no"));
    if (g_MediaSectors != MEDIA_SECTORS_GAME) s.inputs.push_back("MB a sound bank can have\t" + std::to_string(g_MediaSectors / 512));
    if (g_Offline) s.inputs.push_back("offline test\tyes");
    if (!g_HaveAdjuster)
    {
        char t[80];
        _snprintf(t, sizeof(t), "the game's limits\t%u|%u|%u", g_MaxRoom.files, g_MaxRoom.pool, g_MaxRoom.interfaceGpu);
        s.inputs.push_back(t);
    }

    // The packfiles and folders in mods\ in load order; when two mods contain the same file, the first wins:
    // as in load_order.txt, otherwise alphabetical by mod name (a folder foo counts as foo.vpp_pc).
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA((std::string(g_GameDir) + MOD_FOLDER + "\\*").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE)
    {
        do
        {
            std::string name = fd.cFileName;
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
            {
                if (name[0] == '.' || (fd.dwFileAttributes & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM)) ||
                    _stricmp(name.c_str(), "strings") == 0 || _stricmp(name.c_str(), "soundboot") == 0)
                    continue;
                s.found.push_back({name + ".vpp_pc", name});
            }
            else if (name.size() > 7 && _stricmp(name.c_str() + name.size() - 7, ".vpp_pc") == 0)
                s.found.push_back({name, ""});
        } while (FindNextFileA(h, &fd));
        FindClose(h);
    }
    const std::string orderPath = std::string(g_GameDir) + MOD_FOLDER + "\\" + ORDER_FILE;
    if (GetFileAttributesA(orderPath.c_str()) != INVALID_FILE_ATTRIBUTES)
    {
        FileId id;
        std::string text = ReadWholeFile(orderPath);
        s.orderUnread = text.empty() && (!GetFileId(orderPath, id) || id.size != 0);
        s.order = ParseLoadOrder(text);
        std::string line;       // the names, not the file's date: a new comment changes nothing
        for (auto& n : s.order) line += (line.empty() ? "" : "|") + n;
        if (s.orderUnread || !line.empty())
            s.inputs.push_back(std::string(MOD_FOLDER) + "\\" + ORDER_FILE + "\t" + (s.orderUnread ? "can't be read" : line));
    }
    const std::map<std::string, size_t> ranks = OrderRanks(s.order);
    auto rank = [&](const Candidate& c) {
        auto r = ranks.find(OrderKey(c.base));
        return r != ranks.end() ? r->second : ranks.at("*");
    };
    std::sort(s.found.begin(), s.found.end(), [&](const Candidate& a, const Candidate& b) {
        bool x = _stricmp(a.folder.c_str(), ASM_FOLDER) == 0, y = _stricmp(b.folder.c_str(), ASM_FOLDER) == 0;
        if (x != y) return x;
        size_t ra = rank(a), rb = rank(b);
        if (ra != rb) return ra < rb;
        int c = _stricmp(a.base.c_str(), b.base.c_str());
        return c != 0 ? c < 0 : !a.folder.empty() && b.folder.empty(); // folder first on a name clash
    });
    const std::string mods = std::string(MOD_FOLDER) + "\\";
    for (Candidate& c : s.found)
    {
        if (c.folder.empty())
        {
            FileId id;
            GetFileId(g_GameDir + mods + c.base, id);
            s.packIds.emplace(ModPackKey(c.base), id);
            s.inputs.push_back(mods + c.base + "\t" + FileIdText(id));
            continue;
        }
        ListFolderFiles(g_GameDir + mods + c.folder, mods + c.folder, c.files);
        if (_stricmp(c.folder.c_str(), ASM_FOLDER) == 0)
            c.files.erase(std::remove_if(c.files.begin(), c.files.end(), [](const LooseFile& f) { return !InAsmFolder(f) || !EndsWithI(f.shown, ".xml"); }), c.files.end());
        s.inputs.push_back(mods + c.folder + "\\\tfolder");
        for (auto& f : c.files) s.inputs.push_back(f.shown + "\t" + FileIdText(f.id));
    }
    std::vector<std::string> texts = ListNames(mods + "strings\\", "*.txt");
    std::sort(texts.begin(), texts.end(), [](const std::string& a, const std::string& b) { return _stricmp(a.c_str(), b.c_str()) < 0; });
    for (auto& n : texts)
    {
        LooseFile f = {g_GameDir + mods + "strings\\" + n, mods + "strings\\" + n};
        GetFileId(f.path, f.id);
        s.strings.push_back(f);
        s.inputs.push_back(f.shown + "\t" + FileIdText(f.id));
    }
    Hasher game;
    for (auto& n : ListNames("packfiles\\pc\\cache\\", "*.vpp_pc", true))
    {
        FileId id;
        GetFileId(std::string(g_GameDir) + "packfiles\\pc\\cache\\" + n, id);
        s.packIds[GamePackKey(n)] = id;
        s.inputs.push_back("packfiles\\pc\\cache\\" + n + "\t" + FileIdText(id));
        game.Add(s.inputs.back());
    }
    s.game = game.Done();
    g_LooseGame.clear();
    for (std::string dir : {"update\\", ""})
        for (const char* pattern : {"*_pc", "*.xtbl"})
            for (auto& n : ListNames(dir, pattern))
            {
                std::string id = "there";                       // what is in them matters for these two only
                if (EndsWithI(n, ".asm_pc") || EndsWithI(n, ".str2_pc"))
                {
                    FileId f;
                    GetFileId(g_GameDir + dir + n, f);
                    id = FileIdText(f);
                }
                s.inputs.push_back(dir + n + "\t" + id);
                g_LooseGame.emplace(Lower(n), dir + n);
            }
}

// ---- loose mod folders ----------------------------------------------------
// mods\foo\ (subfolders included) is a mod exactly like
// mods\foo.vpp_pc: its files are packed -- bare file names, folders
// walked files-first in byte order, as vpp_tool.py pack does -- into
// <cache>\foo.vpp_pc, which is then mounted and merged like any mod pack.
// The pack is rebuilt only when a file in the folder was added, removed,
// resized or modified, or the pack itself isn't the one that was written
// (signature in <cache>\foo.vpp_pc.sig). The mounted
// pack sits in the same cache folder as the merged packfile (a path depth
// the game is known to accept). For "asm" see PackedName. "strings" and "soundboot" are the loader's
// loose-file folders, not mods; hidden and dot-named entries are ignored.

// Packs mods\<folder>\ into <cache>\<folder>.vpp_pc unless the cached
// copy is up to date. Returns "" or why the folder can't be used.
static std::string BuildFolderPack(const Candidate& c, const std::string& packPath, Report* log)
{
    if (c.files.empty()) return "empty folder";
    std::string sig;
    for (auto& f : c.files) sig += f.shown + "\t" + FileIdText(f.id) + "\t" + PackedName(f) + "\n";
    FileId id;
    if (GetFileId(packPath, id) && ReadWholeFile(packPath + ".sig") == "pack\t" + FileIdText(id) + "\n" + sig)
    {
        PrintOnce(log, "  folder %s\\%s\\: unchanged, cached pack used (%u files)\n", MOD_FOLDER, c.folder.c_str(), (unsigned)c.files.size());
        return "";
    }
    std::vector<VppItem> items;
    for (const LooseFile& f : c.files)
    {
        FileId now;
        if (!GetFileId(f.path, now)) return "can't read " + f.path;
        items.push_back({PackedName(f), now.size, [&f](FILE* to, std::string& err) {
            FILE* from = fopen(f.path.c_str(), "rb");
            if (!from) { err = "can't read " + f.path; return false; }
            std::vector<char> buf(1 << 18);
            while (size_t n = fread(buf.data(), 1, buf.size(), from))
                if (fwrite(buf.data(), 1, n, to) != n) break;
            bool ok = !ferror(from) && !ferror(to);
            fclose(from);
            return ok;
        }});
    }
    CreateDirectoryA(CacheDir().c_str(), NULL);
    std::string err;
    if (!VppWrite(packPath + ".new", items, err)) return "can't write its pack (" + err + ")";
    DeleteFileA((packPath + ".sig").c_str());
    if (!ReplaceFileWith(packPath, packPath + ".new"))
    {
        DeleteFileA((packPath + ".new").c_str());
        throw CacheFolderBusy();
    }
    GetFileId(packPath, id);
    sig = "pack\t" + FileIdText(id) + "\n" + sig;
    if (FILE* f = fopen((packPath + ".sig").c_str(), "wb")) { fwrite(sig.data(), 1, sig.size(), f); fclose(f); }
    PrintOnce(log, "  folder %s\\%s\\: packed %u files\n", MOD_FOLDER, c.folder.c_str(), (unsigned)c.files.size());
    return "";
}

// g_Setup.found -> g_ModPackfiles
static void ScanModPackfiles(Report* log)
{
    const std::vector<Candidate>& found = g_Setup.found;
    g_ModPackfileCount = 0;
    if (found.empty()) Print(log, "  no mod packfiles found in %s\\\n", MOD_FOLDER);
    PrintLoadOrder(log);
    std::vector<std::string> folderPacks; // cache packs in use, for the cleanup below
    for (size_t i = 0; i < found.size(); i++)
    {
        const Candidate& c = found[i];
        if (i > 0 && _stricmp(found[i - 1].base.c_str(), c.base.c_str()) == 0)
        {
            Print(log, "  SKIPPED %s: the folder %s\\%s\\ is the same mod and is used instead\n",
                c.base.c_str(), MOD_FOLDER, found[i - 1].folder.c_str());
            continue;
        }
        if (g_ModPackfileCount >= MAX_MOD_PACKFILES)
        {
            Print(log, "  SKIPPED %s: more than %u mod packfiles\n", c.base.c_str(), MAX_MOD_PACKFILES);
            continue;
        }
        std::string fullPath = std::string(g_GameDir) + MOD_FOLDER + "\\" + c.base;
        if (!c.folder.empty())
        {
            if (c.base.size() > 60 || _stricmp(c.base.c_str(), MERGED_NAME) == 0)
            {
                Print(log, "  SKIPPED folder %s\\%s\\: %s\n", MOD_FOLDER, c.folder.c_str(),
                    c.base.size() > 60 ? "name longer than 53 characters" : "name is reserved for the loader");
                continue;
            }
            fullPath = CacheDir() + "\\" + c.base;
            std::string err = BuildFolderPack(c, fullPath, log);
            if (!err.empty())
            {
                Print(log, "  SKIPPED folder %s\\%s\\: %s\n", MOD_FOLDER, c.folder.c_str(), err.c_str());
                if (!c.files.empty()) g_ReadTrouble = true;
                continue;
            }
            folderPacks.push_back(c.base);
        }

        ModPackfile& mp = g_ModPackfiles[g_ModPackfileCount];
        const char* err = ValidateModPackfile(fullPath.c_str(), c.base.c_str(), mp);
        if (*err)
        {
            Print(log, "  SKIPPED %s%s: %s\n", c.folder.empty() ? "" : "folder ", c.folder.empty() ? c.base.c_str() : c.folder.c_str(), err);
            if (strcmp(err, "could not open") == 0) g_ReadTrouble = true;
            continue;
        }
        mp.merged = false;
        mp.fromFolder = !c.folder.empty();
        Place(mp);
        if (mp.fromFolder) GetFileId(mp.path, g_Setup.packIds[ModPackKey(c.base)]);
        g_ModPackfileCount++;
    }

    // Packs of folders that are gone (or renamed) would only waste space; *.new = a start that was interrupted.
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA((CacheDir() + "\\*").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE)
    {
        do
        {
            std::string n = fd.cFileName, stale = CacheDir() + "\\" + n;
            if (EndsWithI(n, ".new")) DeleteFileA(stale.c_str());
            if (!EndsWithI(n, ".vpp_pc") || _stricmp(n.c_str(), MERGED_NAME) == 0) continue;
            bool used = false;
            for (auto& p : folderPacks) used = used || _stricmp(p.c_str(), n.c_str()) == 0;
            if (used) continue;
            DeleteFileA(stale.c_str());
            DeleteFileA((stale + ".sig").c_str());
        } while (FindNextFileA(h, &fd));
        FindClose(h);
    }
}

// ---- reading, with a record of what was read -------------------------------
// A merge step (Memo) only asks for things through the functions below. Each notes in the step what was asked and a
// hash of the answer; at the next start the same questions are asked again (Answer), and only if an answer is
// different the step is done anew. Hashes of files in a packfile that hasn't changed are known from the last time,
// so asking doesn't read them.
static Records g_Records;               // from the last merge; kept up to date by this one
static Step* g_Step = nullptr;          // the step being done
static std::unordered_set<std::string> g_Asked; // by it
static std::map<std::string, int> g_Again; // results whose steps must be done again, because their bytes are needed

static void Note(char kind, const std::string& key, const Hash& answer)
{
    if (g_Step && g_Asked.insert(kind + key).second) g_Step->deps.push_back({kind, key, answer});
}

// a read that may work the next time: nothing that came of it is kept
static bool ReadFailed(const std::string& err)
{
    if (err.compare(0, 10, "could not ") == 0 && err.compare(0, 20, "could not decompress") != 0)
    {
        g_ReadTrouble = true;
        if (g_Step) g_Step->failedRead = true;
    }
    return false;
}

struct MergeInputs;
static MergeInputs* g_In = nullptr;     // the mods being merged

struct InPack : VppPack
{
    std::string key;                    // GamePackKey / ModPackKey
    FileId id;
    mutable std::vector<Hash> hashes;   // of the entries, as far as known

    bool OpenAs(const std::string& k, const std::string& p, std::string& err)
    {
        key = k;
        if (!VppPack::Open(p, err))
        {
            if (err == "could not open" || err == "truncated directory") g_ReadTrouble = true;
            return false;
        }
        hashes.assign(entries.size(), Hash());
        auto i = g_Setup.packIds.find(k);
        if (i != g_Setup.packIds.end()) id = i->second;
        auto r = g_Records.packs.find(k);
        if (r != g_Records.packs.end() && r->second.id == id && id.written)
            for (auto& e : r->second.entries)
                if (e.first < hashes.size()) hashes[e.first] = e.second;
        return true;
    }
    void Remember() const
    {
        PackHashes& r = g_Records.packs[key];
        r.id = id;
        r.entries.clear();
        for (unsigned i = 0; i < hashes.size(); i++) if (hashes[i]) r.entries[i] = hashes[i];
    }
    bool ReadQuiet(int index, std::string& out, std::string& err) const
    {
        if (!VppPack::Read(index, out, err)) return ReadFailed(err);
        if (!hashes[index]) hashes[index] = HashOf(out);
        return true;
    }
    Hash HashAt(int index) const
    {
        std::string data, err;
        if (hashes[index]) return hashes[index];
        if (flags & 1) { ReadQuiet(index, data, err); return hashes[index]; }
        Hasher h;                       // in pieces: banks with audio are up to 128 MB
        for (unsigned at = 0, size = entries[index].size; at < size;)
        {
            data.resize((std::min)(size - at, 1u << 20));
            if (!VppPack::ReadPart(index, at, data.size(), &data[0], err)) { ReadFailed(err); return Hash(); }
            h.Add(data.data(), data.size());
            at += (unsigned)data.size();
        }
        return hashes[index] = h.Done();
    }
    bool Read(int index, std::string& out, std::string& err) const; // of a mod: noted
    void NoteBytes(int index) const;    // of a mod: the step reads it by itself, in pieces
    // the table at the start of a media bank (media_merge.h), or what is there instead of it
    bool MediaHeadQuiet(int index, std::string& out, std::string& err) const
    {
        if (!VppPack::ReadHead(index, MEDIA_HEAD, out, err)) return ReadFailed(err);
        size_t len = MediaHeadSize(out);
        if (len > MEDIA_HEAD && out.size() == MEDIA_HEAD && !VppPack::ReadHead(index, len, out, err)) return ReadFailed(err);
        out.resize((std::min)(out.size(), (std::max)(len, MEDIA_HEAD)));
        return true;
    }
    Hash MediaHeadHash(int index) const
    {
        std::string head, err;
        if (flags & 1) return HashAt(index);    // compressed: the table can't be read alone, but the hash is remembered
        if (!MediaHeadQuiet(index, head, err)) return Hash();
        Hasher h;
        h.Add((uint32_t)entries[index].size);
        h.Add(head);
        return h.Done();
    }
};

typedef std::vector<std::pair<DWORD, int>> OwnerList;   // (mod, entry), priority order
typedef std::map<std::string, OwnerList> OwnerMap;      // lower name -> its copies

struct MergeInputs
{
    std::vector<InPack>* packs;
    OwnerMap owners;
    const OwnerList* Find(const std::string& lowerName) const
    {
        auto i = owners.find(lowerName);
        return i == owners.end() ? nullptr : &i->second;
    }
};

// The copy of `name` the game itself would use, from its own packfiles.
// Among base packfiles, vanilla precedence (confirmed live) is DLC over the
// patch packfiles over everything else; every other duplicate across base
// packfiles is byte-identical, so any copy of the same rank will do.
static std::vector<InPack>& GamePacks()
{
    static std::vector<InPack> packs;
    static bool opened = false;
    if (!opened)
    {
        opened = true;
        std::string dir = "packfiles\\pc\\cache\\";
        for (auto& n : ListNames(dir, "*.vpp_pc"))
        {
            InPack p;
            std::string err;
            if (p.OpenAs(GamePackKey(n), g_GameDir + dir + n, err)) // condensed packs (no tables/asm in them) fail here; fine
                packs.push_back(std::move(p));
        }
    }
    return packs;
}

// every file name in the game's own packfiles (needs.cpp: anim files)
const std::vector<std::string>& GameFileNames()
{
    // names only, straight from each header: condensed packs (the anim packs among them) fail VppPack::Open, but their
    // directory and names block are stored uncompressed
    static std::vector<std::string> out;
    if (!out.empty()) return out;
    for (auto& name : ListNames("packfiles\\pc\\cache\\", "*.vpp_pc"))
    {
        FILE* f = fopen((std::string(g_GameDir) + "packfiles\\pc\\cache\\" + name).c_str(), "rb");
        if (!f) { g_ReadTrouble = true; continue; }
        unsigned char hdr[0x800];
        if (fread(hdr, 1, sizeof hdr, f) == sizeof hdr && *(unsigned*)hdr == 0x51890ACE && *(unsigned*)(hdr + 4) == 6)
        {
            unsigned nf = *(unsigned*)(hdr + 0x154), dsz = *(unsigned*)(hdr + 0x15C), nsz = *(unsigned*)(hdr + 0x160);
            if (nf < 0x100000 && dsz == nf * 24 && nsz < 0x4000000)
            {
                unsigned namesOff = (0x800 + dsz + 0x7FF) & ~0x7FFu;
                std::string d(dsz, '\0'), n(nsz, '\0');
                if (fseek(f, 0x800, SEEK_SET) == 0 && fread(&d[0], 1, dsz, f) == dsz && fseek(f, namesOff, SEEK_SET) == 0
                    && fread(&n[0], 1, nsz, f) == nsz)
                    for (unsigned i = 0; i < nf; i++)
                    {
                        unsigned off = *(const unsigned*)(d.data() + i * 24);
                        if (off < nsz) out.push_back(std::string(n.c_str() + off));
                    }
            }
        }
        fclose(f);
    }
    return out;
}

DWORD GamePackDataSize(const char* name)
{
    FILE* f = fopen((std::string(g_GameDir) + "packfiles\\pc\\cache\\" + name).c_str(), "rb");
    if (!f) return 0;
    unsigned char hdr[0x200];
    bool ok = fread(hdr, 1, sizeof hdr, f) == sizeof hdr && *(unsigned*)hdr == 0x51890ACE && *(unsigned*)(hdr + 4) == 6;
    fclose(f);
    return ok ? *(unsigned*)(hdr + 0x164) : 0;
}

// lower name -> (game pack, first entry of that name in it), packs in GamePacks() order
static const std::map<std::string, std::vector<std::pair<int, int>>>& GameNameIndex()
{
    static std::map<std::string, std::vector<std::pair<int, int>>> index;
    static bool built = false;
    if (!built)
    {
        built = true;
        const std::vector<InPack>& packs = GamePacks();
        for (int p = 0; p < (int)packs.size(); p++)
            for (int i = 0; i < (int)packs[p].entries.size(); i++)
            {
                auto& v = index[Lower(packs[p].entries[i].name)];
                if (v.empty() || v.back().first != p) v.push_back({p, i});
            }
    }
    return index;
}

// The game searches patch_uncompressed, then patch_compressed (list 1) and only then the DLC and base packfiles. Mods that
// replace both patch packfiles can have different copies in them, and patch_compressed has a newer copy of
// dlc1_character_definitions.xtbl than dlc1.
static const InPack* FindGameCopy(const std::string& name, int& index)
{
    const std::vector<InPack>& packs = GamePacks();
    const InPack* best = nullptr;
    int bestRank = -1;
    auto at = GameNameIndex().find(Lower(name));
    if (at == GameNameIndex().end()) return nullptr;
    for (auto& loc : at->second)
    {
        const InPack& p = packs[loc.first];
        const char* base = strrchr(p.path.c_str(), '\\') + 1;
        int rank = _stricmp(base, "patch_uncompressed.vpp_pc") == 0 ? 3 : _strnicmp(base, "patch_", 6) == 0 ? 2 : _strnicmp(base, "dlc", 3) == 0 ? 1 : 0;
        if (rank > bestRank) { best = &p; index = loc.second; bestRank = rank; }
    }
    return best;
}

static std::string FileNameOf(const std::string& path) { return path.substr(path.rfind('\\') + 1); }

// ---- questions and answers ----

// G: the game's copy (which packfile, bytes)
static Hash AnswerGame(const std::string& name)
{
    int i = 0;
    const InPack* p = FindGameCopy(name, i);
    if (!p) return Hash();
    Hash bytes = p->HashAt(i);
    if (!bytes) return Hash();
    Hasher h;
    h.Add(FileNameOf(p->path));
    h.Add(bytes);
    return h.Done();
}

static bool ReadGameCopy(const std::string& name, std::string& out, std::string& from)
{
    int i = 0;
    std::string err;
    const InPack* p = FindGameCopy(name, i);
    bool ok = p && p->ReadQuiet(i, out, err);
    if (ok) from = FileNameOf(p->path);
    if (g_Step) Note('G', Lower(name), AnswerGame(name));
    return ok;
}

static bool GameRead(const std::string& name, std::string& out)
{
    std::string from;
    return ReadGameCopy(name, out, from);
}

// W: how the game spells a name ("" = it has no such file)
static std::string SpellingInGame(const std::string& lowerName)
{
    auto at = GameNameIndex().find(lowerName);
    return at == GameNameIndex().end() ? "" : GamePacks()[at->second[0].first].entries[at->second[0].second].name;
}
static std::string GameSpelling(const std::string& lowerName)
{
    std::string s = SpellingInGame(lowerName);
    if (g_Step) Note('W', lowerName, HashOf(s));
    return s;
}

// O: which mods have the file, in priority order (mod, spelling, size)
static Hash AnswerOwners(const std::string& lowerName)
{
    const OwnerList* list = g_In->Find(lowerName);
    if (!list) return Hash();
    Hasher h;
    for (auto& o : *list)
    {
        const VppEntry& e = (*g_In->packs)[o.first].entries[o.second];
        h.Add(std::string(g_ModPackfiles[o.first].baseName));
        h.Add(e.name);
        h.Add((uint32_t)e.size);
    }
    return h.Done();
}
static const OwnerList* Owners(const std::string& lowerName)
{
    if (g_Step) Note('O', lowerName, AnswerOwners(lowerName));
    return g_In->Find(lowerName);
}

// F: the bytes of one mod's copy; key: pack, name, how many files of that name come before it in the pack
// H: only the table of a media bank and the size of the file
static Hash AnswerFile(const std::string& key, bool mediaHead = false)
{
    size_t a = key.find('\n'), b = key.find('\n', a + 1);
    const OwnerList* list = g_In->Find(key.substr(a + 1, b - a - 1));
    int nth = atoi(key.c_str() + b + 1);
    if (list)
        for (auto& o : *list)
        {
            const InPack& p = (*g_In->packs)[o.first];
            if (p.key.size() == a && key.compare(0, a, p.key) == 0 && nth-- == 0)
                return mediaHead ? p.MediaHeadHash(o.second) : p.HashAt(o.second);
        }
    return Hash();
}
static std::string FileKey(const InPack& p, int index)
{
    std::string name = Lower(p.entries[index].name);
    int nth = 0;
    if (const OwnerList* list = g_In->Find(name))
        for (auto& o : *list)
            if (&(*g_In->packs)[o.first] == &p && o.second < index) nth++;
    return p.key + "\n" + name + "\n" + std::to_string(nth);
}
bool InPack::Read(int index, std::string& out, std::string& err) const
{
    bool ok = ReadQuiet(index, out, err);
    if (g_Step) Note('F', FileKey(*this, index), ok ? hashes[index] : Hash());
    return ok;
}
void InPack::NoteBytes(int index) const
{
    if (g_Step) Note('F', FileKey(*this, index), HashAt(index));
}

// I: the table of the game's copy of a media bank
static Hash AnswerGameMediaHead(const std::string& name)
{
    int i = 0;
    const InPack* p = FindGameCopy(name, i);
    if (!p) return Hash();
    Hasher h;
    h.Add(FileNameOf(p->path));
    h.Add(p->MediaHeadHash(i));
    return h.Done();
}

// N: does the game have a file of that name, condensed packfiles (soundboot) included
static bool InGame(const std::string& lowerName)
{
    static std::unordered_set<std::string> names;
    if (names.empty())
        for (auto& n : GameFileNames()) names.insert(Lower(n));
    return names.count(lowerName) != 0;
}

// what the merge has made so far
struct Results
{
    std::vector<std::pair<std::string, BlobPtr>> list;  // name as spelled; order of the merged packfile
    std::map<std::string, size_t> index;                // lower name -> list
    std::set<std::string> str2;                         // the .str2_pc among them, lower case

    BlobPtr Find(const std::string& lowerName) const
    {
        auto i = index.find(lowerName);
        return i == index.end() ? nullptr : list[i->second].second;
    }
    void Remove(const std::string& lowerName)
    {
        auto i = index.find(lowerName);
        if (i == index.end()) return;
        list.erase(list.begin() + i->second);
        str2.erase(lowerName);
        index.clear();
        for (size_t k = 0; k < list.size(); k++) index.emplace(Lower(list[k].first), k);
    }
    void Put(const std::string& name, const BlobPtr& b) // a name that is there already keeps its place and spelling
    {
        std::string l = Lower(name);
        auto i = index.emplace(l, list.size());
        if (i.second) list.push_back({name, b});
        else list[i.first->second].second = b;
        if (EndsWithI(l, ".str2_pc")) str2.insert(l);
    }
};
static Results g_Results;

// S: a result of the steps before
static bool ReadResult(const std::string& name, std::string& out)
{
    BlobPtr b = g_Results.Find(Lower(name));
    if (g_Step) Note('S', Lower(name), b ? b->hash : Hash());
    if (b) b->Load(out);
    return b != nullptr;
}

// V: the copy the game will load: merged, else the top mod's, else the game's
static Hash AnswerEffective(const std::string& lowerName)
{
    if (BlobPtr b = g_Results.Find(lowerName)) return b->hash;
    if (const OwnerList* list = g_In->Find(lowerName))
        if (Hash h = (*g_In->packs)[(*list)[0].first].HashAt((*list)[0].second)) return h;
    int i = 0;
    const InPack* p = FindGameCopy(lowerName, i);
    return p ? p->HashAt(i) : Hash();
}
static bool EffectiveRead(const std::string& name, std::string& out)
{
    std::string l = Lower(name), err;
    if (g_Step) Note('V', l, AnswerEffective(l));
    if (BlobPtr b = g_Results.Find(l)) { b->Load(out); return true; }
    if (const OwnerList* list = g_In->Find(l))
        if ((*g_In->packs)[(*list)[0].first].ReadQuiet((*list)[0].second, out, err)) return true;
    int i = 0;
    const InPack* p = FindGameCopy(l, i);
    return p && p->ReadQuiet(i, out, err);
}

// L: a loose strings file (path); Q: the loose copy of a game file (g_LooseGame)
static Hash AnswerLoose(const std::string& path) { return HashOf(ReadWholeFile(path)); }
static Hash AnswerLooseGame(const std::string& lowerName)
{
    auto f = g_LooseGame.find(lowerName);
    return f == g_LooseGame.end() ? Hash() : AnswerLoose(g_GameDir + f->second);
}

static Hash AnswerContainers(const std::string& names);  // X: see BuildMergedAsms
static Hash AnswerPackage(const std::string& lowerStr2); // P: see PackageInfo

static Hash Answer(char kind, const std::string& key)
{
    switch (kind)
    {
    case 'G': return AnswerGame(key);
    case 'W': return HashOf(SpellingInGame(key));
    case 'O': return AnswerOwners(key);
    case 'F': return AnswerFile(key);
    case 'H': return AnswerFile(key, true);
    case 'I': return AnswerGameMediaHead(key);
    case 'N': return HashOf(InGame(key) ? "yes" : "no");
    case 'S': { BlobPtr b = g_Results.Find(key); return b ? b->hash : Hash(); }
    case 'V': return AnswerEffective(key);
    case 'L': return AnswerLoose(key);
    case 'Q': return AnswerLooseGame(key);
    case 'X': return AnswerContainers(key);
    case 'P': return AnswerPackage(key);
    }
    return Hash();
}

static unsigned g_StepsDone, g_StepsKept;

static bool StillTrue(const Step& s)
{
    for (auto& o : s.outs)
        if (!o.second->Here() && g_Again.count(o.second->name)) return false;
    for (auto& d : s.deps)
        if (Answer(d.kind, d.key) != d.answer) return false;
    return true;
}

// One step of the merge: `id` names it, `param` is all it gets besides what it reads. Does it, or takes what it gave
// the last time.
template <class F> static const Step& Memo(const std::string& id, const Hash& param, F run)
{
    auto it = g_Records.steps.find(id);
    if (it != g_Records.steps.end() && it->second->param == param && StillTrue(*it->second))
    {
        it->second->used = true;
        g_StepsKept++;
        return *it->second;
    }
    auto s = std::make_shared<Step>();
    s->param = param;
    s->used = true;
    Report text;
    struct Scope { Scope(Step* s) { g_Step = s; g_Asked.clear(); } ~Scope() { g_Step = nullptr; } } scope(s.get());
    run(*s, &text);
    s->log = std::move(text.text);
    g_Records.steps[id] = s;
    g_StepsDone++;
    return *s;
}

static void Give(Step& s, const std::string& name, std::string&& bytes) { s.outs.push_back({name, Blob::Make(Lower(name), std::move(bytes))}); }

// what a step gave becomes part of the merge
static void Use(const Step& s, Report* log)
{
    for (auto& o : s.outs) g_Results.Put(o.first, o.second);
    if (log) log->Add(s.log);
    g_InterfaceGpuGrowth += s.interfaceBytes;
    g_ModInterfacePegs.insert(g_ModInterfacePegs.end(), s.interfacePegs.begin(), s.interfacePegs.end());
}

// A mod packfile may hold several files of one name (vpp_tool.py packs
// folders recursively, storing bare filenames, so items.xtbl from two
// subfolders becomes two entries). Each copy takes part in merging like a
// mod of its own, in entry order (earlier = higher priority), labelled
// "<pack> #n". Vanilla packfiles never repeat a name, so which copy the game
// itself would serve is unknown -- BuildMergedPackfile puts the result for
// every such name into the merged packfile, which is searched first.
static std::string SourceLabel(const OwnerList& list, size_t k)
{
    int nth = 0, total = 0;
    for (size_t j = 0; j < list.size(); j++)
        if (list[j].first == list[k].first) { total++; if (j <= k) nth++; }
    std::string label = g_ModPackfiles[list[k].first].baseName;
    return total > 1 ? label + " #" + std::to_string(nth) : label;
}

static std::string SourceLabels(const OwnerList& list)
{
    std::string names;
    for (size_t k = 0; k < list.size(); k++) names += (names.empty() ? "" : ", ") + SourceLabel(list, k);
    return names;
}

// A .bnk_pc sound bank mods ship (see bnk_merge.h): merged by HIRC object
// onto the game's copy -- even when only one mod has it, so a mod may ship a
// partial bank with just the objects it adds or changes. Banks the game
// doesn't have, or that aren't v53 BKHD banks, are used
// whole: the highest-priority copy wins. The result goes into the merged
// packfile only when it differs from that copy; SoundbootMidHook takes it
// from there for soundboot banks (vehicles_cache), so the packfile system and
// the RAM copy get the same bytes and size.
static void MergeModBank(const OwnerList& list, const std::string& name, Step& step, Report* log)
{
    std::vector<InPack>& packs = *g_In->packs;
    Owners(Lower(name));
    std::string modNames = SourceLabels(list);
    std::string topLabel = SourceLabel(list, 0);
    const char* top = topLabel.c_str();
    std::string gameCopy, gameFrom, err;
    if (!ReadGameCopy(name, gameCopy, gameFrom))
    {
        if (list.size() > 1)
            Print(log, "  %s is in %s and not in the game: using %s's copy\n", name.c_str(), modNames.c_str(), top);
        return;
    }
    std::vector<std::string> datas(list.size());
    std::vector<BnkSource> sources;
    for (size_t k = 0; k < list.size(); k++)
    {
        if (!packs[list[k].first].Read(list[k].second, datas[k], err))
        {
            Print(log, "  %s: can't read %s's copy (%s), using %s's copy\n", name.c_str(), SourceLabel(list, k).c_str(), err.c_str(), top);
            return;
        }
        sources.push_back({SourceLabel(list, k), &datas[k]});
    }
    std::string out;
    std::vector<std::string> report;
    if (!MergeBnk(gameCopy, sources, out, report, err))
    {
        // it replaces the game's copy whole -- only worth a line when several mods ship one
        if (list.size() > 1)
            Print(log, "  %s is in %s but can't be merged (%s), using %s's copy\n", name.c_str(), modNames.c_str(), err.c_str(), top);
        return;
    }
    if (out == datas[0])
    {
        Print(log, "  %s from %s: nothing to merge, %s's copy used as is\n", name.c_str(), modNames.c_str(), top);
        for (const std::string& line : report)
            if (line.find("CONFLICT") != std::string::npos) Print(log, "%s\n", line.c_str());
        return;
    }
    {
        Print(log, "  merged %s from %s (against the game's copy from %s, %u -> %u bytes):\n", name.c_str(), modNames.c_str(),
            gameFrom.c_str(), (unsigned)gameCopy.size(), (unsigned)out.size());
        for (const std::string& line : report) Print(log, "%s\n", line.c_str());
    }
    Give(step, name, std::move(out));
}

// A bank with the audio itself (<bank>_media.bnk_pc, see media_merge.h) and its table for soundboot (.mbnk_pc), which
// mods ship together or alone. The bank is merged sound by sound when several mods have it or a mod's copy lacks sounds
// of the game; else the mod's own file is used, so that banks of up to 128 MB don't end up in the cache folder for
// nothing. The .mbnk_pc is made from the bank the game will use, whenever the one it would find isn't the same.
static const char* const MEDIA_BANK = "_media.bnk_pc";
static const char* const MEDIA_TABLE = "_media.mbnk_pc";

static void MergeModMedia(const std::string& name, Step& step, Report* log) // name: of the .bnk_pc
{
    std::vector<InPack>& packs = *g_In->packs;
    const std::string lower = Lower(name), table = name.substr(0, name.size() - 6) + "mbnk_pc";
    const OwnerList* list = Owners(lower);
    const OwnerList* tables = Owners(Lower(table));
    std::string err;

    // compressed packfiles can't be read in pieces: that copy is unpacked in memory
    auto source = [&](const InPack& p, int i, const std::string& label, MediaSource& s) {
        std::string head;
        if (!p.MediaHeadQuiet(i, head, err) || !ParseMediaHead(head, p.entries[i].size, s.bank, err)) return false;
        s.label = label;
        auto whole = std::make_shared<std::string>();
        s.read = [&p, i, whole](uint32_t offset, size_t len, char* to, std::string& e) {
            if (!(p.flags & 1)) { bool ok = p.ReadPart(i, offset, len, to, e); return ok || ReadFailed(e); }
            if (whole->empty() && !p.ReadQuiet(i, *whole, e)) return false;
            memcpy(to, whole->data() + offset, len);    // inside the file: ParseMediaHead
            return true;
        };
        return true;
    };

    // the game's copy
    MediaSource game;
    int gi = 0;
    const InPack* gp = FindGameCopy(lower, gi);
    if (g_Step) Note('I', lower, AnswerGameMediaHead(lower));
    bool haveGame = gp && source(*gp, gi, FileNameOf(gp->path), game);
    std::string gameHead = haveGame ? BuildMediaHead(game.bank) : "";

    std::string head;                   // of the bank the game will use
    if (!list)
    {
        if (!haveGame) return;          // nothing the table could belong to
        head = gameHead;
    }
    else
    {
        std::vector<MediaSource> mods;
        std::vector<OwnerList::value_type> from;
        for (size_t k = 0; k < list->size(); k++)
        {
            const InPack& p = packs[(*list)[k].first];
            int i = (*list)[k].second;
            MediaSource s;
            Note('H', FileKey(p, i), p.MediaHeadHash(i));
            if (source(p, i, SourceLabel(*list, k), s)) { mods.push_back(std::move(s)); from.push_back((*list)[k]); }
            else Print(log, "  WARNING: %s from %s can't be used as a media bank: %s\n", name.c_str(), SourceLabel(*list, k).c_str(), err.c_str());
        }
        const std::string top = SourceLabel(*list, 0);
        if (mods.empty())
        {
            Print(log, "  %s taken whole from %s\n", name.c_str(), top.c_str());
            return;
        }
        bool twice = list->size() > 1 && (*list)[0].first == (*list)[1].first;  // in one packfile (SourceLabel)
        std::set<uint32_t> ids;
        for (auto& s : mods[0].bank.sounds) ids.insert(s.id);
        size_t lacks = 0;
        for (auto& s : game.bank.sounds) lacks += !ids.count(s.id);

        MediaPlan plan;
        std::vector<std::string> report;
        bool whole = list->size() == 1 && !lacks && mods[0].bank.aligned;
        if (!whole)
        {
            if (haveGame) Note('G', lower, AnswerGame(lower));
            for (auto& f : from) packs[f.first].NoteBytes(f.second);
            if (!PlanMedia(haveGame ? &game : nullptr, mods, plan, report, err))
            {
                Print(log, "  %s: can't be merged (%s), taken whole from %s\n", name.c_str(), err.c_str(), top.c_str());
                return;
            }
            whole = plan.sameAsTop && !twice && from[0] == (*list)[0];
        }
        if (whole)
        {
            head = BuildMediaHead(mods[0].bank);
            if (haveGame) Print(log, "  %s taken whole from %s: %u sound(s), %u of them new, none of the game's missing\n", name.c_str(), top.c_str(),
                                (unsigned)ids.size(), (unsigned)(ids.size() - game.bank.sounds.size()));
            else Print(log, "  %s taken whole from %s: %u sound(s), not in the game\n", name.c_str(), top.c_str(), (unsigned)ids.size());
            for (auto& l : report) Print(log, "%s\n", l.c_str());
        }
        else
        {
            BlobWriter out;
            BlobPtr b;
            if (WriteMedia(plan, haveGame ? &game : nullptr, mods, [&](const char* d, size_t n) { return out.Add(d, n); }, err)) b = out.Done(lower);
            if (!b)
            {
                g_ReadTrouble = step.failedRead = true;
                Print(log, "  %s: can't be merged (%s), taken whole from %s\n", name.c_str(), err.c_str(), top.c_str());
                return;
            }
            if (haveGame) Print(log, "  merged %s from %s (with the game's copy from %s, %u -> %u sounds, %u -> %u bytes):\n", name.c_str(),
                                SourceLabels(*list).c_str(), game.label.c_str(), (unsigned)game.bank.sounds.size(),
                                (unsigned)plan.bank.sounds.size(), (unsigned)gp->entries[gi].size, b->size);
            else Print(log, "  merged %s from %s (not in the game, %u sounds, %u bytes):\n", name.c_str(), SourceLabels(*list).c_str(),
                       (unsigned)plan.bank.sounds.size(), b->size);
            for (auto& l : report) Print(log, "%s\n", l.c_str());
            head = BuildMediaHead(plan.bank);
            step.outs.push_back({name, b});
        }
    }

    // the table in soundboot, for the banks that have one there
    if (g_Step) Note('N', Lower(table), HashOf(InGame(Lower(table)) ? "yes" : "no"));
    if (!InGame(Lower(table))) return;
    std::string now = gameHead, why = "no mod has it";
    if (tables)
    {
        why = SourceLabel(*tables, 0) + "'s doesn't fit it";
        if (!packs[(*tables)[0].first].Read((*tables)[0].second, now, err)) now.clear();
    }
    if (now == head) return;
    Print(log, "  %s made to fit %s (%s)\n", table.c_str(), list ? name.c_str() : "the game's bank, no mod has one", why.c_str());
    Give(step, table, std::move(head));
}

// interface-backend.peg and ui_bms_dlc_al.peg load into the fixed "interface gpu" pool (0xC20000
// bytes, FUN_005d42d0) with ~0.33 MB to spare; textures mods add there need it raised by
// LimitAdjuster (Install) or must fit (SelectMods).
static void InterfaceGpuPegGrowth(Step& step, const std::string& cname, size_t served, size_t game)
{
    if ((_stricmp(cname.c_str(), "interface-backend.cpeg_pc") == 0 || _stricmp(cname.c_str(), "ui_bms_dlc_al.cpeg_pc") == 0) && served > game)
        step.interfaceBytes += (DWORD)(served - game);
}

// A peg (.cpeg_pc + .gpeg_pc) mods ship (see peg_merge.h): merged by texture
// onto the game's copy -- even when only one mod has it, so a mod may ship a
// partial peg with just the textures it adds or changes, and two mods adding
// textures to interface-backend both work.
// Each mod must ship both halves; a mod with one half only is left out of the
// merge. Pegs the game doesn't have as loose packfile entries (str2 contents)
// or that don't parse are used whole: the highest-priority copy wins. Both
// halves go into the merged packfile only when they differ from that copy.
static void MergeModPeg(const OwnerList& list, const std::string& cname, Step& step, Report* log)
{
    std::vector<InPack>& packs = *g_In->packs;
    Owners(Lower(cname));
    std::string gname = cname.substr(0, cname.size() - 7) + "gpeg_pc";
    const OwnerList* git = Owners(Lower(gname));
    std::string topLabel = SourceLabel(list, 0);
    std::string gameC, gameG, fromC, fromG, err;
    if (!ReadGameCopy(cname, gameC, fromC) || !ReadGameCopy(gname, gameG, fromG))
    {
        if (list.size() > 1)
            Print(log, "  %s is in %s and not in the game: using %s's copy\n", cname.c_str(), SourceLabels(list).c_str(), topLabel.c_str());
        // mod interface peg (see g_ModInterfacePegs): the top mod must ship both halves
        if (_strnicmp(cname.c_str(), "ui_bms_", 7) == 0)
        {
            int gi = -1;
            if (git)
                for (auto& o : *git)
                    if (o.first == list[0].first) { gi = o.second; break; }
            if (gi >= 0)
            {
                unsigned gsize = packs[list[0].first].entries[gi].size;
                step.interfacePegs.push_back(cname.substr(0, cname.size() - 8) + ".peg");
                step.interfaceBytes += gsize;
                Print(log, "  %s + %s from %s: mod interface peg (%u bytes), loaded after ui_bms_dlc_al.peg\n",
                                 cname.c_str(), gname.c_str(), topLabel.c_str(), gsize);
            }
            else Print(log, "  %s: %s has no %s, not loaded as an interface peg\n", cname.c_str(), topLabel.c_str(), gname.c_str());
        }
        return;
    }
    std::vector<std::string> cs(list.size()), gs(list.size());
    std::vector<PegSource> sources;
    std::string names;
    for (size_t k = 0; k < list.size(); k++)
    {
        // the same mod (and copy number) must ship the gpeg too
        int gi = -1;
        if (git)
        {
            int nth = 0, want = 0;
            for (size_t j = 0; j <= k; j++) if (list[j].first == list[k].first) want++;
            for (auto& o : *git)
                if (o.first == list[k].first && ++nth == want) { gi = o.second; break; }
        }
        std::string label = SourceLabel(list, k);
        if (gi < 0)
        {
            Print(log, "  %s: %s has no matching %s, left out of the peg merge\n", cname.c_str(), label.c_str(), gname.c_str());
            continue;
        }
        if (!packs[list[k].first].Read(list[k].second, cs[k], err) || !packs[list[k].first].Read(gi, gs[k], err))
        {
            Print(log, "  %s: can't read %s's copy (%s), using %s's copy\n", cname.c_str(), label.c_str(), err.c_str(), topLabel.c_str());
            return;
        }
        sources.push_back({label, &cs[k], &gs[k]});
        names += (names.empty() ? "" : ", ") + label;
    }
    if (sources.empty()) return;
    std::string outC, outG;
    std::vector<std::string> report;
    if (!MergePeg(gameC, gameG, sources, outC, outG, report, err))
    {
        InterfaceGpuPegGrowth(step, cname, sources[0].gpeg->size(), gameG.size());
        if (list.size() > 1)
            Print(log, "  %s is in %s but can't be merged (%s), using %s's copy\n", cname.c_str(), names.c_str(), err.c_str(), topLabel.c_str());
        return;
    }
    InterfaceGpuPegGrowth(step, cname, outG.size(), gameG.size());
    if (outC == *sources[0].cpeg && outG == *sources[0].gpeg)
    {
        Print(log, "  %s from %s: nothing to merge, %s's copy used as is\n", cname.c_str(), names.c_str(), sources[0].label.c_str());
        for (const std::string& line : report)
            if (line.find("CONFLICT") != std::string::npos) Print(log, "%s\n", line.c_str());
        return;
    }
    {
        Print(log, "  merged %s + %s from %s (against the game's copy from %s, %u -> %u bytes of pixel data):\n", cname.c_str(),
            gname.c_str(), names.c_str(), fromC.c_str(), (unsigned)gameG.size(), (unsigned)outG.size());
        for (const std::string& line : report) Print(log, "%s\n", line.c_str());
    }
    Give(step, cname, std::move(outC));
    Give(step, gname, std::move(outG));
}

// The externalized_components vehicle model (.cvcomp_pc + .gvcomp_pc, see
// comp_merge.h) mods ship: merged by record onto the game's copy -- even when
// only one mod has it, so a mod may ship only the records it adds (e.g. new
// rims) and several such mods all
// load. Each mod must ship both halves (same copy number); a mod with one half
// is left out. Copies that don't parse: the highest-priority copy is used.
static void MergeModComp(const OwnerList& list, const std::string& cname, Step& step, Report* log)
{
    std::vector<InPack>& packs = *g_In->packs;
    Owners(Lower(cname));
    std::string gname = cname.substr(0, cname.size() - 9) + "gvcomp_pc";
    const OwnerList* git = Owners(Lower(gname));
    std::string topLabel = SourceLabel(list, 0);
    std::string gameC, gameG, fromC, fromG, err;
    if (!ReadGameCopy(cname, gameC, fromC) || !ReadGameCopy(gname, gameG, fromG))
    {
        if (list.size() > 1)
            Print(log, "  %s is in %s and not in the game: using %s's copy\n", cname.c_str(), SourceLabels(list).c_str(), topLabel.c_str());
        return;
    }
    std::vector<std::string> cs(list.size()), gs(list.size());
    std::vector<CompSource> sources;
    std::string names;
    for (size_t k = 0; k < list.size(); k++)
    {
        int gi = -1;
        if (git)
        {
            int nth = 0, want = 0;
            for (size_t j = 0; j <= k; j++) if (list[j].first == list[k].first) want++;
            for (auto& o : *git)
                if (o.first == list[k].first && ++nth == want) { gi = o.second; break; }
        }
        std::string label = SourceLabel(list, k);
        if (gi < 0)
        {
            Print(log, "  %s: %s has no matching %s, left out of the merge\n", cname.c_str(), label.c_str(), gname.c_str());
            continue;
        }
        if (!packs[list[k].first].Read(list[k].second, cs[k], err) || !packs[list[k].first].Read(gi, gs[k], err))
        {
            Print(log, "  %s: can't read %s's copy (%s), using %s's copy\n", cname.c_str(), label.c_str(), err.c_str(), topLabel.c_str());
            return;
        }
        sources.push_back({label, &cs[k], &gs[k]});
        names += (names.empty() ? "" : ", ") + label;
    }
    if (sources.empty()) return;
    std::string outC, outG;
    std::vector<std::string> report;
    if (!MergeComp(gameC, gameG, sources, outC, outG, report, err))
    {
        Print(log, "  %s is in %s but can't be merged (%s), using %s's copy\n", cname.c_str(), names.c_str(), err.c_str(), topLabel.c_str());
        return;
    }
    if (outC == *sources[0].cpu && outG == *sources[0].gpu)
    {
        Print(log, "  %s from %s: nothing to merge, %s's copy used as is\n", cname.c_str(), names.c_str(), sources[0].label.c_str());
        return;
    }
    {
        Print(log, "  merged %s + %s from %s (against the game's copy from %s):\n", cname.c_str(), gname.c_str(), names.c_str(), fromC.c_str());
        for (const std::string& line : report) Print(log, "%s\n", line.c_str());
    }
    Give(step, cname, std::move(outC));
    Give(step, gname, std::move(outG));
}

// An .xtbl table (rules in xtbl_merge.h)
static void MergeModTable(const OwnerList& list, const std::string& name, Step& step, Report* log)
{
    std::vector<InPack>& packs = *g_In->packs;
    Owners(Lower(name));
    std::string modNames = SourceLabels(list), err;
    std::vector<std::string> texts(list.size());
    std::vector<XtblSource> sources;
    bool ok = true;
    for (size_t k = 0; k < list.size() && ok; k++)
        ok = packs[list[k].first].Read(list[k].second, texts[k], err);
    for (size_t k = 0; k < list.size(); k++)
        sources.push_back({SourceLabel(list, k), &texts[k]});

    std::string gameCopy, gameFrom, out;
    bool haveGame = ok && ReadGameCopy(name, gameCopy, gameFrom);
    std::vector<std::string> report;
    if (ok)
        ok = MergeXtbl(haveGame ? &gameCopy : nullptr, sources, out, report, err);
    if (!ok)
    {
        Print(log, "  %s is in %s but can't be merged (%s), using %s's copy\n",
            name.c_str(), modNames.c_str(), err.c_str(), SourceLabel(list, 0).c_str());
        return;
    }
    Print(log, "  merged %s from %s (against the game's copy from %s):\n", name.c_str(), modNames.c_str(),
        haveGame ? gameFrom.c_str() : "nowhere -- new table");
    for (const std::string& line : report) Print(log, "%s\n", line.c_str());
    Give(step, name, std::move(out));
}

// The first bytes of a str2: header, directory and names, all that ParseStr2Info looks at.
template <class ReadHead> static bool ReadStr2Info(ReadHead head, Str2Info& info, std::string& err)
{
    std::string d;
    if (!head(0x800, d)) return false;
    if (d.size() >= 0x800)
    {
        unsigned dir, names;
        memcpy(&dir, &d[0x15C], 4);
        memcpy(&names, &d[0x160], 4);
        unsigned long long need = ((0x800ull + dir + 0x7FF) & ~0x7FFull) + names;
        if (!head(need > 0x7FFFFFFF ? 0x7FFFFFFF : (size_t)need, d)) return false;
    }
    return ParseStr2Info(d, info, err);
}

static bool ModStr2Info(const OwnerList& list, Str2Info& info, std::string& err)
{
    const InPack& p = (*g_In->packs)[list[0].first];
    return ReadStr2Info([&](size_t n, std::string& d) { return p.ReadHead(list[0].second, n, d, err) || ReadFailed(err); }, info, err);
}

static bool GameStr2Info(const std::string& name, Str2Info& info, std::string& err)
{
    int i = 0;
    const InPack* p = FindGameCopy(name, i);
    return p && ReadStr2Info([&](size_t n, std::string& d) { return p->ReadHead(i, n, d, err) || ReadFailed(err); }, info, err);
}

// A .str2_pc several mods ship (see str2_merge.h): unpacked, merged file by
// file against the game's copy, repacked like the game's. A str2 only one mod
// ships is left alone (that copy loads, as before). A loose copy (g_LooseGame) takes part too, before all mods.
static void MergeModStr2(const OwnerList& list, const std::string& name, Step& step, Report* log)
{
    std::vector<InPack>& packs = *g_In->packs;
    Owners(Lower(name));
    std::string modNames = SourceLabels(list), topLabel = SourceLabel(list, 0), err;
    std::vector<std::string> datas(list.size());
    std::vector<Str2Source> sources;
    for (size_t k = 0; k < list.size(); k++)
    {
        if (!packs[list[k].first].Read(list[k].second, datas[k], err))
        {
            Print(log, "  %s: can't read %s's copy (%s), using %s's copy\n", name.c_str(), SourceLabel(list, k).c_str(), err.c_str(), topLabel.c_str());
            return;
        }
        sources.push_back({SourceLabel(list, k), &datas[k]});
    }
    auto looseFile = g_LooseGame.find(Lower(name));
    std::string looseData;
    Note('Q', Lower(name), AnswerLooseGame(Lower(name)));
    if (looseFile != g_LooseGame.end())
    {
        looseData = ReadWholeFile(g_GameDir + looseFile->second);
        topLabel = "the loose " + looseFile->second;
        modNames = topLabel + ", " + modNames;
        sources.insert(sources.begin(), {topLabel, &looseData});
    }
    std::string gameCopy, gameFrom, out;
    bool haveGame = ReadGameCopy(name, gameCopy, gameFrom), same = false;
    std::vector<std::string> report;
    if (!MergeStr2(haveGame ? &gameCopy : nullptr, sources, name, out, same, report, err))
    {
        Print(log, "  %s is in %s but can't be merged (%s), using %s's copy\n", name.c_str(), modNames.c_str(), err.c_str(), topLabel.c_str());
        return;
    }
    if (same)
    {
        Print(log, "  %s from %s: nothing to merge, %s's copy used as is\n", name.c_str(), modNames.c_str(), topLabel.c_str());
        for (const std::string& line : report)
            if (line.find("CONFLICT") != std::string::npos) Print(log, "%s\n", line.c_str());
        return;
    }
    Print(log, "  merged %s from %s (against the game's copy from %s, %u -> %u bytes):\n", name.c_str(), modNames.c_str(),
        haveGame ? gameFrom.c_str() : "nowhere -- new package", (unsigned)sources[0].data->size(), (unsigned)out.size());
    for (const std::string& line : report) Print(log, "%s\n", line.c_str());
    Give(step, name, std::move(out));
}

// A str2 only one mod ships is normally used as it is. If it lacks inner
// files the game's copy has (a partial str2 carrying just the changed files),
// it goes through MergeModStr2 too, so the
// missing files come from the game: nothing removed by omission, as with
// several sources. Only names are compared (no decompression).
static bool PartialStr2(const OwnerList& list, const std::string& name)
{
    std::string err;
    Str2Info mi, gi;
    if (!GameNameIndex().count(Lower(name))) return false; // a new package: nothing to fill in
    if (!ModStr2Info(list, mi, err) || !GameStr2Info(name, gi, err)) return false;
    for (auto& f : gi.sizes)
        if (!mi.sizes.count(f.first)) return true;
    return false;
}

// What the game's .asm_pc files say, in short: for each (first copy of a name): spelling, containers; for each
// container: its str2 (lower), the files in it (lower). Kept as text, about 5 MB; made from the asm files only when
// the game's packfiles have changed.
static const std::string& GameContainers()
{
    return Memo("game containers", g_Setup.game, [](Step& step, Report*) {
        Packer p;
        std::set<std::string> seen;
        for (const InPack& pack : GamePacks())
            for (int i = 0; i < (int)pack.entries.size(); i++)
            {
                const std::string& n = pack.entries[i].name;
                if (!EndsWithI(n, ".asm_pc") || !seen.insert(Lower(n)).second) continue;
                std::string data, err;
                AsmFile a;
                if (!pack.ReadQuiet(i, data, err) || !ParseAsm(data, a, err)) continue;
                p.Str(n);
                p.Num((uint32_t)a.containers.size());
                for (auto& c : a.containers)
                {
                    p.Str(ContainerStr2Name(c.name));
                    p.Num((uint32_t)c.prims.size());
                    for (auto& f : c.prims) p.Str(Lower(f.name));
                }
            }
        step.data = p.s;
    }).data;
}

// each(asm name, str2, file) for every file of every container, file "" once per container
template <class F> static void EachGameContainer(F each)
{
    const std::string& all = GameContainers();
    Unpacker u(all);
    std::string str2, file;
    while (u.ok && u.p < all.size())
    {
        std::string name = u.Str();
        for (uint32_t c = u.Num(); c && u.ok; c--)
        {
            str2 = u.Str();
            each(name, str2, std::string());
            for (uint32_t n = u.Num(); n && u.ok; n--)
            {
                file = u.Str();
                each(name, str2, file);
            }
        }
    }
}

static Hash HashOfNames(const std::set<std::string>& names)
{
    Hasher h;
    for (auto& n : names) h.Add(n);
    return h.Done();
}

// The package the game would load without the step that asks: the loader's, the top mod's or the game's own.
struct Str2Base
{
    std::string data, from, name;   // name as its packfile spells it
    std::string gameCopy;
    bool haveGame = false, fromGame = false;
};
static bool FindStr2Base(const std::string& s2, Str2Base& b)
{
    std::string gameFrom, err;
    b.haveGame = ReadGameCopy(s2, b.gameCopy, gameFrom);
    bool merged = ReadResult(s2, b.data);
    const OwnerList* own = Owners(s2);
    if (merged) b.from = "the merged copy";
    else if (own)
    {
        if (!(*g_In->packs)[(*own)[0].first].Read((*own)[0].second, b.data, err)) return false;
        b.from = SourceLabel(*own, 0) + "'s copy";
    }
    else if (b.haveGame) { b.data = b.gameCopy; b.from = gameFrom; b.fromGame = true; }
    else return false;
    b.name = own ? (*g_In->packs)[(*own)[0].first].entries[(*own)[0].second].name : GameSpelling(s2);
    if (b.name.empty()) b.name = s2;
    return true;
}

// Tables the game streams from a str2 instead of reading the loose copy
// (2026-10-11). ~170 game .xtbl files also sit inside str2 packages as
// primitives of an asm container: vehicle_cust_cameras_new.xtbl (interface's
// vehicle_cust_cameras_new.str2_pc, container type 'Vehicle customization
// camera', loaded on shop entry by FUN_00A99DE0), cutscene *-lightset.xtbl,
// mission *_tod_override.xtbl, activity _a_*.xtbl / *_area.xtbl,
// running_man_globals.xtbl. The engine reads THAT copy, so a mod's table
// (served from the merged packfile under its loose name) never arrived.
// For every .xtbl a mod ships, the served table (merged, else the top mod's
// copy) is written into a copy of every game str2 embedding it; the copy goes
// into the merged packfile, so BuildMergedAsms syncs the
// container sizes. A str2 a mod ships itself is only touched when its copy
// of the table is still the game's (a mod's own edit there is kept, logged).
static void EmbedTables(const std::string& s2, const std::set<std::string>& tables, Step& step, Report* log)
{
    std::string err;
    Str2Base base;
    if (!FindStr2Base(s2, base)) return;
    const std::string& name = base.name;
    Str2Pack pack, gamePack;
    if (!UnpackStr2(base.data, pack, err))
    {
        Print(log, "  note: %s (%s) can't be unpacked (%s); its embedded tables stay as they are\n", name.c_str(), base.from.c_str(), err.c_str());
        return;
    }
    bool haveGamePack = base.haveGame && UnpackStr2(base.gameCopy, gamePack, err);
    std::vector<std::string> report;
    bool changed = false;
    for (auto& f : pack.files)
    {
        std::string table = Lower(f.name), served;
        if (!tables.count(table)) continue;
        if (!ReadResult(table, served))
        {
            const OwnerList* own = Owners(table);
            if (!own || !(*g_In->packs)[(*own)[0].first].Read((*own)[0].second, served, err)) continue;
        }
        if (f.data == served) continue;
        if (!base.fromGame && haveGamePack)
        {
            const Str2File* g = nullptr;
            for (auto& gf : gamePack.files)
                if (_stricmp(gf.name.c_str(), f.name.c_str()) == 0) g = &gf;
            if (!g || g->data != f.data)
            {
                report.push_back("    " + f.name + ": " + base.from + " has its own edit of it, kept (the loose table is NOT applied here)");
                continue;
            }
        }
        char buf[64];
        _snprintf(buf, sizeof(buf), " (%u -> %u bytes)", (unsigned)f.data.size(), (unsigned)served.size());
        report.push_back("    " + f.name + buf);
        f.data = served;
        changed = true;
    }
    if (!changed)
    {
        for (const std::string& line : report) Print(log, "  %s:\n%s\n", name.c_str(), line.c_str());
        return;
    }
    std::string out = PackStr2(pack);
    Print(log, "  %s: embedded table(s) replaced by the served copy (base: %s, %u -> %u bytes):\n", name.c_str(),
        base.from.c_str(), (unsigned)base.data.size(), (unsigned)out.size());
    for (const std::string& line : report) Print(log, "%s\n", line.c_str());
    Give(step, name, std::move(out));
}

static void BuildEmbeddedTables(Report* log)
{
    DWORD t0 = GetTickCount();
    std::unordered_set<std::string> tables;
    for (auto& kv : g_In->owners)
        if (EndsWithI(kv.first, ".xtbl")) tables.insert(kv.first);
    if (tables.empty()) return;
    std::map<std::string, std::set<std::string>> hosts; // str2 (lower) -> lower xtbl names it embeds
    EachGameContainer([&](const std::string&, const std::string& str2, const std::string& file) {
        if (tables.count(file)) hosts[str2].insert(file);
    });
    for (auto& h : hosts)
        Use(Memo("tables in " + h.first, HashOfNames(h.second), [&](Step& s, Report* l) { EmbedTables(h.first, h.second, s, l); }), log);
    if (!hosts.empty()) PrintOnce(log, "  embedded tables took %u ms\n", GetTickCount() - t0);
}

// Files injected into game str2 packages (2026-10-12, replacers). A model, rig,
// texture or animation the game only has INSIDE str2 containers (an item's
// container plus every cutscene that carries its own copy, e.g. pistol_gang.*
// in 22 cutscene containers) can't be replaced by shipping it loose. Now every
// loose file a mod ships whose name is a primitive of a game asm container --
// or the gpu half of one (c -> g: ccmesh/gcmesh, csmesh/gsmesh, cpeg/gpeg,
// cvbm/gvbm, ...) -- is written into every str2 that holds it. A peg found
// inside a str2 is merged by texture (peg_merge.h), so a mod may ship a
// partial items_preload_containers.cpeg_pc/.gpeg_pc with just its textures;
// several mods combine. Other files: the top mod's copy (CONFLICT if another
// mod's differs). Base copy as BuildEmbeddedTables (merged > mod's > game's);
// a str2 a mod ships itself is only touched where its inner file is still the
// game's. PackStr2Splice keeps the untouched compressed pieces (fast for big
// cutscene containers). BuildMergedAsms then syncs the container sizes ("the loader's X").
static std::string GpuTwin(const std::string& lower)
{
    size_t dot = lower.rfind('.');
    if (dot == std::string::npos || dot + 1 >= lower.size() || lower[dot + 1] != 'c') return "";
    std::string g = lower;
    g[dot + 1] = 'g';
    return g;
}

// files: names to inject (lower; cpu primitives + their gpu twins)
static void InjectFiles(const std::string& s2, const std::set<std::string>& files, Step& step, Report* log)
{
    std::vector<InPack>& packs = *g_In->packs;
    std::string err;
    Str2Base base;
    if (!FindStr2Base(s2, base)) return;
    const std::string &name = base.name, &from = base.from;

    Str2Pack orig, gamePack;
    if (!UnpackStr2(base.data, orig, err))
    {
        Print(log, "  note: %s (%s) can't be unpacked (%s); nothing injected into it\n", name.c_str(), from.c_str(), err.c_str());
        return;
    }
    Str2Pack pack = orig;
    bool haveGamePack = !base.fromGame && base.haveGame && UnpackStr2(base.gameCopy, gamePack, err);
    auto gameFile = [&](const std::string& fname) -> const std::string* {
        for (auto& gf : gamePack.files)
            if (_stricmp(gf.name.c_str(), fname.c_str()) == 0) return &gf.data;
        return nullptr;
    };
    std::vector<std::string> report;
    bool changed = false;
    for (size_t i = 0; i < pack.files.size(); i++)
    {
        Str2File& f = pack.files[i];
        std::string ln = Lower(f.name);
        if (!files.count(ln) || EndsWithI(ln, ".gpeg_pc")) continue; // a gpeg goes with its cpeg
        const OwnerList* ow = Owners(ln);
        if (!base.fromGame && haveGamePack)
        {
            const std::string* g = gameFile(f.name);
            std::string loose;
            if (ow && packs[(*ow)[0].first].Read((*ow)[0].second, loose, err) && loose == f.data)
                continue; // the package already holds the loose file's bytes
            if (!g || *g != f.data)
            {
                report.push_back("    " + f.name + ": " + from + " has its own edit of it, kept (the loose file is NOT injected here)");
                continue;
            }
        }
        if (EndsWithI(ln, ".cpeg_pc"))
        {
            std::string gname = ln.substr(0, ln.size() - 8) + ".gpeg_pc";
            Str2File* gf = nullptr;
            for (auto& x : pack.files)
                if (Lower(x.name) == gname) gf = &x;
            const OwnerList* og = Owners(gname);
            if (!gf || !ow || !og)
            {
                report.push_back("    " + f.name + ": a peg needs both halves (.cpeg_pc + .gpeg_pc) in the mod and in the package; skipped");
                continue;
            }
            std::vector<std::string> cs(ow->size()), gs(ow->size());
            std::vector<PegSource> srcs;
            for (size_t k = 0; k < ow->size(); k++)
            {
                const auto& e = (*ow)[k];
                int gi = -1; // the same mod's gpeg half
                for (size_t j = 0; j < og->size(); j++)
                    if ((*og)[j].first == e.first) gi = (int)j;
                if (gi < 0 || !packs[e.first].Read(e.second, cs[k], err) ||
                    !packs[(*og)[gi].first].Read((*og)[gi].second, gs[k], err)) continue;
                srcs.push_back({SourceLabel(*ow, k), &cs[k], &gs[k]});
            }
            std::string outC, outG;
            std::vector<std::string> prep;
            if (srcs.empty() || !MergePeg(f.data, gf->data, srcs, outC, outG, prep, err))
            {
                report.push_back("    " + f.name + ": can't be merged (" + err + "); skipped");
                continue;
            }
            if (outC == f.data && outG == gf->data) continue;
            char buf[96];
            _snprintf(buf, sizeof(buf), " + gpeg (%u -> %u bytes, merged by texture)", (unsigned)gf->data.size(), (unsigned)outG.size());
            report.push_back("    " + f.name + buf);
            for (auto& l : prep) report.push_back("  " + l);
            f.data = outC;
            gf->data = outG;
            changed = true;
            continue;
        }
        std::string data;
        if (!ow || !packs[(*ow)[0].first].Read((*ow)[0].second, data, err))
        {
            report.push_back("    " + f.name + ": the mod ships only the other half of this pair; skipped");
            continue;
        }
        for (size_t k = 1; k < ow->size(); k++)
        {
            std::string other;
            if (packs[(*ow)[k].first].Read((*ow)[k].second, other, err) && other != data)
                report.push_back("    CONFLICT: " + f.name + ": " + SourceLabel(*ow, 0) + " wins over " + SourceLabel(*ow, k));
        }
        if (data == f.data) continue;
        char buf[64];
        _snprintf(buf, sizeof(buf), " (%u -> %u bytes)", (unsigned)f.data.size(), (unsigned)data.size());
        report.push_back("    " + f.name + buf);
        f.data = data;
        changed = true;
    }
    if (!changed)
    {
        for (const std::string& line : report) Print(log, "  %s:\n%s\n", name.c_str(), line.c_str());
        return;
    }
    std::string out = PackStr2Splice(base.data, orig, pack);
    Print(log, "  %s: file(s) injected (base: %s, %u -> %u bytes):\n", name.c_str(), from.c_str(), (unsigned)base.data.size(), (unsigned)out.size());
    for (const std::string& line : report) Print(log, "%s\n", line.c_str());
    Give(step, name, std::move(out));
}

static void BuildInjectedFiles(Report* log)
{
    // candidates: loose mod files no other step handles
    std::unordered_set<std::string> cand;
    for (auto& kv : g_In->owners)
    {
        const std::string& k = kv.first;
        if (EndsWithI(k, ".str2_pc") || EndsWithI(k, ".asm_pc") || EndsWithI(k, ".xtbl") || EndsWithI(k, ".txt") ||
            EndsWithI(k, ".vpp_pc") || EndsWithI(k, ".bnk_pc") || EndsWithI(k, ".mbnk_pc")) continue;
        cand.insert(k);
    }
    if (cand.empty()) return;
    DWORD t0 = GetTickCount();
    std::map<std::string, std::set<std::string>> hosts; // str2 (lower) -> names to inject
    EachGameContainer([&](const std::string&, const std::string& str2, const std::string& file) {
        if (file.empty()) return;
        std::string g = GpuTwin(file);
        if (!cand.count(file) && !(g.size() && cand.count(g))) return;
        auto& set = hosts[str2];
        set.insert(file);
        if (g.size()) set.insert(g);
    });
    int nStr2 = 0;
    for (auto& h : hosts)
    {
        const Step& s = Memo("files in " + h.first, HashOfNames(h.second), [&](Step& st, Report* l) { InjectFiles(h.first, h.second, st, l); });
        Use(s, log);
        nStr2 += !s.outs.empty();
    }
    if (!hosts.empty()) PrintOnce(log, "  injected files: %d package(s) changed, %u ms\n", nStr2, GetTickCount() - t0);
}

struct SyncStr2 { Str2Info info; std::string from; bool loose = false; };   // loose: from g_LooseGame
static std::map<std::string, SyncStr2> g_SyncStr2;  // lower str2 name -> the copy the game will load


// A package that also lies loose in the game folder: the game loads that one, unless there is a merged copy (it has the
// loose one in it, see MergeAll). true = done (listed, or not readable)
static bool ListLoosePackage(const std::string& lowerStr2, Report* log)
{
    auto f = g_LooseGame.find(lowerStr2);
    if (f == g_LooseGame.end() || g_Results.Find(lowerStr2)) return false;
    SyncStr2 s;
    std::string err, data = ReadWholeFile(g_GameDir + f->second);
    if (ParseStr2Info(data, s.info, err))
    {
        s.from = "the loose";
        s.loose = true;
        g_SyncStr2[lowerStr2] = s;
    }
    else
        Print(log, "  note: the loose %s isn't a readable str2 (%s); asm sizes not synced for it\n", f->second.c_str(), err.c_str());
    return true;
}

// Fills g_SyncStr2: every package mods ship, those no mod ships but the loader rebuilt, and the loose ones.
static void ListPackages(Report* log)
{
    g_SyncStr2.clear();
    for (auto& kv : g_In->owners)
    {
        const auto& top = kv.second[0];
        const std::string& name = (*g_In->packs)[top.first].entries[top.second].name;
        if (!EndsWithI(name, ".str2_pc") || ListLoosePackage(kv.first, log)) continue;
        std::string err;
        SyncStr2 s;
        BlobPtr merged = g_Results.Find(kv.first);
        if (!(merged ? ReadStr2Info([&](size_t n, std::string& d) { merged->Head(n, d); return true; }, s.info, err) : ModStr2Info(kv.second, s.info, err)))
        {
            Print(log, "  note: %s in %s isn't a readable str2 (%s); asm sizes not synced for it\n", name.c_str(), SourceLabel(kv.second, 0).c_str(), err.c_str());
            continue;
        }
        s.from = merged ? std::string("the merged") : SourceLabel(kv.second, 0) + "'s";
        g_SyncStr2[kv.first] = s;
    }
    // str2s no mod ships but the loader rebuilt (BuildEmbeddedTables, BuildInjectedFiles, BuildCutsceneItems)
    for (auto& n : g_Results.str2)
    {
        if (g_SyncStr2.count(n) || g_In->Find(n) || ListLoosePackage(n, log)) continue;
        SyncStr2 s;
        std::string err;
        BlobPtr b = g_Results.Find(n);
        if (!ReadStr2Info([&](size_t k, std::string& d) { b->Head(k, d); return true; }, s.info, err))
        {
            Print(log, "  note: the loader's %s isn't a readable str2 (%s); asm sizes not synced for it\n", n.c_str(), err.c_str());
            continue;
        }
        s.from = "the loader's";
        g_SyncStr2[n] = s;
    }
    // Loose ones no mod ships: old mods come with sizes that don't fit their own packages (seen with a
    // main_menu_top.str2_pc: the game waits forever for the rest of a file in FUN_00de5720 while it starts)
    for (auto& f : g_LooseGame)
        if (EndsWithI(f.first, ".str2_pc") && !g_SyncStr2.count(f.first)) ListLoosePackage(f.first, log);
}

// What a package holds, as the game will load it: the merged, the top mod's or the game's copy. null = there is none.
// Before ListPackages only what is asked for is looked at: a package that a later step replaces isn't stored in the
// cache, so reading it would make its steps run again (NeedContent).
static std::map<std::string, std::unique_ptr<Str2Info>> g_AskedPackages;
static const Str2Info* FindPackage(const std::string& lowerStr2)
{
    auto s = g_SyncStr2.find(lowerStr2);
    if (s != g_SyncStr2.end()) return &s->second.info;
    static std::map<std::string, std::unique_ptr<Str2Info>> games;  // the game's don't change while it runs
    BlobPtr made = g_Results.Find(lowerStr2);
    const OwnerList* mods = g_In->Find(lowerStr2);
    auto& known = made || mods ? g_AskedPackages : games;
    auto k = known.find(lowerStr2);
    if (k == known.end())
    {
        auto info = std::make_unique<Str2Info>();
        std::string err;
        bool ok = made ? ReadStr2Info([&](size_t n, std::string& d) { made->Head(n, d); return true; }, *info, err)
                : mods ? ModStr2Info(*mods, *info, err) : GameStr2Info(lowerStr2, *info, err);
        if (!ok) info.reset();
        k = known.emplace(lowerStr2, std::move(info)).first;
    }
    return k->second.get();
}
static Hash AnswerPackage(const std::string& lowerStr2)
{
    const Str2Info* s = FindPackage(lowerStr2);
    if (!s) return Hash();
    Hasher h;
    h.Add((uint32_t)s->base);
    h.Add((uint32_t)s->readSize);
    for (auto& f : s->files) { h.Add(f); h.Add((uint32_t)s->sizes.at(Lower(f))); }
    return h.Done();
}

static AsmFacts Facts()
{
    AsmFacts f;
    f.str2 = [](const std::string& n) { if (g_Step) Note('P', n, AnswerPackage(n)); return FindPackage(n); };
    f.table = EffectiveRead;
    return f;
}

// Entries for the .str2_pc packages mods ship that no .asm_pc or .asm.xml lists (asm_xml.h: GuessContainer). The game
// finds a package only through such an entry. What isn't certain is left to the mod's author, with a note in the log.
// lower asm name -> lines "<package>\t<container>\t<type>"
static std::map<std::string, std::string> g_MissingContainers;
static void PlanMissingContainers(Report* log)
{
    std::map<std::string, std::string>& plan = g_MissingContainers;
    plan.clear();
    std::set<std::string> left;
    for (auto& kv : g_In->owners) if (EndsWithI(kv.first, ".str2_pc")) left.insert(kv.first);
    if (left.empty()) return;
    EachGameContainer([&](const std::string&, const std::string& str2, const std::string& file) { if (file.empty()) left.erase(str2); });
    std::vector<std::string> unlisted(left.begin(), left.end());
    if (unlisted.empty()) return;
    std::string param;
    std::vector<std::string> lists;             // the .asm_pc and .asm.xml mods ship, lower case
    for (auto& kv : g_In->owners)
        if (EndsWithI(kv.first, ".asm_pc") || EndsWithI(kv.first, ASM_XML)) lists.push_back(kv.first);
    for (auto& n : unlisted) param += n + "\n";
    for (auto& n : lists) param += n + "\n";
    const Step& s = Memo("missing containers", HashOf(param), [&](Step& step, Report* l) {
        std::set<std::string> listed;
        for (auto& n : lists)
            for (auto& o : *Owners(n))
            {
                std::string data, err;
                AsmFile a;
                AsmXml x;
                if (!(*g_In->packs)[o.first].Read(o.second, data, err)) continue;   // MergeModAsm says so
                if (EndsWithI(n, ".asm_pc")) { if (ParseAsm(data, a, err)) for (auto& c : a.containers) listed.insert(ContainerStr2Name(c.name)); }
                else if (ParseAsmXml(data, x, err)) for (auto& c : x.containers) listed.insert(ContainerStr2Name(c.name));
            }
        AsmFacts facts = Facts();
        for (auto& n : unlisted)
        {
            if (listed.count(n)) continue;
            const OwnerList& own = *Owners(n);
            const std::string& spelled = (*g_In->packs)[own[0].first].entries[own[0].second].name;
            if (!facts.str2(n)) continue;       // not readable: BuildMergedAsms says so
            ContainerGuess g = GuessContainer(spelled, facts);
            if (!g.type.empty()) step.data += g.asmName + "\n" + n + "\t" + g.name + "\t" + g.type + "\n";
            else Print(l, "  NOTE: %s from %s is in no .asm_pc or .asm.xml, so the game can't find it, and what it is isn't certain: %s. "
                          "Its mod needs an .asm.xml entry for it.\n", spelled.c_str(), SourceLabel(own, 0).c_str(), g.why.c_str());
        }
    });
    Use(s, log);
    for (size_t p = 0; p < s.data.size();)
    {
        size_t a = s.data.find('\n', p), b = s.data.find('\n', a + 1);
        plan[s.data.substr(p, a - p)] += s.data.substr(a + 1, b - a);
        p = b + 1;
    }
}

// The entries of PlanMissingContainers for one .asm_pc.
static AsmFile GenerateContainers(const std::string& lines, const AsmFile& base, AsmFacts& facts, std::vector<std::string>& report)
{
    AsmXml x;
    std::map<std::string, std::vector<std::string>> byType;
    for (size_t p = 0; p < lines.size();)
    {
        size_t e = lines.find('\n', p), a = lines.find('\t', p), b = lines.find('\t', a + 1);
        AsmXmlContainer c;
        c.name = lines.substr(a + 1, b - a - 1);
        c.type = lines.substr(b + 1, e - b - 1);
        x.containers.push_back(c);
        byType[*c.type].push_back(c.name);
        p = e + 1;
    }
    for (auto& t : byType)
    {
        std::string names;
        for (size_t i = 0; i < t.second.size() && i < 10; i++) names += (i ? ", " : "") + t.second[i];
        if (t.second.size() > 10) names += " and " + std::to_string(t.second.size() - 10) + " more";
        report.push_back("made " + std::to_string(t.second.size()) + " missing container(s) of type \"" + t.first + "\": " + names);
    }
    std::vector<std::string> bad;
    AsmFile out = CompleteAsm(x, base, facts, bad);
    for (auto& r : bad) report.push_back("generated entry, " + r.substr(r.find(": ") + 2));
    return out;
}

// What mods give besides their .asm_pc files for one .asm_pc: the entries of their .asm.xml files and those the loader
// makes (PlanMissingContainers). Each comes with the index of its mod, MAXDWORD for the loader's own.
struct ExtraAsm { DWORD mod; std::string label, data; };
static std::vector<ExtraAsm> ExtraAsms(const std::string& name, Report* log)
{
    std::vector<ExtraAsm> out;
    const std::string xmlName = name.substr(0, name.size() - 7) + ASM_XML;
    const OwnerList* xmls = Owners(Lower(xmlName));
    auto missing = g_MissingContainers.find(Lower(name));
    if (!xmls && missing == g_MissingContainers.end()) return out;

    AsmFile base;
    std::string game, from, err;
    bool haveGame = ReadGameCopy(name, game, from);
    // an .asm_pc the game doesn't have: the ids are the same in all of its files
    if (!(haveGame || ReadGameCopy("ui_images.asm_pc", game, from)) || !ParseAsm(game, base, err))
    {
        Print(log, "  %s: can't read the game's copy, so no entries from .asm.xml files\n", name.c_str());
        return out;
    }
    if (!haveGame) base.containers.clear();
    AsmFacts facts = Facts();
    for (size_t k = 0; xmls && k < xmls->size(); k++)
    {
        std::string text, label = SourceLabel(*xmls, k);
        AsmXml x;
        if (!(*g_In->packs)[(*xmls)[k].first].Read((*xmls)[k].second, text, err) || !ParseAsmXml(text, x, err))
        {
            Print(log, "  %s from %s can't be used: %s\n", xmlName.c_str(), label.c_str(), err.c_str());
            continue;
        }
        std::vector<std::string> notes;
        AsmFile a = CompleteAsm(x, base, facts, notes);
        for (auto& n : notes) Print(log, "  %s from %s, %s\n", xmlName.c_str(), label.c_str(), n.c_str());
        if (!a.containers.empty()) out.push_back({(*xmls)[k].first, label + " (.asm.xml)", BuildAsm(a)});
    }
    if (missing != g_MissingContainers.end())
    {
        std::vector<std::string> notes;
        AsmFile a = GenerateContainers(missing->second, base, facts, notes);
        for (auto& n : notes) Print(log, "  %s: %s\n", name.c_str(), n.c_str());
        if (!a.containers.empty()) out.push_back({MAXDWORD, "the loader (generated)", BuildAsm(a)});
    }
    return out;
}

// for the param of a step that calls ExtraAsms
static Hash MissingHash(std::initializer_list<const char*> asmNames)
{
    std::string all;
    for (auto n : asmNames)
    {
        auto m = g_MissingContainers.find(n);
        if (m != g_MissingContainers.end()) all += std::string(n) + "\n" + m->second;
    }
    return all.empty() ? Hash() : HashOf(all);
}

// Cutscene items (2026-10-25). A cutscene's props are the <Item>s of its <cs>.cte_xtbl; each names
// (<Mesh>) a static cutscene model or an items_3d item, and the cutscene finds the item's files ONLY in its own
// container (cutscenes.vpp_pc <cs>.str2_pc + <cs>_f.str2_pc for a female player; entries in
// cutscene_containers.asm_pc). A table that names an item the container lacks fails to load the cutscene
// (2026-10-25). So for every cutscene table a mod ships loose (<cs>.cte_xtbl; also
// written into the containers by BuildInjectedFiles), each items_3d item it names whose files aren't in the
// cutscene container yet is copied in: the item container's primitives (+ gpu halves) and those of its
// default props (magazines: Upgrade_ID 0 or 'Attach by default', when they are items) -- from the served copies
// (loader's > top mod's > game's), so the cutscene follows a mod's item changes. The files are appended to the
// container's str2 and their primitives to its asm entry (g_CutsceneExtraPrims, applied by BuildMergedAsms
// before the size sync; cutscene allocator, types translated by name).
static std::map<std::string, std::vector<AsmPrim>> g_CutsceneExtraPrims; // lower container name -> appended prims

static void AddCutsceneItems(const std::vector<std::string>& ctes, Step& step, Report* log)
{
    std::vector<InPack>& packs = *g_In->packs;
    Packer extraPrims;                  // lower container name, appended primitives; read by BuildCutsceneItems
    std::string err;
    // served copy of a file: merged (loader) > top mod > game
    auto served = [&](const std::string& name, std::string& out, std::string& from) -> bool {
        for (auto& m : step.outs)
            if (_stricmp(m.first.c_str(), name.c_str()) == 0) { m.second->Load(out); from = "the loader's"; return true; }
        if (ReadResult(name, out)) { from = "the loader's"; return true; }
        const OwnerList* ow = Owners(Lower(name));
        if (ow && packs[(*ow)[0].first].Read((*ow)[0].second, out, err))
        { from = SourceLabel(*ow, 0) + "'s"; return true; }
        return ReadGameCopy(name, out, from);
    };
    auto tagText = [](const std::string& s, size_t from, size_t to, const char* tag) -> std::string {
        std::string open = std::string("<") + tag + ">", close = std::string("</") + tag + ">";
        size_t a = s.find(open, from);
        if (a == std::string::npos || a >= to) return "";
        a += open.size();
        size_t b = s.find(close, a);
        if (b == std::string::npos || b > to) return "";
        std::string v = s.substr(a, b - a);
        while (!v.empty() && isspace((unsigned char)v.back())) v.pop_back();
        size_t k = 0;
        while (k < v.size() && isspace((unsigned char)v[k])) k++;
        return v.substr(k);
    };
    // items_3d: item name (lower) -> default prop item names
    std::string items, itemsFrom;
    if (!served("items_3d.xtbl", items, itemsFrom)) return;
    std::map<std::string, std::vector<std::string>> itemProps;
    {
        size_t end = items.find("</Table>");
        if (end == std::string::npos) end = items.size();
        size_t p = 0;
        while ((p = items.find("<Item>", p)) != std::string::npos && p < end)
        {
            size_t q = items.find("</Item>", p);
            if (q == std::string::npos) break;
            std::string name = tagText(items, p, q, "Name");
            std::vector<std::string> props;
            size_t r = p;
            while ((r = items.find("<Prop>", r)) != std::string::npos && r < q)
            {
                size_t e = items.find("</Prop>", r);
                if (e == std::string::npos || e > q) break;
                std::string pn = tagText(items, r, e, "Name"), id = tagText(items, r, e, "Upgrade_ID");
                std::string body = items.substr(r, e - r);
                if (!pn.empty() && (id == "0" || body.find("Attach by default") != std::string::npos)) props.push_back(pn);
                r = e;
            }
            if (!name.empty()) itemProps[Lower(name)] = props;
            p = q;
        }
        for (auto& ip : itemProps) // only props that are items themselves (not upgrade VID numbers)
        {
            std::vector<std::string> keep;
            for (auto& pn : ip.second)
                if (itemProps.count(Lower(pn))) keep.push_back(pn);
            ip.second = keep;
        }
    }
    // item containers: every container of the item asm files (mods in priority order, then the game's)
    std::vector<AsmFile> itemAsms;
    for (const char* an : {"items_preload_containers.asm_pc", "items_containers.asm_pc"})
    {
        std::vector<std::string> copies;
        if (const OwnerList* ow = Owners(an))
            for (auto& e : *ow)
            {
                std::string d;
                if (packs[e.first].Read(e.second, d, err)) copies.push_back(d);
            }
        for (auto& e : ExtraAsms(an, nullptr)) copies.push_back(e.data);
        std::string g, gf;
        if (ReadGameCopy(an, g, gf)) copies.push_back(g);
        for (auto& d : copies)
        {
            AsmFile a;
            if (ParseAsm(d, a, err)) itemAsms.push_back(a);
        }
    }
    std::map<std::string, std::pair<AsmContainer, size_t>> itemCons; // lower name -> container, index of its asm
    for (size_t ai = 0; ai < itemAsms.size(); ai++)
        for (auto& c : itemAsms[ai].containers)
            if (!itemCons.count(Lower(c.name))) itemCons[Lower(c.name)] = {c, ai};
    // the cutscene containers' asm
    std::string csAsmData, csAsmFrom;
    AsmFile csAsm;
    if (!served("cutscene_containers.asm_pc", csAsmData, csAsmFrom) || !ParseAsm(csAsmData, csAsm, err)) return;
    for (auto& e : ExtraAsms("cutscene_containers.asm_pc", nullptr))    // ids as in the game's, like all of them
    {
        AsmFile a;
        if (!ParseAsm(e.data, a, err)) continue;
        for (auto& c : a.containers)
        {
            bool have = false;
            for (auto& o : csAsm.containers) have = have || _stricmp(o.name.c_str(), c.name.c_str()) == 0;
            if (!have) csAsm.containers.push_back(c);
        }
    }
    auto tableId = [](const AsmFile& a, int t, const std::string& name) -> int {
        for (auto& e : a.tables[t])
            if (_stricmp(e.first.c_str(), name.c_str()) == 0) return e.second;
        return -1;
    };
    auto tableName = [](const AsmFile& a, int t, int id) -> std::string {
        for (auto& e : a.tables[t])
            if (e.second == id) return e.first;
        return "";
    };
    int csAlloc = tableId(csAsm, 0, "cutscene");
    if (csAlloc < 0) { Print(log, "  cutscene items: no 'cutscene' allocator in cutscene_containers.asm_pc\n"); return; }
    auto gpuTwin = [](const std::string& n) -> std::string {
        size_t dot = n.rfind('.');
        if (dot == std::string::npos || dot + 1 >= n.size() || tolower((unsigned char)n[dot + 1]) != 'c') return "";
        std::string g = n;
        g[dot + 1] = n[dot + 1] == 'C' ? 'G' : 'g';
        return g;
    };

    for (auto& cteName : ctes)
    {
        std::string cte, cteFrom;
        if (!served(cteName, cte, cteFrom)) continue;
        std::string stem = cteName.substr(0, cteName.size() - std::string(".cte_xtbl").size());
        // items the table names; an item whose own files get copied brings its default props (magazines) along --
        // not for items the container already holds (vanilla cutscenes carry no magazine files and work)
        std::vector<std::string> want;
        size_t p = 0;
        while ((p = cte.find("<Mesh>", p)) != std::string::npos)
        {
            size_t q = cte.find("</Mesh>", p);
            if (q == std::string::npos) break;
            std::string m = cte.substr(p + 6, q - p - 6);
            p = q;
            if (!itemProps.count(Lower(m)) || std::find(want.begin(), want.end(), m) != want.end()) continue;
            want.push_back(m);
        }
        if (want.empty()) continue;
        for (const std::string& csName : {stem, stem + "_f"})
        {
            const AsmContainer* csc = nullptr;
            for (auto& c : csAsm.containers)
                if (_stricmp(c.name.c_str(), csName.c_str()) == 0) csc = &c;
            if (!csc) continue;
            std::set<std::string> have;
            for (auto& pr : csc->prims) have.insert(Lower(pr.name));
            std::vector<AsmPrim> addPrims;
            std::vector<Str2File> addFiles;
            std::vector<std::string> report;
            std::vector<std::string> todo = want;
            for (size_t wi = 0; wi < todo.size(); wi++)
            {
                const std::string item = todo[wi];
                auto ic = itemCons.find(Lower(item));
                if (ic == itemCons.end()) continue; // no item container (e.g. a static cutscene model)
                const AsmContainer& src = ic->second.first;
                const AsmFile& srcAsm = itemAsms[ic->second.second];
                bool all = !src.prims.empty();
                for (auto& pr : src.prims) all = all && have.count(Lower(pr.name));
                if (all) continue; // the cutscene already has this item's files (e.g. the game's own guns)
                std::string s2, s2From;
                Str2Pack sp;
                if (!served(ContainerStr2Name(src.name), s2, s2From) || !UnpackStr2(s2, sp, err))
                {
                    report.push_back("    " + item + ": its container " + ContainerStr2Name(src.name) + " can't be read; not added");
                    continue;
                }
                auto file = [&](const std::string& n) -> const std::string* {
                    for (auto& f : sp.files)
                        if (_stricmp(f.name.c_str(), n.c_str()) == 0) return &f.data;
                    return nullptr;
                };
                unsigned bytes = 0;
                std::vector<AsmPrim> prims;
                std::vector<Str2File> files;
                bool ok = true;
                for (auto& pr : src.prims)
                {
                    if (have.count(Lower(pr.name))) continue;
                    const std::string* c = file(pr.name);
                    std::string gn = gpuTwin(pr.name);
                    const std::string* g = gn.empty() ? nullptr : file(gn);
                    int type = tableId(csAsm, 1, tableName(srcAsm, 1, pr.type));
                    if (!c || type < 0) { ok = false; break; }
                    AsmPrim np = pr;
                    np.type = (unsigned char)type;
                    np.alloc = (unsigned char)csAlloc;
                    np.group = 0;
                    np.cpu = (unsigned)c->size();
                    np.gpu = g ? (unsigned)g->size() : 0;
                    prims.push_back(np);
                    files.push_back({pr.name, *c});
                    if (g) files.push_back({gn, *g});
                    bytes += np.cpu + np.gpu;
                }
                if (!ok)
                {
                    report.push_back("    " + item + ": a file of " + src.name + " is missing or of an unknown type; not added");
                    continue;
                }
                for (auto& pr : prims) have.insert(Lower(pr.name));
                for (auto& pr : itemProps[Lower(item)]) // its default props, when it is copied in
                    if (std::find(todo.begin(), todo.end(), pr) == todo.end()) todo.push_back(pr);
                addPrims.insert(addPrims.end(), prims.begin(), prims.end());
                addFiles.insert(addFiles.end(), files.begin(), files.end());
                char buf[200];
                _snprintf(buf, sizeof(buf), "    %s: %u file(s) from %s (%s, %u KB)", item.c_str(), (unsigned)files.size(),
                    ContainerStr2Name(src.name).c_str(), s2From.c_str(), bytes / 1024);
                report.push_back(buf);
            }
            if (addPrims.empty())
            {
                for (auto& l : report) Print(log, "  cutscene items %s:\n%s\n", csName.c_str(), l.c_str());
                continue;
            }
            std::string s2name = ContainerStr2Name(csName), base, baseFrom;
            Str2Pack orig;
            if (!served(s2name, base, baseFrom) || !UnpackStr2(base, orig, err))
            {
                Print(log, "  cutscene items: %s can't be read; nothing added\n", s2name.c_str());
                continue;
            }
            Str2Pack pack = orig;
            for (auto& f : addFiles) pack.files.push_back(f);
            std::string name = GameSpelling(s2name);
            if (name.empty()) name = s2name;
            std::string out = PackStr2(pack);
            unsigned outSize = (unsigned)out.size();
            Give(step, name, std::move(out));
            extraPrims.Str(Lower(csName));
            extraPrims.Num((uint32_t)addPrims.size());
            for (auto& p : addPrims)
            {
                extraPrims.Str(p.name);
                extraPrims.Num(p.type | p.alloc << 8 | p.flags << 16 | p.ext << 24);
                extraPrims.Num(p.cpu);
                extraPrims.Num(p.gpu);
                extraPrims.Num(p.group);
            }
            {
                Print(log, "  cutscene items %s: %u file(s) added for %s (base: %s %s, %u -> %u bytes):\n",
                    csName.c_str(), (unsigned)addFiles.size(), cteName.c_str(), baseFrom.c_str(), s2name.c_str(),
                    (unsigned)base.size(), outSize);
                for (auto& l : report) Print(log, "%s\n", l.c_str());
            }
        }
    }
    step.data = extraPrims.s;
}

static void BuildCutsceneItems(Report* log)
{
    g_CutsceneExtraPrims.clear();
    std::vector<std::string> ctes;
    std::string names;
    for (auto& kv : g_In->owners)
        if (EndsWithI(kv.first, ".cte_xtbl")) { ctes.push_back(kv.first); names += kv.first + "\n"; }
    if (ctes.empty()) return;
    DWORD t0 = GetTickCount();
    Hash param = HashOf(names), made = MissingHash({"items_preload_containers.asm_pc", "items_containers.asm_pc", "cutscene_containers.asm_pc"});
    if (made)
    {
        Hasher h;
        h.Add(param);
        h.Add(made);
        param = h.Done();
    }
    const Step& s = Memo("cutscene items", param, [&](Step& step, Report* l) { AddCutsceneItems(ctes, step, l); });
    Use(s, log);
    Unpacker u(s.data);
    while (u.ok && u.p < s.data.size())
    {
        auto& prims = g_CutsceneExtraPrims[u.Str()];
        for (uint32_t n = u.Num(); n && u.ok; n--)
        {
            AsmPrim p;
            p.name = u.Str();
            uint32_t v = u.Num();
            p.type = (unsigned char)v; p.alloc = (unsigned char)(v >> 8); p.flags = (unsigned char)(v >> 16); p.ext = (unsigned char)(v >> 24);
            p.cpu = u.Num();
            p.gpu = u.Num();
            p.group = (unsigned char)u.Num();
            prims.push_back(p);
        }
    }
    PrintOnce(log, "  cutscene items: %u container(s) changed, %u ms\n", (unsigned)s.outs.size(), GetTickCount() - t0);
}

// .asm_pc files (see asm_merge.h). For every asm a mod ships, its containers
// are merged onto the game's copy of that asm. Then every container whose
// <name>.str2_pc a mod ships gets its sizes recomputed from that str2 -- in
// every asm that has the container, the game's own included (the official
// patch repeats fixed containers in a differently named
// patch_vint_doc_containers.asm_pc, so matching asm files by name alone
// wouldn't do). So a mod changing a str2 needn't ship an asm at all, and
// several mods' asm files don't hide each other. Results whose bytes differ
// from what the game would load anyway go into the merged packfile. A str2
// the loader merged or rebuilt is synced from that
// copy, and its containers are merged by primitive (asm_merge.h).
// A loose copy in the game folder or update\ (g_LooseGame) is merged like a mod's, before all mods: it used to override
// them. Without this the game would read the sizes there for a package a mod changed, and crash (a bigger one runs over
// the end of the buffer list in FUN_00dabf90, read at 0x00dac040). A package that is loose itself beats every mod's
// copy, so its container is the loose asm's or the game's, never a mod's.
// X: all an asm step uses of g_SyncStr2, the merged str2s and g_CutsceneExtraPrims: what they say about the
// containers of that asm (names: lower, one per line)
static Hash AnswerContainers(const std::string& names)
{
    Hasher h;
    for (size_t p = 0; p < names.size();)
    {
        size_t e = names.find('\n', p);
        std::string c = names.substr(p, e - p), s2 = ContainerStr2Name(c);
        p = e + 1;
        if (g_Results.str2.count(s2)) { h.Add(c); h.Add(std::string("merged")); }
        auto s = g_SyncStr2.find(s2);
        if (s == g_SyncStr2.end()) continue;
        h.Add(c);
        h.Add(s->second.from);              // says too whether it is a loose one
        h.Add((uint32_t)s->second.info.base);
        h.Add((uint32_t)s->second.info.readSize);
        for (auto& f : s->second.info.sizes) { h.Add(f.first); h.Add((uint32_t)f.second); }
        auto ex = g_CutsceneExtraPrims.find(c);
        if (ex == g_CutsceneExtraPrims.end()) continue;
        for (auto& p : ex->second)
        {
            h.Add(p.name);
            h.Add((uint32_t)(p.type | p.alloc << 8 | p.flags << 16 | p.ext << 24));
            h.Add((uint32_t)p.cpu);
            h.Add((uint32_t)p.gpu);
            h.Add((uint32_t)p.group);
        }
    }
    return h.Done();
}

static void MergeModAsm(const std::string& name, Step& step, Report* log)
{
    std::vector<InPack>& packs = *g_In->packs;
    const OwnerList* own = Owners(Lower(name));
    std::string gameCopy, gameFrom, err;
    bool haveGame = ReadGameCopy(name, gameCopy, gameFrom);

    std::vector<std::string> datas;
    std::vector<AsmSource> sources;
    std::vector<DWORD> sourceMods;
    std::string modNames;
    if (own)
    {
        datas.resize(own->size());
        bool ok = true;
        for (size_t k = 0; k < own->size() && ok; k++)
            ok = packs[(*own)[k].first].Read((*own)[k].second, datas[k], err);
        for (size_t k = 0; k < own->size(); k++)
        {
            sources.push_back({SourceLabel(*own, k), &datas[k]});
            sourceMods.push_back((*own)[k].first);
        }
        if (!ok)
        {
            Print(log, "  %s: can't read a mod's copy (%s), using %s's copy\n", name.c_str(), err.c_str(), sources[0].label.c_str());
            return;
        }
    }
    std::string looseData;
    auto looseFile = g_LooseGame.find(Lower(name));
    const bool loose = looseFile != g_LooseGame.end();
    Note('Q', Lower(name), AnswerLooseGame(Lower(name)));
    AsmFile looseAsm;
    if (loose)
    {
        looseData = ReadWholeFile(g_GameDir + looseFile->second);
        if (!ParseAsm(looseData, looseAsm, err))
        {
            Print(log, "  WARNING: the loose %s can't be read (%s). It overrides every packfile, so containers and sizes of mods are missing in the game\n",
                looseFile->second.c_str(), err.c_str());
            return;
        }
    }
    // What the game would load without this step.
    const std::string& wouldLoad = loose ? looseData : own ? datas[0] : gameCopy;

    // XML entries of a mod come right after its .asm_pc, generated ones after all mods.
    std::vector<ExtraAsm> extra = ExtraAsms(name, log);
    for (auto& e : extra)
    {
        size_t at = 0;
        while (at < sources.size() && sourceMods[at] <= e.mod) at++;
        sources.insert(sources.begin() + at, {e.label, &e.data});
        sourceMods.insert(sourceMods.begin() + at, e.mod);
    }
    if (loose) sources.insert(sources.begin(), {"the loose " + looseFile->second, &looseData});
    if (sources.empty() && !haveGame) return;
    for (auto& s : sources) modNames += (modNames.empty() ? "" : ", ") + s.label;

    AsmFile a;
    std::vector<std::string> report;
    bool ok = !sources.empty() ? MergeAsm(haveGame ? &gameCopy : nullptr, sources, a, report, err, &g_Results.str2)
                               : ParseAsm(gameCopy, a, err);
    if (!ok)
    {
        Print(log, "  %s can't be merged (%s), using %s's copy\n", name.c_str(), err.c_str(),
            loose ? "the game folder" : own ? SourceLabel(*own, 0).c_str() : "the game");
        // which merged str2s MergeAsm was told about isn't noted here, so the next start tries again
        step.failedRead = !sources.empty();
        return;
    }
    std::string names;
    for (auto& c : a.containers) names += Lower(c.name) + "\n";
    Note('X', names, AnswerContainers(names));
    AsmFile gameAsm;
    if (haveGame) ParseAsm(gameCopy, gameAsm, err);
    for (auto& c : a.containers)
    {
        auto s = g_SyncStr2.find(ContainerStr2Name(c.name));
        if (s == g_SyncStr2.end()) continue;
        if (s->second.loose)
            for (const AsmFile* f : {&looseAsm, &gameAsm})
            {
                auto same = std::find_if(f->containers.begin(), f->containers.end(), [&](const AsmContainer& x) { return _stricmp(x.name.c_str(), c.name.c_str()) == 0; });
                if (same == f->containers.end() || !std::equal(f->tables, f->tables + 3, a.tables)) continue;
                c = *same;
                break;
            }
        auto ex = g_CutsceneExtraPrims.find(Lower(c.name)); // BuildCutsceneItems' appended files
        if (ex != g_CutsceneExtraPrims.end() && !s->second.loose)
        {
            int added = 0;
            for (auto& np : ex->second)
            {
                bool have = false;
                for (auto& pr : c.prims) have = have || _stricmp(pr.name.c_str(), np.name.c_str()) == 0;
                if (have) continue;
                c.prims.push_back(np);
                c.sizes.push_back({np.cpu, np.gpu});
                added++;
            }
            if (added)
            {
                char buf[128];
                _snprintf(buf, sizeof(buf), "    container '%s': %d cutscene item primitive(s) appended", c.name.c_str(), added);
                report.push_back(buf);
            }
        }
        SyncResult r = SyncContainer(c, s->second.info);
        if (r == SYNC_UPDATED)
            report.push_back("    container '" + c.name + "' sizes updated from " + s->second.from + " " + s->first);
        else if (r == SYNC_NOT_APPLICABLE)
            report.push_back("    container '" + c.name + "': its files aren't all in " + s->second.from + " " + s->first + ", sizes left as they are");
    }
    std::string out = BuildAsm(a);
    if (out == wouldLoad)
    {
        if (!sources.empty())
            Print(log, "  %s from %s: nothing to merge or sync, %s's copy used as is\n", name.c_str(), modNames.c_str(), sources[0].label.c_str());
        for (const std::string& line : report)
            if (line.find("CONFLICT") != std::string::npos) Print(log, "%s\n", line.c_str());
        return;
    }
    Print(log, "  merged %s from %s (against the game's copy from %s):\n", name.c_str(),
        modNames.empty() ? "no mod -- container sizes only" : modNames.c_str(), haveGame ? gameFrom.c_str() : "nowhere -- new file");
    for (const std::string& line : report) Print(log, "%s\n", line.c_str());
    if (loose) Print(log, "    the game reads this copy instead of the loose %s\n", looseFile->second.c_str());
    Give(step, name, std::move(out));
}

static void BuildMergedAsms(Report* log)
{
    std::map<std::string, std::string> asmNames; // lower -> as spelled
    std::map<std::string, std::string> fromXml;
    for (auto& kv : g_In->owners)
    {
        const auto& top = kv.second[0];
        const std::string& name = (*g_In->packs)[top.first].entries[top.second].name;
        if (EndsWithI(name, ".asm_pc")) asmNames[kv.first] = name;
        if (EndsWithI(name, ASM_XML)) fromXml[kv.first.substr(0, kv.first.size() - strlen(ASM_XML)) + ".asm_pc"] = name.substr(0, name.size() - strlen(ASM_XML)) + ".asm_pc";
    }
    for (auto& x : fromXml)
    {
        std::string game = asmNames.count(x.first) ? "" : SpellingInGame(x.first);
        asmNames.emplace(x.first, game.empty() ? x.second : game);
    }
    if (asmNames.empty() && g_SyncStr2.empty()) return;

    DWORD t0 = GetTickCount();
    // game asm files holding a container of one of these str2s
    if (!g_SyncStr2.empty())
        EachGameContainer([&](const std::string& name, const std::string& str2, const std::string& file) {
            if (file.empty() && g_SyncStr2.count(str2)) asmNames.emplace(Lower(name), name);
        });
    // loose asm files that hold one of them where the game's copy of that asm doesn't
    for (auto& f : g_LooseGame)
    {
        AsmFile a;
        std::string err;
        if (!EndsWithI(f.first, ".asm_pc") || asmNames.count(f.first) || !ParseAsm(ReadWholeFile(g_GameDir + f.second), a, err)) continue;
        for (auto& c : a.containers)
            if (g_SyncStr2.count(ContainerStr2Name(c.name)))
            {
                std::string game = SpellingInGame(f.first);
                asmNames.emplace(f.first, game.empty() ? FileNameOf("\\" + f.second) : game);
                break;
            }
    }
    for (auto& m : g_MissingContainers) asmNames.emplace(m.first, m.first);
    for (auto& an : asmNames)
        Use(Memo("containers " + an.first, MissingHash({an.first.c_str()}), [&](Step& s, Report* l) { MergeModAsm(an.second, s, l); }), log);
    PrintOnce(log, "  asm merge/size sync took %u ms\n", GetTickCount() - t0);
}

// Localized strings (see strings_merge.h). Mods add or change them with
// string tables (.le_strings) and with plain-text strings files:
// *.strings.txt inside their packfiles and loose mods\strings\*.txt. The game
// has no free table slot, so everything is merged into the game's own tables,
// language by language:
// - A mod's table counts only with the texts that differ from the game's.
//   Those it leaves out are kept, so a table may be partial. Tables of several
//   mods are combined by string id; the first in priority order wins.
// - Strings files come on top of all tables, whichever mod has them: loose
//   ones first, then those in packfiles in priority order; the first
//   definition of a key per language wins. A text without a [lang] section is
//   for the language in the file name (foo_de.strings.txt), or for every one.
// - A string the game has is replaced in the table where the game finds it
//   (the first hit in load order). A new one stays in the table a mod has it
//   in, or goes into static_<lang> when the game loads no table of that name.
// - A language that would have no text for a new string gets the US one: the
//   game shows the raw key otherwise. Its own texts stay.
// A game table a mod has a copy of is written even if nothing in it differs
// from the game's: the game would take the mod's file, which may be partial or
// damaged. Only when that file already is the result it is used as it is.
static const char* const STRING_TABLES[] = {"static", "hud", "activity", "diversion", "mission", "menu", "multiplayer",
    "customize", "subtitle", "platform_pc", "patch0", "dlc1", "dlc2", "dlc3"}; // the game's load (= lookup) order
static const int STRING_TABLE_COUNT = sizeof(STRING_TABLES) / sizeof(*STRING_TABLES);
static const char* const STRINGS_SUFFIX = ".strings.txt";
static const char* const STRING_TABLE = ".le_strings";

static std::string Ascii(const std::u16string& s, size_t max = 60)
{
    std::string u = Utf16ToUtf8(s);
    for (char& c : u) if (c == '\n' || c == '\r') c = ' ';
    return u.size() > max ? u.substr(0, max) + "..." : u;
}

struct StringFile { int mod, entry; std::string label; };   // mod -1: g_Setup.strings[entry]

// "de" of foo_de, "" when the name doesn't end like that
static std::string NameLanguage(const std::string& lowerName)
{
    size_t n = lowerName.size();
    bool has = n > 3 && lowerName[n - 3] == '_' && isalpha((unsigned char)lowerName[n - 2]) && isalpha((unsigned char)lowerName[n - 1]);
    return has ? lowerName.substr(n - 2) : "";
}

// a mod's .le_strings
struct ModTable
{
    const StringFile* file;
    std::string lang;
    int table;                      // in STRING_TABLES when it is a copy of a game table, else -1
    bool usable;
    bool regular;                   // laid out like the game's, each text once
    std::unordered_map<uint32_t, std::u16string> texts;
};

// what the game loads for one language
struct GameTables
{
    LeStrings tables[STRING_TABLE_COUNT];
    std::string from[STRING_TABLE_COUNT];                               // packfile, "" = not there
    std::unordered_map<uint32_t, std::pair<int, size_t>> where;         // id -> table, entry: the lookup's hit
    const std::u16string* Find(uint32_t id) const
    {
        auto i = where.find(id);
        return i == where.end() ? nullptr : &tables[i->second.first].entries[i->second.second].second;
    }
};

struct TableText { const std::u16string* text; const ModTable* from; };
typedef std::map<uint32_t, TableText> TableTexts;

static void MergeStrings(const std::vector<StringFile>& sources, const std::vector<StringFile>& tableFiles, Step& step, Report* log)
{
    std::vector<InPack>& packs = *g_In->packs;

    // the game's table files (lower name -> as spelled) and languages
    std::map<std::string, std::string> spelled;
    for (const InPack& p : GamePacks())     // g_Setup.game is in the step's param
        for (auto& e : p.entries)
            if (EndsWithI(e.name, STRING_TABLE)) spelled.emplace(Lower(e.name), e.name);
    std::vector<std::string> langs;         // the game loads: those of static
    std::string langList;
    std::set<std::string> inNames;          // of any table, also JP and SK
    for (auto& s : spelled)
    {
        inNames.insert(NameLanguage(s.first.substr(0, s.first.size() - strlen(STRING_TABLE))));
        if (s.first.compare(0, 7, "static_") == 0 && s.first.size() == 7 + 2 + 11)
        {
            langs.push_back(s.first.substr(7, 2));
            langList += (langList.empty() ? "" : " ") + langs.back();
        }
    }
    auto hasLang = [&](const std::string& lang) { return std::find(langs.begin(), langs.end(), lang) != langs.end(); };
    auto tableFile = [](int table, const std::string& lang) { return std::string(STRING_TABLES[table]) + "_" + lang + STRING_TABLE; };

    std::vector<StringDef> defs;
    std::vector<int> defMod;                // of each: StringFile::mod
    std::vector<std::string> warnings, files;
    // the language of foo_de.strings.txt, mods\strings\foo_de.txt; "" = none in the name
    auto fileLang = [&](const StringFile& s)
    {
        std::string n = Lower(s.mod < 0 ? s.label : packs[s.mod].entries[s.entry].name);
        n.resize(n.size() - strlen(EndsWithI(n, STRINGS_SUFFIX) ? STRINGS_SUFFIX : ".txt"));
        std::string lang = NameLanguage(n);
        if (lang == "en") lang = "us";
        if (lang.empty() || inNames.count(lang)) return lang;
        warnings.push_back("    NOTE: " + s.label + ": the game has no language \"" + lang + "\", its texts are for every language");
        return std::string();
    };
    for (const StringFile& s : sources)
    {
        std::string text, err;
        if (s.mod < 0)
        {
            const std::string& path = g_Setup.strings[s.entry].path;
            text = ReadWholeFile(path);
            Note('L', path, HashOf(text));
            FileId id;
            if (text.empty() && (!GetFileId(path, id) || id.size)) { g_ReadTrouble = step.failedRead = true; continue; }
        }
        files.push_back(s.label);
        if (s.mod >= 0 && !packs[s.mod].Read(s.entry, text, err))
        {
            warnings.push_back("    " + files.back() + ": can't read (" + err + ")");
            continue;
        }
        ParseStringsText(text, files.back(), fileLang(s), defs, warnings);
        defMod.resize(defs.size(), s.mod);
    }
    if (files.empty() && tableFiles.empty()) return;

    // first definition per (language, hash) wins
    std::map<std::pair<std::string, uint32_t>, size_t> chosen;
    std::map<uint32_t, std::string> keyOf; // hash -> key (first seen)
    for (size_t i = 0; i < defs.size(); i++)
    {
        const StringDef& d = defs[i];
        auto k = keyOf.find(d.hash);
        if (k == keyOf.end()) keyOf[d.hash] = d.key;
        else if (_stricmp(k->second.c_str(), d.key.c_str()) != 0)
            warnings.push_back("    HASH COLLISION: '" + d.key + "' (" + d.source + ") and '" + k->second +
                               "' have the same string id; the game can't tell them apart, '" + d.key + "' skipped");
        if (k != keyOf.end() && _stricmp(k->second.c_str(), d.key.c_str()) != 0) continue;
        auto c = chosen.find({d.lang, d.hash});
        if (c == chosen.end()) chosen[{d.lang, d.hash}] = i;
        else if (defs[c->second].text != d.text)
            warnings.push_back("    CONFLICT " + d.key + (d.lang.empty() ? "" : " [" + d.lang + "]") + ": " +
                               defs[c->second].source + " wins over " + d.source);
    }

    auto noLang = [&](const std::string& what, const std::string& lang) {
        warnings.push_back("    " + what + ": the game has no [" + lang + "] strings (has " + langList + "), ignored");
    };
    const std::string refLang = hasLang("us") ? "us" : langs.empty() ? "" : langs[0];
    for (auto& c : chosen)
        if (!c.first.first.empty() && !hasLang(c.first.first)) noLang(defs[c.second].source, c.first.first);

    // the mods' tables
    std::vector<ModTable> modTables;
    for (const StringFile& f : tableFiles)
    {
        std::string name = Lower(packs[f.mod].entries[f.entry].name), data, err;
        std::string base = name.substr(0, name.size() - strlen(STRING_TABLE));
        const std::string lang = NameLanguage(base);
        if (lang.empty())
        {
            warnings.push_back("    WARNING: " + f.label + " ignored: the name must end in _us, _de or another language");
            continue;
        }
        ModTable t = {&f, lang, -1, false, false};
        for (int i = 0; i < STRING_TABLE_COUNT; i++)
            if (base.compare(0, base.size() - 3, STRING_TABLES[i]) == 0 && spelled.count(name)) t.table = i;
        if (!hasLang(t.lang)) { noLang(f.label, t.lang); continue; }
        if (t.table < 0 && spelled.count(name))
        {
            warnings.push_back("    NOTE: " + f.label + " ignored: the game never loads its own table of that name");
            continue;
        }
        LeStrings parsed;
        if (packs[f.mod].Read(f.entry, data, err) && ParseLeStrings(data, parsed, err))
        {
            t.usable = true;
            t.regular = BuildLeStrings(parsed) == data;
            for (auto& e : parsed.entries) t.texts[e.first] = std::move(e.second);
            t.regular = t.regular && t.texts.size() == parsed.entries.size();
        }
        else warnings.push_back("    WARNING: " + f.label + " can't be used: " + err);
        modTables.push_back(std::move(t));
    }

    std::vector<std::string> report;
    auto readGame = [&](const std::string& lang)
    {
        GameTables g;
        for (int i = 0; i < STRING_TABLE_COUNT; i++)
        {
            std::string name = tableFile(i, lang), data, err, from;
            if (!spelled.count(name)) continue;
            LeStrings& t = g.tables[i];
            if (!ReadGameCopy(name, data, from) || !ParseLeStrings(data, t, err))
            {
                report.push_back("    can't read the game's " + name + ", nothing merged into it");
                t = LeStrings();
                continue;
            }
            g.from[i] = from;
            for (size_t e = 0; e < t.entries.size(); e++) g.where.emplace(t.entries[e].first, std::make_pair(i, e));
        }
        return g;
    };

    auto named = [&](uint32_t id) {
        auto k = keyOf.find(id);
        char t[20];
        _snprintf(t, sizeof(t), "id %08X", id);
        return k != keyOf.end() ? k->second : std::string(t);
    };
    const int SHOWN = 20;                   // conflicts named one by one, per pair of files
    std::map<std::pair<std::string, std::string>, int> conflicts;
    auto conflict = [&](const std::string& what, const std::string& winner, const std::string& loser, const std::u16string& a, const std::u16string& b) {
        if (++conflicts[{winner, loser}] <= SHOWN)
            report.push_back("    CONFLICT " + what + ": " + winner + " wins over " + loser + ", \"" + Ascii(a) + "\" over \"" + Ascii(b) + "\"");
    };

    // what the mods' tables of a language change and add
    auto modTexts = [&](const std::string& lang, const GameTables& g)
    {
        TableTexts all;
        for (const ModTable& t : modTables)
        {
            if (!t.usable || t.lang != lang) continue;
            unsigned changed = 0, added = 0, same = 0, left = 0;
            std::unordered_map<uint32_t, const std::u16string*> own;    // the game's table of that name
            if (t.table >= 0)
                for (auto& e : g.tables[t.table].entries)
                {
                    own[e.first] = &e.second;
                    left += !t.texts.count(e.first);
                }
            std::map<uint32_t, const std::u16string*> sorted;
            for (auto& e : t.texts) sorted[e.first] = &e.second;
            for (auto& e : sorted)
            {
                const std::u16string* hit = g.Find(e.first);
                auto o = own.find(e.first);
                if ((hit && *hit == *e.second) || (o != own.end() && *o->second == *e.second)) { same++; continue; }
                (hit ? changed : added)++;
                auto w = all.emplace(e.first, TableText{e.second, &t});
                if (!w.second && *w.first->second.text != *e.second)
                    conflict(named(e.first), w.first->second.from->file->label, t.file->label, *w.first->second.text, *e.second);
            }
            report.push_back("    " + t.file->label + ": " + std::to_string(changed) + " text(s) changed, " + std::to_string(added) + " new, " +
                             std::to_string(same) + " as in the game" + (left ? ", " + std::to_string(left) + " of the game's not in it, kept" : ""));
        }
        return all;
    };

    int tablesWritten = 0;
    std::set<size_t> told;                  // definitions whose conflict with a table is in the log
    std::map<const ModTable*, unsigned> noUs;
    GameTables us;
    TableTexts usTexts;
    if (!langs.empty())
    {
        us = readGame(refLang);
        usTexts = modTexts(refLang, us);
    }
    for (const std::string& lang : langs)
    {
        const bool ref = lang == refLang;
        GameTables other;
        TableTexts otherTexts;
        if (!ref)
        {
            other = readGame(lang);
            otherTexts = modTexts(lang, other);
        }
        GameTables& g = ref ? us : other;
        const TableTexts& texts = ref ? usTexts : otherTexts;

        std::set<uint32_t> ids;
        for (auto& k : keyOf) ids.insert(k.first);
        for (auto& t : texts) ids.insert(t.first);
        for (auto& t : usTexts) ids.insert(t.first);
        struct Change { uint32_t id; const std::u16string* text; const StringDef* def; };
        std::vector<Change> changes[STRING_TABLE_COUNT];
        for (uint32_t id : ids)
        {
            Change c = {id};
            int table = 0;                  // static, when nothing else says where
            auto t = texts.find(id);
            auto d = chosen.find({lang, id});
            if (d == chosen.end()) d = chosen.find({std::string(), id});
            const ModTable* from = nullptr;
            if (d != chosen.end())
            {
                c.def = &defs[d->second];
                c.text = &c.def->text;
                if (t != texts.end() && *t->second.text != *c.text && t->second.from->file->mod != defMod[d->second] && told.insert(d->second).second)
                    conflict(c.def->key, c.def->source, t->second.from->file->label, *c.text, *t->second.text);
            }
            else if (t != texts.end())
            {
                c.text = t->second.text;
                from = t->second.from;
                if (!ref && !g.Find(id) && !us.Find(id) && !usTexts.count(id) && !chosen.count({refLang, id})) noUs[from]++;
            }
            else if (g.Find(id)) continue;
            else if (d = chosen.find({refLang, id}); d != chosen.end())
            {
                c.def = &defs[d->second];
                c.text = &c.def->text;
            }
            else
            {
                t = usTexts.find(id);
                if (t == usTexts.end()) continue;
                c.text = t->second.text;
                from = t->second.from;
            }
            if (const std::u16string* now = g.Find(id))
            {
                if (*now == *c.text) continue;
                table = g.where[id].first;
            }
            else if (auto u = us.where.find(id); u != us.where.end() && !g.from[u->second.first].empty()) table = u->second.first;
            else if (from && from->table >= 0 && !g.from[from->table].empty()) table = from->table;
            changes[table].push_back(c);
        }

        for (int i = 0; i < STRING_TABLE_COUNT; i++)
        {
            const ModTable* copy = nullptr; // the mod's file the game would take
            bool twice = false;             // in that mod: which one it takes isn't known
            for (auto& t : modTables)
                if (t.table == i && t.lang == lang)
                {
                    if (!copy) copy = &t;
                    else twice = twice || t.file->mod == copy->file->mod;
                }
            if ((changes[i].empty() && !copy) || g.from[i].empty()) continue;
            LeStrings& t = g.tables[i];
            int added = 0, replaced = 0;
            for (const Change& c : changes[i])
            {
                auto at = g.where.find(c.id);
                std::string what = "  (new, " + std::string(STRING_TABLES[i]) + ")";
                if (at == g.where.end()) { t.entries.push_back({c.id, *c.text}); added++; }
                else
                {
                    std::u16string& old = t.entries[at->second.second].second;
                    what = "  (replaces \"" + Ascii(old) + "\" in " + STRING_TABLES[i] + ")";
                    old = *c.text;
                    replaced++;
                }
                if (ref && c.def) report.push_back("    " + c.def->key + " = \"" + Ascii(*c.text) + "\"" + what);
            }
            const std::string& name = spelled[tableFile(i, lang)];
            if (copy && copy->regular && !twice && copy->texts.size() == t.entries.size() &&
                std::all_of(t.entries.begin(), t.entries.end(), [&](const std::pair<uint32_t, std::u16string>& e) {
                    auto m = copy->texts.find(e.first);
                    return m != copy->texts.end() && m->second == e.second;
                }))
            {
                if (ref) report.push_back("    " + copy->file->label + " used as it is");
                continue;
            }
            Give(step, name, BuildLeStrings(t));
            tablesWritten++;
            if (ref) report.push_back("    -> " + name + " from " + g.from[i] + ": " + std::to_string(added) + " new, " + std::to_string(replaced) + " replaced");
        }
    }
    for (auto& c : conflicts)
        if (c.second > SHOWN)
            report.push_back("    CONFLICT " + std::to_string(c.second - SHOWN) + " more text(s): " + c.first.first + " wins over " + c.first.second);
    for (auto& t : modTables)
        if (noUs.count(&t))
            report.push_back("    NOTE: " + std::to_string(noUs[&t]) + " new text(s) of " + t.file->label + " have no " + refLang +
                             " text: languages without one show the key instead");

    {
        if (!files.empty())
        {
            Print(log, "  strings: %zu definition(s) from %zu file(s):", defs.size(), files.size());
            for (auto& f : files) Print(log, " %s", f.c_str());
            Print(log, "\n");
        }
        if (!tableFiles.empty()) Print(log, "  strings: %zu string table(s) of mods:\n", tableFiles.size());
        for (auto& w : warnings) Print(log, "%s\n", w.c_str());
        for (auto& r : report) Print(log, "%s\n", r.c_str());
        Print(log, "  strings: %d table file(s) written for %zu language(s) (details above for '%s')\n",
                tablesWritten, langs.size(), refLang.c_str());
    }
}

static void BuildMergedStrings(Report* log)
{
    std::vector<InPack>& packs = *g_In->packs;
    std::vector<StringFile> sources, tables;
    Hasher all;
    all.Add(g_Setup.game);
    for (size_t i = 0; i < g_Setup.strings.size(); i++) sources.push_back({-1, (int)i, "strings\\" + FileNameOf(g_Setup.strings[i].path)});
    for (size_t m = 0; m < packs.size(); m++)
        for (int i = 0; i < (int)packs[m].entries.size(); i++)
        {
            const std::string& n = packs[m].entries[i].name;
            bool table = EndsWithI(n, STRING_TABLE);
            if (!table && !EndsWithI(n, STRINGS_SUFFIX)) continue;
            int nth = 1, total = 0; // same-named copies (from subfolders) each count, "#n" in messages
            for (int j = 0; j < (int)packs[m].entries.size(); j++)
                if (_stricmp(packs[m].entries[j].name.c_str(), n.c_str()) == 0) { total++; if (j < i) nth++; }
            (table ? tables : sources).push_back({(int)m, i, std::string(g_ModPackfiles[m].baseName) + ":" + n + (total > 1 ? " #" + std::to_string(nth) : "")});
        }
    if (sources.empty() && tables.empty()) return;
    for (auto& s : sources) all.Add(s.label);
    for (auto& t : tables) all.Add(t.label);
    DWORD t0 = GetTickCount();
    Use(Memo("strings", all.Done(), [&](Step& step, Report* l) { MergeStrings(sources, tables, step, l); }), log);
    PrintOnce(log, "  strings took %u ms\n", GetTickCount() - t0);
}

// What the merge gave besides the packfile, for LimitAdjuster and the next start.
static NeedList g_Needs;
static NameLists g_Names;

// ---- without LimitAdjuster: the mods must fit into the game's own room -----------------------
// Only the packfile count is raised then. Three things keep the game's size, and going over any of them
// would break the boot (the game's own packfiles mount after the mods):
//   packfile pool   every permanent packfile's directory and names, each 16-byte aligned (FUN_00dde870).
//                   The game's own use is read from its packfiles: 642 KB of 736, so about 110 KB are
//                   free = some 2,000 mod files.
//   files           32768 entries; the count below is on the safe side (every pack in the cache folder,
//                   also those that are mounted for a moment only, + misc_tables' second copy)
//   interface gpu   textures added to interface-backend / ui_bms_dlc_al and mods' own ui_bms_*.peg
// SelectMods goes through the mods in priority order and takes every pack that still fits, so with too
// many mods the last ones are left out. That happens before the merge, so merged files
// never name anything from a pack that isn't there. The merged packfile lists every merged file a second
// time: tables (.xtbl) are always merged, so they count twice from the start; what else ends up there is
// known only after the merge, and if that is too much, the selection is made again with the excess set aside.
static FreeRoom g_Free;                    // left for mods in the game's own limits (no adjuster)
static DWORD g_SetAside = 0;               // pool bytes the merged packfile took too many in the round before
static std::vector<ModPackfile> g_AllMods; // every usable mod, priority order

// the game's packfiles that stay mounted (table 0x012f8c30, phase bits 1 / 2 / 4); + dlc*.vpp_pc
static bool StaysMounted(const std::string& name)
{
    static const char* const names[] = {
        "voices", "startup", "shaders", "misc_tables", "misc", "interface_startup", "decals", "effects", "items",
        "vehicles_preload", "vehicles", "sound_turbo", "skybox", "interface", "cutscene_sounds", "customize_item",
        "cutscenes", "customize_player", "cutscene_tables", "sounds_common", "characters", "sounds",
        "patch_uncompressed", "patch_compressed"};
    if (_strnicmp(name.c_str(), "dlc", 3) == 0) return true;
    for (const char* n : names)
        if (_stricmp(name.c_str(), (std::string(n) + ".vpp_pc").c_str()) == 0) return true;
    return false;
}

// what a mounted packfile takes of the pool; names and directory apart, each up to 16 bytes of alignment
static DWORD PoolBytes(DWORD dirBytes) { return dirBytes + 0x20; }

static void ReadFreeRoom()
{
    DWORD files = 0, pool = 0;
    for (auto& name : ListNames("packfiles\\pc\\cache\\", "*.vpp_pc"))
    {
        FILE* f = fopen((std::string(g_GameDir) + "packfiles\\pc\\cache\\" + name).c_str(), "rb");
        if (!f) { g_ReadTrouble = true; continue; }
        DWORD hdr[0x5A];
        if (fread(hdr, 1, sizeof hdr, f) == sizeof hdr && hdr[0] == VPP_MAGIC)
        {
            files += hdr[0x154 / 4] * (_stricmp(name.c_str(), "misc_tables.vpp_pc") == 0 ? 2 : 1);
            if (StaysMounted(name)) pool += PoolBytes(hdr[0x15C / 4] + hdr[0x160 / 4]);
        }
        fclose(f);
    }
    g_Free.files = g_MaxRoom.files > files ? g_MaxRoom.files - files : 0;
    g_Free.pool = g_MaxRoom.pool > pool + 0x10 ? g_MaxRoom.pool - pool - 0x10 : 0;
    g_Free.interfaceGpu = g_MaxRoom.interfaceGpu >= INTERFACE_GPU_VANILLA ? g_MaxRoom.interfaceGpu - INTERFACE_GPU_VANILLA + INTERFACE_GPU_SPARE : 0;
}

// a peg that takes room in the interface gpu pool (InterfaceGpuPegGrowth, g_ModInterfacePegs)
static bool IsInterfacePeg(const std::string& name)
{
    return EndsWithI(name, ".cpeg_pc") &&
           (_strnicmp(name.c_str(), "ui_bms_", 7) == 0 || _stricmp(name.c_str(), "interface-backend.cpeg_pc") == 0);
}

static void ResetInterfaceTextures()
{
    g_InterfaceGpuGrowth = 0;
    g_ModInterfacePegs.clear();
}

// interface texture bytes the packs selected so far (g_ModPackfiles) add together, counted by merging just those pegs
static DWORD InterfaceTextureBytes(std::vector<InPack>& packs)
{
    MergeInputs in = {&packs};
    for (DWORD m = 0; m < g_ModPackfileCount; m++)
        for (int i = 0; i < (int)packs[m].entries.size(); i++)
        {
            const std::string& n = packs[m].entries[i].name;
            if (IsInterfacePeg(n) || (EndsWithI(n, ".gpeg_pc") && IsInterfacePeg(n.substr(0, n.size() - 7) + "cpeg_pc")))
                in.owners[Lower(n)].push_back({m, i});
        }
    g_In = &in;
    Step s;                             // not kept
    for (auto& kv : in.owners)
        if (IsInterfacePeg(kv.first))
            MergeModPeg(kv.second, packs[kv.second[0].first].entries[kv.second[0].second].name, s, nullptr);
    g_In = nullptr;
    return s.interfaceBytes;
}

// g_AllMods -> g_ModPackfiles: every pack, in priority order, that fits with those before it
static void SelectMods(Report* log)
{
    std::vector<InPack> packs;
    std::set<std::string> tables;      // merged once each, however many mods have them
    DWORD files = 0, pool = PoolBytes(g_SetAside), textures = 0, out = 0;
    g_ModPackfileCount = 0;
    for (const ModPackfile& m : g_AllMods)
    {
        DWORD poolLeft = g_Free.pool > pool ? g_Free.pool - pool : 0;
        std::string why, err;
        char text[200];
        InPack pack;
        std::vector<std::string> newTables;
        DWORD need = PoolBytes(m.dirBytes);
        bool peg = false;
        if (pack.OpenAs(ModPackKey(m.baseName), m.path, err))
            for (auto& e : pack.entries)
            {
                peg = peg || IsInterfacePeg(e.name);
                if (!EndsWithI(e.name, ".xtbl") || !tables.insert(Lower(e.name)).second) continue;
                newTables.push_back(Lower(e.name));
                need += 24 + (DWORD)e.name.size() + 1;
            }
        if (need > poolLeft)
        {
            _snprintf(text, sizeof text, "the list of its %u files takes %u bytes of the game's packfile pool, %u are left",
                      m.numFiles, need, poolLeft);
            why = text;
        }
        else if (files + m.numFiles > g_Free.files)
        {
            _snprintf(text, sizeof text, "%u files, the game has room for %u more", m.numFiles, g_Free.files - files);
            why = text;
        }
        else
        {
            g_ModPackfiles[g_ModPackfileCount++] = m;
            packs.push_back(std::move(pack));
            DWORD now = peg ? InterfaceTextureBytes(packs) : textures;
            if (now > g_Free.interfaceGpu && now > textures)
            {
                _snprintf(text, sizeof text, "its interface textures take %u KB, the game has room for %u KB more",
                          (now - textures + 1023) / 1024, g_Free.interfaceGpu > textures ? (g_Free.interfaceGpu - textures) / 1024 : 0);
                why = text;
                g_ModPackfileCount--;
                packs.pop_back();
            }
            else
            {
                files += m.numFiles;
                pool += need;
                textures = now;
            }
        }
        if (why.empty()) continue;
        for (auto& t : newTables) tables.erase(t);
        out++;
        Print(log, "  LEFT OUT %s: %s\n", m.baseName, why.c_str());
    }
    for (auto& p : packs) p.Remember();
    if (out)
        Print(log, "  %u of %u mod packfiles LEFT OUT: the game has no room for them. LimitAdjuster.asi makes room for all.\n",
                out, (unsigned)g_AllMods.size());
}

// The merged packfile's directory next to the selected mods. false = doesn't fit: select and merge again.
static bool MergedFits(Report* log)
{
    DWORD dirBytes = 0, pool = 0;
    for (auto& f : g_Results.list) dirBytes += 24 + (DWORD)f.first.size() + 1;
    for (DWORD i = 0; i < g_ModPackfileCount; i++) pool += PoolBytes(g_ModPackfiles[i].dirBytes);
    if (g_Results.list.empty() || g_ModPackfileCount == 0 || pool + PoolBytes(dirBytes) <= g_Free.pool) return true;
    DWORD over = pool + PoolBytes(dirBytes) - g_Free.pool;
    g_SetAside += over;                // grows with every round, so this ends (at the latest with no mod left)
    Print(log, "  the merged packfile's own file list (%u bytes) is %u bytes too big: chosen and merged again\n", dirBytes, over);
    return false;
}

// The game reads a file in a compressed packfile only whole and in one go. It streams packages and reads sound banks
// in pieces, so those fail unless a merge step put them into the (uncompressed) merged packfile. (Banks that are in
// soundboot.vpp_pc may still work: SoundbootMidHook unpacks them.) The game itself ships banks of up to 516 bytes compressed.
static void WarnCompressed(Report* log)
{
    const std::vector<InPack>& packs = *g_In->packs;
    std::map<DWORD, std::vector<std::string>> bad; // mod -> files
    for (auto& kv : g_In->owners)
    {
        DWORD m = kv.second[0].first;
        const VppEntry& e = packs[m].entries[kv.second[0].second];
        bool bank = EndsWithI(e.name, "bnk_pc") && e.size > 516; // .bnk_pc, .mbnk_pc
        if (packs[m].flags & 1 && (bank || EndsWithI(e.name, ".str2_pc")) && !g_Results.Find(kv.first)) bad[m].push_back(e.name);
    }
    for (auto& kv : bad)
    {
        Print(log, "  WARNING: %s is a compressed packfile: the game may not be able to read these %u of its files. Pack this mod again without compressing it (Gibbed's -c).\n",
                g_ModPackfiles[kv.first].baseName, (unsigned)kv.second.size());
        for (size_t i = 0; i < kv.second.size() && i < 10; i++) Print(log, "    %s\n", kv.second[i].c_str());
        if (kv.second.size() > 10) Print(log, "    ... and %u more\n", (unsigned)kv.second.size() - 10);
    }
}

static std::string NeedStep(const std::string& id, const std::string& param, const NeedRun& run, Report* log)
{
    const Step& s = Memo("needs: " + id, HashOf(param), [&](Step& step, Report* l) { run(step.data, l); });
    if (log) log->Add(s.log);
    return s.data;
}

static bool g_OldPackHere;      // the previous merged packfile is the one in the cache folder in use

// done by BuildMergedStrings and BuildMergedAsms, all copies together
static bool MergedLater(const std::string& name)
{
    return EndsWithI(name, STRINGS_SUFFIX) || EndsWithI(name, STRING_TABLE) || EndsWithI(name, ASM_XML);
}

// Merges what the mods in g_In ship into g_Results and writes the packfile.
// false = it doesn't fit next to the mods (only without LimitAdjuster): select again
static bool MergeAll(Report* log)
{
    std::vector<InPack>& packs = *g_In->packs;
    g_Results = Results();
    ResetInterfaceTextures();
    for (auto& s : g_Records.steps) s.second->used = false;
    g_StepsDone = g_StepsKept = 0;
    for (auto& kv : g_In->owners)
    {
        // Every mod .xtbl is merged onto the game's copy -- even when only
        // one mod has it -- so mods may ship partial tables (just their new
        // or changed entries/fields) without wiping the rest. .asm_pc files
        // are merged by container (BuildMergedAsms). Other files are used
        // whole; with several mods, the highest-priority copy wins.
        const OwnerList& list = kv.second;
        const std::string& name = packs[list[0].first].entries[list[0].second].name;
        auto step = [&](auto merge) {
            Use(Memo("merge " + kv.first, Hash(), [&](Step& s, Report* l) { merge(list, name, s, l); }), log);
        };

        if (EndsWithI(name, ".asm_pc"))
            continue;
        if (EndsWithI(name, ".str2_pc"))
        {
            if (list.size() > 1 || g_LooseGame.count(kv.first) || PartialStr2(list, name)) step(MergeModStr2);
            continue;
        }
        if (EndsWithI(name, MEDIA_BANK) || EndsWithI(name, MEDIA_TABLE))
        {
            bool bank = EndsWithI(name, MEDIA_BANK);
            std::string bankName = bank ? name : name.substr(0, name.size() - 7) + "bnk_pc";
            if (bank || !g_In->Find(Lower(bankName)))   // else done with the bank
                Use(Memo("merge " + kv.first, HashOf(std::to_string(g_MediaSectors)), [&](Step& s, Report* l) { MergeModMedia(bankName, s, l); }), log);
            continue;
        }
        if (EndsWithI(name, ".bnk_pc")) { step(MergeModBank); continue; }
        if (EndsWithI(name, ".cpeg_pc")) { step(MergeModPeg); continue; }
        if (EndsWithI(name, ".gpeg_pc") && g_In->Find(Lower(name.substr(0, name.size() - 7) + "cpeg_pc")))
            continue;                                   // merged with its .cpeg_pc
        if (EndsWithI(name, ".cvcomp_pc")) { step(MergeModComp); continue; }
        if (EndsWithI(name, ".gvcomp_pc") && g_In->Find(Lower(name.substr(0, name.size() - 9) + "cvcomp_pc")))
            continue;                                   // merged with its .cvcomp_pc
        if (EndsWithI(name, ".xtbl")) { step(MergeModTable); continue; }
        if (list.size() > 1 && !MergedLater(name))
            Print(log, "  %s is in %s: files of this type can't be merged, using %s's copy\n",
                name.c_str(), SourceLabels(list).c_str(), SourceLabel(list, 0).c_str());
    }

    // Loose packages the merged ones have in them. The steps below build on those, but for the other loose ones they
    // start from the game's copy: the game keeps reading the loose file then.
    std::set<std::string> looseMerged;
    for (auto& n : g_Results.str2) if (g_LooseGame.count(n)) looseMerged.insert(n);
    auto dropHiding = [&] {
        for (auto& f : g_LooseGame)
            if (EndsWithI(f.first, ".str2_pc") && !looseMerged.count(f.first) && g_Results.Find(f.first))
            {
                Print(log, "  NOTE: the loose %s in the game folder is used, so changes of mods to files in it are missing\n", f.second.c_str());
                g_Results.Remove(f.first);
            }
    };

    BuildEmbeddedTables(log);
    BuildInjectedFiles(log);
    dropHiding();
    g_SyncStr2.clear();
    g_AskedPackages.clear();
    PlanMissingContainers(log);
    BuildCutsceneItems(log);
    dropHiding();
    g_AskedPackages.clear();
    ListPackages(log);
    BuildMergedAsms(log);
    BuildMergedStrings(log);

    // A name the top mod packfile holds more than once (see SourceLabel)
    // must be served from the merged packfile: if no merge step produced it
    // (not mergeable, or the merge equals copy #1), copy #1 goes in as is.
    for (auto& kv : g_In->owners)
    {
        const OwnerList& list = kv.second;
        if (list.size() < 2 || list[0].first != list[1].first || MergedLater(kv.first) || g_Results.Find(kv.first)) continue;
        Use(Memo("copy " + kv.first, Hash(), [&](Step& s, Report* l) {
            const std::string& name = packs[list[0].first].entries[list[0].second].name;
            std::string data, err;
            Owners(kv.first);
            if (!packs[list[0].first].Read(list[0].second, data, err))
            {
                Print(l, "  %s: can't read %s's copy (%s)\n", name.c_str(), SourceLabel(list, 0).c_str(), err.c_str());
                return;
            }
            Print(l, "  %s is in %s: %s's copy put into the merged packfile\n", name.c_str(), SourceLabels(list).c_str(), SourceLabel(list, 0).c_str());
            Give(s, name, std::move(data));
        }), log);
    }

    if (!g_HaveAdjuster && !MergedFits(log)) return false;
    WarnCompressed(log);

    // what base game + DLC + mods need, for LimitAdjuster's auto-sizing (needs.cpp), the cars that crush others, and what is new
    DWORD t0 = GetTickCount();
    std::vector<std::string> modFiles;
    std::string vehicles;
    for (auto& kv : g_In->owners)
    {
        modFiles.push_back(kv.first);
        if (EndsWithI(kv.first, "_veh.xtbl")) vehicles += kv.first + "\n";
    }
    g_Names = {{"crushers", NeedStep("crushers", vehicles, [&](std::string& data, Report*) { data = ModCrushers(EffectiveRead, modFiles); }, log)}};
    if (g_HaveAdjuster)
        for (auto& l : ModAddedNames(EffectiveRead, GameRead, NeedStep, modFiles, log)) g_Names.push_back(l);
    g_Needs = ComputeNeeds(EffectiveRead, NeedStep, modFiles, !g_HaveAdjuster, log);
    PrintOnce(log, "  counting took %u ms\n", GetTickCount() - t0);

    std::string mergedPath = CacheDir() + "\\" + MERGED_NAME;
    if (g_Results.list.empty())
    {
        SetOldPack("");
        g_Records.files.clear();
        DeleteFileA(mergedPath.c_str()); // stale output from an earlier mod set
        return true;
    }

    // the previous packfile stays when every file in it is still what the merge gives
    t0 = GetTickCount();
    bool same = g_OldPackHere && g_Records.files.size() == g_Results.list.size();
    unsigned kept = 0;
    std::vector<std::pair<std::string, Hash>> files;
    std::vector<std::string> missing;
    for (size_t i = 0; i < g_Results.list.size(); i++)
    {
        const auto& r = g_Results.list[i];
        kept += r.second->InOldPack();
        files.push_back({r.first, r.second->hash});
        same = same && r.second->InOldPack() && g_Records.files[i] == files.back();
        if (!r.second->Here()) missing.push_back(r.second->name);
    }
    if (!missing.empty())
    {
        for (size_t i = 1; i < missing.size(); i++) g_Again[missing[i]]++;  // all of them in one go
        throw NeedContent{missing[0]};
    }
    if (!same)
    {
        std::vector<VppItem> items;
        for (auto& r : g_Results.list)
            items.push_back({r.first, r.second->size, [&r](FILE* f, std::string&) { r.second->CopyTo(f); return !ferror(f); }});
        std::string err;
        CreateDirectoryA(CacheDir().c_str(), NULL);
        if (!VppWrite(mergedPath + ".new", items, err))
        {
            Print(log, "  ERROR writing merged tables (%s); falling back to one copy per table\n", err.c_str());
            g_ReadTrouble = true;
            g_Records.files.clear();
            return true;
        }
        if (g_OldPackHere) SetOldPack("");
        if (!ReplaceFileWith(mergedPath, mergedPath + ".new"))
        {
            DeleteFileA((mergedPath + ".new").c_str());
            if (g_OldPackHere) SetOldPack(mergedPath);
            throw CacheFolderBusy();
        }
    }
    PrintOnce(log, "  %u of %u merge steps done, the other results are from the last merge; %s, %u ms\n", g_StepsDone, g_StepsDone + g_StepsKept,
              same ? "the merged packfile stays as it is" : (std::to_string(kept) + " of " + std::to_string(files.size()) + " files copied from the last merged packfile").c_str(),
              GetTickCount() - t0);
    SetOldPack("");
    g_Records.files = files;

    // Top priority: shift the mods down one and put the merged pack first.
    memmove(&g_ModPackfiles[1], &g_ModPackfiles[0], g_ModPackfileCount * sizeof(ModPackfile));
    g_ModPackfileCount++;
    ModPackfile& mp = g_ModPackfiles[0];
    memset(&mp, 0, sizeof(mp));
    strcpy(mp.baseName, MERGED_NAME);
    mp.merged = true;
    Place(mp);
    mp.numFiles = (DWORD)files.size();
    for (auto& f : files) mp.dirBytes += 24 + (DWORD)f.first.size() + 1;
    Print(log, "  wrote %u merged table(s) to %s\\%s\n", mp.numFiles, MERGED_DIR, MERGED_NAME);
    return true;
}

// Opens the mods in g_ModPackfiles and merges them. false: see MergeAll
static bool BuildMergedPackfile(Report* log)
{
    std::vector<InPack> packs(g_ModPackfileCount);
    MergeInputs in = {&packs};
    for (DWORD m = 0; m < g_ModPackfileCount; m++)
    {
        std::string err;
        if (!packs[m].OpenAs(ModPackKey(g_ModPackfiles[m].baseName), g_ModPackfiles[m].path, err))
        {
            if (packs[m].flags & 2)
                Print(log, "  WARNING: %s is a condensed packfile: the game can't read any file in it. Pack this mod again without condensing it (Gibbed's -n).\n", g_ModPackfiles[m].baseName);
            else
                Print(log, "  WARNING: can't read %s's contents (%s)\n", g_ModPackfiles[m].baseName, err.c_str());
            continue;
        }
        for (int i = 0; i < (int)packs[m].entries.size(); i++)
        {
            const std::string& name = packs[m].entries[i].name;
            in.owners[Lower(name)].push_back({m, i});
            auto loose = g_LooseGame.find(Lower(name));
            if (loose != g_LooseGame.end() && !EndsWithI(name, ".asm_pc") && !EndsWithI(name, ".str2_pc"))
                Print(log, "  WARNING: a loose %s is in the game folder; loose files override every packfile, so %s's copy is ignored\n",
                    loose->second.c_str(), g_ModPackfiles[m].baseName);
        }
    }

    struct Scope { Scope(MergeInputs* i) { g_In = i; } ~Scope() { g_In = nullptr; g_Results = Results(); } } scope(&in);
    g_Again.clear();
    for (Report::Mark start = log->Here();;)
        try
        {
            bool fits = MergeAll(log);
            for (auto& p : packs) p.Remember();
            return fits;
        }
        catch (NeedContent& n)
        {
            // A result is needed that isn't stored any more (a later step had replaced it) or can't be read back:
            // once more from the start, with that step done. All others are taken from the records.
            log->BackTo(start);
            if (++g_Again[n.name] <= 5) continue;
            Print(log, "  ERROR: can't read back the merged %s; falling back to one copy per table\n", n.name.c_str());
            g_ReadTrouble = true;
            ResetInterfaceTextures();
            return true;
        }
}

// merge without LimitAdjuster; false = no mod can be mounted
static bool MergeWithinGameLimits(Report* log)
{
    Print(log, "  SRTT LIMIT ADJUSTER NOT FOUND (LimitAdjuster.asi, 1.0.0 or newer): mods load within the game's own limits.\n"
               "  Replaced and merged files and small additions work. The Limit Adjuster adds: room for any number of mod files\n"
               "  and interface textures, bigger tables, cars / weapons / effects added to the game's base tables, more\n"
               "  physics files, and new animation groups.\n");
    ReadFreeRoom();
    Print(log, "  free in the game: %u KB of packfile pool, %u files, %u KB of interface textures\n",
          g_Free.pool / 1024, g_Free.files, g_Free.interfaceGpu / 1024);
    g_AllMods.assign(g_ModPackfiles, g_ModPackfiles + g_ModPackfileCount);
    g_SetAside = 0;
    do SelectMods(log); while (!BuildMergedPackfile(log));
    DWORD pool = 0;
    for (DWORD i = 0; i < g_ModPackfileCount; i++) pool += PoolBytes(g_ModPackfiles[i].dirBytes);
    if (pool > g_Free.pool)            // only a merged packfile bigger than the whole room
    {
        Print(log, "  the merged packfile alone doesn't fit. No mods are loaded.\n");
        return false;
    }
    Print(log, "  used by mods: %u of %u KB of packfile pool, %u of %u KB of interface textures\n",
          (pool + 1023) / 1024, g_Free.pool / 1024, (g_InterfaceGpuGrowth + 1023) / 1024, g_Free.interfaceGpu / 1024);
    return true;
}

// ---- the start: use the last merge, or merge --------------------------------

static Hash g_Build;                    // of this plugin file: another build may merge differently

static std::string CachePath(int folder) { return CacheDir(folder) + "\\patch_mods.cache"; }

// the packfiles in the cache folder as they are now, for Snapshot::outputs
static std::vector<std::string> CachedPacks(const std::vector<Snapshot::Pack>& packs)
{
    std::vector<std::string> lines;
    for (auto& p : packs)
    {
        if (!p.merged && !p.fromFolder) continue;
        FileId id;
        std::string path = CacheDir() + "\\" + p.baseName;
        if (!GetFileId(path, id)) continue;
        std::string line = p.baseName + "\t" + FileIdText(id);
        if (p.merged)                   // and what its directory says
        {
            VppPack pack;
            std::string err;
            Hasher h;
            if (pack.Open(path, err))
                for (auto& e : pack.entries) { h.Add(e.name); h.Add((uint32_t)e.size); h.Add((uint32_t)e.fileOffset); }
            char t[16];
            _snprintf(t, sizeof(t), "|%08X", h.Done().w[0]);
            line += t;
        }
        lines.push_back(line);
    }
    return lines;
}

static void UseSnapshot(const Snapshot& s)
{
    g_ModPackfileCount = 0;
    for (auto& p : s.packs)
    {
        if (g_ModPackfileCount > MAX_MOD_PACKFILES) break;
        ModPackfile& mp = g_ModPackfiles[g_ModPackfileCount++];
        memset(&mp, 0, sizeof(mp));
        strncpy(mp.baseName, p.baseName.c_str(), sizeof(mp.baseName) - 1);
        mp.fromFolder = p.fromFolder;
        mp.merged = p.merged;
        mp.numFiles = p.numFiles;
        mp.dirBytes = p.dirBytes;
        Place(mp);
    }
    g_InterfaceGpuGrowth = s.interfaceBytes;
    g_ModInterfacePegs = s.interfacePegs;
    g_Needs = s.needs;
    g_Names = s.names;
}

static Snapshot TakeSnapshot(const Report& log)
{
    Snapshot s;
    s.complete = !g_ReadTrouble;
    s.inputs = g_Setup.inputs;
    for (DWORD i = 0; i < g_ModPackfileCount; i++)
    {
        const ModPackfile& m = g_ModPackfiles[i];
        s.packs.push_back({m.baseName, m.fromFolder, m.merged, m.numFiles, m.dirBytes});
    }
    s.outputs = CachedPacks(s.packs);
    SYSTEMTIME t;
    GetLocalTime(&t);
    char when[40];
    _snprintf(when, sizeof(when), "%04d-%02d-%02d %02d:%02d:%02d", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
    s.when = when;
    s.interfaceBytes = g_InterfaceGpuGrowth;
    s.interfacePegs = g_ModInterfacePegs;
    s.needs = g_Needs;
    s.names = g_Names;
    s.report = log.text;
    return s;
}

// why the last merge can't be used as it is, for the log
static void PrintChanges(const Snapshot& old, const std::vector<std::string>& outputsNow, Report* log)
{
    auto split = [](const std::vector<std::string>& lines) {
        std::map<std::string, std::string> m;
        for (auto& l : lines) m[l.substr(0, l.find('\t'))] = l;
        return m;
    };
    unsigned n = 0;
    auto compare = [&](const std::map<std::string, std::string>& a, const std::map<std::string, std::string>& b) {
        auto line = [&](const std::string& what, const char* how) { if (n++ < 10) PrintOnce(log, "  %s: %s\n", how, what.c_str()); };
        for (auto& x : b)
            if (!a.count(x.first)) line(x.first, "new since the last merge");
            else if (a.at(x.first) != x.second) line(x.first, "changed since the last merge");
        for (auto& x : a)
            if (!b.count(x.first)) line(x.first, "gone since the last merge");
    };
    compare(split(old.inputs), split(g_Setup.inputs));
    compare(split(old.outputs), split(outputsNow));
    if (n > 10) PrintOnce(log, "  ... and %u more changes\n", n - 10);
    if (!old.complete) PrintOnce(log, "  a file couldn't be read at the last merge\n");
}

// The records of the last merge, and which of its results the previous merged packfile still has.
static void LoadLastMerge(const Snapshot& old, const std::vector<std::string>& outputsNow, int folder, Report* log)
{
    std::string packPath = CacheDir(folder) + "\\" + MERGED_NAME, err;
    VppPack pack;
    if (!LoadRecords(CachePath(folder), g_Build, g_Records)) { g_Records = Records(); return; }
    bool open = pack.Open(packPath, err);
    auto line = [](const std::vector<std::string>& v) { for (auto& l : v) if (l.compare(0, strlen(MERGED_NAME), MERGED_NAME) == 0) return l; return std::string(); };
    // not the file that was written (a copied game folder, a damaged file): every file in it is checked first
    bool trusted = folder == g_CacheFolder && !line(old.outputs).empty() && line(old.outputs) == line(outputsNow);
    std::map<std::string, std::pair<Hash, int>> there;
    std::set<std::string> bad;
    for (auto& f : g_Records.files)
    {
        int i = open ? pack.Find(f.first) : -1;
        std::string data;
        if (i >= 0 && (trusted || (pack.Read(i, data, err) && HashOf(data) == f.second))) there[Lower(f.first)] = {f.second, i};
        else bad.insert(Lower(f.first));
    }
    if (!bad.empty())
    {
        PrintOnce(log, "  %u of %u files in the last merged packfile are damaged or missing\n", (unsigned)bad.size(), (unsigned)g_Records.files.size());
        for (auto s = g_Records.steps.begin(); s != g_Records.steps.end();)     // the steps they came from are done again
        {
            bool lost = false;
            for (auto& o : s->second->outs) lost = lost || bad.count(o.second->name);
            s = lost ? g_Records.steps.erase(s) : std::next(s);
        }
    }
    for (auto& s : g_Records.steps)
        for (auto& o : s.second->outs)
        {
            auto t = there.find(o.second->name);
            if (t != there.end() && t->second.first == o.second->hash && pack.entries[t->second.second].size == o.second->size)
                o.second->at = pack.entries[t->second.second].fileOffset;
        }
    if (!trusted || !bad.empty()) g_Records.files.clear();       // write it anew: good files are copied, the rest of it isn't kept
    if (!open) return;
    g_OldPackHere = folder == g_CacheFolder;
    pack.Close();
    SetOldPack(packPath);
}

// scans and merges into the cache folder in use; false = no mods to mount
static bool MergeNow(const Snapshot* old, Report* log)
{
    g_ReadTrouble = false;
    if (old)
    {
        std::vector<std::string> now = CachedPacks(old->packs);
        PrintChanges(*old, now, log);
        if (g_Records.steps.empty()) LoadLastMerge(*old, now, g_CacheFolder, log);
    }
    ScanModPackfiles(log);
    OpenSpool(CacheDir() + "\\merge_spool.tmp");
    bool ok = true;
    if (g_ModPackfileCount == 0 && g_Setup.strings.empty())
    {
        SetOldPack("");
        DeleteFileA((CacheDir() + "\\" + MERGED_NAME).c_str());
        DeleteFileA(CachePath(g_CacheFolder).c_str());
        ok = false;
    }
    else
    {
        for (DWORD i = 0; i < g_ModPackfileCount; i++)
            Print(log, "  found %s (%u files)\n", g_ModPackfiles[i].baseName, g_ModPackfiles[i].numFiles);
        if (g_HaveAdjuster) BuildMergedPackfile(log);
        else ok = MergeWithinGameLimits(log) && g_ModPackfileCount != 0;
    }
    SetOldPack("");
    if (ok)
    {
        for (auto& p : GamePacks()) p.Remember();
        for (auto p = g_Records.packs.begin(); p != g_Records.packs.end();)     // mods that are gone
            p = g_Setup.packIds.count(p->first) ? std::next(p) : g_Records.packs.erase(p);
        // last of all: from here on this merge can be used again
        if (!SaveCache(CachePath(g_CacheFolder), g_Build, TakeSnapshot(*log), g_Records))
            PrintOnce(log, "  can't write %s: the next start merges everything again\n", CachePath(g_CacheFolder).c_str());
    }
    return ok;
}

static void DeleteFilesIn(const std::string& dir, bool folderToo)
{
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA((dir + "\\*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) DeleteFileA((dir + "\\" + fd.cFileName).c_str());
    while (FindNextFileA(h, &fd));
    FindClose(h);
    if (folderToo) RemoveDirectoryA(dir.c_str());
}

// Finds the mods and gets the merged packfile ready: g_ModPackfiles, g_Needs and the interface pegs are set
// afterwards, however it was done. false = no mods to mount
static bool PrepareMods(FILE* file, HMODULE plugin)
{
    DWORD t0 = GetTickCount();
    char pluginPath[MAX_PATH] = "";
    GetModuleFileNameA(plugin, pluginPath, MAX_PATH);
    std::string pluginBytes = ReadWholeFile(pluginPath);
    g_Build = pluginBytes.empty() ? Hash() : HashOf(pluginBytes);
    ListSetup();
    if (g_Setup.found.empty() && g_Setup.strings.empty() && GetFileAttributesA(CacheDir(0).c_str()) == INVALID_FILE_ATTRIBUTES)
    {
        if (file) fprintf(file, "  no mod packfiles found in %s%s\\\n", g_GameDir, MOD_FOLDER);
        return false;
    }

    static FolderLock lock;             // stays until the game ends
    Report log;
    log.file = file;
    Report::Mark start = log.Here();
    bool ok = false, done = false;
    for (int n = 0; n < CACHE_FOLDERS && !done; n++)
    {
        g_CacheFolder = n;
        g_OldPackHere = false;
        log.BackTo(start);
        bool locked = lock.Open(CacheDir());
        if (locked && !lock.Take(FolderLock::BUILDING, false, n ? 2000 : 60000)) continue; // another copy is merging
        Snapshot last;
        bool have = g_Build && LoadSnapshot(CachePath(n), g_Build, last);
        if (have && last.complete && last.inputs == g_Setup.inputs && last.outputs == CachedPacks(last.packs))
        {
            if (file) fprintf(file, "  nothing has changed since the merge of %s: it is used again (%u ms). Its report:\n", last.when.c_str(), GetTickCount() - t0);
            UseSnapshot(last);
            log.Add(last.report);
            ok = done = true;
        }
        else if (!locked || lock.Take(FolderLock::IN_USE, false, 0))
        {
            if (!have && file && GetFileAttributesA((CacheDir() + "\\" + MERGED_NAME).c_str()) != INVALID_FILE_ATTRIBUTES)
                fprintf(file, "  no usable record of the last merge (another version of this plugin, or a damaged file): merging everything\n");
            try
            {
                ok = MergeNow(have ? &last : nullptr, &log);
                done = true;
            }
            catch (CacheFolderBusy&)
            {
                g_ModPackfileCount = 0;
            }
            CloseSpool();
            lock.Release(FolderLock::IN_USE);
        }
        else if (have && g_Records.steps.empty())   // a running copy of the game uses it: its results are still good to copy
            LoadLastMerge(last, CachedPacks(last.packs), n, &log);
        if (done) lock.Take(FolderLock::IN_USE, true, 0);
        lock.Release(FolderLock::BUILDING);
    }
    SetOldPack("");
    if (!g_Records.packs.empty())
        for (auto& p : GamePacks()) p.Close();
    g_Records = Records();
    if (!done)
    {
        if (file) fprintf(file, "  ERROR: files in every %s* folder are in use by another program. No mods are loaded.\n", MERGED_DIR);
        g_ModPackfileCount = 0;
        return false;
    }
    // left by a second copy of the game that has ended
    for (int n = g_CacheFolder + 1; n < CACHE_FOLDERS; n++)
    {
        FolderLock other;
        if (GetFileAttributesA(CacheDir(n).c_str()) == INVALID_FILE_ATTRIBUTES || !other.Open(CacheDir(n))) continue;
        bool unused = other.Take(FolderLock::BUILDING, false, 0) && other.Take(FolderLock::IN_USE, false, 0);
        other.Close();
        if (unused) DeleteFilesIn(CacheDir(n), true);
    }
    return ok;
}

// Fires right before the CALL to the game's earliest packfile-mount phase
// (FUN_007085a0). Mounts the mod packfiles, then registers them in
// priority list 0 so their files beat every other packfile's (see header
// comment). FUN_00708090 prepends the cache directory and appends "_pc",
// so it gets a path relative to that directory with "_pc" stripped. Runs
// on the game's main thread, same as the call it precedes.
static void ModPackfileMidHook(SafetyHookContext& /*ctx*/)
{
    const char* up = *(BYTE*)ADDR_PF_CACHE_ALT_FLAG ? "..\\" : "..\\..\\..\\";
    int before = *(int*)ADDR_PF_MOUNTED_COUNT;

    PackfileBatchBegin();
    for (DWORD i = 0; i < g_ModPackfileCount; i++)
    {
        ModPackfile& mp = g_ModPackfiles[i];
        _snprintf(mp.gameName, sizeof(mp.gameName), "%s%s\\%s", up, mp.dir, mp.baseName);
        mp.gameName[sizeof(mp.gameName) - 1] = '\0';
        mp.gameName[strlen(mp.gameName) - 3] = '\0'; // strip "_pc"
        int countBefore = *(int*)ADDR_PF_MOUNTED_COUNT;
        char ok = MountPackfile(mp.gameName, 1, 0, 0, 0);
        mp.mounted = ok && *(int*)ADDR_PF_MOUNTED_COUNT == countBefore + 1;
    }
    PackfileBatchEnd();

    PriorityList* list0 = (PriorityList*)ADDR_PRIORITY_LIST0;
    bool listOk = list0->count == 0; // vanilla never uses list 0
    if (listOk)
    {
        list0->items = g_PriorityItems;
        list0->capacity = (int)(sizeof(g_PriorityItems) / sizeof(g_PriorityItems[0]));
        for (DWORD i = 0; i < g_ModPackfileCount; i++)
        {
            ModPackfile& mp = g_ModPackfiles[i];
            if (!mp.mounted) continue;
            DWORD pf = FindPermanentPackfile(mp.baseName);
            if (!pf) continue;
            int countBefore = list0->count;
            AddPriorityPackfile(pf, 0);
            mp.prioritized = list0->count == countBefore + 1;
        }
    }

    FILE* log = fopen(g_LogPath, "a");
    if (log)
    {
        fprintf(log, "mounted at boot (permanent packfile count %d -> %d), in priority order:\n", before, *(int*)ADDR_PF_MOUNTED_COUNT);
        if (!listOk)
            fprintf(log, "  WARNING: priority list 0 already in use (count %d) -- mods mounted but won't override other packfiles\n", list0->count);
        for (DWORD i = 0; i < g_ModPackfileCount; i++)
        {
            const ModPackfile& mp = g_ModPackfiles[i];
            fprintf(log, "  %s %s (%u files)%s\n", !mp.mounted ? "FAILED" : mp.prioritized ? "OK    " : "OK, NOT PRIORITIZED",
                mp.gameName, mp.numFiles, mp.merged ? "  <- merged tables" : "");
        }
        fclose(log);
    }
}

// soundboot files shipped by mods: repoint the RAM index entries (see header).
static void SoundbootMidHook(SafetyHookContext& /*ctx*/)
{
    FILE* log = fopen(g_LogPath, "a");
    int n = 0;
    std::map<std::string, bool> done;
    // loose mods\soundboot\*.bnk_pc / *.mbnk_pc first: used ONLY for this boot copy, so a
    // loose file must keep the original's size. Audio init (FUN_0048c280) records each boot
    // bank's size from the PACKFILE SYSTEM's copy (FUN_0048c1b0) and clamps the reads from this
    // RAM copy to it (FUN_00492ce0): a bigger loose bank is read truncated and fails to load.
    // A bank of a different size belongs in a mod packfile (below), which feeds both copies.
    {
        std::string dir = std::string(g_GameDir) + MOD_FOLDER + "\\soundboot\\";
        WIN32_FIND_DATAA fd;
        HANDLE fh = FindFirstFileA((dir + "*").c_str(), &fd);
        if (fh != INVALID_HANDLE_VALUE)
        {
            do
            {
                std::string name = fd.cFileName;
                if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
                if (!EndsWithI(name, ".bnk_pc") && !EndsWithI(name, ".mbnk_pc")) continue;
                std::string key = Lower(name.substr(0, name.rfind('.')));
                if (done.count(key)) continue;
                DWORD* entry = SoundbootLookup(key.c_str(), 0);
                if (!entry)
                {
                    if (log) fprintf(log, "  soundboot\\%s: not in soundboot, ignored\n", name.c_str());
                    continue;
                }
                FILE* f = fopen((dir + name).c_str(), "rb");
                if (!f) continue;
                fseek(f, 0, SEEK_END); long size = ftell(f); fseek(f, 0, SEEK_SET);
                void* buf = VirtualAlloc(nullptr, size > 0 ? size : 1, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
                size_t got = buf ? fread(buf, 1, size, f) : 0;
                fclose(f);
                if (!buf || got != (size_t)size) continue;
                done[key] = true;
                DWORD oldSize = entry[1];
                entry[0] = (DWORD)buf;
                entry[1] = (DWORD)size;
                n++;
                if (log) fprintf(log, "  soundboot: %s taken whole from %s\\soundboot (%u -> %ld bytes)\n", name.c_str(), MOD_FOLDER, oldSize, size);
            } while (FindNextFileA(fh, &fd));
            FindClose(fh);
        }
    }
    for (DWORD i = 0; i < g_ModPackfileCount; i++)
    {
        // the merged packfile (index 0, when there is one) included: a bank merged from several mods
        // (MergeModBank) must reach this RAM copy too, with the size the packfile system reports
        const ModPackfile& mp = g_ModPackfiles[i];
        VppPack pack; std::string err;
        if (!pack.Open(mp.path, err)) continue;
        for (int e = 0; e < (int)pack.entries.size(); e++)
        {
            const std::string& name = pack.entries[e].name;
            // the index is keyed by the name without its extension (FUN_00dac900 cuts at the last '.')
            if (!EndsWithI(name, ".bnk_pc") && !EndsWithI(name, ".mbnk_pc")) continue;
            std::string key = Lower(name.substr(0, name.rfind('.')));
            if (done.count(key)) continue;
            DWORD* entry = SoundbootLookup(key.c_str(), 0);
            if (!entry) continue;
            done[key] = true;
            std::string data;
            // soundboot only has the table of a bank with audio: of the whole bank (a mod without the .mbnk_pc) take just that
            bool ok = pack.ReadHead(e, MEDIA_HEAD, data, err);
            size_t tableSize = ok && EndsWithI(name, MEDIA_BANK) ? MediaHeadSize(data) : 0;
            ok = ok && (tableSize ? pack.ReadHead(e, tableSize, data, err) : pack.Read(e, data, err));
            if (tableSize && data.size() > tableSize) data.resize(tableSize);
            if (!ok)
            {
                if (log) fprintf(log, "  soundboot: %s from %s FAILED: %s\n", name.c_str(), mp.baseName, err.c_str());
                continue;
            }
            // page-aligned and never freed (the game keeps soundboot for the whole session)
            void* buf = VirtualAlloc(nullptr, data.size() ? data.size() : 1, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
            if (!buf) continue;
            memcpy(buf, data.data(), data.size());
            DWORD oldSize = entry[1];
            entry[0] = (DWORD)buf;
            entry[1] = (DWORD)data.size();
            n++;
            if (log) fprintf(log, "  soundboot: %s %s%s (%u -> %u bytes)\n", name.c_str(), mp.merged ? "merged" : "taken whole from ",
                             mp.merged ? "" : mp.baseName, oldSize, (unsigned)data.size());
        }
    }
    if (log) { fprintf(log, "soundboot indexed: %d file(s) merged or from mods\n", n); fclose(log); }
}


// for mod_files.cpp: the mounted mod packfiles in priority order, without the merged pack
void ContentModPacks(std::vector<std::pair<std::string, std::string>>& out)
{
    for (DWORD i = 0; i < g_ModPackfileCount; i++)
    {
        const ModPackfile& mp = g_ModPackfiles[i];
        if (!mp.mounted || mp.merged) continue;
        out.push_back({mp.fromFolder ? std::string(MOD_FOLDER) + "\\" + std::string(mp.baseName, strlen(mp.baseName) - 7) + "\\"
                                     : std::string(mp.baseName), mp.path});
    }
}

// Every address above belongs to one build: the Steam
// SaintsRowTheThird_DX11.exe (PE timestamp 0x4FBFD589). The DX9
// SaintsRowTheThird.exe and other builds have unrelated code there, so the
// bytes at every hook site and called function are compared first and
// nothing is touched on a mismatch.
struct ExpectedBytes { DWORD addr; const char* what; BYTE len; BYTE bytes[8]; };
static const ExpectedBytes EXPECTED[] = {
    {ADDR_PF_FIRST_PHASE_CALL,   "first mount phase CALL",  5, {0xE8, 0x97, 0x7C, 0x13, 0x00}},
    {ADDR_SOUNDBOOT_INDEXED,     "soundboot index end",     4, {0x8B, 0xE5, 0x5D, 0xC3}},
    {0x00495680, "soundboot lookup",       8, {0xA1, 0x4C, 0x0F, 0x69, 0x06, 0x53, 0x8B, 0x5C}},
    {0x00708090, "mount packfile",         8, {0x81, 0xEC, 0x0C, 0x01, 0x00, 0x00, 0xA1, 0xCC}},
    {0x005cffc0, "packfile batch begin",   8, {0x80, 0x3D, 0x6C, 0xAC, 0x89, 0x04, 0x00, 0x74}},
    {0x005d0000, "packfile batch end",     8, {0x80, 0x3D, 0x6C, 0xAC, 0x89, 0x04, 0x00, 0x74}},
    {0x00ddea40, "find permanent packfile",8, {0x53, 0x56, 0x57, 0x33, 0xFF, 0x39, 0x3D, 0x38}},
    {0x00ddfad0, "add priority packfile",  8, {0x6A, 0xFF, 0x68, 0x68, 0xA3, 0xFD, 0x00, 0x64}},
};

// Loose .asm_pc and .str2_pc files the merged packfile has a copy of (the loose one is merged into it): the game must
// read that copy.
// FUN_00de4cf0(out, path, type) is its one check for a file on disk, made before it looks in the packfiles
// (FUN_00dacf80); for these names it says "not there".
static const DWORD ADDR_DISK_FILE_CHECK = 0x00de4cf0;
static std::set<std::string> g_HiddenLoose;     // lower names; not changed once the hook is in
static const ModPackfile* g_MergedPack = nullptr;

static char __cdecl DiskFileCheck(void* out, const char* path, int type)
{
    if (path && g_MergedPack->mounted)
    {
        size_t n = strlen(path);
        if (n > 8 && (_stricmp(path + n - 7, ".asm_pc") == 0 || _stricmp(path + n - 8, ".str2_pc") == 0))
        {
            const char* base = path + n;
            while (base > path && base[-1] != '\\' && base[-1] != '/') base--;
            if (g_HiddenLoose.count(Lower(base))) return 0;
        }
    }
    return g_DiskFileHook.ccall<char>(out, path, type);
}

// Which ones follows from what is in the merged packfile, so nothing about it is kept in the cache.
static void InstallLooseHook(FILE* log)
{
    for (DWORD i = 0; i < g_ModPackfileCount; i++)
    {
        if (!g_ModPackfiles[i].merged) continue;
        VppPack pack;
        std::string err;
        if (!pack.Open(g_ModPackfiles[i].path, err)) return;
        for (auto& e : pack.entries)
            if ((EndsWithI(e.name, ".asm_pc") || EndsWithI(e.name, ".str2_pc")) && g_LooseGame.count(Lower(e.name))) g_HiddenLoose.insert(Lower(e.name));
        g_MergedPack = &g_ModPackfiles[i];
        break;
    }
    if (g_HiddenLoose.empty()) return;
    static const BYTE start[] = {0x83, 0xEC, 0x24, 0x83, 0x7C, 0x24, 0x30, 0x00};
    if (Matches(ADDR_DISK_FILE_CHECK, start, sizeof(start)) || *(BYTE*)(uintptr_t)ADDR_DISK_FILE_CHECK == 0xE9)   // E9: another mod's hook, chained
        g_DiskFileHook = safetyhook::create_inline((void*)(uintptr_t)ADDR_DISK_FILE_CHECK, (void*)&DiskFileCheck);
    if (!log) return;
    for (auto& n : g_HiddenLoose)
        if (g_DiskFileHook) fprintf(log, "  the loose %s is in the merged copy, which the game reads instead (hook at 0x%08X)\n", g_LooseGame[n].c_str(), ADDR_DISK_FILE_CHECK);
        else fprintf(log, "  WARNING: the loose %s overrides every packfile, and the code to change that at 0x%08X isn't the expected one:"
                          " packages that mods change can crash the game. Move the loose file away.\n", g_LooseGame[n].c_str(), ADDR_DISK_FILE_CHECK);
}

// read(addr, buf, len) -> true if all len bytes could be read
template <class Reader>
static bool CheckGameExe(FILE* log, Reader read)
{
    bool ok = true;
    for (const ExpectedBytes& e : EXPECTED)
    {
        BYTE got[8] = {};
        if (read(e.addr, got, e.len) && memcmp(got, e.bytes, e.len) == 0)
            continue;
        if (log)
        {
            fprintf(log, "  unexpected bytes at 0x%08X (%s):", e.addr, e.what);
            for (BYTE i = 0; i < e.len; i++) fprintf(log, " %02X", got[i]);
            fprintf(log, "\n");
        }
        ok = false;
    }
    return ok;
}

typedef void(__cdecl* LoadInterfacePegFn)(const char* name, void* pool);

// replaces the game's CALL for ui_bms_dlc_al.peg: that peg, then every mod interface peg, same pool
static void __cdecl LoadInterfacePegsHook(const char* name, void* pool)
{
    LoadInterfacePegFn load = (LoadInterfacePegFn)ADDR_LOAD_INTERFACE_PEG;
    load(name, pool);
    for (const std::string& n : g_ModInterfacePegs)
        load(n.c_str(), pool);
}

static void InstallInterfacePegHook(FILE* log)
{
    if (g_ModInterfacePegs.empty()) return;
    BYTE* site = (BYTE*)ADDR_DLC_AL_PEG_CALL;
    DWORD rel = ADDR_LOAD_INTERFACE_PEG - (ADDR_DLC_AL_PEG_CALL + 5);
    if (site[0] != 0xE8 || memcmp(site + 1, &rel, 4) != 0)
    {
        if (log) fprintf(log, "  WARNING: unexpected bytes at 0x%08X (ui_bms_dlc_al.peg CALL): %u mod interface peg(s) not loaded\n",
                         ADDR_DLC_AL_PEG_CALL, (unsigned)g_ModInterfacePegs.size());
        return;
    }
    BYTE call[5] = {0xE8};
    DWORD nrel = (DWORD)(uintptr_t)&LoadInterfacePegsHook - (ADDR_DLC_AL_PEG_CALL + 5);
    memcpy(call + 1, &nrel, 4);
    WriteBytes(site, call, 5);
    if (log)
    {
        fprintf(log, "  mod interface pegs (CALL 0x%08X):", ADDR_DLC_AL_PEG_CALL);
        for (const std::string& n : g_ModInterfacePegs) fprintf(log, " %s", n.c_str());
        fprintf(log, "\n");
    }
}

// the packfiles, their files and interface textures; false = there is no room, nothing may be mounted
static bool MakeRoom(FILE* log, DWORD& extraFiles)
{
    if (g_InterfaceGpuGrowth && g_HaveAdjuster)
    {
        DWORD size = ((DWORD (__cdecl*)(DWORD))AdjusterFn("SrttLimits_InterfaceTextures"))(g_InterfaceGpuGrowth);
        if (log && size)
            fprintf(log, "  interface gpu pool raised to 0x%X by LimitAdjuster (mod pegs add %u bytes)\n", size, g_InterfaceGpuGrowth);
        else if (log)
            fprintf(log, "  WARNING: mod pegs add %u bytes to the interface gpu pool, but LimitAdjuster couldn't raise it"
                         " (see its log)\n", g_InterfaceGpuGrowth);
    }

    DWORD extraPool = 0;
    for (DWORD i = 0; i < g_ModPackfileCount; i++)
    {
        extraFiles += g_ModPackfiles[i].numFiles;
        // FUN_00dde870 allocates dir and names separately, 16-byte aligned.
        extraPool += g_ModPackfiles[i].dirBytes + 0x40;
    }
    if (!g_HaveAdjuster)
        Write32(PF_MAX_PACKS_IMM, Read32(PF_MAX_PACKS_IMM) + g_ModPackfileCount);   // code checked by ReadGameLimits
    else if (!((int (__cdecl*)(DWORD, DWORD, DWORD))AdjusterFn("SrttLimits_ModPackfiles"))(extraFiles, g_ModPackfileCount, extraPool))
    {
        if (log)
            fprintf(log, "  LimitAdjuster couldn't make room for the mod packfiles (see its log). No mods are loaded.\n");
        return false;
    }
    return true;
}

static void Install(HMODULE hModule)
{
    FILE* log = fopen(g_LogPath, "w");
    if (log) fprintf(log, "PackfileLoader %s\n", LOADER_VERSION);

    char exePath[MAX_PATH];
    GetModuleFileNameA(NULL, exePath, MAX_PATH);
    auto readSelf = [](DWORD addr, BYTE* buf, size_t len) {
        SIZE_T got = 0;
        return ReadProcessMemory(GetCurrentProcess(), (LPCVOID)(uintptr_t)addr, buf, len, &got) && got == len;
    };
    if (!CheckGameExe(log, readSelf))
    {
        if (log)
        {
            fprintf(log, "  UNSUPPORTED GAME EXE: %s\n"
                         "  This loader supports only the Steam / GOG SaintsRowTheThird_DX11.exe (the DX10/DX11 renderer).\n"
                         "  Nothing was patched and no mods are loaded.\n", exePath);
            fclose(log);
        }
        return;
    }

    g_HaveAdjuster = LoadAdjuster(g_GameDir, g_PluginDir);
    if (g_HaveAdjuster) AskMediaSectors();

    strcpy(g_ContentLogPath, g_LogPath);        // Log() appends to the same file

    if ((!g_HaveAdjuster && !ReadGameLimits(log)) || !PrepareMods(log, hModule))
    {
        if (log) fclose(log);
        return;
    }
    SendNeeds(g_Needs, g_Names, log);

    InstallInterfacePegHook(log);
    DWORD extraFiles = 0;
    if (!MakeRoom(log, extraFiles))
    {
        if (log) fclose(log);
        return;
    }

    g_ModPackfileHook = safetyhook::create_mid(ADDR_PF_FIRST_PHASE_CALL, ModPackfileMidHook);
    g_SoundbootHook = safetyhook::create_mid(ADDR_SOUNDBOOT_INDEXED, SoundbootMidHook);
    InstallLooseHook(log);
    if (log)
    {
        if (g_HaveAdjuster)
            fprintf(log, "  room for %u packfile(s), %u files made by LimitAdjuster\n", g_ModPackfileCount, extraFiles);
        else
            fprintf(log, "  packfile count raised by %u to %u, no other limit changed (%u files)\n", g_ModPackfileCount,
                    Read32(PF_MAX_PACKS_IMM), extraFiles);
        fprintf(log, "  ModPackfileHook valid=%d (hook at 0x%08X)\n", (int)(bool)g_ModPackfileHook, ADDR_PF_FIRST_PHASE_CALL);
        fprintf(log, "  SoundbootHook valid=%d (hook at 0x%08X)\n", (int)(bool)g_SoundbootHook, ADDR_SOUNDBOOT_INDEXED);
        fclose(log);
    }
    InstallModAnims();
    InstallModSims();
}

BOOL APIENTRY DllMain(HMODULE hModule, DWORD reasonForCall, LPVOID /*reserved*/)
{
    if (reasonForCall == DLL_PROCESS_ATTACH)
    {
        DisableThreadLibraryCalls(hModule);

        // Only inside the game: the hooks patch fixed addresses of its exe.
        // The exe's folder is the game folder; this file can also be in its scripts\ or plugins\ folder.
        GetModuleFileNameA(NULL, g_GameDir, MAX_PATH);
        char* exe = strrchr(g_GameDir, '\\') ? strrchr(g_GameDir, '\\') + 1 : g_GameDir;
        bool inGame = _strnicmp(exe, "SaintsRowTheThird", 17) == 0;
        *exe = '\0';
        _snprintf(g_LogPath, MAX_PATH, "%sPackfileLoader.log", g_GameDir);

        GetModuleFileNameA(hModule, g_PluginDir, MAX_PATH);
        if (char* slash = strrchr(g_PluginDir, '\\')) slash[1] = '\0';
        if (inGame)
            Install(hModule);
    }
    return TRUE;
}

// for the offline checks, where the game never mounts the packfiles (tests\boot_anims.cpp)
extern "C" __declspec(dllexport) void __cdecl OfflineMountAll()
{
    for (DWORD i = 0; i < g_ModPackfileCount; i++) g_ModPackfiles[i].mounted = true;
}

// Offline dry run (selftest.exe loader-dry-run): the start of the loader with <gameDir>\mods, its cache in outDir,
// logging to logPath. Touches no game memory and installs no hooks. OfflineMergeTest: as with LimitAdjuster (when
// a stand-in for it is loaded, it gets the same calls as in the game); OfflineFallbackTest: as without it.
static void OfflineTest(const char* gameDir, const char* outDir, const char* logPath, bool adjuster)
{
    g_Offline = true;
    g_HaveAdjuster = adjuster;
    if (adjuster) AskMediaSectors();
    _snprintf(g_GameDir, MAX_PATH, "%s\\", gameDir);
    g_MergedOutDir = outDir;
    FILE* log = fopen(logPath, "w");
    HMODULE self = NULL;
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)&OfflineTest, &self);
    DWORD t0 = GetTickCount();
    if (!PrepareMods(log, self)) g_ModPackfileCount = 0;
    if (log) fprintf(log, "  PrepareMods took %u ms\n", GetTickCount() - t0);
    DWORD files = 0;
    if (adjuster && AdjusterFn("SrttLimits_ModPackfiles"))
    {
        SendNeeds(g_Needs, g_Names, log);
        MakeRoom(log, files);
    }
    // the files that would be registered (packs count as mounted here)
    OfflineMountAll();
    if (log)
    {
        fprintf(log, "to mount, in priority order:\n");
        for (DWORD i = 0; i < g_ModPackfileCount; i++)
            fprintf(log, "  %s (%u files, %u bytes of names)%s\n", g_ModPackfiles[i].path, g_ModPackfiles[i].numFiles, g_ModPackfiles[i].dirBytes,
                    g_ModPackfiles[i].merged ? "  <- merged tables" : "");
        fprintf(log, "interface pegs: %u bytes", g_InterfaceGpuGrowth);
        for (auto& p : g_ModInterfacePegs) fprintf(log, " %s", p.c_str());
        fprintf(log, "\n");
        for (const char* ext : {".sim_pc", ".anim_pc"})
        {
            std::vector<std::string> list;
            ForEachModFile(ext, [](void* ctx, const char*, const char* source, const void*, DWORD size)
                { ((std::vector<std::string>*)ctx)->push_back(std::string(source) + " (" + std::to_string(size) + " bytes)"); }, &list);
            fprintf(log, "mod files %s: %u\n", ext, (unsigned)list.size());
            for (auto& s : list) fprintf(log, "  %s\n", s.c_str());
        }
        fclose(log);
    }
}

extern "C" __declspec(dllexport) void __cdecl OfflineMergeTest(const char* gameDir, const char* outDir, const char* logPath)
{
    OfflineTest(gameDir, outDir, logPath, true);
}

extern "C" __declspec(dllexport) void __cdecl OfflineFallbackTest(const char* gameDir, const char* outDir, const char* logPath)
{
    OfflineTest(gameDir, outDir, logPath, false);
}

// Offline exe check (selftest.exe exe-check): runs the same byte comparison
// against an exe file on disk, its sections mapped by hand. Returns 1 if the
// loader would run on it, 0 if not, -1 if the file isn't a readable PE.
extern "C" __declspec(dllexport) int __cdecl OfflineExeCheck(const char* exePath, const char* logPath)
{
    FILE* f = fopen(exePath, "rb");
    if (!f) return -1;
    std::string b;
    fseek(f, 0, SEEK_END); b.resize(ftell(f)); fseek(f, 0, SEEK_SET);
    size_t got = b.empty() ? 0 : fread(&b[0], 1, b.size(), f);
    fclose(f);
    if (got != b.size() || b.size() < 0x40) return -1;
    DWORD pe = *(const DWORD*)&b[0x3C];
    if (pe + 0xF8 > b.size()) return -1;
    WORD nsec = *(const WORD*)&b[pe + 6], opt = *(const WORD*)&b[pe + 20];
    DWORD imageBase = *(const DWORD*)&b[pe + 24 + 28];
    size_t sec = pe + 24 + opt;
    auto readFile = [&](DWORD addr, BYTE* buf, size_t len) {
        for (WORD i = 0; i < nsec && sec + i * 40 + 40 <= b.size(); i++)
        {
            const DWORD* s = (const DWORD*)&b[sec + i * 40 + 8]; // VirtualSize, VirtualAddress, SizeOfRawData, PointerToRawData
            DWORD rva = addr - imageBase;
            if (rva >= s[1] && rva + len <= s[1] + s[2] && s[3] + (rva - s[1]) + len <= b.size())
            {
                memcpy(buf, &b[s[3] + (rva - s[1])], len);
                return true;
            }
        }
        return false;
    };
    FILE* log = fopen(logPath, "w");
    bool ok = CheckGameExe(log, readFile);
    if (log) { fprintf(log, ok ? "  supported\n" : "  UNSUPPORTED\n"); fclose(log); }
    return ok ? 1 : 0;
}
