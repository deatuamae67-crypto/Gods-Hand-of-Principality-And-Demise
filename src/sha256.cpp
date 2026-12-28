// Pulseforge Rewrite. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

#include "sha256.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <vector>

// The processor's own SHA-256 instructions where it has them (checked when
// the program runs): x86's SHA extensions, ARMv8's SHA2. Every .ghx block and
// manifest is checked with SHA-256, so this is most of a chart's load time
// otherwise.
#if (defined(__x86_64__) || defined(__i386__) || defined(_M_X64) || defined(_M_IX86)) && \
    (defined(__GNUC__) || defined(__clang__) || defined(_MSC_VER))
#define GH_SHA_X86 1
#include <immintrin.h>
#if defined(_MSC_VER) && !defined(__clang__)
#include <intrin.h>
#define GH_SHA_X86_ATTR
#else
#include <cpuid.h>
#define GH_SHA_X86_ATTR __attribute__((target("sha,sse4.1")))
#endif
#elif defined(__aarch64__) && (defined(__GNUC__) || defined(__clang__))
#if defined(__ARM_FEATURE_SHA2) || defined(__ARM_FEATURE_CRYPTO)
#define GH_SHA_ARM 1
#define GH_SHA_ARM_ATTR
#elif defined(__linux__) && defined(__clang__) && __clang_major__ >= 16
#define GH_SHA_ARM 1
#define GH_SHA_ARM_ATTR __attribute__((target("sha2")))
#elif defined(__linux__) && !defined(__clang__)
#define GH_SHA_ARM 1
#define GH_SHA_ARM_ATTR __attribute__((target("+crypto")))
#endif
#if defined(GH_SHA_ARM)
#include <arm_neon.h>
#if defined(__linux__)
#include <sys/auxv.h>
#endif
#endif
#endif

namespace gh {

namespace {

constexpr uint32_t kK[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be,
    0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa,
    0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967, 0x27b70a85,
    0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3,
    0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070, 0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f,
    0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};

inline uint32_t rotr(uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }

void portableBlocks(uint32_t* st, const uint8_t* p, size_t n) {
    for (; n > 0; --n, p += 64) {
        uint32_t w[64];
        for (int i = 0; i < 16; ++i)
            w[i] = uint32_t(p[4 * i]) << 24 | uint32_t(p[4 * i + 1]) << 16 | uint32_t(p[4 * i + 2]) << 8 | uint32_t(p[4 * i + 3]);
        for (int i = 16; i < 64; ++i) {
            const uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
            const uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
            w[i] = w[i - 16] + s0 + w[i - 7] + s1;
        }
        uint32_t a = st[0], b = st[1], c = st[2], d = st[3], e = st[4], f = st[5], g = st[6], h = st[7];
        for (int i = 0; i < 64; ++i) {
            const uint32_t s1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
            const uint32_t ch = (e & f) ^ (~e & g);
            const uint32_t t1 = h + s1 + ch + kK[i] + w[i];
            const uint32_t s0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
            const uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
            const uint32_t t2 = s0 + maj;
            h = g;
            g = f;
            f = e;
            e = d + t1;
            d = c;
            c = b;
            b = a;
            a = t1 + t2;
        }
        st[0] += a;
        st[1] += b;
        st[2] += c;
        st[3] += d;
        st[4] += e;
        st[5] += f;
        st[6] += g;
        st[7] += h;
    }
}

#if defined(GH_SHA_X86)
bool cpuHasSha() {
#if defined(_MSC_VER) && !defined(__clang__)
    int r[4];
    __cpuid(r, 0);
    if (r[0] < 7) return false;
    __cpuid(r, 1);
    const bool sse = (r[2] & (1 << 9)) && (r[2] & (1 << 19));  // SSSE3, SSE4.1
    __cpuidex(r, 7, 0);
    return sse && (r[1] & (1 << 29));
#else
    unsigned a = 0, b = 0, c = 0, d = 0;
    if (__get_cpuid_max(0, nullptr) < 7) return false;
    if (!__get_cpuid(1, &a, &b, &c, &d)) return false;
    const bool sse = (c & (1u << 9)) && (c & (1u << 19));  // SSSE3, SSE4.1
    __cpuid_count(7, 0, a, b, c, d);
    return sse && (b & (1u << 29));
#endif
}

// Four rounds at a time with SHA256RNDS2, the message schedule with
// SHA256MSG1/MSG2 (the state as the instructions keep it: ABEF and CDGH).
GH_SHA_X86_ATTR void shaNiBlocks(uint32_t* st, const uint8_t* p, size_t n) {
    const __m128i swap = _mm_setr_epi8(3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12);
    __m128i t = _mm_shuffle_epi32(_mm_loadu_si128(reinterpret_cast<const __m128i*>(st)), 0xB1);      // CDAB
    __m128i s1 = _mm_shuffle_epi32(_mm_loadu_si128(reinterpret_cast<const __m128i*>(st + 4)), 0x1B);  // EFGH
    __m128i s0 = _mm_alignr_epi8(t, s1, 8);                                                           // ABEF
    s1 = _mm_blend_epi16(s1, t, 0xF0);                                                                // CDGH
    for (; n > 0; --n, p += 64) {
        const __m128i abef = s0, cdgh = s1;
        __m128i m[4];
        for (int i = 0; i < 4; ++i) m[i] = _mm_shuffle_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(p + 16 * i)), swap);
        for (int r = 0; r < 16; ++r) {
            __m128i wk = _mm_add_epi32(m[r & 3], _mm_loadu_si128(reinterpret_cast<const __m128i*>(kK + 4 * r)));
            s1 = _mm_sha256rnds2_epu32(s1, s0, wk);
            if (r < 12) {
                const __m128i w3 = m[(r + 3) & 3];
                __m128i x = _mm_sha256msg1_epu32(m[r & 3], m[(r + 1) & 3]);
                x = _mm_add_epi32(x, _mm_alignr_epi8(w3, m[(r + 2) & 3], 4));
                m[r & 3] = _mm_sha256msg2_epu32(x, w3);
            }
            wk = _mm_shuffle_epi32(wk, 0x0E);
            s0 = _mm_sha256rnds2_epu32(s0, s1, wk);
        }
        s0 = _mm_add_epi32(s0, abef);
        s1 = _mm_add_epi32(s1, cdgh);
    }
    t = _mm_shuffle_epi32(s0, 0x1B);    // FEBA
    s1 = _mm_shuffle_epi32(s1, 0xB1);   // DCHG
    s0 = _mm_blend_epi16(t, s1, 0xF0);  // DCBA
    s1 = _mm_alignr_epi8(s1, t, 8);     // HGFE
    _mm_storeu_si128(reinterpret_cast<__m128i*>(st), s0);
    _mm_storeu_si128(reinterpret_cast<__m128i*>(st + 4), s1);
}
#endif

