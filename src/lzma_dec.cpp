// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

#include "lzma_dec.hpp"

#include <cstring>
#include <vector>

#include "sha256.hpp"

namespace gh::lzma {

namespace {

using Prob = uint16_t;
constexpr unsigned kNumBitModelTotalBits = 11, kNumMoveBits = 5;
constexpr Prob kProbInit = 1 << (kNumBitModelTotalBits - 1);
constexpr uint32_t kTopValue = 1u << 24;
constexpr unsigned kNumStates = 12, kNumPosBitsMax = 4, kNumLenToPosStates = 4, kNumAlignBits = 4;
constexpr unsigned kStartPosModelIndex = 4, kEndPosModelIndex = 14, kNumFullDistances = 1 << (kEndPosModelIndex >> 1);
constexpr unsigned kMatchMinLen = 2;

// The range decoder: an interval [code, range) narrowed bit by bit. `bad`
// when the input ran out or the coder broke its own rules (code < range).
class RangeDecoder {
public:
    RangeDecoder(const uint8_t* in, size_t n) : p_(in), end_(in + n) {
        const uint8_t first = next();
        for (int i = 0; i < 4; ++i) code_ = code_ << 8 | next();
        if (first != 0 || code_ == range_) bad_ = true;
    }
    unsigned bit(Prob& prob) {
        const uint32_t bound = (range_ >> kNumBitModelTotalBits) * prob;
        unsigned b;
        if (code_ < bound) {
            prob = Prob(prob + (((1u << kNumBitModelTotalBits) - prob) >> kNumMoveBits));
            range_ = bound;
            b = 0;
        } else {
            prob = Prob(prob - (prob >> kNumMoveBits));
            code_ -= bound;
            range_ -= bound;
            b = 1;
        }
        normalize();
        return b;
    }
    uint32_t direct(unsigned bits) {  // bits >= 1
        uint32_t r = 0;
        do {
            range_ >>= 1;
            code_ -= range_;
            const uint32_t t = 0u - (code_ >> 31);
            code_ += range_ & t;
            if (code_ == range_) bad_ = true;
            normalize();
            r = (r << 1) + (t + 1);
        } while (--bits);
        return r;
    }
    bool bad() const { return bad_; }
    // An LZMA2 chunk's end: every byte of it used, and the coder at rest.
    bool finished() const { return !bad_ && code_ == 0 && p_ == end_; }

private:
    uint8_t next() {
        if (p_ == end_) {
            bad_ = true;
            return 0;
        }
        return *p_++;
    }
    void normalize() {
        if (range_ < kTopValue) {
            range_ <<= 8;
            code_ = code_ << 8 | next();
        }
    }
    const uint8_t* p_;
    const uint8_t* end_;
    uint32_t range_ = 0xFFFFFFFFu, code_ = 0;
    bool bad_ = false;
};

unsigned treeDecode(Prob* probs, unsigned bits, RangeDecoder& rc) {
    unsigned m = 1;
    for (unsigned i = 0; i < bits; ++i) m = (m << 1) + rc.bit(probs[m]);
    return m - (1u << bits);
}

unsigned treeReverse(Prob* probs, unsigned bits, RangeDecoder& rc) {
    unsigned m = 1, sym = 0;
    for (unsigned i = 0; i < bits; ++i) {
        const unsigned b = rc.bit(probs[m]);
        m = (m << 1) + b;
        sym |= b << i;
    }
    return sym;
}

template <size_t N>
void fill(Prob (&a)[N]) {
    for (Prob& p : a) p = kProbInit;
}

struct LenDecoder {
    Prob choice[2];
    Prob low[1 << kNumPosBitsMax][1 << 3], mid[1 << kNumPosBitsMax][1 << 3], high[1 << 8];
    void reset() {
        fill(choice);
        for (auto& a : low) fill(a);
        for (auto& a : mid) fill(a);
        fill(high);
    }
    unsigned decode(RangeDecoder& rc, unsigned posState) {
        if (!rc.bit(choice[0])) return treeDecode(low[posState], 3, rc);
        if (!rc.bit(choice[1])) return 8 + treeDecode(mid[posState], 3, rc);
        return 16 + treeDecode(high, 8, rc);
    }
};

enum class Stop { Full, Marker, Bad };

// The models and the state, which LZMA2 keeps from one chunk to the next.
struct Decoder {
    unsigned lc = 0, lp = 0, pb = 0;
    std::vector<Prob> literal;
    Prob isMatch[kNumStates << kNumPosBitsMax], isRep0Long[kNumStates << kNumPosBitsMax];
    Prob isRep[kNumStates], isRepG0[kNumStates], isRepG1[kNumStates], isRepG2[kNumStates];
    Prob posSlot[kNumLenToPosStates][1 << 6], posDec[1 + kNumFullDistances - kEndPosModelIndex], align[1 << kNumAlignBits];
    LenDecoder lenDec, repLenDec;
    unsigned state = 0;
    uint32_t rep0 = 0, rep1 = 0, rep2 = 0, rep3 = 0;

