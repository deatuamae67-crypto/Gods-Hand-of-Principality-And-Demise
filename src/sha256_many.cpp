// Pulseforge Rewrite. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

// SHA-256 of many messages at once (sha256.hpp): a lane each, several
// lanes a step - AVX-512's sixteen, AVX2's eight, SSE2's or NEON's four,
// SHA-NI's or ARMv8 SHA2's interleaved - the fastest way this processor
// has measured the first time there is much to do. A message is parts of a
// pattern repeated (a record's copies): each lane goes through its own
// pattern where it stands, no copies of it made for the blocks of a long
// run; what is short is put together a few kilobytes at a time.

#include "sha256.hpp"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <mutex>

#if defined(__x86_64__) || defined(__i386__) || defined(_M_X64) || defined(_M_IX86)
#define GH_MANY_X86 1
#include <immintrin.h>
#if defined(_MSC_VER) && !defined(__clang__)
#include <intrin.h>
#define GH_T_SSE2
#define GH_T_AVX2
#define GH_T_AVX512
#define GH_T_SHA
#else
#include <cpuid.h>
#define GH_T_SSE2 __attribute__((target("sse2")))
#define GH_T_AVX2 __attribute__((target("avx2")))
#define GH_T_AVX512 __attribute__((target("avx512f,avx512bw")))
#define GH_T_SHA __attribute__((target("sha,sse4.1,ssse3")))
#endif
#if defined(__x86_64__) || defined(_M_X64)
#define GH_MANY_AVX512 1  // (sixteen vector registers short in 32-bit code)
#endif
#elif (defined(__aarch64__) || defined(__ARM_NEON)) && (defined(__GNUC__) || defined(__clang__))
#define GH_MANY_NEON 1
#include <arm_neon.h>
#if defined(__aarch64__)
// ARMv8's SHA2 where sha256.cpp uses it (the same tests).
#if defined(__ARM_FEATURE_SHA2) || defined(__ARM_FEATURE_CRYPTO)
#define GH_MANY_ARMSHA 1
#define GH_T_ARMSHA
#elif defined(__linux__) && defined(__clang__) && __clang_major__ >= 16
#define GH_MANY_ARMSHA 1
#define GH_T_ARMSHA __attribute__((target("sha2")))
#elif defined(__linux__) && !defined(__clang__)
#define GH_MANY_ARMSHA 1
#define GH_T_ARMSHA __attribute__((target("+crypto")))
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
constexpr uint32_t kIV[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};

constexpr int kMaxLanes = 16;

// Where a lane's next block is: 64 bytes at p, then p 64 further on, back
// by `back` once past `wrap` (a pattern's copies: the same bytes again).
struct Cursor {
    const uint8_t* p;
    uintptr_t wrap;
    size_t back;
};
inline void advance(Cursor& c) {
    c.p += 64;
    if (uintptr_t(c.p) > c.wrap) c.p -= c.back;
}

using Kernel = void (*)(uint32_t* st, Cursor* c, size_t n);

// One lane: the blocks given to sha256.cpp's as far as they lie in a row.
template <void (*Blocks)(uint32_t*, const uint8_t*, size_t)>
void oneLane(uint32_t* st, Cursor* c, size_t n) {
    while (n) {
        const uintptr_t p = uintptr_t(c->p);
        const size_t k = std::min<size_t>(n, p <= c->wrap ? size_t((c->wrap - p) / 64 + 1) : 1);
        Blocks(st, c->p, k);
        n -= k;
        c->p += 64 * k;
        if (uintptr_t(c->p) > c->wrap) c->p -= c->back;
    }
}
void portableLane(uint32_t* st, const uint8_t* p, size_t n) { sha256BlocksPortable(st, p, n); }
void fastLane(uint32_t* st, const uint8_t* p, size_t n) { sha256Blocks(st, p, n); }

#if defined(GH_MANY_X86)
struct X86 {
    bool sse2 = false, avx2 = false, avx512 = false;
};
X86 x86() {
    X86 f;
    uint32_t ecx1 = 0, edx1 = 0, ebx7 = 0;
    uint64_t xcr0 = 0;
#if defined(_MSC_VER) && !defined(__clang__)
    int r[4];
    __cpuid(r, 0);
    const int top = r[0];
    __cpuid(r, 1);
    ecx1 = uint32_t(r[2]);
    edx1 = uint32_t(r[3]);
    if (top >= 7) {
        __cpuidex(r, 7, 0);
        ebx7 = uint32_t(r[1]);
    }
    if (ecx1 & (1u << 27)) xcr0 = _xgetbv(0);
#else
    unsigned a = 0, b = 0, c = 0, d = 0;
    const unsigned top = __get_cpuid_max(0, nullptr);
    if (top >= 1 && __get_cpuid(1, &a, &b, &c, &d)) {
        ecx1 = c;
        edx1 = d;
    }
    if (top >= 7) {
        __cpuid_count(7, 0, a, b, c, d);
        ebx7 = b;
    }
    if (ecx1 & (1u << 27)) {  // OSXSAVE: the system keeps the wide registers
        uint32_t lo = 0, hi = 0;
        __asm__ volatile("xgetbv" : "=a"(lo), "=d"(hi) : "c"(0));
        xcr0 = (uint64_t(hi) << 32) | lo;
    }
#endif
    f.sse2 = (edx1 & (1u << 26)) != 0;
    const bool ymm = (ecx1 & (1u << 28)) && (xcr0 & 6) == 6;  // AVX, its registers saved
    const bool zmm = ymm && (xcr0 & 0xE0) == 0xE0;
    f.avx2 = ymm && (ebx7 & (1u << 5));
    f.avx512 = zmm && (ebx7 & (1u << 16)) && (ebx7 & (1u << 30));  // F and BW
    return f;
}