#if defined(GH_SHA_ARM)
bool cpuHasSha() {
#if defined(__ARM_FEATURE_SHA2) || defined(__ARM_FEATURE_CRYPTO)
    return true;
#else
#ifndef HWCAP_SHA2
#define HWCAP_SHA2 (1 << 6)
#endif
    return (getauxval(AT_HWCAP) & HWCAP_SHA2) != 0;
#endif
}

GH_SHA_ARM_ATTR void shaNiBlocks(uint32_t* st, const uint8_t* p, size_t n) {
    uint32x4_t s0 = vld1q_u32(st), s1 = vld1q_u32(st + 4);
    for (; n > 0; --n, p += 64) {
        const uint32x4_t abcd = s0, efgh = s1;
        uint32x4_t m[4];
        for (int i = 0; i < 4; ++i) m[i] = vreinterpretq_u32_u8(vrev32q_u8(vld1q_u8(p + 16 * i)));
        for (int r = 0; r < 16; ++r) {
            const uint32x4_t wk = vaddq_u32(m[r & 3], vld1q_u32(kK + 4 * r));
            if (r < 12) m[r & 3] = vsha256su1q_u32(vsha256su0q_u32(m[r & 3], m[(r + 1) & 3]), m[(r + 2) & 3], m[(r + 3) & 3]);
            const uint32x4_t prev = s0;
            s0 = vsha256hq_u32(s0, s1, wk);
            s1 = vsha256h2q_u32(s1, prev, wk);
        }
        s0 = vaddq_u32(s0, abcd);
        s1 = vaddq_u32(s1, efgh);
    }
    vst1q_u32(st, s0);
    vst1q_u32(st + 4, s1);
}
#endif

using BlocksFn = void (*)(uint32_t*, const uint8_t*, size_t);

