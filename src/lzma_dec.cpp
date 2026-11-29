// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

#include "lzma_dec.hpp"

#include <cstring>
#include <vector>

namespace gh::lzma {

namespace {

constexpr unsigned kNumBitModelTotalBits = 11, kNumMoveBits = 5;
constexpr uint16_t kProbInit = 1 << (kNumBitModelTotalBits - 1);
constexpr uint32_t kTopValue = 1u << 24;
constexpr unsigned kNumStates = 12, kNumPosBitsMax = 4, kNumLenToPosStates = 4, kNumAlignBits = 4;
constexpr unsigned kStartPosModelIndex = 4, kEndPosModelIndex = 14, kNumFullDistances = 1 << (kEndPosModelIndex >> 1);
constexpr unsigned kMatchMinLen = 2;

// The range decoder: an interval [code, range) narrowed bit by bit.
struct RangeDecoder {
    const uint8_t* p;
    const uint8_t* end;
    uint32_t range = 0xFFFFFFFFu, code = 0;
    bool bad = false;  // the stream ran out, or broke the coder's rules

    RangeDecoder(const uint8_t* in, size_t n) : p(in), end(in + n) {
        const uint8_t first = next();
        for (int i = 0; i < 4; ++i) code = code << 8 | next();
        if (first != 0 || code == range) bad = true;
    }
    uint8_t next() {
        if (p == end) {
            bad = true;
            return 0;
        }
        return *p++;
    }
    void normalize() {
        if (range < kTopValue) {
            range <<= 8;
            code = code << 8 | next();
        }
    }
    uint32_t direct(unsigned bits) {
        uint32_t r = 0;
        do {
            range >>= 1;
            code -= range;
            const uint32_t t = 0u - (code >> 31);
            code += range & t;
            if (code == range) bad = true;
            normalize();
            r = (r << 1) + (t + 1);
        } while (--bits);
        return r;
    }
    unsigned bit(uint16_t& prob) {
        const uint32_t bound = (range >> kNumBitModelTotalBits) * prob;
        unsigned b;
        if (code < bound) {
            prob = uint16_t(prob + (((1u << kNumBitModelTotalBits) - prob) >> kNumMoveBits));
            range = bound;
            b = 0;
        } else {
            prob = uint16_t(prob - (prob >> kNumMoveBits));
            code -= bound;
            range -= bound;
            b = 1;
        }
        normalize();
        return b;
    }
};

unsigned treeDecode(uint16_t* probs, unsigned bits, RangeDecoder& rc) {
    unsigned m = 1;
    for (unsigned i = 0; i < bits; ++i) m = (m << 1) + rc.bit(probs[m]);
    return m - (1u << bits);
}

unsigned treeReverse(uint16_t* probs, unsigned bits, RangeDecoder& rc) {
    unsigned m = 1, sym = 0;
    for (unsigned i = 0; i < bits; ++i) {
        const unsigned b = rc.bit(probs[m]);
        m = (m << 1) + b;
        sym |= b << i;
    }
    return sym;
}

struct LenDecoder {
    uint16_t choice = kProbInit, choice2 = kProbInit;
    uint16_t low[1 << kNumPosBitsMax][1 << 3], mid[1 << kNumPosBitsMax][1 << 3], high[1 << 8];
    LenDecoder() {
        for (auto& a : low)
            for (auto& v : a) v = kProbInit;
        for (auto& a : mid)
            for (auto& v : a) v = kProbInit;
        for (auto& v : high) v = kProbInit;
    }
    unsigned decode(RangeDecoder& rc, unsigned posState) {
        if (!rc.bit(choice)) return treeDecode(low[posState], 3, rc);
        if (!rc.bit(choice2)) return 8 + treeDecode(mid[posState], 3, rc);
        return 16 + treeDecode(high, 8, rc);
    }
};

unsigned afterLiteral(unsigned s) { return s < 4 ? 0 : s < 10 ? s - 3 : s - 6; }
unsigned afterMatch(unsigned s) { return s < 7 ? 7 : 10; }
unsigned afterRep(unsigned s) { return s < 7 ? 8 : 11; }
unsigned afterShortRep(unsigned s) { return s < 7 ? 9 : 11; }

}  // namespace

bool decodeRaw(const uint8_t* in, size_t inSize, uint8_t props, uint32_t dictSize, uint8_t* out, size_t outSize,
               std::string& err) {
    if (props >= 9 * 5 * 5) {
        err = "LZMA: bad properties";
        return false;
    }
    const unsigned lc = props % 9, lp = (props / 9) % 5, pb = props / 45;
    if (dictSize < (1u << 12)) dictSize = 1u << 12;
    std::vector<uint16_t> lit(size_t(0x300) << (lc + lp), kProbInit);
    uint16_t isMatch[kNumStates << kNumPosBitsMax], isRep0Long[kNumStates << kNumPosBitsMax];
    uint16_t isRep[kNumStates], isRepG0[kNumStates], isRepG1[kNumStates], isRepG2[kNumStates];
    uint16_t posSlot[kNumLenToPosStates][1 << 6], posDec[1 + kNumFullDistances - kEndPosModelIndex], align[1 << kNumAlignBits];
    for (auto& v : isMatch) v = kProbInit;
    for (auto& v : isRep0Long) v = kProbInit;
    for (uint16_t* a : {isRep, isRepG0, isRepG1, isRepG2})
        for (unsigned i = 0; i < kNumStates; ++i) a[i] = kProbInit;
    for (auto& a : posSlot)
        for (auto& v : a) v = kProbInit;
    for (auto& v : posDec) v = kProbInit;
    for (auto& v : align) v = kProbInit;
    LenDecoder lenDec, repLenDec;
    RangeDecoder rc(in, inSize);
    if (rc.bad) {
        err = "LZMA: damaged stream";
        return false;
    }
    size_t pos = 0;
    uint32_t rep0 = 0, rep1 = 0, rep2 = 0, rep3 = 0;
    unsigned state = 0;
    const size_t pbMask = (size_t(1) << pb) - 1, lpMask = (size_t(1) << lp) - 1;
    while (pos < outSize) {
        const unsigned posState = unsigned(pos & pbMask);
        if (!rc.bit(isMatch[(state << kNumPosBitsMax) + posState])) {
            // A literal, coded against the byte a match at rep0 would give.
            const unsigned prev = pos ? out[pos - 1] : 0;
            uint16_t* probs = &lit[size_t(0x300) * ((((pos & lpMask) << lc) + (prev >> (8 - lc))))];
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
            state = afterLiteral(state);
            if (rc.bad) break;
            continue;
        }
        unsigned len;
        if (rc.bit(isRep[state])) {
            if (pos == 0) {
                err = "LZMA: damaged stream";
                return false;
            }
            if (!rc.bit(isRepG0[state])) {
                if (!rc.bit(isRep0Long[(state << kNumPosBitsMax) + posState])) {  // one byte from rep0
                    state = afterShortRep(state);
                    out[pos] = out[pos - rep0 - 1];
                    ++pos;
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
            state = afterRep(state);
        } else {
            rep3 = rep2;
            rep2 = rep1;
            rep1 = rep0;
            len = lenDec.decode(rc, posState);
            state = afterMatch(state);
            // The distance: a slot, then bits under it (modelled, direct, or aligned).
            const unsigned lenState = len < kNumLenToPosStates - 1 ? len : kNumLenToPosStates - 1;
            const unsigned slot = treeDecode(posSlot[lenState], 6, rc);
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
            if (rep0 == 0xFFFFFFFFu) break;  // the end marker: before the size given
            if (rep0 >= dictSize || rep0 >= pos) {
                err = "LZMA: damaged stream (a match before the start)";
                return false;
            }
        }
        len += kMatchMinLen;
        if (len > outSize - pos) {
            err = "LZMA: damaged stream (a match past the end)";
            return false;
        }
        // The match: byte by byte when it overlaps itself (a run).
        const size_t from = pos - rep0 - 1;
        if (rep0 + 1 >= len) {
            std::memcpy(out + pos, out + from, len);
        } else {
            for (unsigned i = 0; i < len; ++i) out[pos + i] = out[from + i];
        }
        pos += len;
        if (rc.bad) break;
    }
    if (rc.bad || pos != outSize) {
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

}  // namespace gh::lzma