// ---- SSE2, four lanes ----
GH_T_SSE2 inline __m128i bswap4(__m128i x) {  // each word's bytes the other way round (no PSHUFB in SSE2)
    x = _mm_or_si128(_mm_slli_epi16(x, 8), _mm_srli_epi16(x, 8));
    return _mm_shufflelo_epi16(_mm_shufflehi_epi16(x, 0xB1), 0xB1);
}
GH_T_SSE2 inline void load4(__m128i* w, Cursor* c) {
    __m128i r[4][4];
    for (int j = 0; j < 4; ++j) {
        for (int q = 0; q < 4; ++q) r[j][q] = bswap4(_mm_loadu_si128(reinterpret_cast<const __m128i*>(c[j].p + 16 * q)));
        advance(c[j]);
    }
    for (int q = 0; q < 4; ++q) {
        const __m128i t0 = _mm_unpacklo_epi32(r[0][q], r[1][q]), t1 = _mm_unpackhi_epi32(r[0][q], r[1][q]);
        const __m128i t2 = _mm_unpacklo_epi32(r[2][q], r[3][q]), t3 = _mm_unpackhi_epi32(r[2][q], r[3][q]);
        w[4 * q] = _mm_unpacklo_epi64(t0, t2);
        w[4 * q + 1] = _mm_unpackhi_epi64(t0, t2);
        w[4 * q + 2] = _mm_unpacklo_epi64(t1, t3);
        w[4 * q + 3] = _mm_unpackhi_epi64(t1, t3);
    }
}
#define GH_LANES_ATTR GH_T_SSE2
#define GH_LANES_NAME kSse2
#define GH_LANES 4
#define GH_V __m128i
#define GH_ADD(a, b) _mm_add_epi32(a, b)
#define GH_ROR(x, n) _mm_or_si128(_mm_srli_epi32(x, n), _mm_slli_epi32(x, 32 - (n)))
#define GH_XOR3(a, b, c) _mm_xor_si128(_mm_xor_si128(a, b), c)
#define GH_SUM0(x) GH_XOR3(GH_ROR(x, 2), GH_ROR(x, 13), GH_ROR(x, 22))
#define GH_SUM1(x) GH_XOR3(GH_ROR(x, 6), GH_ROR(x, 11), GH_ROR(x, 25))
#define GH_SIG0(x) GH_XOR3(GH_ROR(x, 7), GH_ROR(x, 18), _mm_srli_epi32(x, 3))
#define GH_SIG1(x) GH_XOR3(GH_ROR(x, 17), GH_ROR(x, 19), _mm_srli_epi32(x, 10))
#define GH_CH(e, f, g) _mm_xor_si128(_mm_and_si128(e, _mm_xor_si128(f, g)), g)
#define GH_MAJ(a, b, c) _mm_or_si128(_mm_and_si128(a, b), _mm_and_si128(c, _mm_or_si128(a, b)))
#define GH_SET1(k) _mm_set1_epi32(int(k))
#define GH_LOADU(p) _mm_loadu_si128(reinterpret_cast<const __m128i*>(p))
#define GH_STOREU(p, v) _mm_storeu_si128(reinterpret_cast<__m128i*>(p), v)
#define GH_LOAD_BLOCKS(w, c) load4(w, c)
#include "sha256_lanes.inc"
#undef GH_LANES_ATTR
#undef GH_LANES_NAME
#undef GH_LANES
#undef GH_V
#undef GH_ADD
#undef GH_ROR
#undef GH_XOR3
#undef GH_SUM0
#undef GH_SUM1
#undef GH_SIG0
#undef GH_SIG1
#undef GH_CH
#undef GH_MAJ
#undef GH_SET1
#undef GH_LOADU
#undef GH_STOREU
#undef GH_LOAD_BLOCKS

