#pragma once
// What the loader keeps from the last merge, so that a start only does what is new (2026-12-23).
//
// Next to the merged packfile (patch_mods.vpp_pc) lies patch_mods.cache with two parts:
//   Snapshot   everything the merge depended on (a list of files with size and times, this plugin's own build, the
//              adjuster) and everything it gave besides the packfile. When all of that still holds, the packfile is
//              mounted as it is; no mod is opened.
//   Records    one Step per merged result: every answer it read (whose copy of a file, which bytes: by hash) and
//              what it gave. A step whose answers are all the same is not done again; its bytes are copied from the
//              previous merged packfile, which is the only place they are stored in.
// The file is written last, so it never describes a packfile that isn't there. Both parts have a checksum; a damaged
// or older file counts as none, and everything is merged again.

#include <windows.h>
#include <cstdint>
#include <cstdio>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

// ---- hashes: MurmurHash3_x86_128 (public domain, Austin Appleby) --------------------------------------------------
struct Hash
{
    uint32_t w[4] = {0, 0, 0, 0};
    bool operator==(const Hash& o) const { return w[0] == o.w[0] && w[1] == o.w[1] && w[2] == o.w[2] && w[3] == o.w[3]; }
    bool operator!=(const Hash& o) const { return !(*this == o); }
    explicit operator bool() const { return (w[0] | w[1] | w[2] | w[3]) != 0; }   // all zero = no hash / not there
};

class Hasher
{
public:
    void Add(const void* data, size_t len);
    void Add(const std::string& s) { uint32_t n = (uint32_t)s.size(); Add(&n, 4); Add(s.data(), s.size()); } // with its length
    void Add(const Hash& h) { Add(h.w, sizeof(h.w)); }
    void Add(uint32_t v) { Add(&v, 4); }
    Hash Done();
private:
    void Block(const uint8_t* p);
    uint32_t h[4] = {0, 0, 0, 0};
    uint8_t rest[16];
    size_t nRest = 0;
    uint64_t total = 0;
};

Hash HashOf(const std::string& bytes);      // of the bytes alone, as Blob::hash

// ---- files on disk ------------------------------------------------------------------------------------------------
// Asked from the file itself, not from the folder listing: that one can be out of date for a hard-linked file. The
// change time (NTFS) also moves when a file is replaced by one with the same size and date.
struct FileId
{
    uint64_t size = 0, written = 0, changed = 0;
    bool operator==(const FileId& o) const { return size == o.size && written == o.written && changed == o.changed; }
    bool operator!=(const FileId& o) const { return !(*this == o); }
};
bool GetFileId(const std::string& path, FileId& id);
std::string FileIdText(const FileId& id);
std::string ReadWholeFile(const std::string& path);     // empty if it can't be read
bool ReplaceFileWith(const std::string& path, const std::string& newFile);  // rename over it; tries for 2 seconds

// ---- results ------------------------------------------------------------------------------------------------------
struct Blob;
typedef std::shared_ptr<Blob> BlobPtr;

// The bytes of one result: in memory, in the spool file, or in the previous merged packfile. A result that a later
// step replaced (a merged package that then got files injected) isn't stored anywhere; if it is needed after all,
// NeedContent is thrown and the merge starts again with its steps done anew.
struct Blob
{
    std::string name;       // lower case
    Hash hash;
    unsigned size = 0;

    bool Here() const { return mem || at >= 0; }
    void Load(std::string& out) const;                      // throws NeedContent
    void Head(size_t len, std::string& out) const;          // the first len bytes; throws NeedContent
    void CopyTo(FILE* f) const;                             // throws NeedContent; write errors show in ferror(f)
    bool InOldPack() const { return !mem && at >= 0 && !inSpool; }

    static BlobPtr Make(const std::string& lowerName, std::string&& bytes);
    ~Blob();

    std::shared_ptr<std::string> mem;
    mutable long long at = -1;      // offset in the file it is in
    bool inSpool = false;
};

struct NeedContent { std::string name; };

// A result too big for the memory, made in pieces: they go straight to the spool file. One at a time, and no Blob may
// be made in between.
class BlobWriter
{
public:
    bool Add(const char* data, size_t len);     // false: can't be written
    BlobPtr Done(const std::string& lowerName);
private:
    Hasher hasher;
    unsigned size = 0;
};

