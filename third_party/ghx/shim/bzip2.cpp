// Pulseforge Rewrite's bzip2 decoder for the GHX reader: one whole .bz2 stream
// from memory, as libbzip2's BZ2_bzDecompress gives it when it has all of the
// input and enough room for the output. Written from the format as libbzip2
// 1.0.8 reads it: Huffman-coded MTF/RLE2 symbols, the inverse Burrows-Wheeler
// transform, the initial run-length coding and both CRCs. Blocks from bzip2
// 0.9.0's "randomised" mode are refused.

#include "bzlib.h"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace {

class Bits {
public:
    Bits(const unsigned char* p, std::size_t n) : p_(p), n_(n) {}
    std::uint32_t get(int k) {  // k <= 32, most significant bit first
        while (have_ < k) {
            acc_ = acc_ << 8 | (pos_ < n_ ? p_[pos_] : 0);
            over_ |= pos_ >= n_;
            ++pos_;
            have_ += 8;
        }
        have_ -= k;
        return std::uint32_t(acc_ >> have_) & std::uint32_t((std::uint64_t(1) << k) - 1);
    }
    bool bit() { return get(1) != 0; }
    bool over() const { return over_; }
    std::size_t used() const { return pos_; }  // whole bytes taken so far

private:
    const unsigned char* p_;
    std::size_t n_, pos_ = 0;
    std::uint64_t acc_ = 0;
    int have_ = 0;
    bool over_ = false;
};

struct Crc {
    std::uint32_t t[256];
    Crc() {
        for (std::uint32_t i = 0; i < 256; ++i) {
            std::uint32_t c = i << 24;
            for (int k = 0; k < 8; ++k) c = c & 0x80000000u ? c << 1 ^ 0x04C11DB7u : c << 1;
            t[i] = c;
        }
    }
    std::uint32_t add(std::uint32_t crc, unsigned char b) const { return crc << 8 ^ t[(crc >> 24 ^ b) & 0xFF]; }
};
const Crc& crcTable() {
    static const Crc c;
    return c;
}

// A canonical Huffman code as bzip2 assigns it (by length, then by symbol).
struct Huffman {
    std::uint16_t count[21] = {};
    std::uint16_t symbol[258] = {};
    void build(const unsigned char* len, unsigned n) {
        std::uint16_t offs[22] = {};
        for (unsigned i = 0; i < n; ++i) ++count[len[i]];
        for (int l = 1; l <= 20; ++l) offs[l + 1] = std::uint16_t(offs[l] + count[l]);
        for (unsigned i = 0; i < n; ++i) symbol[offs[len[i]]++] = std::uint16_t(i);
    }
    int decode(Bits& b) const {
        int code = 0, first = 0, index = 0;
        for (int l = 1; l <= 20; ++l) {
            code |= int(b.get(1));
            const int c = count[l];
            if (code - first < c) return symbol[index + (code - first)];
            index += c;
            first = (first + c) << 1;
            code <<= 1;
        }
        return -1;
    }
};

constexpr std::uint64_t kBlockMagic = 0x314159265359ull, kEndMagic = 0x177245385090ull;
constexpr unsigned kMaxSelectors = 18002, kGroupSize = 50;