    // Properties byte ((pb * 5 + lp) * 9 + lc); false if out of range or,
    // for LZMA2, lc + lp past 4.
    bool setProps(unsigned props, bool lzma2) {
        if (props >= 9 * 5 * 5) return false;
        lc = props % 9;
        lp = (props / 9) % 5;
        pb = props / 45;
        return !lzma2 || lc + lp <= 4;
    }
    void reset() {
        literal.assign(size_t(0x300) << (lc + lp), kProbInit);
        fill(isMatch);
        fill(isRep0Long);
        fill(isRep);
        fill(isRepG0);
        fill(isRepG1);
        fill(isRepG2);
        for (auto& a : posSlot) fill(a);
        fill(posDec);
        fill(align);
        lenDec.reset();
        repLenDec.reset();
        state = 0;
        rep0 = rep1 = rep2 = rep3 = 0;
    }

    // Decodes into out[pos..end). The dictionary is out[dictStart..pos), at
    // most dictCap of it; positions count from dictStart.
    Stop run(RangeDecoder& rc, uint8_t* out, size_t& pos, size_t end, size_t dictStart, uint64_t dictCap) {
        const size_t pbMask = (size_t(1) << pb) - 1, lpMask = (size_t(1) << lp) - 1;
        while (pos < end) {
            const size_t total = pos - dictStart;
            const unsigned posState = unsigned(total & pbMask);
            if (!rc.bit(isMatch[(state << kNumPosBitsMax) + posState])) {
                // A literal, coded against the byte a match at rep0 would give.
                const unsigned prev = total ? out[pos - 1] : 0;
                Prob* probs = &literal[size_t(0x300) * (((total & lpMask) << lc) + (prev >> (8 - lc)))];
                unsigned sym = 1;
                if (state >= 7) {
                    unsigned matchByte = out[pos - rep0 - 1];
                    do {
                        const unsigned matchBit = (matchByte >> 7) & 1;
                        matchByte <<= 1;
                        const unsigned b = rc.bit(probs[((1 + matchBit) << 8) + sym]);
                        sym = (sym << 1) | b;
                        if (matchBit != b) break;
                    } while (sym < 0x100);
                }
                while (sym < 0x100) sym = (sym << 1) | rc.bit(probs[sym]);
                out[pos++] = uint8_t(sym - 0x100);
                state = state < 4 ? 0 : state < 10 ? state - 3 : state - 6;
                if (rc.bad()) return Stop::Bad;
                continue;
            }
            unsigned len;
            if (rc.bit(isRep[state])) {
                if (total == 0) return Stop::Bad;
                if (!rc.bit(isRepG0[state])) {
                    if (!rc.bit(isRep0Long[(state << kNumPosBitsMax) + posState])) {  // one byte from rep0
                        if (rep0 >= total) return Stop::Bad;
                        state = state < 7 ? 9 : 11;
                        out[pos] = out[pos - rep0 - 1];
                        ++pos;
                        if (rc.bad()) return Stop::Bad;
                        continue;
                    }
                } else {
                    uint32_t dist;
                    if (!rc.bit(isRepG1[state])) {
                        dist = rep1;
                    } else {
                        if (!rc.bit(isRepG2[state])) {
                            dist = rep2;
                        } else {
                            dist = rep3;
                            rep3 = rep2;
                        }
                        rep2 = rep1;
                    }
                    rep1 = rep0;
                    rep0 = dist;
                }
                len = repLenDec.decode(rc, posState);
                state = state < 7 ? 8 : 11;
            } else {
                rep3 = rep2;
                rep2 = rep1;
                rep1 = rep0;
                len = lenDec.decode(rc, posState);
                state = state < 7 ? 7 : 10;
                // The distance: a slot, then bits under it (modelled, direct, or aligned).
                const unsigned slot = treeDecode(posSlot[len < kNumLenToPosStates - 1 ? len : kNumLenToPosStates - 1], 6, rc);
                if (slot < kStartPosModelIndex) {
                    rep0 = slot;
                } else {
                    const unsigned direct = (slot >> 1) - 1;
                    uint32_t dist = (2u | (slot & 1)) << direct;
                    if (slot < kEndPosModelIndex) {
                        dist += treeReverse(posDec + dist - slot, direct, rc);
                    } else {
                        dist += rc.direct(direct - kNumAlignBits) << kNumAlignBits;
                        dist += treeReverse(align, kNumAlignBits, rc);
                    }
                    rep0 = dist;
                }
                if (rep0 == 0xFFFFFFFFu) return rc.bad() ? Stop::Bad : Stop::Marker;
            }
            if (rep0 >= total || rep0 >= dictCap) return Stop::Bad;  // before the start
            len += kMatchMinLen;
            if (len > end - pos) return Stop::Bad;  // past the end
            // The match: byte by byte when it overlaps itself (a run).
            const uint8_t* from = out + pos - rep0 - 1;
            if (rep0 + 1 >= len) {
                std::memcpy(out + pos, from, len);
            } else {
                for (unsigned i = 0; i < len; ++i) out[pos + i] = from[i];
            }
            pos += len;
            if (rc.bad()) return Stop::Bad;
        }
        return Stop::Full;
    }
};

// The dictionary as the decoders size it: at least 4 KiB, whole 16 bytes.
uint64_t dictCapacity(uint32_t dictSize) {
    const uint64_t d = (uint64_t(dictSize) + 15) & ~uint64_t(15);
    return d < 4096 ? 4096 : d;
}

Result lzma2(const uint8_t* in, size_t& ip, size_t inSize, uint8_t* out, size_t& op, size_t outSize, uint64_t dictCap) {
    Decoder z;
    bool needDictReset = true, needProps = true;
    size_t dictStart = op;
    for (;;) {
        if (ip >= inSize) return Result::DataError;
        const unsigned control = in[ip++];
        if (control == 0) return Result::Ok;
        if (control >= 0xE0 || control == 1) {  // a dictionary reset, and new properties to come
            needProps = true;
            needDictReset = false;
            dictStart = op;
        } else if (needDictReset) {
            return Result::DataError;
        }
        if (control >= 0x80) {  // LZMA: sizes, maybe properties, then the range coder's bytes
            if (inSize - ip < 4) return Result::DataError;
            const size_t unpacked = (size_t(control & 0x1F) << 16 | size_t(in[ip]) << 8 | in[ip + 1]) + 1;
            const size_t packed = (size_t(in[ip + 2]) << 8 | in[ip + 3]) + 1;
            ip += 4;
            if (control >= 0xC0) {
                if (ip >= inSize || !z.setProps(in[ip++], true)) return Result::DataError;
                z.reset();
                needProps = false;
            } else if (needProps) {
                return Result::DataError;
            } else if (control >= 0xA0) {
                z.reset();
            }
            if (packed > inSize - ip) return Result::DataError;
            if (unpacked > outSize - op) return Result::BufError;
            RangeDecoder rc(in + ip, packed);
            if (rc.bad() || z.run(rc, out, op, op + unpacked, dictStart, dictCap) != Stop::Full || !rc.finished())
                return Result::DataError;
            ip += packed;
        } else {  // stored
            if (control > 2 || inSize - ip < 2) return Result::DataError;
            const size_t size = (size_t(in[ip]) << 8 | in[ip + 1]) + 1;
            ip += 2;
            if (size > inSize - ip) return Result::DataError;
            if (size > outSize - op) return Result::BufError;
            std::memcpy(out + op, in + ip, size);
            ip += size;
            op += size;
        }
    }
}

// ---- .xz -------------------------------------------------------------------

struct Crcs {
    uint32_t t32[256];
    uint64_t t64[256];
    Crcs() {
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t c = i;
            uint64_t d = i;
            for (int k = 0; k < 8; ++k) {
                c = c & 1 ? c >> 1 ^ 0xEDB88320u : c >> 1;
                d = d & 1 ? d >> 1 ^ 0xC96C5795D7870F42ull : d >> 1;
            }
            t32[i] = c;
            t64[i] = d;
        }
    }
};
const Crcs& crcs() {
    static const Crcs c;
    return c;
}
uint32_t crc32(const uint8_t* p, size_t n) {
    const Crcs& t = crcs();
    uint32_t c = 0xFFFFFFFFu;
    while (n--) c = t.t32[(c ^ *p++) & 0xFF] ^ c >> 8;
    return ~c;
}
uint64_t crc64(const uint8_t* p, size_t n) {
    const Crcs& t = crcs();
    uint64_t c = ~uint64_t(0);
    while (n--) c = t.t64[(c ^ *p++) & 0xFF] ^ c >> 8;
    return ~c;
}
uint64_t le(const uint8_t* p, unsigned n) {
    uint64_t v = 0;
    for (unsigned i = 0; i < n; ++i) v |= uint64_t(p[i]) << 8 * i;
    return v;
}

constexpr uint64_t kUnknown = ~uint64_t(0);

// A variable-length integer: 7 bits a byte, low first, in its shortest form.
bool vli(const uint8_t* p, size_t& pos, size_t end, uint64_t& v) {
    v = 0;
    for (unsigned i = 0; i < 9; ++i) {
        if (pos >= end) return false;
        const uint8_t b = p[pos++];
        v |= uint64_t(b & 0x7F) << 7 * i;
        if (!(b & 0x80)) return i == 0 || b != 0;
    }
    return false;
}

Result xz(const uint8_t* in, size_t& ip, size_t inSize, uint8_t* out, size_t& op, size_t outSize, uint64_t& memLimit) {
    static const uint8_t kMagic[6] = {0xFD, '7', 'z', 'X', 'Z', 0};
    if (inSize - ip < 6 || std::memcmp(in + ip, kMagic, 6)) return Result::FormatError;
    if (inSize - ip < 12) return Result::DataError;
    const uint8_t flags[2] = {in[ip + 6], in[ip + 7]};
    if (crc32(flags, 2) != le(in + ip + 8, 4)) return Result::DataError;
    if (flags[0] || (flags[1] & 0xF0)) return Result::OptionsError;
    const unsigned check = flags[1] & 0x0F;
    const size_t checkSize = check ? size_t(4) << (check - 1) / 3 : 0;
    ip += 12;

    struct Record {
        uint64_t unpadded, uncompressed;
    };
    std::vector<Record> blocks;
    for (;;) {
        if (ip >= inSize) return Result::DataError;
        const size_t blockStart = ip;
        if (in[ip] == 0) break;  // the index
        const size_t headerSize = (size_t(in[ip]) + 1) * 4;
        if (headerSize > inSize - ip) return Result::DataError;
        const uint8_t* h = in + ip;
        const size_t hEnd = headerSize - 4;
        if (crc32(h, hEnd) != le(h + hEnd, 4)) return Result::DataError;
        const unsigned bFlags = h[1];
        if (bFlags & 0x3C) return Result::OptionsError;
        size_t hp = 2;
        uint64_t compressed = kUnknown, uncompressed = kUnknown;
        if ((bFlags & 0x40) && (!vli(h, hp, hEnd, compressed) || compressed == 0)) return Result::DataError;
        if ((bFlags & 0x80) && !vli(h, hp, hEnd, uncompressed)) return Result::DataError;
        if (bFlags & 3) return Result::OptionsError;  // a filter chain: only LZMA2 alone here
        uint64_t id = 0, propsSize = 0;
        if (!vli(h, hp, hEnd, id) || !vli(h, hp, hEnd, propsSize)) return Result::DataError;
        if (id != 0x21 || propsSize != 1 || hp >= hEnd) return Result::OptionsError;
        const unsigned dictProp = h[hp++];
        if (dictProp > 40) return Result::OptionsError;
        for (; hp < hEnd; ++hp)
            if (h[hp]) return Result::OptionsError;
        const uint32_t dictSize = dictProp == 40 ? 0xFFFFFFFFu : (2u | (dictProp & 1)) << (dictProp / 2 + 11);
        const uint64_t need = dictCapacity(dictSize) + (uint64_t(1) << 16);  // near what liblzma counts
        if (need > memLimit) {
            memLimit = need;
            return Result::MemLimitError;
        }
        ip += headerSize;

        const size_t dataStart = ip, outStart = op;
        size_t dataEnd = inSize;
        if (compressed != kUnknown) {
            if (compressed > inSize - ip) return Result::DataError;
            dataEnd = ip + size_t(compressed);
        }
        const Result r = lzma2(in, ip, dataEnd, out, op, outSize, dictCapacity(dictSize));
        if (r != Result::Ok) return r;
        const uint64_t packedSize = ip - dataStart, size = op - outStart;
        if ((compressed != kUnknown && compressed != packedSize) || (uncompressed != kUnknown && uncompressed != size))
            return Result::DataError;
        while ((ip - blockStart) % 4) {
            if (ip >= inSize || in[ip]) return Result::DataError;
            ++ip;
        }
        if (checkSize > inSize - ip) return Result::DataError;
        const uint8_t* stored = in + ip;
        if (check == 1) {
            if (crc32(out + outStart, size_t(size)) != le(stored, 4)) return Result::DataError;
        } else if (check == 4) {
            if (crc64(out + outStart, size_t(size)) != le(stored, 8)) return Result::DataError;
        } else if (check == 10) {
            Sha256 sha;
            sha.update(out + outStart, size_t(size));
            if (std::memcmp(sha.finish().data(), stored, 32)) return Result::DataError;
        }  // other checks: skipped unverified, as liblzma does by default
        ip += checkSize;
        blocks.push_back({headerSize + packedSize + checkSize, size});
    }

    const size_t indexStart = ip++;
    uint64_t count = 0;
    if (!vli(in, ip, inSize, count) || count != blocks.size()) return Result::DataError;
    for (const Record& b : blocks) {
        uint64_t unpadded = 0, uncompressed = 0;
        if (!vli(in, ip, inSize, unpadded) || !vli(in, ip, inSize, uncompressed)) return Result::DataError;
        if (unpadded != b.unpadded || uncompressed != b.uncompressed) return Result::DataError;
    }
    while ((ip - indexStart) % 4) {
        if (ip >= inSize || in[ip]) return Result::DataError;
        ++ip;
    }
    if (inSize - ip < 4 || crc32(in + indexStart, ip - indexStart) != le(in + ip, 4)) return Result::DataError;
    ip += 4;
    const uint64_t indexSize = ip - indexStart;

    if (inSize - ip < 12) return Result::DataError;
    const uint8_t* f = in + ip;
    if (f[10] != 'Y' || f[11] != 'Z' || crc32(f + 4, 6) != le(f, 4)) return Result::DataError;
    if ((le(f + 4, 4) + 1) * 4 != indexSize || f[8] != flags[0] || f[9] != flags[1]) return Result::DataError;
    ip += 12;
    return Result::Ok;
}

}  // namespace