// ---- AVX2, eight lanes ----
GH_T_AVX2 inline void transpose8(const __m256i* r, __m256i* w) {
    __m256i t[8], u[8];
    for (int i = 0; i < 4; ++i) {
        t[2 * i] = _mm256_unpacklo_epi32(r[2 * i], r[2 * i + 1]);
        t[2 * i + 1] = _mm256_unpackhi_epi32(r[2 * i], r[2 * i + 1]);
    }
    for (int i = 0; i < 2; ++i) {
        u[4 * i] = _mm256_unpacklo_epi64(t[4 * i], t[4 * i + 2]);
        u[4 * i + 1] = _mm256_unpackhi_epi64(t[4 * i], t[4 * i + 2]);
        u[4 * i + 2] = _mm256_unpacklo_epi64(t[4 * i + 1], t[4 * i + 3]);
        u[4 * i + 3] = _mm256_unpackhi_epi64(t[4 * i + 1], t[4 * i + 3]);
    }
    for (int q = 0; q < 4; ++q) {
        w[q] = _mm256_permute2x128_si256(u[q], u[4 + q], 0x20);
        w[4 + q] = _mm256_permute2x128_si256(u[q], u[4 + q], 0x31);
    }
}
GH_T_AVX2 inline void load8(__m256i* w, Cursor* c) {
    const __m256i swap = _mm256_setr_epi8(3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12, 3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9,
                                          8, 15, 14, 13, 12);
    __m256i lo[8], hi[8];
    for (int j = 0; j < 8; ++j) {
        lo[j] = _mm256_shuffle_epi8(_mm256_loadu_si256(reinterpret_cast<const __m256i*>(c[j].p)), swap);
        hi[j] = _mm256_shuffle_epi8(_mm256_loadu_si256(reinterpret_cast<const __m256i*>(c[j].p + 32)), swap);
        advance(c[j]);
    }
    transpose8(lo, w);
    transpose8(hi, w + 8);
}
#define GH_LANES_ATTR GH_T_AVX2
#define GH_LANES_NAME kAvx2
#define GH_LANES 8
#define GH_V __m256i
#define GH_ADD(a, b) _mm256_add_epi32(a, b)
#define GH_ROR(x, n) _mm256_or_si256(_mm256_srli_epi32(x, n), _mm256_slli_epi32(x, 32 - (n)))
#define GH_XOR3(a, b, c) _mm256_xor_si256(_mm256_xor_si256(a, b), c)
#define GH_SUM0(x) GH_XOR3(GH_ROR(x, 2), GH_ROR(x, 13), GH_ROR(x, 22))
#define GH_SUM1(x) GH_XOR3(GH_ROR(x, 6), GH_ROR(x, 11), GH_ROR(x, 25))
#define GH_SIG0(x) GH_XOR3(GH_ROR(x, 7), GH_ROR(x, 18), _mm256_srli_epi32(x, 3))
#define GH_SIG1(x) GH_XOR3(GH_ROR(x, 17), GH_ROR(x, 19), _mm256_srli_epi32(x, 10))
#define GH_CH(e, f, g) _mm256_xor_si256(_mm256_and_si256(e, _mm256_xor_si256(f, g)), g)
#define GH_MAJ(a, b, c) _mm256_or_si256(_mm256_and_si256(a, b), _mm256_and_si256(c, _mm256_or_si256(a, b)))
#define GH_SET1(k) _mm256_set1_epi32(int(k))
#define GH_LOADU(p) _mm256_loadu_si256(reinterpret_cast<const __m256i*>(p))
#define GH_STOREU(p, v) _mm256_storeu_si256(reinterpret_cast<__m256i*>(p), v)
#define GH_LOAD_BLOCKS(w, c) load8(w, c)
#include "sha256_lanes.inc"
#undef GH_LANES_ATTR
#undef GH_LANES_NAME
#undef GH_LANES
#undef GH_V
#undef GH_ADD
#undef GH_ROR
#undef GH_XOR3
#undef GH_SUM0
#undef GH_SUM1
#undef GH_SIG0
#undef GH_SIG1
#undef GH_CH
#undef GH_MAJ
#undef GH_SET1
#undef GH_LOADU
#undef GH_STOREU
#undef GH_LOAD_BLOCKS

