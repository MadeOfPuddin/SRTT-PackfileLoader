// merge_cache.cpp -- see merge_cache.h

#include "merge_cache.h"
#include <algorithm>
#include <cstring>
#include <io.h>

// ---- hashes ----
static uint32_t Rotl(uint32_t x, int r) { return (x << r) | (x >> (32 - r)); }
static uint32_t Mix(uint32_t h) { h ^= h >> 16; h *= 0x85ebca6b; h ^= h >> 13; h *= 0xc2b2ae35; h ^= h >> 16; return h; }
static const uint32_t C1 = 0x239b961b, C2 = 0xab0e9789, C3 = 0x38b34ae5, C4 = 0xa1e38b93;

void Hasher::Block(const uint8_t* p)
{
    uint32_t k[4];
    memcpy(k, p, 16);
    h[0] ^= Rotl(k[0] * C1, 15) * C2; h[0] = (Rotl(h[0], 19) + h[1]) * 5 + 0x561ccd1b;
    h[1] ^= Rotl(k[1] * C2, 16) * C3; h[1] = (Rotl(h[1], 17) + h[2]) * 5 + 0x0bcaa747;
    h[2] ^= Rotl(k[2] * C3, 17) * C4; h[2] = (Rotl(h[2], 15) + h[3]) * 5 + 0x96cd1c35;
    h[3] ^= Rotl(k[3] * C4, 18) * C1; h[3] = (Rotl(h[3], 13) + h[0]) * 5 + 0x32ac3b17;
}

void Hasher::Add(const void* data, size_t len)
{
    const uint8_t* p = (const uint8_t*)data;
    total += len;
    if (nRest)
    {
        size_t n = (std::min)(len, 16 - nRest);
        memcpy(rest + nRest, p, n);
        nRest += n; p += n; len -= n;
        if (nRest < 16) return;
        Block(rest);
        nRest = 0;
    }
    for (; len >= 16; p += 16, len -= 16) Block(p);
    if (len) memcpy(rest, p, len);
    nRest = len;
}

Hash Hasher::Done()
{
    uint32_t k[4] = {0, 0, 0, 0};
    memcpy(k, rest, nRest);
    if (nRest > 12) h[3] ^= Rotl(k[3] * C4, 18) * C1;
    if (nRest > 8) h[2] ^= Rotl(k[2] * C3, 17) * C4;
    if (nRest > 4) h[1] ^= Rotl(k[1] * C2, 16) * C3;
    if (nRest > 0) h[0] ^= Rotl(k[0] * C1, 15) * C2;
    h[0] ^= (uint32_t)total; h[1] ^= (uint32_t)total; h[2] ^= (uint32_t)total; h[3] ^= (uint32_t)(total ^ (total >> 32));
    h[0] += h[1] + h[2] + h[3]; h[1] += h[0]; h[2] += h[0]; h[3] += h[0];
    for (uint32_t& x : h) x = Mix(x);
    h[0] += h[1] + h[2] + h[3]; h[1] += h[0]; h[2] += h[0]; h[3] += h[0];
    Hash r;
    memcpy(r.w, h, sizeof(h));
    if (!r) r.w[0] = 1;                     // zero means "no hash"
    return r;
}

Hash HashOf(const std::string& bytes)
{
    Hasher h;
    h.Add(bytes.data(), bytes.size());
    return h.Done();
}

