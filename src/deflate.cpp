// deflate.cpp -- small DEFLATE / zlib encoder (RFC 1950/1951) for writing
// merged str2_pc packages. LZ77 with hash chains and one-step lazy matching,
// then per block the smallest of dynamic Huffman, fixed Huffman or stored.
// Output is checked by selftest (str2-check) against inflate.cpp and zlib.
#include "deflate.h"
#include <cstdint>
#include <cstring>
#include <queue>

namespace
{
const int WSIZE = 32768;
const int HBITS = 15;
const int MAX_CHAIN = 256;
const int NICE_LEN = 258;
const size_t BLOCK_SYMS = 16384;

const unsigned short LEN_BASE[29] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
const unsigned char LEN_EXTRA[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
const unsigned short DIST_BASE[30] = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537,
                                      2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
const unsigned char DIST_EXTRA[30] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};
const unsigned char CL_ORDER[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};

struct Sym
{
    unsigned short len;  // literal byte when dist == 0, else match length 3..258
    unsigned short dist; // 0 = literal
};

int LenCode(int len)
{
    int c = 0;
    while (c < 28 && LEN_BASE[c + 1] <= len) c++;
    return c;
}

int DistCode(int dist)
{
    int c = 0;
    while (c < 29 && DIST_BASE[c + 1] <= dist) c++;
    return c;
}

struct BitWriter
{
    std::string& out;
    uint64_t buf = 0;
    int cnt = 0;
    explicit BitWriter(std::string& o) : out(o) {}
    void Put(unsigned value, int bits)
    {
        buf |= (uint64_t)value << cnt;
        cnt += bits;
        while (cnt >= 8) { out += (char)(buf & 0xFF); buf >>= 8; cnt -= 8; }
    }
    void Align() { if (cnt > 0) Put(0, 8 - cnt); }
};

// Huffman code lengths limited to maxBits. Always gives at least two symbols
// a length, so every code is complete (inflaters reject incomplete ones).
void BuildLengths(const unsigned* freqIn, int n, int maxBits, unsigned char* len)
{
    std::vector<uint64_t> freq(freqIn, freqIn + n);
    int used = 0;
    for (int i = 0; i < n; i++) used += freq[i] != 0;
    if (used < 2)
        for (int i = 0; i < n && used < 2; i++)
            if (!freq[i]) { freq[i] = 1; used++; }
    for (;;)
    {
        typedef std::pair<uint64_t, int> Node;
        std::priority_queue<Node, std::vector<Node>, std::greater<Node>> heap;
        std::vector<int> parent(2 * n, -1);
        for (int i = 0; i < n; i++) if (freq[i]) heap.push({freq[i], i});
        int next = n;
        while (heap.size() > 1)
        {
            Node a = heap.top(); heap.pop();
            Node b = heap.top(); heap.pop();
            parent[a.second] = parent[b.second] = next;
            heap.push({a.first + b.first, next++});
        }
        int maxDepth = 0;
        for (int i = 0; i < n; i++)
        {
            int d = 0;
            if (freq[i]) for (int p = parent[i]; p >= 0; p = parent[p]) d++;
            len[i] = (unsigned char)d;
            if (d > maxDepth) maxDepth = d;
        }
        if (maxDepth <= maxBits) return;
        for (auto& f : freq) if (f) f = (f + 1) / 2; // flatten and retry
    }
}

// Canonical codes, bit-reversed for LSB-first output.
void BuildCodes(const unsigned char* len, int n, unsigned short* code)
{
    int count[16] = {0}, next[16] = {0};
    for (int i = 0; i < n; i++) count[len[i]]++;
    count[0] = 0;
    for (int b = 1, c = 0; b < 16; b++) { c = (c + count[b - 1]) << 1; next[b] = c; }
    for (int i = 0; i < n; i++)
    {
        if (!len[i]) { code[i] = 0; continue; }
        unsigned c = next[len[i]]++, r = 0;
        for (int b = 0; b < len[i]; b++) r |= ((c >> b) & 1) << (len[i] - 1 - b);
        code[i] = (unsigned short)r;
    }
}

struct Encoder
{
    const unsigned char* in;
    size_t total;
    std::vector<int> head, prev;
    size_t inserted = 0;
    BitWriter bw;

    Encoder(const unsigned char* data, size_t n, std::string& out)
        : in(data), total(n), head(1 << HBITS, -1), prev(n ? n : 1, -1), bw(out) {}

