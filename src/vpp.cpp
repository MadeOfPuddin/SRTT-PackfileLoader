#include "vpp.h"
#include "inflate.h"
#include <cstdio>
#include <cstring>
#include <cstdint>
#include <string.h>
#include <io.h>

namespace
{
const uint32_t VPP_MAGIC = 0x51890ACE;
const uint32_t ALIGN = 0x800;
const uint32_t FLAG_COMPRESSED = 1;
const uint32_t FLAG_CONDENSED = 2;

uint32_t Align(uint32_t x) { return (x + ALIGN - 1) & ~(ALIGN - 1); }

uint32_t U32(const unsigned char* p) { uint32_t v; memcpy(&v, p, 4); return v; }

bool ReadAt(FILE* f, uint32_t offset, void* buf, size_t len)
{
    // 64-bit seek: sr3_city_1.vpp_pc is ~2.6GB, past a signed long.
    return _fseeki64(f, (long long)offset, SEEK_SET) == 0 && fread(buf, 1, len, f) == len;
}
} // namespace

bool VppPack::Open(const std::string& p, std::string& err)
{
    path = p;
    entries.clear();
    FILE* f = fopen(p.c_str(), "rb");
    if (!f) { err = "could not open"; return false; }

    unsigned char header[0x170];
    bool ok = ReadAt(f, 0, header, sizeof(header));
    if (!ok || U32(header) != VPP_MAGIC || U32(header + 4) != 6)
    {
        fclose(f);
        err = "not a VPP v6 packfile";
        return false;
    }
    flags = U32(header + 0x14c);
    uint32_t numFiles = U32(header + 0x154);
    uint32_t dirSize = U32(header + 0x15c);
    uint32_t namesSize = U32(header + 0x160);
    if (flags & FLAG_CONDENSED)
    {
        fclose(f);
        err = "condensed packfiles are not supported";
        return false;
    }
    if (dirSize != numFiles * 24 || namesSize > 0x1000000)
    {
        fclose(f);
        err = "corrupt header";
        return false;
    }

    std::vector<unsigned char> dir(dirSize), names(namesSize + 1, 0);
    uint32_t namesOffset = Align(ALIGN + dirSize);
    uint32_t dataOffset = Align(namesOffset + namesSize);
    ok = ReadAt(f, ALIGN, dir.data(), dirSize) && ReadAt(f, namesOffset, names.data(), namesSize);
    fclose(f);
    if (!ok) { err = "truncated directory"; return false; }

    uint32_t streamPos = dataOffset;
    entries.reserve(numFiles);
    for (uint32_t i = 0; i < numFiles; i++)
    {
        const unsigned char* e = &dir[i * 24];
        uint32_t nameOff = U32(e), off = U32(e + 8), size = U32(e + 12), csize = U32(e + 16);
        if (nameOff >= namesSize) { err = "corrupt directory"; return false; }
        VppEntry entry;
        entry.name = (const char*)&names[nameOff];
        entry.size = size;
        if (flags & FLAG_COMPRESSED)
        {
            entry.stored = csize;
            entry.fileOffset = streamPos;
            streamPos = Align(streamPos + csize);
        }
        else
        {
            entry.stored = size;
            entry.fileOffset = dataOffset + off;
        }
        entries.push_back(entry);
    }
    return true;
}

int VppPack::Find(const std::string& name) const
{
    for (size_t i = 0; i < entries.size(); i++)
        if (_stricmp(entries[i].name.c_str(), name.c_str()) == 0)
            return (int)i;
    return -1;
}

// How many packs may stay open between reads: the C runtime has 512 files for everything, and there can be 512 mods.
static int g_KeptOpen;
static const int KEEP_OPEN = 100;

std::shared_ptr<FILE> VppPack::File() const
{
    if (file) return file;
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return nullptr;
    if (g_KeptOpen >= KEEP_OPEN) return std::shared_ptr<FILE>(f, fclose);   // for this read only
    g_KeptOpen++;
    file.reset(f, [](FILE* x) { fclose(x); g_KeptOpen--; });
    return file;
}