BlocksFn pickBlocks() {
#if defined(GH_SHA_X86) || defined(GH_SHA_ARM)
    if (cpuHasSha()) return shaNiBlocks;
#endif
    return portableBlocks;
}

// Chosen once, the first time it is needed (whatever order statics start in).
BlocksFn blocksFn() {
    static const BlocksFn fn = pickBlocks();
    return fn;
}

}  // namespace

bool sha256Accelerated() { return blocksFn() != portableBlocks; }

void sha256Blocks(uint32_t st[8], const uint8_t* p, size_t blocks) { blocksFn()(st, p, blocks); }
void sha256BlocksPortable(uint32_t st[8], const uint8_t* p, size_t blocks) { portableBlocks(st, p, blocks); }

void sha256Portable(const void* data, size_t bytes, uint8_t out[32]) {
    // The same digest without the processor's instructions (for the tests).
    uint32_t st[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    const uint8_t* p = static_cast<const uint8_t*>(data);
    portableBlocks(st, p, bytes / 64);
    uint8_t tail[128] = {};
    const size_t rest = bytes % 64;
    if (rest) std::memcpy(tail, p + bytes - rest, rest);
    tail[rest] = 0x80;
    const size_t len = rest < 56 ? 64 : 128;
    const uint64_t bits = uint64_t(bytes) * 8;
    for (int i = 0; i < 8; ++i) tail[len - 1 - size_t(i)] = uint8_t(bits >> (8 * i));
    portableBlocks(st, tail, len / 64);
    for (int i = 0; i < 8; ++i)
        for (int j = 0; j < 4; ++j) out[4 * i + j] = uint8_t(st[i] >> (24 - 8 * j));
}

Sha256::Sha256() : h_{0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19} {}

void Sha256::block(const uint8_t* p) { blocksFn()(h_.data(), p, 1); }

void Sha256::update(const void* data, size_t bytes) {
    if (!bytes) return;
    const uint8_t* p = static_cast<const uint8_t*>(data);
    total_ += bytes;
    if (used_ > 0) {
        const size_t take = std::min(bytes, size_t(64) - used_);
        std::memcpy(buf_ + used_, p, take);
        used_ += take;
        p += take;
        bytes -= take;
        if (used_ < 64) return;
        block(buf_);
        used_ = 0;
    }
    if (bytes >= 64) {
        blocksFn()(h_.data(), p, bytes / 64);
        p += bytes - bytes % 64;
        bytes %= 64;
    }
    if (bytes > 0) {
        std::memcpy(buf_, p, bytes);
        used_ = bytes;
    }
}

std::array<uint8_t, 32> Sha256::finish() {
    const uint64_t bits = total_ * 8;
    const uint8_t one = 0x80;
    update(&one, 1);
    const uint8_t zero = 0;
    while (used_ != 56) update(&zero, 1);
    uint8_t len[8];
    for (int i = 0; i < 8; ++i) len[i] = uint8_t(bits >> (56 - 8 * i));
    update(len, 8);
    std::array<uint8_t, 32> out{};
    for (int i = 0; i < 8; ++i)
        for (int j = 0; j < 4; ++j) out[size_t(4 * i + j)] = uint8_t(h_[size_t(i)] >> (24 - 8 * j));
    return out;
}

std::string Sha256::finishHex() {
    static const char* kHex = "0123456789abcdef";
    const auto d = finish();
    std::string s;
    s.reserve(64);
    for (uint8_t b : d) {
        s += kHex[b >> 4];
        s += kHex[b & 15];
    }
    return s;
}

bool sha256File(const std::string& path, std::string& hex, std::string* err) {
    const std::filesystem::path p(std::u8string(path.begin(), path.end()));
#if defined(_WIN32)
    FILE* f = _wfopen(p.wstring().c_str(), L"rb");
#else
    FILE* f = std::fopen(p.c_str(), "rb");
#endif
    if (!f) {
        if (err) *err = "cannot open " + path;
        return false;
    }
    Sha256 h;
    std::vector<uint8_t> buf(1 << 20);
    size_t n;
    while ((n = std::fread(buf.data(), 1, buf.size(), f)) > 0) h.update(buf.data(), n);
    const bool bad = std::ferror(f) != 0;
    std::fclose(f);
    if (bad) {
        if (err) *err = "cannot read " + path;
        return false;
    }
    hex = h.finishHex();
    return true;
}

}  // namespace gh