    unsigned Hash(size_t p) const
    {
        uint32_t v = (uint32_t)in[p] << 16 | (uint32_t)in[p + 1] << 8 | in[p + 2];
        return (v * 2654435761u) >> (32 - HBITS);
    }
    void InsertUpTo(size_t q)
    {
        for (; inserted < q; inserted++)
            if (inserted + 2 < total)
            {
                unsigned h = Hash(inserted);
                prev[inserted] = head[h];
                head[h] = (int)inserted;
            }
    }
    // Longest earlier match for position p that ends by `end`.
    int Find(size_t p, size_t end, int& dist)
    {
        InsertUpTo(p);
        int maxLen = (int)(end - p < 258 ? end - p : 258);
        if (maxLen < 3 || p + 2 >= total) return 0;
        int best = 0, chain = MAX_CHAIN;
        for (int cand = head[Hash(p)]; cand >= 0 && p - cand <= WSIZE && chain-- > 0; cand = prev[cand])
        {
            if (in[cand + best] != in[p + best] || in[cand] != in[p]) continue;
            int l = 0;
            while (l < maxLen && in[cand + l] == in[p + l]) l++;
            if (l > best)
            {
                best = l;
                dist = (int)(p - cand);
                if (l >= NICE_LEN || l == maxLen) break;
            }
        }
        if (best == 3 && dist > 4096) best = 0; // a far 3-byte match costs more than three literals
        return best >= 3 ? best : 0;
    }

    void WriteSyms(const std::vector<Sym>& syms, const unsigned short* lc, const unsigned char* ll,
                   const unsigned short* dc, const unsigned char* dl)
    {
        for (const Sym& s : syms)
        {
            if (!s.dist) { bw.Put(lc[s.len], ll[s.len]); continue; }
            int c = LenCode(s.len);
            bw.Put(lc[257 + c], ll[257 + c]);
            bw.Put(s.len - LEN_BASE[c], LEN_EXTRA[c]);
            int d = DistCode(s.dist);
            bw.Put(dc[d], dl[d]);
            bw.Put(s.dist - DIST_BASE[d], DIST_EXTRA[d]);
        }
        bw.Put(lc[256], ll[256]);
    }