bool decodeRaw(const uint8_t* in, size_t inSize, uint8_t props, uint32_t dictSize, uint8_t* out, size_t outSize,
               std::string& err) {
    Decoder z;
    if (!z.setProps(props, false)) {
        err = "LZMA: bad properties";
        return false;
    }
    z.reset();
    RangeDecoder rc(in, inSize);
    if (rc.bad()) {
        err = "LZMA: damaged stream";
        return false;
    }
    size_t pos = 0;
    if (z.run(rc, out, pos, outSize, 0, dictSize < 4096 ? 4096 : dictSize) != Stop::Full || rc.bad()) {
        err = "LZMA: damaged or cut-short stream";
        return false;
    }
    return true;
}

bool decodeZipEntry(const uint8_t* in, size_t inSize, uint8_t* out, size_t outSize, std::string& err) {
    if (inSize < 9 || (uint32_t(in[2]) | uint32_t(in[3]) << 8) != 5) {
        err = "LZMA: not a zip entry's header";
        return false;
    }
    const uint32_t dict = uint32_t(in[5]) | uint32_t(in[6]) << 8 | uint32_t(in[7]) << 16 | uint32_t(in[8]) << 24;
    return decodeRaw(in + 9, inSize - 9, in[4], dict, out, outSize, err);
}