#if defined(GH_MANY_AVX512)
// ---- AVX-512, sixteen lanes: each lane's block a register, turned into
// each word a register in four steps of shuffles ----
GH_T_AVX512 inline void load16(__m512i* r, Cursor* c) {
    const __m512i swap = _mm512_set4_epi32(0x0c0d0e0f, 0x08090a0b, 0x04050607, 0x00010203);
    for (int j = 0; j < 16; ++j) {
        r[j] = _mm512_shuffle_epi8(_mm512_loadu_si512(c[j].p), swap);
        advance(c[j]);
    }
    __m512i t[16];
    for (int i = 0; i < 8; ++i) {
        t[2 * i] = _mm512_unpacklo_epi32(r[2 * i], r[2 * i + 1]);
        t[2 * i + 1] = _mm512_unpackhi_epi32(r[2 * i], r[2 * i + 1]);
    }
    for (int i = 0; i < 4; ++i) {
        r[4 * i] = _mm512_unpacklo_epi64(t[4 * i], t[4 * i + 2]);
        r[4 * i + 1] = _mm512_unpackhi_epi64(t[4 * i], t[4 * i + 2]);
        r[4 * i + 2] = _mm512_unpacklo_epi64(t[4 * i + 1], t[4 * i + 3]);
        r[4 * i + 3] = _mm512_unpackhi_epi64(t[4 * i + 1], t[4 * i + 3]);
    }
    // r[4i + q]'s quarter L: word 4L + q of lanes 4i..4i+3
    for (int q = 0; q < 4; ++q) {
        const __m512i x0 = _mm512_shuffle_i32x4(r[q], r[4 + q], 0x44), x1 = _mm512_shuffle_i32x4(r[q], r[4 + q], 0xEE);
        const __m512i y0 = _mm512_shuffle_i32x4(r[8 + q], r[12 + q], 0x44), y1 = _mm512_shuffle_i32x4(r[8 + q], r[12 + q], 0xEE);
        t[q] = _mm512_shuffle_i32x4(x0, y0, 0x88);
        t[4 + q] = _mm512_shuffle_i32x4(x0, y0, 0xDD);
        t[8 + q] = _mm512_shuffle_i32x4(x1, y1, 0x88);
        t[12 + q] = _mm512_shuffle_i32x4(x1, y1, 0xDD);
    }
    for (int i = 0; i < 16; ++i) r[i] = t[i];
}
#define GH_LANES_ATTR GH_T_AVX512
#define GH_LANES_NAME kAvx512
#define GH_LANES 16
#define GH_V __m512i
#define GH_ADD(a, b) _mm512_add_epi32(a, b)
#define GH_ROR(x, n) _mm512_ror_epi32(x, n)
#define GH_XOR3(a, b, c) _mm512_ternarylogic_epi32(a, b, c, 0x96)
#define GH_SUM0(x) GH_XOR3(GH_ROR(x, 2), GH_ROR(x, 13), GH_ROR(x, 22))
#define GH_SUM1(x) GH_XOR3(GH_ROR(x, 6), GH_ROR(x, 11), GH_ROR(x, 25))
#define GH_SIG0(x) GH_XOR3(GH_ROR(x, 7), GH_ROR(x, 18), _mm512_srli_epi32(x, 3))
#define GH_SIG1(x) GH_XOR3(GH_ROR(x, 17), GH_ROR(x, 19), _mm512_srli_epi32(x, 10))
#define GH_CH(e, f, g) _mm512_ternarylogic_epi32(e, f, g, 0xCA)
#define GH_MAJ(a, b, c) _mm512_ternarylogic_epi32(a, b, c, 0xE8)
#define GH_SET1(k) _mm512_set1_epi32(int(k))
#define GH_LOADU(p) _mm512_loadu_si512(p)
#define GH_STOREU(p, v) _mm512_storeu_si512(p, v)
#define GH_LOAD_BLOCKS(w, c) load16(w, c)
#include "sha256_lanes.inc"
#undef GH_LANES_ATTR
#undef GH_LANES_NAME
#undef GH_LANES
#undef GH_V
#undef GH_ADD
#undef GH_ROR
#undef GH_XOR3
#undef GH_SUM0
#undef GH_SUM1
#undef GH_SIG0
#undef GH_SIG1
#undef GH_CH
#undef GH_MAJ
#undef GH_SET1
#undef GH_LOADU
#undef GH_STOREU
#undef GH_LOAD_BLOCKS
#endif

// ---- SHA-NI, N messages interleaved (one's rounds while another's wait
// on theirs); the state as the instructions keep it, ABEF and CDGH ----
template <int N>
GH_T_SHA void kShaNi(uint32_t* st, Cursor* c, size_t n) {
    const __m128i swap = _mm_setr_epi8(3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12);
    __m128i s0[N], s1[N];
    for (int j = 0; j < N; ++j) {
        s0[j] = _mm_set_epi32(int(st[0 * N + j]), int(st[1 * N + j]), int(st[4 * N + j]), int(st[5 * N + j]));
        s1[j] = _mm_set_epi32(int(st[2 * N + j]), int(st[3 * N + j]), int(st[6 * N + j]), int(st[7 * N + j]));
    }
    for (; n; --n) {
        __m128i abef[N], cdgh[N], m[N][4];
        for (int j = 0; j < N; ++j) {
            abef[j] = s0[j];
            cdgh[j] = s1[j];
            for (int i = 0; i < 4; ++i)
                m[j][i] = _mm_shuffle_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(c[j].p + 16 * i)), swap);
            advance(c[j]);
        }
        for (int r = 0; r < 16; ++r) {
            const __m128i k = _mm_loadu_si128(reinterpret_cast<const __m128i*>(kK + 4 * r));
            __m128i wk[N];
            for (int j = 0; j < N; ++j) {
                wk[j] = _mm_add_epi32(m[j][r & 3], k);
                s1[j] = _mm_sha256rnds2_epu32(s1[j], s0[j], wk[j]);
            }
            if (r < 12)
                for (int j = 0; j < N; ++j) {
                    const __m128i w3 = m[j][(r + 3) & 3];
                    __m128i x = _mm_sha256msg1_epu32(m[j][r & 3], m[j][(r + 1) & 3]);
                    x = _mm_add_epi32(x, _mm_alignr_epi8(w3, m[j][(r + 2) & 3], 4));
                    m[j][r & 3] = _mm_sha256msg2_epu32(x, w3);
                }
            for (int j = 0; j < N; ++j) {
                wk[j] = _mm_shuffle_epi32(wk[j], 0x0E);
                s0[j] = _mm_sha256rnds2_epu32(s0[j], s1[j], wk[j]);
            }
        }
        for (int j = 0; j < N; ++j) {
            s0[j] = _mm_add_epi32(s0[j], abef[j]);
            s1[j] = _mm_add_epi32(s1[j], cdgh[j]);
        }
    }
    for (int j = 0; j < N; ++j) {
        alignas(16) uint32_t x[4], y[4];  // x: F E B A, y: H G D C (element 0 first)
        _mm_store_si128(reinterpret_cast<__m128i*>(x), s0[j]);
        _mm_store_si128(reinterpret_cast<__m128i*>(y), s1[j]);
        st[0 * N + j] = x[3];
        st[1 * N + j] = x[2];
        st[4 * N + j] = x[1];
        st[5 * N + j] = x[0];
        st[2 * N + j] = y[3];
        st[3 * N + j] = y[2];
        st[6 * N + j] = y[1];
        st[7 * N + j] = y[0];
    }
}
#endif  // GH_MANY_X86