    void Block(const std::vector<Sym>& syms, size_t rawStart, size_t rawEnd)
    {
        unsigned lf[286] = {0}, df[30] = {0};
        uint64_t extraBits = 0;
        for (const Sym& s : syms)
        {
            if (!s.dist) { lf[s.len]++; continue; }
            int c = LenCode(s.len), d = DistCode(s.dist);
            lf[257 + c]++; df[d]++;
            extraBits += LEN_EXTRA[c] + DIST_EXTRA[d];
        }
        lf[256] = 1;

        unsigned char ll[286], dl[30];
        BuildLengths(lf, 286, 15, ll);
        BuildLengths(df, 30, 15, dl);
        int hlit = 286, hdist = 30;
        while (hlit > 257 && !ll[hlit - 1]) hlit--;
        while (hdist > 1 && !dl[hdist - 1]) hdist--;

        // run-length coded code lengths: {symbol, extra value}
        unsigned char lens[316];
        memcpy(lens, ll, hlit);
        memcpy(lens + hlit, dl, hdist);
        int n = hlit + hdist;
        std::vector<std::pair<int, int>> rle;
        for (int i = 0; i < n;)
        {
            int cur = lens[i], run = 1;
            while (i + run < n && lens[i + run] == cur) run++;
            i += run;
            if (cur == 0)
            {
                while (run >= 11) { int r = run < 138 ? run : 138; rle.push_back({18, r - 11}); run -= r; }
                if (run >= 3) { rle.push_back({17, run - 3}); run = 0; }
                while (run-- > 0) rle.push_back({0, 0});
            }
            else
            {
                rle.push_back({cur, 0}); run--;
                while (run >= 3) { int r = run < 6 ? run : 6; rle.push_back({16, r - 3}); run -= r; }
                while (run-- > 0) rle.push_back({cur, 0});
            }
        }
        unsigned cf[19] = {0};
        for (auto& r : rle) cf[r.first]++;
        unsigned char cl[19];
        BuildLengths(cf, 19, 7, cl);
        int hclen = 19;
        while (hclen > 4 && !cl[CL_ORDER[hclen - 1]]) hclen--;

        uint64_t dyn = 3 + 14 + 3 * hclen, fix = 3, raw = rawEnd - rawStart;
        for (auto& r : rle) dyn += cl[r.first] + (r.first == 16 ? 2 : r.first == 17 ? 3 : r.first == 18 ? 7 : 0);
        for (int i = 0; i < 286; i++)
        {
            dyn += (uint64_t)lf[i] * ll[i];
            fix += (uint64_t)lf[i] * (i < 144 ? 8 : i < 256 ? 9 : i < 280 ? 7 : 8);
        }
        for (int i = 0; i < 30; i++) { dyn += (uint64_t)df[i] * dl[i]; fix += (uint64_t)df[i] * 5; }
        dyn += extraBits; fix += extraBits;
        uint64_t stored = raw * 8 + (raw / 65535 + 1) * (3 + 7 + 32);

        if (raw > 0 && stored < dyn && stored < fix)
        {
            for (size_t p = rawStart; p < rawEnd;)
            {
                unsigned chunk = (unsigned)(rawEnd - p < 65535 ? rawEnd - p : 65535);
                bw.Put(0, 3);
                bw.Align();
                bw.Put(chunk, 16);
                bw.Put(~chunk & 0xFFFF, 16);
                for (unsigned k = 0; k < chunk; k++) bw.Put(in[p + k], 8);
                p += chunk;
            }
            return;
        }
        unsigned short lc[288], dc[30];
        if (fix <= dyn)
        {
            unsigned char fl[288], fd[30];
            for (int i = 0; i < 288; i++) fl[i] = i < 144 ? 8 : i < 256 ? 9 : i < 280 ? 7 : 8;
            for (int i = 0; i < 30; i++) fd[i] = 5;
            BuildCodes(fl, 288, lc);
            BuildCodes(fd, 30, dc);
            bw.Put(0, 1);
            bw.Put(1, 2);
            WriteSyms(syms, lc, fl, dc, fd);
            return;
        }
        unsigned short cc[19];
        BuildCodes(ll, 286, lc);
        BuildCodes(dl, 30, dc);
        BuildCodes(cl, 19, cc);
        bw.Put(0, 1);
        bw.Put(2, 2);
        bw.Put(hlit - 257, 5);
        bw.Put(hdist - 1, 5);
        bw.Put(hclen - 4, 4);
        for (int i = 0; i < hclen; i++) bw.Put(cl[CL_ORDER[i]], 3);
        for (auto& r : rle)
        {
            bw.Put(cc[r.first], cl[r.first]);
            if (r.first == 16) bw.Put(r.second, 2);
            else if (r.first == 17) bw.Put(r.second, 3);
            else if (r.first == 18) bw.Put(r.second, 7);
        }
        WriteSyms(syms, lc, ll, dc, dl);
    }

    // One piece [start, end): blocks, then a sync flush.
    void Piece(size_t start, size_t end)
    {
        std::vector<Sym> syms;
        size_t blockStart = start;
        for (size_t p = start; p < end;)
        {
            int dist = 0, len = Find(p, end, dist);
            if (len && len < NICE_LEN && p + 1 < end)
            {
                int dist2 = 0, len2 = Find(p + 1, end, dist2);
                if (len2 > len) len = 0; // a literal now, the longer match next round
            }
            if (len) { syms.push_back({(unsigned short)len, (unsigned short)dist}); p += len; }
            else { syms.push_back({in[p], 0}); p++; }
            if (syms.size() >= BLOCK_SYMS || p >= end)
            {
                Block(syms, blockStart, p);
                syms.clear();
                blockStart = p;
            }
        }
        bw.Put(0, 3); // sync flush: empty stored block
        bw.Align();
        bw.Put(0x0000, 16);
        bw.Put(0xFFFF, 16);
    }
};
} // namespace

std::string ZlibDeflateSync(const std::vector<const std::string*>& pieces, std::vector<unsigned>& pieceSizes)
{
    std::string all;
    for (auto* p : pieces) all += *p;
    std::string out = "\x78\xDA";
    Encoder enc((const unsigned char*)all.data(), all.size(), out);
    pieceSizes.clear();
    size_t pos = 0, written = 0;
    for (auto* p : pieces)
    {
        enc.Piece(pos, pos + p->size());
        pos += p->size();
        pieceSizes.push_back((unsigned)(out.size() - written));
        written = out.size();
    }
    return out;
}
