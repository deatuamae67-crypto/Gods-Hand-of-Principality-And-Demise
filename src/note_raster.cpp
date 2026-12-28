// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

#include "note_raster.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <random>

#if GH_X86_ASM
// src/asm/blend_x64.S (GCC, Clang) or src/asm/blend_x64.asm (MSVC).
extern "C" void gh_blend_row_sse2(uint32_t* dst, const uint32_t* src, size_t n, uint32_t alpha256);
#define GH_ASM_ROW gh_blend_row_sse2
#define GH_ASM_NAME "x86-64 SSE2"
#elif GH_ARM_ASM
// src/asm/blend_arm64.S (Android, Apple Silicon, ARM Linux).
extern "C" void gh_blend_row_neon(uint32_t* dst, const uint32_t* src, size_t n, uint32_t alpha256);
#define GH_ASM_ROW gh_blend_row_neon
#define GH_ASM_NAME "ARM64 NEON"
// Builds without those files (32-bit Windows and Android, a universal
// macOS build): the same sums in the compiler's SIMD intrinsics, where it has them.
#elif defined(__SSE2__) || (defined(_M_IX86_FP) && _M_IX86_FP >= 2)
#include <emmintrin.h>
#define GH_SIMD_SSE2 1
#define GH_SSE2_FN
#define GH_SSE2_INLINE inline
#define GH_ASM_NAME "x86 SSE2"
#elif (defined(__GNUC__) || defined(__clang__)) && (defined(__i386__) || defined(__x86_64__))
#include <cpuid.h>
#include <emmintrin.h>  // a processor of before SSE2 (32-bit Windows): asked when it runs
#define GH_SIMD_SSE2 1
#define GH_SSE2_DISPATCH 1
#define GH_SSE2_FN __attribute__((target("sse2")))
#define GH_SSE2_INLINE __attribute__((target("sse2"), always_inline)) inline
#define GH_ASM_NAME "x86 SSE2"
#elif defined(__ARM_NEON) || defined(__ARM_NEON__) || defined(_M_ARM64)
#include <arm_neon.h>
#define GH_SIMD_NEON 1
#if defined(__aarch64__) || defined(_M_ARM64)
#define GH_ASM_NAME "ARM64 NEON"
#else
#define GH_ASM_NAME "ARM NEON"
#endif
#endif