#if defined(GH_MANY_NEON)
// ---- NEON, four lanes ----
inline void loadNeon(uint32x4_t* w, Cursor* c) {
    uint32x4_t r[4][4];
    for (int j = 0; j < 4; ++j) {
        for (int q = 0; q < 4; ++q) r[j][q] = vreinterpretq_u32_u8(vrev32q_u8(vld1q_u8(c[j].p + 16 * q)));
        advance(c[j]);
    }
    for (int q = 0; q < 4; ++q) {
        const uint32x4x2_t ab = vtrnq_u32(r[0][q], r[1][q]), cd = vtrnq_u32(r[2][q], r[3][q]);
        w[4 * q] = vcombine_u32(vget_low_u32(ab.val[0]), vget_low_u32(cd.val[0]));
        w[4 * q + 1] = vcombine_u32(vget_low_u32(ab.val[1]), vget_low_u32(cd.val[1]));
        w[4 * q + 2] = vcombine_u32(vget_high_u32(ab.val[0]), vget_high_u32(cd.val[0]));
        w[4 * q + 3] = vcombine_u32(vget_high_u32(ab.val[1]), vget_high_u32(cd.val[1]));
    }
}
#define GH_LANES_ATTR
#define GH_LANES_NAME kNeon
#define GH_LANES 4
#define GH_V uint32x4_t
#define GH_ADD(a, b) vaddq_u32(a, b)
#define GH_ROR(x, n) vsriq_n_u32(vshlq_n_u32(x, 32 - (n)), x, n)
#define GH_XOR3(a, b, c) veorq_u32(veorq_u32(a, b), c)
#define GH_SUM0(x) GH_XOR3(GH_ROR(x, 2), GH_ROR(x, 13), GH_ROR(x, 22))
#define GH_SUM1(x) GH_XOR3(GH_ROR(x, 6), GH_ROR(x, 11), GH_ROR(x, 25))
#define GH_SIG0(x) GH_XOR3(GH_ROR(x, 7), GH_ROR(x, 18), vshrq_n_u32(x, 3))
#define GH_SIG1(x) GH_XOR3(GH_ROR(x, 17), GH_ROR(x, 19), vshrq_n_u32(x, 10))
#define GH_CH(e, f, g) vbslq_u32(e, f, g)
#define GH_MAJ(a, b, c) vbslq_u32(veorq_u32(a, b), c, b)
#define GH_SET1(k) vdupq_n_u32(k)
#define GH_LOADU(p) vld1q_u32(p)
#define GH_STOREU(p, v) vst1q_u32(p, v)
#define GH_LOAD_BLOCKS(w, c) loadNeon(w, c)
#include "sha256_lanes.inc"
#undef GH_LANES_ATTR
#undef GH_LANES_NAME
#undef GH_LANES
#undef GH_V
#undef GH_ADD
#undef GH_ROR
#undef GH_XOR3
#undef GH_SUM0
#undef GH_SUM1
#undef GH_SIG0
#undef GH_SIG1
#undef GH_CH
#undef GH_MAJ
#undef GH_SET1
#undef GH_LOADU
#undef GH_STOREU
#undef GH_LOAD_BLOCKS
#endif

#if defined(GH_MANY_ARMSHA)
// ---- ARMv8 SHA2, N messages interleaved ----
template <int N>
GH_T_ARMSHA void kArmSha(uint32_t* st, Cursor* c, size_t n) {
    uint32x4_t s0[N], s1[N];
    for (int j = 0; j < N; ++j) {
        const uint32_t x[4] = {st[0 * N + j], st[1 * N + j], st[2 * N + j], st[3 * N + j]};
        const uint32_t y[4] = {st[4 * N + j], st[5 * N + j], st[6 * N + j], st[7 * N + j]};
        s0[j] = vld1q_u32(x);
        s1[j] = vld1q_u32(y);
    }
    for (; n; --n) {
        uint32x4_t abcd[N], efgh[N], m[N][4];
        for (int j = 0; j < N; ++j) {
            abcd[j] = s0[j];
            efgh[j] = s1[j];
            for (int i = 0; i < 4; ++i) m[j][i] = vreinterpretq_u32_u8(vrev32q_u8(vld1q_u8(c[j].p + 16 * i)));
            advance(c[j]);
        }
        for (int r = 0; r < 16; ++r) {
            const uint32x4_t k = vld1q_u32(kK + 4 * r);
            for (int j = 0; j < N; ++j) {
                const uint32x4_t wk = vaddq_u32(m[j][r & 3], k);
                if (r < 12)
                    m[j][r & 3] = vsha256su1q_u32(vsha256su0q_u32(m[j][r & 3], m[j][(r + 1) & 3]), m[j][(r + 2) & 3], m[j][(r + 3) & 3]);
                const uint32x4_t prev = s0[j];
                s0[j] = vsha256hq_u32(s0[j], s1[j], wk);
                s1[j] = vsha256h2q_u32(s1[j], prev, wk);
            }
        }
        for (int j = 0; j < N; ++j) {
            s0[j] = vaddq_u32(s0[j], abcd[j]);
            s1[j] = vaddq_u32(s1[j], efgh[j]);
        }
    }
    for (int j = 0; j < N; ++j) {
        uint32_t x[4], y[4];
        vst1q_u32(x, s0[j]);
        vst1q_u32(y, s1[j]);
        for (int i = 0; i < 4; ++i) {
            st[i * N + j] = x[i];
            st[(4 + i) * N + j] = y[i];
        }
    }
}
#endif

