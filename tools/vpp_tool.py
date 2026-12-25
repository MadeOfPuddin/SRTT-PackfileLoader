"""Minimal Saints Row: The Third .vpp_pc (VPP version 6) tool.

    python vpp_tool.py list    <pack.vpp_pc>
    python vpp_tool.py extract <pack.vpp_pc> <out_dir> [name ...]
    python vpp_tool.py pack    <out.vpp_pc> <file or folder> [...]

`pack` takes files and/or folders; a folder is walked recursively (in
sorted order). Packfiles have no folders inside, so every file is stored
under its bare filename -- subfolders only organise the source. Files of
the same name (e.g. a/items.xtbl and b/items.xtbl) are ALL packed: the
packfile loader merges them like separate mods, the one packed first
taking priority (log labels "<pack> #1", "#2", ...).

Layout (reverse-engineered from the game's own packfiles):
  0x000  u32 magic 0x51890ACE, u32 version 6, rest of the 0x800 header zero
         except a block at 0x14C:
           flags, 0, num_files, pack_size, dir_size, names_size,
           data_size (uncompressed total), compressed_size (-1 if stored)
         flags bit 0 = compressed (per-file zlib streams; with bit 1
         "condensed" too: one stream for the whole data block)
  0x800  directory: num_files x 24 bytes
           name_offset, 0, data_offset, size, compressed_size (-1), 0
  then   names block (NUL-terminated, 0x800-aligned start)
  then   data block (0x800-aligned start); every file 0x800-aligned.
         Stored packs: file i at data_start + data_offset.
         Compressed packs: data_offset is in uncompressed space; the zlib
         streams sit back to back in the data block, each 0x800-aligned.

`pack` always writes an uncompressed packfile (flags 0), which the game
reads fine (items.vpp_pc and patch_uncompressed.vpp_pc are stored that way).
"""
import os
import struct
import sys
import zlib

MAGIC = 0x51890ACE
ALIGN = 0x800


def align(x):
    return (x + ALIGN - 1) & ~(ALIGN - 1)


def read_pack(path):
    d = open(path, 'rb').read()
    magic, version = struct.unpack_from('<2I', d, 0)
    if magic != MAGIC or version != 6:
        raise SystemExit(f'{path}: not a VPP v6 packfile')
    flags, _, nf, _, dsz, nsz, _, _ = struct.unpack_from('<8I', d, 0x14C)
    names_off = align(ALIGN + dsz)
    data_off = align(names_off + nsz)
    entries = []
    cpos = data_off
    # compressed + condensed (flags 3, soundboot.vpp_pc): ONE zlib stream for
    # the whole data block, files at their offsets inside it
    whole = zlib.decompressobj().decompress(d[data_off:]) if flags & 3 == 3 else None
    for i in range(nf):
        noff, _, off, size, csize, _ = struct.unpack_from('<6I', d, ALIGN + i * 24)
        name = d[names_off + noff:d.index(b'\0', names_off + noff)].decode('latin1')
        if whole is not None:
            raw = whole[off:off + size]
        elif flags & 1:
            raw = zlib.decompressobj().decompress(d[cpos:cpos + csize])
            cpos = align(cpos + csize)
        else:
            raw = d[data_off + off:data_off + off + size]
        if len(raw) != size:
            raise SystemExit(f'{name}: got {len(raw)} bytes, expected {size}')
        entries.append((name, raw))
    return flags, entries


def write_pack(path, files):
    names = b''
    name_offs = []
    for name, _ in files:
        name_offs.append(len(names))
        names += name.encode('latin1') + b'\0'
    dir_size = len(files) * 24
    names_off = align(ALIGN + dir_size)
    data_start = align(names_off + len(names))

    directory = b''
    data = bytearray()
    for (name, raw), noff in zip(files, name_offs):
        off = len(data)
        directory += struct.pack('<6I', noff, 0, off, len(raw), 0xFFFFFFFF, 0)
        data += raw
        if name != files[-1][0]:
            data += b'\0' * (align(len(data)) - len(data))
    total = data_start + len(data)

    header = bytearray(ALIGN)
    struct.pack_into('<2I', header, 0, MAGIC, 6)
    struct.pack_into('<8I', header, 0x14C, 0, 0, len(files), total, dir_size,
                     len(names), len(data), 0xFFFFFFFF)
    out = bytearray(header)
    out += directory
    out += b'\0' * (names_off - len(out))
    out += names
    out += b'\0' * (data_start - len(out))
    out += data
    assert len(out) == total
    if os.path.exists(path):
        os.remove(path)                 # may be hard-linked into test mirrors: never write in place
    open(path, 'wb').write(out)


def main(argv):
    if len(argv) < 3:
        raise SystemExit(__doc__)
    cmd, pack = argv[1], argv[2]
    if cmd == 'list':
        flags, entries = read_pack(pack)
        print(f'flags=0x{flags:x} files={len(entries)}')
        for name, raw in entries:
            print(f'{len(raw):10d}  {name}')
    elif cmd == 'extract':
        out_dir = argv[3]
        wanted = {n.lower() for n in argv[4:]}
        os.makedirs(out_dir, exist_ok=True)
        for name, raw in read_pack(pack)[1]:
            if not wanted or name.lower() in wanted:
                open(os.path.join(out_dir, name), 'wb').write(raw)
                print('extracted', name)
    elif cmd == 'pack':
        paths = []
        for p in argv[3:]:
            if os.path.isdir(p):
                for root, dirs, names in os.walk(p):
                    dirs.sort()
                    paths += [os.path.join(root, n) for n in sorted(names)]
            else:
                paths.append(p)
        files = [(os.path.basename(p), open(p, 'rb').read()) for p in paths]
        if not files:
            raise SystemExit('nothing to pack')
        write_pack(pack, files)
        print(f'wrote {pack} ({len(files)} files)')
    else:
        raise SystemExit(__doc__)


if __name__ == '__main__':
    main(sys.argv)
