#pragma once
#include <string>
#include <vector>

// Compresses `pieces` back to back as ONE zlib stream the way the game's
// condensed str2_pc packages are written: zlib header (78 DA), each piece
// ended by a sync flush (empty stored block 00 00 FF FF), no final block and
// no Adler-32 trailer. The LZ77 window runs across pieces, as zlib's does.
// pieceSizes[i] = compressed bytes that belong to piece i (the first one
// includes the 2-byte header) -- the str2 directory's compressed sizes.
std::string ZlibDeflateSync(const std::vector<const std::string*>& pieces, std::vector<unsigned>& pieceSizes);