// ---- The ways, and the fastest of them ----
struct Way {
    std::string name;
    int lanes;
    Kernel k;
    double rate = 0;  // bytes a second with every lane busy (measured)
};

std::vector<Way> available() {
    std::vector<Way> v;
#if defined(GH_MANY_X86)
    const X86 f = x86();
#if defined(GH_MANY_AVX512)
    if (f.avx512) v.push_back({"AVX-512, 16 at a time", 16, kAvx512});
#endif
    if (f.avx2) v.push_back({"AVX2, 8 at a time", 8, kAvx2});
    if (sha256Accelerated()) {
        v.push_back({"SHA-NI, 4 at a time", 4, kShaNi<4>});
        v.push_back({"SHA-NI, 2 at a time", 2, kShaNi<2>});
    }
    if (f.sse2) v.push_back({"SSE2, 4 at a time", 4, kSse2});
#endif
#if defined(GH_MANY_ARMSHA)
    if (sha256Accelerated()) {
        v.push_back({"ARMv8 SHA2, 4 at a time", 4, kArmSha<4>});
        v.push_back({"ARMv8 SHA2, 2 at a time", 2, kArmSha<2>});
    }
#endif
#if defined(GH_MANY_NEON)
    v.push_back({"NEON, 4 at a time", 4, kNeon});
#endif
    if (sha256Accelerated()) v.push_back({"one at a time (the processor's SHA-256 instructions)", 1, oneLane<fastLane>});
    v.push_back({"one at a time", 1, oneLane<portableLane>});
    return v;
}

// Each way timed on the same blocks, twice (the faster time kept: the
// first may run before the processor is up to speed).
void measure(std::vector<Way>& ways) {
    std::vector<uint8_t> buf(kMaxLanes * 4096 + 64);
    uint32_t x = 0x9e3779b9u;
    for (uint8_t& b : buf) {
        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;
        b = uint8_t(x);
    }
    alignas(64) uint32_t st[8 * kMaxLanes];
    for (int round = 0; round < 2; ++round)
        for (Way& w : ways) {
            std::memset(st, 0, sizeof st);
            const auto t0 = std::chrono::steady_clock::now();
            double secs = 0;
            uint64_t bytes = 0;
            do {
                Cursor c[kMaxLanes];
                for (int j = 0; j < w.lanes; ++j) c[j] = {buf.data() + size_t(j) * 4096, UINTPTR_MAX, 0};
                w.k(st, c, 64);
                bytes += uint64_t(64) * 64 * unsigned(w.lanes);
                secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
            } while (secs < 0.002);
            w.rate = std::max(w.rate, double(bytes) / secs);
        }
}

struct Ways {
    std::vector<Way> all;                          // each this processor has
    std::atomic<const Way*> pick[kMaxLanes + 1];  // the fastest for that many lanes busy
    std::atomic<bool> measured{false};
    std::mutex m;
    Ways() : all(available()) {
        // Until measured (little to do): the widest, and one at a time for
        // fewer than four.
        const Way* one = &all.back();
        for (const Way& w : all)
            if (w.lanes == 1) {
                one = &w;
                break;
            }
        for (int k = 0; k <= kMaxLanes; ++k) pick[k].store(k < 4 ? one : &all.front());
    }
    void measureOnce() {
        std::lock_guard<std::mutex> lock(m);
        if (measured.load()) return;
        measure(all);
        for (int k = 0; k <= kMaxLanes; ++k) {
            const Way* best = &all.back();
            double bestRate = 0;
            for (const Way& w : all) {
                const double r = w.rate * std::min(1.0, double(std::max(k, 1)) / w.lanes);
                if (r > bestRate) {
                    bestRate = r;
                    best = &w;
                }
            }
            pick[k].store(best);
        }
        measured.store(true);
    }
};
Ways& ways() {
    static Ways w;
    return w;
}

// ---- A lane: one message at a time ----
uint64_t partBytes(const Sha256Part& p) { return uint64_t(p.len) * p.copies; }

constexpr uint64_t kDirect = 32 << 10;  // a part this long gone through where it is (its pattern repeated)
constexpr size_t kStage = 4096;         // else put together this much at a time
constexpr size_t kChunk = 16 << 10;     // a pattern repeated to at least this many bytes