namespace gh::raster {

// Two channels a multiply (each 16 bits wide: 255 * 256 fits), the same sum
// as one channel at a time - every pixel the same - in about two thirds of
// the time.
void blendRowC(uint32_t* dst, const uint32_t* src, size_t n, uint32_t alpha256) {
    constexpr uint32_t kLo = 0x00FF00FFu;  // channels 0 and 2 (R, B); shifted by 8, 1 and 3 (G, A)
    for (size_t i = 0; i < n; ++i) {
        const uint32_t s = src[i], d = dst[i];
        const uint32_t rb = ((s & kLo) * alpha256 >> 8) & kLo;  // s * alpha256 / 256
        const uint32_t ga = (((s >> 8) & kLo) * alpha256 >> 8) & kLo;
        const uint32_t inv = 255u - (ga >> 16);
        uint32_t drb = (d & kLo) * inv + 0x00800080u;  // x / 255, rounded: (t + (t >> 8)) >> 8
        uint32_t dga = ((d >> 8) & kLo) * inv + 0x00800080u;
        drb = ((drb + ((drb >> 8) & kLo)) >> 8) & kLo;
        dga = ((dga + ((dga >> 8) & kLo)) >> 8) & kLo;
        uint32_t orb = rb + drb, oga = ga + dga;  // 510 a channel at most: past 255, 255
        orb = (orb | (((orb >> 8) & 0x00010001u) * 255u)) & kLo;
        oga = (oga | (((oga >> 8) & 0x00010001u) * 255u)) & kLo;
        dst[i] = orb | oga << 8;
    }
}

namespace {
#if defined(GH_SIMD_SSE2)
// Two pixels' channels, 16 bits each: blendRowC's sums (255 * 256 and
// 255 * 255 + 128 fit), packus's saturation its min(255, ...).
GH_SSE2_INLINE __m128i blend2(__m128i s, __m128i d, __m128i a, __m128i k255, __m128i k128) {
    const __m128i c = _mm_srli_epi16(_mm_mullo_epi16(s, a), 8);
    const __m128i al = _mm_shufflehi_epi16(_mm_shufflelo_epi16(c, _MM_SHUFFLE(3, 3, 3, 3)), _MM_SHUFFLE(3, 3, 3, 3));
    __m128i t = _mm_add_epi16(_mm_mullo_epi16(d, _mm_sub_epi16(k255, al)), k128);
    t = _mm_srli_epi16(_mm_add_epi16(t, _mm_srli_epi16(t, 8)), 8);
    return _mm_add_epi16(c, t);
}
GH_SSE2_FN void blendRowSse2(uint32_t* dst, const uint32_t* src, size_t n, uint32_t alpha256) {
    const __m128i zero = _mm_setzero_si128(), a = _mm_set1_epi16(short(alpha256));
    const __m128i k255 = _mm_set1_epi16(255), k128 = _mm_set1_epi16(128);
    size_t i = 0;
    for (; i + 4 <= n; i += 4) {  // four pixels at a time
        const __m128i s = _mm_loadu_si128(reinterpret_cast<const __m128i*>(src + i));
        const __m128i d = _mm_loadu_si128(reinterpret_cast<const __m128i*>(dst + i));
        const __m128i lo = blend2(_mm_unpacklo_epi8(s, zero), _mm_unpacklo_epi8(d, zero), a, k255, k128);
        const __m128i hi = blend2(_mm_unpackhi_epi8(s, zero), _mm_unpackhi_epi8(d, zero), a, k255, k128);
        _mm_storeu_si128(reinterpret_cast<__m128i*>(dst + i), _mm_packus_epi16(lo, hi));
    }
    if (i < n) blendRowC(dst + i, src + i, n - i, alpha256);
}
bool sse2Here() {
#if defined(GH_SSE2_DISPATCH)
    static const bool has = [] {
        unsigned a = 0, b = 0, c = 0, d = 0;
        return __get_cpuid(1, &a, &b, &c, &d) && (d & bit_SSE2) != 0;
    }();
    return has;
#else
    return true;
#endif
}
#elif defined(GH_SIMD_NEON)
// Eight pixels at a time, a channel a register (vld4 parts them, vst4 puts
// them back): blendRowC's sums, vqmovn's saturation its min(255, ...).
void blendRowNeon(uint32_t* dst, const uint32_t* src, size_t n, uint32_t alpha256) {
    const uint16x8_t k255 = vdupq_n_u16(255), k128 = vdupq_n_u16(128);
    const uint16_t a = uint16_t(alpha256);
    size_t i = 0;
    for (; i + 8 <= n; i += 8) {
        const uint8x8x4_t s = vld4_u8(reinterpret_cast<const uint8_t*>(src + i));
        uint8x8x4_t d = vld4_u8(reinterpret_cast<const uint8_t*>(dst + i));
        uint16x8_t c[4];
        for (int k = 0; k < 4; ++k) c[k] = vshrq_n_u16(vmulq_n_u16(vmovl_u8(s.val[k]), a), 8);
        const uint16x8_t inv = vsubq_u16(k255, c[3]);
        for (int k = 0; k < 4; ++k) {
            uint16x8_t t = vmlaq_u16(k128, vmovl_u8(d.val[k]), inv);
            t = vshrq_n_u16(vsraq_n_u16(t, t, 8), 8);
            d.val[k] = vqmovn_u16(vaddq_u16(c[k], t));
        }
        vst4_u8(reinterpret_cast<uint8_t*>(dst + i), d);
    }
    if (i < n) blendRowC(dst + i, src + i, n - i, alpha256);
}
#endif
}  // namespace

void blendRowAsm(uint32_t* dst, const uint32_t* src, size_t n, uint32_t alpha256) {
#if defined(GH_ASM_ROW)
    GH_ASM_ROW(dst, src, n, alpha256);
#elif defined(GH_SIMD_SSE2)
    if (sse2Here()) blendRowSse2(dst, src, n, alpha256);
    else blendRowC(dst, src, n, alpha256);
#elif defined(GH_SIMD_NEON)
    blendRowNeon(dst, src, n, alpha256);
#else
    blendRowC(dst, src, n, alpha256);
#endif
}

bool haveAsm() {
#if defined(GH_ASM_ROW) || defined(GH_SIMD_NEON)
    return true;
#elif defined(GH_SIMD_SSE2)
    return sse2Here();
#else
    return false;
#endif
}

const char* asmName() {
#if defined(GH_ASM_NAME)
    return haveAsm() ? GH_ASM_NAME : "";
#else
    return "";
#endif
}

bool selfTest() {
    if (!haveAsm()) return true;
    std::mt19937 rng(1234);
    std::vector<uint32_t> src(67), a(67), b(67);
    for (int round = 0; round < 64; ++round) {
        for (size_t i = 0; i < src.size(); ++i) {
            // Premultiplied: colour channels never above alpha.
            const uint32_t al = rng() & 255u;
            uint32_t p = al << 24;
            for (int k = 0; k < 3; ++k) p |= (al ? rng() % (al + 1) : 0u) << (8 * k);
            src[i] = p;
            a[i] = b[i] = rng();
        }
        const uint32_t alpha = round == 0 ? 256u : uint32_t(rng() % 257u);
        const size_t n = 1 + size_t(round) % 66;  // odd and even counts: the assembly's last pixel
        const size_t off = size_t(round) & 1;     // and pixels not on 8-byte boundaries
        blendRowC(a.data() + off, src.data(), n, alpha);
        blendRowAsm(b.data() + off, src.data(), n, alpha);
        if (std::memcmp(a.data(), b.data(), a.size() * 4) != 0) return false;
    }
    return true;
}

void findSpans(Sprite& s) {
    s.spans.assign(size_t(std::max(0, s.h)), 0u);
    s.left = s.w, s.top = s.h, s.right = 0, s.bottom = 0;
    for (int y = 0; y < s.h; ++y) {
        const uint32_t* row = &s.px[size_t(y) * size_t(s.w)];
        int x0 = 0, x1 = s.w;
        while (x0 < x1 && (row[x0] >> 24) == 0) ++x0;
        while (x1 > x0 && (row[x1 - 1] >> 24) == 0) --x1;
        s.spans[size_t(y)] = x0 < x1 ? uint32_t(x0) | uint32_t(x1) << 16 : 0u;
        if (x0 < x1) {
            s.left = std::min(s.left, x0), s.right = std::max(s.right, x1);
            s.top = std::min(s.top, y), s.bottom = y + 1;
        }
    }
    if (s.right <= s.left) s.left = s.top = s.right = s.bottom = 0;
}

void Layer::resize(int w, int h) {
    if (w == w_ && h == h_) return;
    w_ = std::max(0, w);
    h_ = std::max(0, h);
    px_.assign(size_t(w_) * size_t(h_), 0u);  // the caller makes a new, empty texture too
    top_ = prevTop_ = h_;
    bottom_ = prevBottom_ = 0;
    left_ = prevLeft_ = w_;
    right_ = prevRight_ = 0;
}

void Layer::begin() {
    // Clear what the last frame drew; those rows go to the graphics card again, empty.
    if (bottom_ > top_ && right_ > left_)
        for (int y = top_; y < bottom_; ++y) std::memset(&px_[size_t(y) * w_ + left_], 0, size_t(right_ - left_) * 4);
    prevTop_ = top_;
    prevBottom_ = bottom_;
    prevLeft_ = left_;
    prevRight_ = right_;
    top_ = h_;
    bottom_ = 0;
    left_ = w_;
    right_ = 0;
    blended_ = 0;
}

void Layer::blit(const Sprite& s, int x, int y, float alpha, bool useAsm) {
    if (s.w <= 0 || s.h <= 0 || !(alpha > 0.0f)) return;
    const uint32_t a256 = uint32_t(std::lround(std::min(alpha, 1.0f) * 256.0f));
    if (a256 == 0) return;
    const int x0 = std::max(0, x), x1 = std::min(w_, x + s.w);
    const int y0 = std::max(0, y), y1 = std::min(h_, y + s.h);
    if (x0 >= x1 || y0 >= y1) return;
    void (*row)(uint32_t*, const uint32_t*, size_t, uint32_t) = useAsm ? blendRowAsm : blendRowC;
    const bool spans = s.spans.size() == size_t(s.h);
    int drawnTop = y1, drawnBottom = y0;
    for (int yy = y0; yy < y1; ++yy) {
        int a = x0, b = x1;  // this row's columns, in the layer
        if (spans) {
            const uint32_t sp = s.spans[size_t(yy - y)];
            if (!sp) continue;  // fully transparent row
            a = std::max(a, x + int(sp & 0xFFFFu));
            b = std::min(b, x + int(sp >> 16));
            if (a >= b) continue;
        }
        row(&px_[size_t(yy) * w_ + a], &s.px[size_t(yy - y) * s.w + size_t(a - x)], size_t(b - a), a256);
        blended_ += uint64_t(b - a);
        drawnTop = std::min(drawnTop, yy);
        drawnBottom = yy + 1;
    }
    if (drawnTop >= drawnBottom) return;
    top_ = std::min(top_, drawnTop);
    bottom_ = std::max(bottom_, drawnBottom);
    left_ = std::min(left_, x0);
    right_ = std::max(right_, x1);
}

int Layer::uploadTop() const {
    const bool now = bottom_ > top_, before = prevBottom_ > prevTop_;
    if (now && before) return std::min(top_, prevTop_);
    return now ? top_ : (before ? prevTop_ : 0);
}

int Layer::uploadBottom() const {
    const bool now = bottom_ > top_, before = prevBottom_ > prevTop_;
    if (now && before) return std::max(bottom_, prevBottom_);
    return now ? bottom_ : (before ? prevBottom_ : 0);
}

int Layer::uploadLeft() const {
    const bool now = bottom_ > top_, before = prevBottom_ > prevTop_;
    if (now && before) return std::min(left_, prevLeft_);
    return now ? left_ : (before ? prevLeft_ : 0);
}

int Layer::uploadRight() const {
    const bool now = bottom_ > top_, before = prevBottom_ > prevTop_;
    if (now && before) return std::max(right_, prevRight_);
    return now ? right_ : (before ? prevRight_ : 0);
}

}  // namespace gh::raster
