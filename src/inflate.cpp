// inflate.cpp -- minimal zlib/DEFLATE decoder (RFC 1950/1951), after Mark
// Adler's public-domain "puff". Only used to read compressed .vpp_pc
// packfiles (per-file zlib streams), so it favors simplicity over speed.

#include "inflate.h"
#include <cstring>

namespace
{
const int MAXBITS = 15;
const int MAXLCODES = 286;
const int MAXDCODES = 30;
const int FIXLCODES = 288;

struct State
{
    const unsigned char* in;
    size_t inLen, inPos;
    unsigned char* out;
    size_t outLen, outPos;
    unsigned bitBuf;
    int bitCnt;
    bool error;

    int Bits(int need)
    {
        unsigned val = bitBuf;
        while (bitCnt < need)
        {
            if (inPos >= inLen) { error = true; return 0; }
            val |= (unsigned)in[inPos++] << bitCnt;
            bitCnt += 8;
        }
        bitBuf = val >> need;
        bitCnt -= need;
        return (int)(val & ((1u << need) - 1));
    }
};

struct Huffman
{
    short count[MAXBITS + 1];
    short symbol[FIXLCODES > MAXLCODES + MAXDCODES ? FIXLCODES : MAXLCODES + MAXDCODES];
};

// Returns 0 for a complete code, >0 for incomplete, <0 for over-subscribed.
int Construct(Huffman& h, const short* length, int n)
{
    memset(h.count, 0, sizeof(h.count));
    for (int s = 0; s < n; s++)
        h.count[length[s]]++;
    if (h.count[0] == n)
        return 0;
    int left = 1;
    for (int len = 1; len <= MAXBITS; len++)
    {
        left <<= 1;
        left -= h.count[len];
        if (left < 0)
            return left;
    }
    short offs[MAXBITS + 1];
    offs[1] = 0;
    for (int len = 1; len < MAXBITS; len++)
        offs[len + 1] = offs[len] + h.count[len];
    for (int s = 0; s < n; s++)
        if (length[s] != 0)
            h.symbol[offs[length[s]]++] = (short)s;
    return left;
}

int Decode(State& s, const Huffman& h)
{
    int code = 0, first = 0, index = 0;
    for (int len = 1; len <= MAXBITS; len++)
    {
        code |= s.Bits(1);
        if (s.error) return -1;
        int count = h.count[len];
        if (code - count < first)
            return h.symbol[index + (code - first)];
        index += count;
        first += count;
        first <<= 1;
        code <<= 1;
    }
    s.error = true;
    return -1;
}

bool Stored(State& s)
{
    s.bitBuf = 0;
    s.bitCnt = 0;
    if (s.inPos + 4 > s.inLen) return false;
    unsigned len = s.in[s.inPos] | (s.in[s.inPos + 1] << 8);
    unsigned nlen = s.in[s.inPos + 2] | (s.in[s.inPos + 3] << 8);
    s.inPos += 4;
    if (len != (~nlen & 0xffff)) return false;
    if (s.inPos + len > s.inLen || s.outPos + len > s.outLen) return false;
    memcpy(s.out + s.outPos, s.in + s.inPos, len);
    s.inPos += len;
    s.outPos += len;
    return true;
}

bool Codes(State& s, const Huffman& lencode, const Huffman& distcode)
{
    static const short lbase[29] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31,
                                    35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
    static const short lext[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2,
                                   3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
    static const short dbase[30] = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193,
                                    257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145,
                                    8193, 12289, 16385, 24577};
    static const short dext[30] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6,
                                   7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};
    for (;;)
    {
        int symbol = Decode(s, lencode);
        if (symbol < 0) return false;
        if (symbol < 256)
        {
            if (s.outPos >= s.outLen) return false;
            s.out[s.outPos++] = (unsigned char)symbol;
        }
        else if (symbol == 256)
        {
            return true;
        }
        else
        {
            symbol -= 257;
            if (symbol >= 29) return false;
            size_t len = lbase[symbol] + s.Bits(lext[symbol]);
            int dsym = Decode(s, distcode);
            if (dsym < 0 || dsym >= 30) return false;
            size_t dist = dbase[dsym] + s.Bits(dext[dsym]);
            if (s.error || dist > s.outPos || s.outPos + len > s.outLen) return false;
            for (; len; len--, s.outPos++)
                s.out[s.outPos] = s.out[s.outPos - dist];
        }
    }
}