alignas(64) const uint8_t kZeros[64] = {};

struct Lane {
    Sha256Message* m = nullptr;
    uint64_t total = 0;      // its length
    uint32_t st[8] = {};
    uint64_t pos = 0;        // bytes hashed (a multiple of 64)
    size_t part = 0;         // the part `pos` is in
    uint64_t partStart = 0;  // where it begins
    size_t check = 0;        // the next check
    uint64_t fast = 0;       // blocks the cursor gives before the lane is looked at again
    Cursor c{kZeros, uintptr_t(kZeros), 64};
    std::string chunk, stage;
    uint32_t chunkLen = 0;  // the pattern `chunk` repeats (its first chunkLen bytes)
};

// The message's bytes [from, from + n) into out, from the lane's part on.
void copyOut(const Lane& L, uint64_t from, size_t n, uint8_t* out) {
    const Sha256Message& m = *L.m;
    size_t j = L.part;
    uint64_t s = L.partStart;
    while (n && j < m.parts.size()) {
        const Sha256Part& pt = m.parts[j];
        const uint64_t end = s + partBytes(pt);
        if (from >= end) {
            s = end;
            ++j;
            continue;
        }
        const uint8_t* pat = reinterpret_cast<const uint8_t*>(m.bytes.data()) + pt.at;
        uint64_t off = (from - s) % pt.len, left = end - from;
        while (n && left) {
            const size_t k = size_t(std::min<uint64_t>(std::min<uint64_t>(n, left), pt.len - off));
            std::memcpy(out, pat + off, k);
            out += k;
            n -= k;
            from += k;
            left -= k;
            off += k;
            if (off == pt.len) off = 0;
        }
    }
}

// A check where the lane stands: its last bytes and the padding hashed on
// a copy of the state.
bool finish(const Lane& L, const Sha256Check& c) {
    uint32_t st[8];
    std::memcpy(st, L.st, sizeof st);
    uint8_t tail[128] = {};
    const size_t rest = size_t(c.length - L.pos);
    copyOut(L, L.pos, rest, tail);
    tail[rest] = 0x80;
    const size_t len = rest < 56 ? 64 : 128;
    const uint64_t bits = c.length * 8;
    for (int i = 0; i < 8; ++i) tail[len - 1 - size_t(i)] = uint8_t(bits >> (8 * i));
    sha256Blocks(st, tail, len / 64);
    uint8_t d[32];
    for (int i = 0; i < 8; ++i)
        for (int j = 0; j < 4; ++j) d[4 * i + j] = uint8_t(st[i] >> (24 - 8 * j));
    return std::memcmp(d, c.digest, 32) == 0;
}

struct Source {
    Sha256Message* const* msgs;
    size_t count;
    std::atomic<size_t>* next;
    bool take(Lane& L) {
        for (;;) {
            const size_t i = next->fetch_add(1);
            if (i >= count) return false;
            Sha256Message* m = msgs[i];
            if (!m || m->checks.empty()) continue;
            L.m = m;
            L.total = m->length();
            bool sound = true;  // checks in order, none past the end, every part a pattern
            for (size_t k = 0; k < m->checks.size(); ++k)
                sound = sound && m->checks[k].length <= L.total && (k == 0 || m->checks[k - 1].length <= m->checks[k].length);
            for (const Sha256Part& p : m->parts) sound = sound && (p.copies == 0 || (p.len > 0 && uint64_t(p.at) + p.len <= m->bytes.size()));
            if (!sound) {
                for (Sha256Check& c : m->checks) c.ok = false;
                continue;
            }
            std::memcpy(L.st, kIV, sizeof L.st);
            L.pos = L.partStart = L.fast = 0;
            L.part = L.check = 0;
            return true;
        }
    }
};

