#pragma once
// Reading and writing SR3 .vpp_pc packfiles (VPP version 6). Layout is
// documented in vpp_tool.py.

#include <cstdio>
#include <functional>
#include <memory>
#include <string>
#include <vector>

struct VppEntry
{
    std::string name;
    unsigned size;       // uncompressed
    unsigned stored;     // bytes on disk (== size when not compressed)
    unsigned fileOffset; // absolute offset of the data / zlib stream
};

struct VppPack
{
    std::string path;
    unsigned flags = 0;
    std::vector<VppEntry> entries;

    // Reads the header and directory. On failure returns false and sets err.
    bool Open(const std::string& path, std::string& err);
    // Index of an entry by case-insensitive name, or -1.
    int Find(const std::string& name) const;
    bool Read(int index, std::string& out, std::string& err) const;
    // Only the first `len` bytes of an entry (all of it when it is shorter or compressed).
    bool ReadHead(int index, size_t len, std::string& out, std::string& err) const;
    // `len` bytes from `offset` on of an entry; not in a compressed packfile.
    bool ReadPart(int index, unsigned offset, size_t len, char* to, std::string& err) const;
    // The file stays open between reads (of up to 100 packs); Close (or the destructor) closes it.
    void Close() const { file.reset(); }

private:
    mutable std::shared_ptr<FILE> file;
    std::shared_ptr<FILE> File() const;
};

// One file for VppWrite: put(f, err) writes exactly `size` bytes to f.
struct VppItem
{
    std::string name;
    unsigned long long size;
    std::function<bool(FILE* f, std::string& err)> put;
};

// Writes an uncompressed packfile containing exactly these files, one after another (nothing is collected in
// memory), and flushes it to the disk. On failure returns false and sets err; the half-written file is deleted.
bool VppWrite(const std::string& path, const std::vector<VppItem>& files, std::string& err);