int decodeStream(const unsigned char* in, std::size_t inSize, unsigned char* out, std::size_t outSize, std::size_t& inUsed,
                 std::size_t& outUsed) {
    Bits b(in, inSize);
    if (b.get(8) != 'B' || b.get(8) != 'Z' || b.get(8) != 'h') return BZ_DATA_ERROR;
    const std::uint32_t level = b.get(8);
    if (level < '1' || level > '9' || b.over()) return BZ_DATA_ERROR;
    const std::size_t blockMax = std::size_t(level - '0') * 100000;
    const Crc& crc = crcTable();
    std::uint32_t combined = 0;
    std::size_t o = 0;
    std::vector<std::uint32_t> tt;
    std::vector<unsigned char> selectors;
    for (;;) {
        const std::uint64_t magic = std::uint64_t(b.get(24)) << 24 | b.get(24);
        if (magic == kEndMagic) {
            const std::uint32_t stored = b.get(32);
            if (b.over() || stored != combined) return BZ_DATA_ERROR;
            inUsed = b.used();
            outUsed = o;
            return BZ_STREAM_END;
        }
        if (magic != kBlockMagic) return BZ_DATA_ERROR;
        const std::uint32_t blockCrc = b.get(32);
        if (b.bit()) return BZ_DATA_ERROR;  // randomised
        const std::uint32_t origPtr = b.get(24);

        // The bytes the block uses.
        unsigned char seqToUnseq[256];
        unsigned inUse = 0;
        const std::uint32_t ranges = b.get(16);
        for (unsigned i = 0; i < 16; ++i)
            if (ranges & 0x8000u >> i) {
                const std::uint32_t m = b.get(16);
                for (unsigned j = 0; j < 16; ++j)
                    if (m & 0x8000u >> j) seqToUnseq[inUse++] = static_cast<unsigned char>(i * 16 + j);
            }
        if (inUse == 0) return BZ_DATA_ERROR;
        const unsigned alphaSize = inUse + 2;

        // Huffman tables and which one each group of 50 symbols uses.
        const unsigned groups = b.get(3);
        const unsigned nSelectors = b.get(15);
        if (groups < 2 || groups > 6 || nSelectors < 1) return BZ_DATA_ERROR;
        selectors.assign(nSelectors < kMaxSelectors ? nSelectors : kMaxSelectors, 0);
        unsigned char front[6] = {0, 1, 2, 3, 4, 5};
        for (unsigned i = 0; i < nSelectors; ++i) {
            unsigned j = 0;
            while (b.bit())
                if (++j >= groups) return BZ_DATA_ERROR;
            if (i < selectors.size()) {
                const unsigned char v = front[j];
                for (; j > 0; --j) front[j] = front[j - 1];
                front[0] = v;
                selectors[i] = v;
            }
        }
        Huffman codes[6];
        for (unsigned t = 0; t < groups; ++t) {
            unsigned char len[258];
            int curr = int(b.get(5));
            for (unsigned i = 0; i < alphaSize; ++i) {
                for (;;) {
                    if (curr < 1 || curr > 20) return BZ_DATA_ERROR;
                    if (!b.bit()) break;
                    curr += b.bit() ? -1 : 1;
                }
                len[i] = static_cast<unsigned char>(curr);
            }
            codes[t].build(len, alphaSize);
        }
        if (b.over()) return BZ_DATA_ERROR;

        // MTF and RLE2 symbols to the block's bytes.
        unsigned char mtf[256];
        for (unsigned i = 0; i < 256; ++i) mtf[i] = static_cast<unsigned char>(i);
        std::uint32_t counts[256] = {};
        tt.clear();
        std::size_t groupIndex = 0;
        unsigned groupLeft = 0;
        const Huffman* code = nullptr;
        std::uint32_t run = 0, weight = 1;
        for (;;) {
            if (groupLeft == 0) {
                if (groupIndex >= selectors.size()) return BZ_DATA_ERROR;
                code = &codes[selectors[groupIndex++]];
                groupLeft = kGroupSize;
            }
            --groupLeft;
            const int sym = code->decode(b);
            if (sym < 0 || b.over()) return BZ_DATA_ERROR;
            if (sym <= 1) {  // RUNA, RUNB: a run of the front byte, in bijective base 2
                if (weight >= (1u << 21)) return BZ_DATA_ERROR;
                run += std::uint32_t(sym + 1) * weight;
                weight <<= 1;
                continue;
            }
            if (run) {
                if (run > blockMax - tt.size()) return BZ_DATA_ERROR;
                const unsigned char uc = seqToUnseq[mtf[0]];
                counts[uc] += run;
                tt.insert(tt.end(), run, uc);
                run = 0;
                weight = 1;
            }
            if (unsigned(sym) == alphaSize - 1) break;  // end of block
            if (tt.size() >= blockMax) return BZ_DATA_ERROR;
            const unsigned k = unsigned(sym) - 1;
            const unsigned char v = mtf[k];
            std::memmove(mtf + 1, mtf, k);
            mtf[0] = v;
            const unsigned char uc = seqToUnseq[v];
            ++counts[uc];
            tt.push_back(uc);
        }
        const std::size_t n = tt.size();
        if (origPtr >= n) return BZ_DATA_ERROR;

        // Inverse BWT: each entry keeps its byte in the low 8 bits and gets
        // the index of the entry after it in the upper 24.
        std::uint32_t next[256];
        std::uint32_t sum = 0;
        for (unsigned c = 0; c < 256; ++c) {
            next[c] = sum;
            sum += counts[c];
        }
        for (std::size_t i = 0; i < n; ++i) {
            const unsigned c = tt[i] & 0xFF;
            tt[next[c]++] |= std::uint32_t(i) << 8;
        }
        std::uint32_t at = tt[origPtr] >> 8;
        std::uint32_t blockSum = 0xFFFFFFFFu;
        int last = -1, same = 0;
        for (std::size_t i = 0; i < n; ++i) {
            at = tt[at];
            const unsigned char ch = static_cast<unsigned char>(at & 0xFF);
            at >>= 8;
            if (same == 4) {  // four equal bytes, then how many more of them
                if (ch > outSize - o) return BZ_OUTBUFF_FULL;
                for (unsigned r = 0; r < ch; ++r) {
                    out[o++] = static_cast<unsigned char>(last);
                    blockSum = crc.add(blockSum, static_cast<unsigned char>(last));
                }
                same = 0;
                continue;
            }
            if (ch == last) ++same;
            else {
                same = 1;
                last = ch;
            }
            if (o >= outSize) return BZ_OUTBUFF_FULL;
            out[o++] = ch;
            blockSum = crc.add(blockSum, ch);
        }
        blockSum = ~blockSum;
        if (blockSum != blockCrc) return BZ_DATA_ERROR;
        combined = (combined << 1 | combined >> 31) ^ blockSum;
    }
}

}  // namespace

