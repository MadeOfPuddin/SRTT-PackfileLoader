#pragma once
#include <cstddef>

// Decompresses one zlib stream into exactly dstLen bytes. Returns false on
// any malformed input or if the output isn't exactly dstLen bytes long.
bool ZlibInflate(const unsigned char* src, size_t srcLen, unsigned char* dst, size_t dstLen);