void OpenSpool(const std::string& path);        // results past 32 MB and those of a BlobWriter go there; the file deletes itself
void CloseSpool();
void SetOldPack(const std::string& path);       // the file Blob::at points into ("" = close it)

// ---- records ------------------------------------------------------------------------------------------------------
struct Dep
{
    char kind;              // what was asked, see Answer() in srtt_packfile_loader.cpp
    std::string key;
    Hash answer;
};

struct Step
{
    Hash param;                                             // what the caller passed in
    std::vector<Dep> deps;
    std::vector<std::pair<std::string, BlobPtr>> outs;      // name as spelled, bytes
    std::string log, data;                                  // data: whatever else it found out
    DWORD interfaceBytes = 0;
    std::vector<std::string> interfacePegs;
    bool used = false;                                      // by this merge
    bool failedRead = false;                                // a file couldn't be read: not worth keeping
};
typedef std::map<std::string, std::shared_ptr<Step>> StepMap;

// the hashes of a packfile's entries that some merge needed; true as long as the file is the same
struct PackHashes
{
    FileId id;
    std::map<unsigned, Hash> entries;       // entry index -> hash of its (unpacked) bytes
};

struct Records
{
    std::map<std::string, PackHashes> packs;
    StepMap steps;
    std::vector<std::pair<std::string, Hash>> files;        // the merged packfile: lower name, bytes
};

struct Snapshot
{
    bool complete = false;                  // false: only the records are good
    std::vector<std::string> inputs;        // everything the merge depended on, one per line
    std::vector<std::string> outputs;       // the packfiles it left in the cache folder, one per line
    std::string when;
    struct Pack { std::string baseName; bool fromFolder, merged; DWORD numFiles, dirBytes; };
    std::vector<Pack> packs;                // to mount, in priority order
    DWORD interfaceBytes = 0;
    std::vector<std::string> interfacePegs;
    std::vector<std::pair<std::string, DWORD>> needs;
    std::vector<std::pair<std::string, std::string>> names;     // lists for LimitAdjuster
    std::string report;
};

// build: hash of the plugin file. false = no file, a damaged one, or another build's.
bool LoadSnapshot(const std::string& path, const Hash& build, Snapshot& s);
bool LoadRecords(const std::string& path, const Hash& build, Records& r);
bool SaveCache(const std::string& path, const Hash& build, const Snapshot& s, const Records& r);

// ---- packing small things into Step::data -------------------------------------------------------------------------
struct Packer
{
    std::string s;
    void Num(uint32_t v) { s.append((const char*)&v, 4); }
    void Big(uint64_t v) { s.append((const char*)&v, 8); }
    void Str(const std::string& t) { Num((uint32_t)t.size()); s += t; }
    void Add(const Hash& h) { s.append((const char*)h.w, sizeof(h.w)); }
};
struct Unpacker
{
    const std::string& s;
    size_t p = 0;
    bool ok = true;
    explicit Unpacker(const std::string& t) : s(t) {}
    bool Has(size_t n) { if (n > s.size() - p) ok = false; return ok; }
    uint32_t Num() { uint32_t v = 0; if (Has(4)) { memcpy(&v, s.data() + p, 4); p += 4; } return v; }
    uint64_t Big() { uint64_t v = 0; if (Has(8)) { memcpy(&v, s.data() + p, 8); p += 8; } return v; }
    std::string Str() { uint32_t n = Num(); std::string t; if (Has(n)) { t = s.substr(p, n); p += n; } return t; }
    Hash GetHash() { Hash h; if (Has(sizeof(h.w))) { memcpy(h.w, s.data() + p, sizeof(h.w)); p += sizeof(h.w); } return h; }
};

// ---- one cache folder, several copies of the game -----------------------------------------------------------------
// Each running copy holds a shared lock on the cache folder it mounted from, so that no other copy changes the
// packfiles under it. The lock ends with the process.
class FolderLock
{
public:
    enum Part { BUILDING = 0, IN_USE = 1 };
    bool Open(const std::string& folder);                               // makes the folder if needed
    bool Take(Part part, bool shared, DWORD waitMs);
    void Release(Part part);
    void Close();
    bool IsOpen() const { return h != INVALID_HANDLE_VALUE; }
private:
    HANDLE h = INVALID_HANDLE_VALUE;
};