// The lane's next blocks lined up (its checks where it stands done, the
// next message taken when one is done); false when no message is left.
bool ready(Lane& L, Source& src) {
    for (;;) {
        if (!L.m && !src.take(L)) {
            L.c = {kZeros, uintptr_t(kZeros), 64};
            return false;
        }
        Sha256Message& m = *L.m;
        while (L.check < m.checks.size() && m.checks[L.check].length / 64 * 64 == L.pos) {
            m.checks[L.check].ok = finish(L, m.checks[L.check]);
            ++L.check;
        }
        if (L.check == m.checks.size()) {
            L.m = nullptr;
            continue;
        }
        const uint64_t until = m.checks[L.check].length / 64 * 64;  // past pos
        while (L.part < m.parts.size() && L.partStart + partBytes(m.parts[L.part]) <= L.pos) {
            L.partStart += partBytes(m.parts[L.part]);
            ++L.part;
        }
        const Sha256Part& pt = m.parts[L.part];
        const uint64_t left = L.partStart + partBytes(pt) - L.pos, off = L.pos - L.partStart;
        const uint8_t* pat = reinterpret_cast<const uint8_t*>(m.bytes.data()) + pt.at;
        if (pt.copies == 1 && left >= 64) {  // bytes as they are
            L.fast = std::min((until - L.pos) / 64, left / 64);
            L.c = {pat + off, UINTPTR_MAX, 0};
            return true;
        }
        if (left >= kDirect) {  // a long run: its pattern repeated, gone through again and again
            if (L.chunkLen != pt.len || std::memcmp(L.chunk.data(), pat, pt.len) != 0) {
                const size_t q = (std::max<size_t>(kChunk, size_t(pt.len) + 128) + pt.len - 1) / pt.len;
                L.chunk.clear();
                L.chunk.reserve(q * pt.len);
                for (size_t i = 0; i < q; ++i) L.chunk.append(reinterpret_cast<const char*>(pat), pt.len);
                L.chunkLen = pt.len;
            }
            const uint8_t* base = reinterpret_cast<const uint8_t*>(L.chunk.data());
            const size_t size = L.chunk.size();
            L.fast = std::min((until - L.pos) / 64, left / 64);
            L.c = {base + off % pt.len, uintptr_t(base + size - 64), size_t(pt.len) * ((size - 64) / pt.len)};
            return true;
        }
        // Short parts: a few kilobytes of them put together, up to where a
        // long one begins.
        uint64_t end = std::min<uint64_t>(until, L.pos + kStage);
        uint64_t s = L.partStart + partBytes(pt);
        for (size_t j = L.part + 1; j < m.parts.size() && s < end; ++j) {
            const uint64_t b = partBytes(m.parts[j]);
            if (b >= kDirect + 64 || (m.parts[j].copies == 1 && b >= 128)) {
                end = std::min(end, (s + 63) / 64 * 64);
                break;
            }
            s += b;
        }
        end = end / 64 * 64;
        L.stage.resize(size_t(end - L.pos));
        copyOut(L, L.pos, L.stage.size(), reinterpret_cast<uint8_t*>(L.stage.data()));
        L.fast = (end - L.pos) / 64;
        L.c = {reinterpret_cast<const uint8_t*>(L.stage.data()), UINTPTR_MAX, 0};
        return true;
    }
}

void run(Source& src, const Way* forced) {
    Ways& W = ways();
    const Way* widest = forced ? forced : W.pick[kMaxLanes].load();
    const int width = widest->lanes;
    Lane lanes[kMaxLanes];
    Lane* act[kMaxLanes];
    int k = 0;
    for (int i = 0; i < width; ++i)
        if (ready(lanes[i], src)) act[k++] = &lanes[i];
    alignas(64) uint32_t st[8 * kMaxLanes];
    Cursor cur[kMaxLanes];
    int turn = 0;
    while (k > 0) {
        const Way& w = forced ? *forced : *W.pick[k].load(std::memory_order_relaxed);
        const int m = std::min(k, w.lanes);
        Lane* sel[kMaxLanes];
        uint64_t n = UINT64_MAX;
        for (int s = 0; s < m; ++s) {
            sel[s] = act[(turn + s) % k];
            n = std::min(n, sel[s]->fast);
        }
        for (int s = 0; s < w.lanes; ++s) {
            if (s < m) {
                for (int i = 0; i < 8; ++i) st[i * w.lanes + s] = sel[s]->st[i];
                cur[s] = sel[s]->c;
            } else {
                for (int i = 0; i < 8; ++i) st[i * w.lanes + s] = 0;
                cur[s] = {kZeros, uintptr_t(kZeros), 64};
            }
        }
        w.k(st, cur, size_t(n));
        int done = 0;
        for (int s = 0; s < m; ++s) {
            Lane& L = *sel[s];
            for (int i = 0; i < 8; ++i) L.st[i] = st[i * w.lanes + s];
            L.c = cur[s];
            L.pos += 64 * n;
            L.fast -= n;
            if (L.fast == 0 && !ready(L, src)) {
                L.m = nullptr;
                ++done;
            }
        }
        if (done) {
            int j = 0;
            for (int i = 0; i < k; ++i)
                if (act[i]->m) act[j++] = act[i];
            k = j;
        }
        turn = k ? (turn + m) % k : 0;
    }
}

}  // namespace

void sha256CheckMany(Sha256Message* const* msgs, size_t count, std::atomic<size_t>& next) {
    Ways& W = ways();
    if (!W.measured.load()) {
        uint64_t bytes = 0;
        for (size_t i = 0; i < count && bytes < (64u << 20); ++i)
            if (msgs[i]) bytes += msgs[i]->length();
        if (bytes >= (64u << 20)) W.measureOnce();  // worth the few milliseconds
    }
    Source src{msgs, count, &next};
    run(src, nullptr);
}

std::string sha256ManyWay() {
    Ways& W = ways();
    W.measureOnce();
    return W.pick[kMaxLanes].load()->name;
}

int sha256ManyWays() { return int(ways().all.size()); }

std::string sha256ManyWayName(int way) {
    const auto& all = ways().all;
    return way >= 0 && size_t(way) < all.size() ? all[size_t(way)].name : std::string();
}

void sha256CheckManyWith(int way, Sha256Message* const* msgs, size_t count, std::atomic<size_t>& next) {
    const auto& all = ways().all;
    if (way < 0 || size_t(way) >= all.size()) return;
    Source src{msgs, count, &next};
    run(src, &all[size_t(way)]);
}

}  // namespace gh