// ---- files on disk ----
bool GetFileId(const std::string& path, FileId& id)
{
    HANDLE h = CreateFileA(path.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                           OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
    if (h == INVALID_HANDLE_VALUE) return false;
    FILE_BASIC_INFO b;
    FILE_STANDARD_INFO s;
    bool ok = GetFileInformationByHandleEx(h, FileBasicInfo, &b, sizeof(b)) && GetFileInformationByHandleEx(h, FileStandardInfo, &s, sizeof(s));
    CloseHandle(h);
    if (!ok) return false;
    id.size = s.EndOfFile.QuadPart;
    id.written = b.LastWriteTime.QuadPart;
    id.changed = b.ChangeTime.QuadPart;
    return true;
}

std::string FileIdText(const FileId& id)
{
    char t[80];
    _snprintf(t, sizeof(t), "%llu|%016llX|%016llX", id.size, id.written, id.changed);
    return t;
}

std::string ReadWholeFile(const std::string& path)
{
    std::string s;
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return s;
    long size = _filelength(_fileno(f));
    s.resize(size > 0 ? size : 0);
    if (size > 0 && fread(&s[0], 1, size, f) != (size_t)size) s.clear();
    fclose(f);
    return s;
}

bool ReplaceFileWith(const std::string& path, const std::string& newFile)
{
    for (int i = 0; i < 20; i++)            // a virus scanner may have it open for a moment
    {
        if (i) Sleep(100);
        if (MoveFileExA(newFile.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return true;
        DWORD e = GetLastError();
        if (e != ERROR_ACCESS_DENIED && e != ERROR_SHARING_VIOLATION) return false;
    }
    return false;
}

// ---- results ----
static FILE* g_Spool;
static long long g_SpoolEnd;
static FILE* g_OldPack;
static size_t g_InMemory;
static const size_t MEMORY_FOR_RESULTS = 32 << 20;

void OpenSpool(const std::string& path)
{
    CloseSpool();
    g_Spool = fopen(path.c_str(), "w+bTD");
}

void CloseSpool()
{
    if (g_Spool) fclose(g_Spool);
    g_Spool = nullptr;
    g_SpoolEnd = 0;
}

void SetOldPack(const std::string& path)
{
    if (g_OldPack) fclose(g_OldPack);
    g_OldPack = path.empty() ? nullptr : fopen(path.c_str(), "rb");
}

BlobPtr Blob::Make(const std::string& lowerName, std::string&& bytes)
{
    BlobPtr b = std::make_shared<Blob>();
    b->name = lowerName;
    b->hash = HashOf(bytes);
    b->size = (unsigned)bytes.size();
    if (g_InMemory + bytes.size() > MEMORY_FOR_RESULTS && g_Spool && _fseeki64(g_Spool, g_SpoolEnd, SEEK_SET) == 0
        && fwrite(bytes.data(), 1, bytes.size(), g_Spool) == bytes.size() && fflush(g_Spool) == 0)
    {
        b->at = g_SpoolEnd;
        b->inSpool = true;
        g_SpoolEnd += bytes.size();
        return b;
    }
    b->mem = std::make_shared<std::string>(std::move(bytes));
    g_InMemory += b->size;
    return b;
}

bool BlobWriter::Add(const char* data, size_t len)
{
    if (!g_Spool || (!size && _fseeki64(g_Spool, g_SpoolEnd, SEEK_SET) != 0) || fwrite(data, 1, len, g_Spool) != len) return false;
    hasher.Add(data, len);
    size += (unsigned)len;
    return true;
}

BlobPtr BlobWriter::Done(const std::string& lowerName)
{
    if (!g_Spool || fflush(g_Spool) != 0) return nullptr;
    BlobPtr b = std::make_shared<Blob>();
    b->name = lowerName;
    b->hash = hasher.Done();
    b->size = size;
    b->at = g_SpoolEnd;
    b->inSpool = true;
    g_SpoolEnd += size;
    return b;
}

Blob::~Blob()
{
    if (mem) g_InMemory -= size;
}

void Blob::Head(size_t len, std::string& out) const
{
    len = (std::min)(len, (size_t)size);
    if (mem) { out.assign(*mem, 0, len); return; }
    FILE* f = inSpool ? g_Spool : g_OldPack;
    out.assign(len, '\0');
    if (at < 0 || !f || _fseeki64(f, at, SEEK_SET) != 0 || (len && fread(&out[0], 1, len, f) != len)) { at = -1; throw NeedContent{name}; }
}

void Blob::Load(std::string& out) const
{
    Head(size, out);
    if (!mem && HashOf(out) != hash) { at = -1; throw NeedContent{name}; }
}

void Blob::CopyTo(FILE* to) const
{
    if (mem) { fwrite(mem->data(), 1, mem->size(), to); return; }
    FILE* f = inSpool ? g_Spool : g_OldPack;
    if (at < 0 || !f || _fseeki64(f, at, SEEK_SET) != 0) { at = -1; throw NeedContent{name}; }
    std::vector<char> buf((std::min<size_t>)(size, 1 << 20));
    Hasher h;
    for (unsigned left = size; left;)
    {
        size_t n = (std::min<size_t>)(left, buf.size());
        if (fread(buf.data(), 1, n, f) != n) { at = -1; throw NeedContent{name}; }
        h.Add(buf.data(), n);
        if (fwrite(buf.data(), 1, n, to) != n) return;
        left -= (unsigned)n;
    }
    if (h.Done() != hash) { at = -1; throw NeedContent{name}; }
}

// ---- the cache file ----
// magic, plugin build, then two parts: length, hash, bytes
static const char MAGIC[8] = {'S', 'R', 'T', 'T', 'M', 'C', '0', '1'};

static void PutLines(Packer& p, const std::vector<std::string>& v) { p.Num((uint32_t)v.size()); for (auto& s : v) p.Str(s); }
static std::vector<std::string> GetLines(Unpacker& u)
{
    std::vector<std::string> v;
    for (uint32_t n = u.Num(); n && u.ok; n--) v.push_back(u.Str());
    return v;
}
static void PutId(Packer& p, const FileId& i) { p.Big(i.size); p.Big(i.written); p.Big(i.changed); }
static FileId GetId(Unpacker& u) { FileId i; i.size = u.Big(); i.written = u.Big(); i.changed = u.Big(); return i; }

static bool ReadPart(const std::string& path, const Hash& build, int part, std::string& out)
{
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return false;
    long long size = _filelengthi64(_fileno(f));
    char magic[8];
    Hash b;
    bool ok = fread(magic, 1, 8, f) == 8 && memcmp(magic, MAGIC, 8) == 0 && fread(b.w, 1, 16, f) == 16 && b == build;
    for (int i = 0; ok && i <= part; i++)
    {
        uint32_t len = 0;
        Hash h;
        ok = fread(&len, 1, 4, f) == 4 && fread(h.w, 1, 16, f) == 16 && _ftelli64(f) + len <= size;
        if (ok && i < part) ok = _fseeki64(f, len, SEEK_CUR) == 0;
        else if (ok)
        {
            out.assign(len, '\0');
            ok = (!len || fread(&out[0], 1, len, f) == len) && HashOf(out) == h;
        }
    }
    fclose(f);
    return ok;
}

bool LoadSnapshot(const std::string& path, const Hash& build, Snapshot& s)
{
    std::string bytes;
    if (!ReadPart(path, build, 0, bytes)) return false;
    Unpacker u(bytes);
    s.complete = u.Num() != 0;
    s.inputs = GetLines(u);
    s.outputs = GetLines(u);
    s.when = u.Str();
    for (uint32_t n = u.Num(); n && u.ok; n--)
    {
        Snapshot::Pack p;
        p.baseName = u.Str();
        p.fromFolder = u.Num() != 0;
        p.merged = u.Num() != 0;
        p.numFiles = u.Num();
        p.dirBytes = u.Num();
        s.packs.push_back(p);
    }
    s.interfaceBytes = u.Num();
    s.interfacePegs = GetLines(u);
    for (uint32_t n = u.Num(); n && u.ok; n--)
    {
        std::string name = u.Str();
        s.needs.push_back({name, u.Num()});
    }
    for (uint32_t n = u.Num(); n && u.ok; n--)
    {
        std::string list = u.Str();
        s.names.push_back({list, u.Str()});
    }
    s.report = u.Str();
    return u.ok && u.p == bytes.size();
}

bool LoadRecords(const std::string& path, const Hash& build, Records& r)
{
    std::string bytes;
    if (!ReadPart(path, build, 1, bytes)) return false;
    Unpacker u(bytes);
    for (uint32_t n = u.Num(); n && u.ok; n--)
    {
        PackHashes& p = r.packs[u.Str()];
        p.id = GetId(u);
        for (uint32_t k = u.Num(); k && u.ok; k--) { uint32_t i = u.Num(); p.entries[i] = u.GetHash(); }
    }
    for (uint32_t n = u.Num(); n && u.ok; n--)
    {
        std::string name = u.Str();
        r.files.push_back({name, u.GetHash()});
    }
    for (uint32_t n = u.Num(); n && u.ok; n--)
    {
        auto s = std::make_shared<Step>();
        std::string id = u.Str();
        s->param = u.GetHash();
        for (uint32_t k = u.Num(); k && u.ok; k--)
        {
            Dep d;
            d.kind = (char)u.Num();
            d.key = u.Str();
            d.answer = u.GetHash();
            s->deps.push_back(std::move(d));
        }
        for (uint32_t k = u.Num(); k && u.ok; k--)
        {
            std::string name = u.Str();
            BlobPtr b = std::make_shared<Blob>();
            b->name = u.Str();
            b->hash = u.GetHash();
            b->size = u.Num();
            s->outs.push_back({name, b});
        }
        s->log = u.Str();
        s->data = u.Str();
        s->interfaceBytes = u.Num();
        s->interfacePegs = GetLines(u);
        r.steps[id] = s;
    }
    return u.ok && u.p == bytes.size();
}

bool SaveCache(const std::string& path, const Hash& build, const Snapshot& s, const Records& r)
{
    Packer a, b;
    a.Num(s.complete);
    PutLines(a, s.inputs);
    PutLines(a, s.outputs);
    a.Str(s.when);
    a.Num((uint32_t)s.packs.size());
    for (auto& p : s.packs) { a.Str(p.baseName); a.Num(p.fromFolder); a.Num(p.merged); a.Num(p.numFiles); a.Num(p.dirBytes); }
    a.Num(s.interfaceBytes);
    PutLines(a, s.interfacePegs);
    a.Num((uint32_t)s.needs.size());
    for (auto& n : s.needs) { a.Str(n.first); a.Num(n.second); }
    a.Num((uint32_t)s.names.size());
    for (auto& n : s.names) { a.Str(n.first); a.Str(n.second); }
    a.Str(s.report);

    b.Num((uint32_t)r.packs.size());
    for (auto& p : r.packs)
    {
        b.Str(p.first);
        PutId(b, p.second.id);
        b.Num((uint32_t)p.second.entries.size());
        for (auto& e : p.second.entries) { b.Num(e.first); b.Add(e.second); }
    }
    b.Num((uint32_t)r.files.size());
    for (auto& f : r.files) { b.Str(f.first); b.Add(f.second); }
    b.Num((uint32_t)std::count_if(r.steps.begin(), r.steps.end(), [](auto& x) { return x.second->used && !x.second->failedRead; }));
    for (auto& kv : r.steps)
    {
        const Step& st = *kv.second;
        if (!st.used || st.failedRead) continue;
        b.Str(kv.first);
        b.Add(st.param);
        b.Num((uint32_t)st.deps.size());
        for (auto& d : st.deps) { b.Num((unsigned char)d.kind); b.Str(d.key); b.Add(d.answer); }
        b.Num((uint32_t)st.outs.size());
        for (auto& o : st.outs) { b.Str(o.first); b.Str(o.second->name); b.Add(o.second->hash); b.Num(o.second->size); }
        b.Str(st.log);
        b.Str(st.data);
        b.Num(st.interfaceBytes);
        PutLines(b, st.interfacePegs);
    }

    std::string tmp = path + ".new";
    FILE* f = fopen(tmp.c_str(), "wb");
    if (!f) return false;
    bool ok = fwrite(MAGIC, 1, 8, f) == 8 && fwrite(build.w, 1, 16, f) == 16;
    for (const std::string* p : {&a.s, &b.s})
    {
        uint32_t len = (uint32_t)p->size();
        Hash h = HashOf(*p);
        ok = ok && fwrite(&len, 1, 4, f) == 4 && fwrite(h.w, 1, 16, f) == 16 && fwrite(p->data(), 1, len, f) == len;
    }
    ok = ok && fflush(f) == 0 && _commit(_fileno(f)) == 0;
    ok = fclose(f) == 0 && ok;
    if (ok) ok = ReplaceFileWith(path, tmp);
    if (!ok) DeleteFileA(tmp.c_str());
    return ok;
}

// ---- lock ----
bool FolderLock::Open(const std::string& folder)
{
    Close();
    CreateDirectoryA(folder.c_str(), NULL);
    h = CreateFileA((folder + "\\patch_mods.lock").c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                    OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    return IsOpen();
}

bool FolderLock::Take(Part part, bool shared, DWORD waitMs)
{
    if (!IsOpen()) return false;
    for (DWORD t0 = GetTickCount();;)
    {
        OVERLAPPED o = {};
        o.Offset = part;
        if (LockFileEx(h, LOCKFILE_FAIL_IMMEDIATELY | (shared ? 0 : LOCKFILE_EXCLUSIVE_LOCK), 0, 1, 0, &o)) return true;
        if (GetTickCount() - t0 >= waitMs) return false;
        Sleep(50);
    }
}

void FolderLock::Release(Part part)
{
    OVERLAPPED o = {};
    o.Offset = part;
    if (IsOpen()) UnlockFileEx(h, 0, 1, 0, &o);
}

void FolderLock::Close()
{
    if (IsOpen()) CloseHandle(h);
    h = INVALID_HANDLE_VALUE;
}