bool decodeAlone(const uint8_t* in, size_t inSize, uint8_t* out, size_t outSize, std::string& err) {
    if (inSize < 13) {
        err = "LZMA: too short";
        return false;
    }
    const uint32_t dict = uint32_t(in[1]) | uint32_t(in[2]) << 8 | uint32_t(in[3]) << 16 | uint32_t(in[4]) << 24;
    return decodeRaw(in + 13, inSize - 13, in[0], dict, out, outSize, err);
}

Result decodeLzma2(const uint8_t* in, size_t& inPos, size_t inSize, uint8_t* out, size_t& outPos, size_t outSize,
                   uint32_t dictSize) {
    if (inPos > inSize || outPos > outSize) return Result::DataError;
    size_t ip = inPos, op = outPos;
    const Result r = lzma2(in, ip, inSize, out, op, outSize, dictCapacity(dictSize));
    if (r == Result::Ok) {
        inPos = ip;
        outPos = op;
    }
    return r;
}

Result decodeXz(const uint8_t* in, size_t& inPos, size_t inSize, uint8_t* out, size_t& outPos, size_t outSize,
                uint64_t& memLimit) {
    if (inPos > inSize || outPos > outSize) return Result::DataError;
    size_t ip = inPos, op = outPos;
    const Result r = xz(in, ip, inSize, out, op, outSize, memLimit);
    if (r == Result::Ok) {
        inPos = ip;
        outPos = op;
    }
    return r;
}

}  // namespace gh::lzma