bool VppPack::Read(int index, std::string& out, std::string& err) const
{
    const VppEntry& e = entries[index];
    std::shared_ptr<FILE> f = File();
    if (!f) { err = "could not open"; return false; }
    std::string stored(e.stored, '\0');
    if (e.stored && !ReadAt(f.get(), e.fileOffset, &stored[0], e.stored)) { err = "could not read " + e.name; return false; }

    if (!(flags & FLAG_COMPRESSED))
    {
        out.swap(stored);
        return true;
    }
    out.assign(e.size, '\0');
    if (e.size && !ZlibInflate((const unsigned char*)stored.data(), stored.size(), (unsigned char*)&out[0], e.size))
    {
        err = "could not decompress " + e.name;
        return false;
    }
    return true;
}

bool VppPack::ReadHead(int index, size_t len, std::string& out, std::string& err) const
{
    const VppEntry& e = entries[index];
    if ((flags & FLAG_COMPRESSED) || len >= e.stored) return Read(index, out, err);
    std::shared_ptr<FILE> f = File();
    if (!f) { err = "could not open"; return false; }
    out.assign(len, '\0');
    if (len && !ReadAt(f.get(), e.fileOffset, &out[0], len)) { err = "could not read " + e.name; return false; }
    return true;
}

bool VppPack::ReadPart(int index, unsigned offset, size_t len, char* to, std::string& err) const
{
    const VppEntry& e = entries[index];
    std::shared_ptr<FILE> f = File();
    if (!f) { err = "could not open"; return false; }
    if ((flags & FLAG_COMPRESSED) || offset > e.stored || len > e.stored - offset || (len && !ReadAt(f.get(), e.fileOffset + offset, to, len)))
    {
        err = "could not read " + e.name;
        return false;
    }
    return true;
}

bool VppWrite(const std::string& path, const std::vector<VppItem>& files, std::string& err)
{
    std::string names, dir;
    unsigned long long data = 0;
    for (size_t i = 0; i < files.size(); i++)
    {
        uint32_t e[6] = {(uint32_t)names.size(), 0, (uint32_t)data, (uint32_t)files[i].size, 0xFFFFFFFF, 0};
        dir.append((const char*)e, sizeof(e));
        names += files[i].name;
        names += '\0';
        data += files[i].size;
        if (i + 1 < files.size()) data = (data + ALIGN - 1) & ~(unsigned long long)(ALIGN - 1);
        if (data > 0xF0000000ull) { err = "more than 4 GB of files"; return false; }
    }
    uint32_t namesOffset = Align(ALIGN + (uint32_t)dir.size());
    uint32_t dataStart = Align(namesOffset + (uint32_t)names.size());

    std::string head(ALIGN, '\0');
    uint32_t hdr[2] = {VPP_MAGIC, 6};
    memcpy(&head[0], hdr, sizeof(hdr));
    uint32_t info[8] = {0, 0, (uint32_t)files.size(), dataStart + (uint32_t)data, (uint32_t)dir.size(), (uint32_t)names.size(),
                        (uint32_t)data, 0xFFFFFFFF};
    memcpy(&head[0x14c], info, sizeof(info));
    head += dir;
    head.resize(namesOffset, '\0');
    head += names;
    head.resize(dataStart, '\0');

    FILE* f = fopen(path.c_str(), "wb");
    if (!f) { err = "could not create " + path; return false; }
    static const char zeros[ALIGN] = {};
    try
    {
        bool ok = fwrite(head.data(), 1, head.size(), f) == head.size();
        unsigned long long pos = 0;
        for (size_t i = 0; ok && i < files.size(); i++)
        {
            ok = files[i].put(f, err) && _ftelli64(f) == (long long)(dataStart + pos + files[i].size);
            if (!ok && err.empty()) err = "could not write " + files[i].name + " to " + path;
            pos += files[i].size;
            size_t pad = i + 1 < files.size() ? (size_t)(-(long long)pos & (ALIGN - 1)) : 0;
            ok = ok && fwrite(zeros, 1, pad, f) == pad;
            pos += pad;
        }
        ok = ok && fflush(f) == 0 && _commit(_fileno(f)) == 0;
        ok = fclose(f) == 0 && ok;
        f = nullptr;
        if (ok) return true;
    }
    catch (...)
    {
        if (f) fclose(f);
        remove(path.c_str());
        throw;
    }
    if (err.empty()) err = "could not write " + path;
    remove(path.c_str());
    return false;
}