int ghx_bz2_decompress_init(ghx_bz_stream* s, int verbosity, int small) {
    if (!s || verbosity < 0 || verbosity > 4 || (small != 0 && small != 1)) return BZ_PARAM_ERROR;
    s->total_in_lo32 = s->total_in_hi32 = 0;
    s->total_out_lo32 = s->total_out_hi32 = 0;
    return BZ_OK;
}

int ghx_bz2_decompress(ghx_bz_stream* s) {
    if (!s || (!s->next_in && s->avail_in) || (!s->next_out && s->avail_out)) return BZ_PARAM_ERROR;
    std::size_t used = 0, made = 0;
    const int r = decodeStream(reinterpret_cast<const unsigned char*>(s->next_in), s->avail_in,
                               reinterpret_cast<unsigned char*>(s->next_out), s->avail_out, used, made);
    if (r != BZ_STREAM_END) return r;
    s->next_in += used;
    s->avail_in -= static_cast<unsigned>(used);
    const std::uint64_t in = (std::uint64_t(s->total_in_hi32) << 32 | s->total_in_lo32) + used;
    s->total_in_lo32 = static_cast<unsigned>(in);
    s->total_in_hi32 = static_cast<unsigned>(in >> 32);
    s->next_out += made;
    s->avail_out -= static_cast<unsigned>(made);
    const std::uint64_t out = (std::uint64_t(s->total_out_hi32) << 32 | s->total_out_lo32) + made;
    s->total_out_lo32 = static_cast<unsigned>(out);
    s->total_out_hi32 = static_cast<unsigned>(out >> 32);
    return BZ_STREAM_END;
}

int ghx_bz2_decompress_end(ghx_bz_stream* s) { return s ? BZ_OK : BZ_PARAM_ERROR; }