bool Fixed(State& s)
{
    static bool built = false;
    static Huffman lencode, distcode;
    if (!built)
    {
        short lengths[FIXLCODES];
        int sym = 0;
        for (; sym < 144; sym++) lengths[sym] = 8;
        for (; sym < 256; sym++) lengths[sym] = 9;
        for (; sym < 280; sym++) lengths[sym] = 7;
        for (; sym < FIXLCODES; sym++) lengths[sym] = 8;
        Construct(lencode, lengths, FIXLCODES);
        for (sym = 0; sym < MAXDCODES; sym++) lengths[sym] = 5;
        Construct(distcode, lengths, MAXDCODES);
        built = true;
    }
    return Codes(s, lencode, distcode);
}

bool Dynamic(State& s)
{
    static const short order[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
    short lengths[MAXLCODES + MAXDCODES];
    int nlen = s.Bits(5) + 257;
    int ndist = s.Bits(5) + 1;
    int ncode = s.Bits(4) + 4;
    if (s.error || nlen > MAXLCODES || ndist > MAXDCODES) return false;

    int index;
    for (index = 0; index < ncode; index++) lengths[order[index]] = (short)s.Bits(3);
    for (; index < 19; index++) lengths[order[index]] = 0;
    Huffman lencode, distcode;
    if (s.error || Construct(lencode, lengths, 19) != 0) return false;

    index = 0;
    while (index < nlen + ndist)
    {
        int symbol = Decode(s, lencode);
        if (symbol < 0) return false;
        if (symbol < 16)
        {
            lengths[index++] = (short)symbol;
            continue;
        }
        short len = 0;
        if (symbol == 16)
        {
            if (index == 0) return false;
            len = lengths[index - 1];
            symbol = 3 + s.Bits(2);
        }
        else if (symbol == 17)
            symbol = 3 + s.Bits(3);
        else
            symbol = 11 + s.Bits(7);
        if (s.error || index + symbol > nlen + ndist) return false;
        while (symbol--) lengths[index++] = len;
    }
    if (lengths[256] == 0) return false;

    int err = Construct(lencode, lengths, nlen);
    if (err < 0 || (err > 0 && nlen - lencode.count[0] != 1)) return false;
    err = Construct(distcode, lengths + nlen, ndist);
    if (err < 0 || (err > 0 && ndist - distcode.count[0] != 1)) return false;
    return Codes(s, lencode, distcode);
}
} // namespace

bool ZlibInflate(const unsigned char* src, size_t srcLen, unsigned char* dst, size_t dstLen)
{
    // 2-byte zlib header: CM must be 8 (deflate), no preset dictionary.
    if (srcLen < 2 || (src[0] & 0x0f) != 8 || ((src[0] << 8) | src[1]) % 31 != 0 || (src[1] & 0x20))
        return false;

    State s = {};
    s.in = src;
    s.inLen = srcLen;
    s.inPos = 2;
    s.out = dst;
    s.outLen = dstLen;

    // The game's packfile streams are sync-flushed rather than finished:
    // the data ends with complete blocks but no block has BFINAL set (Python's
    // zlib reports them as not at EOF too). So stop as soon as the expected
    // size has been produced, not only at a final block.
    int last;
    do
    {
        last = s.Bits(1);
        int type = s.Bits(2);
        if (s.error) return false;
        bool ok = type == 0 ? Stored(s) : type == 1 ? Fixed(s) : type == 2 ? Dynamic(s) : false;
        if (!ok || s.error) return false;
        if (s.outPos == dstLen) return true;
    } while (!last);
    return false;
}
