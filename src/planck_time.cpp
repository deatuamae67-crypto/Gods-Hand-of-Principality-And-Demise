// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

#include "planck_time.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace gh {
namespace {

using W = std::array<uint64_t, 4>;
// Plain 64-bit words throughout: MSVC and 32-bit builds (Windows x86 and
// ARM, armeabi-v7a) have no __int128, and these are only for typing and
// writing times.

// a * b as a 128-bit (hi, lo) pair, in 32-bit halves.
uint64_t mul64(uint64_t a, uint64_t b, uint64_t& hi) {
    const uint64_t a0 = a & 0xFFFFFFFFu, a1 = a >> 32, b0 = b & 0xFFFFFFFFu, b1 = b >> 32;
    const uint64_t p00 = a0 * b0, p01 = a0 * b1, p10 = a1 * b0, p11 = a1 * b1;
    const uint64_t mid = (p00 >> 32) + (p01 & 0xFFFFFFFFu) + (p10 & 0xFFFFFFFFu);
    hi = p11 + (p01 >> 32) + (p10 >> 32) + (mid >> 32);
    return (mid << 32) | (p00 & 0xFFFFFFFFu);
}

bool topBit(const W& a) { return (a[3] >> 63) != 0; }
bool zero(const W& a) { return (a[0] | a[1] | a[2] | a[3]) == 0; }
W negate(W a) {
    for (uint64_t& x : a) x = ~x;
    for (uint64_t& x : a)
        if (++x != 0) break;
    return a;
}
W add(const W& a, const W& b) {
    W r{};
    uint64_t c = 0;
    for (size_t i = 0; i < 4; ++i) {
        const uint64_t s = a[i] + b[i];
        const uint64_t t = s + c;
        c = (s < a[i] || t < s) ? 1 : 0;
        r[i] = t;
    }
    return r;
}
W sub(const W& a, const W& b) {
    W r{};
    uint64_t borrow = 0;
    for (size_t i = 0; i < 4; ++i) {
        const uint64_t d = a[i] - b[i];
        const uint64_t e = d - borrow;
        borrow = (a[i] < b[i] || d < borrow) ? 1 : 0;
        r[i] = e;
    }
    return r;
}
int compare(const W& a, const W& b) {  // as unsigned numbers
    for (int i = 3; i >= 0; --i)
        if (a[size_t(i)] != b[size_t(i)]) return a[size_t(i)] < b[size_t(i)] ? -1 : 1;
    return 0;
}
// a = a * m + plus; false past 256 bits.
bool mulAdd(W& a, uint64_t m, uint64_t plus) {
    uint64_t c = plus;
    for (uint64_t& x : a) {
        uint64_t hi = 0;
        uint64_t lo = mul64(x, m, hi);
        lo += c;
        if (lo < c) ++hi;
        x = lo;
        c = hi;
    }
    return c == 0;
}
// a = a / d (d not zero); the remainder. A bit at a time: the remainder stays
// under d, so twice it plus a bit is under 2d, past 64 bits only by a carry.
uint64_t divSmall(W& a, uint64_t d) {
    W q{};
    uint64_t r = 0;
    for (int bit = 255; bit >= 0; --bit) {
        const bool carry = (r >> 63) != 0;
        r = (r << 1) | ((a[size_t(bit / 64)] >> (bit % 64)) & 1u);
        if (carry || r >= d) {
            r -= d;  // with the carry: (2^64 + r) - d, under d, as the words wrap
            q[size_t(bit / 64)] |= uint64_t(1) << (bit % 64);
        }
    }
    a = q;
    return r;
}
// a mod d, both under 2^255, d not zero.
W modulo(const W& a, const W& d) {
    W r{};
    for (int bit = 255; bit >= 0; --bit) {
        r[3] = (r[3] << 1) | (r[2] >> 63);
        r[2] = (r[2] << 1) | (r[1] >> 63);
        r[1] = (r[1] << 1) | (r[0] >> 63);
        r[0] = (r[0] << 1) | ((a[size_t(bit / 64)] >> (bit % 64)) & 1u);
        if (compare(r, d) >= 0) r = sub(r, d);
    }
    return r;
}
W magnitude(const W& a) { return topBit(a) ? negate(a) : a; }

}  // namespace

bool PreciseTime::parse(std::string_view s, PreciseTime& out) {
    size_t i = 0;
    auto space = [&](char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; };
    while (i < s.size() && space(s[i])) ++i;
    bool minus = false;
    if (i < s.size() && (s[i] == '+' || s[i] == '-')) minus = s[i++] == '-';
    std::string digits;  // without the leading zeros
    long long frac = 0;  // digits after the point
    bool dot = false, any = false;
    for (; i < s.size(); ++i) {
        const char c = s[i];
        if (c >= '0' && c <= '9') {
            any = true;
            if (!digits.empty() || c != '0') digits += c;
            if (dot) ++frac;
        } else if (c == '.' && !dot) {
            dot = true;
        } else {
            break;
        }
    }
    if (!any) return false;
    long long e = 0;
    if (i < s.size() && (s[i] == 'e' || s[i] == 'E')) {
        ++i;
        bool eminus = false, ed = false;
        if (i < s.size() && (s[i] == '+' || s[i] == '-')) eminus = s[i++] == '-';
        for (; i < s.size() && s[i] >= '0' && s[i] <= '9'; ++i) {
            ed = true;
            if (e < 1000000) e = e * 10 + (s[i] - '0');
        }
        if (!ed) return false;
        if (eminus) e = -e;
    }
    while (i < s.size() && space(s[i])) ++i;
    if (i != s.size()) return false;
    W m{};
    if (!digits.empty()) {
        // The units: digits x 10^(e - frac + 47).
        const long long shift = e - frac + kDecimals, n = (long long)digits.size();
        if (shift >= 0) {
            if (n + shift > 78) return false;
            for (char c : digits)
                if (!mulAdd(m, 10, uint64_t(c - '0'))) return false;
            for (long long k = 0; k < shift; ++k)
                if (!mulAdd(m, 10, 0)) return false;
        } else if (n + shift >= 0) {
            const long long keep = n + shift;  // the digits down to the unit; the next one rounds
            for (long long k = 0; k < keep; ++k)
                if (!mulAdd(m, 10, uint64_t(digits[size_t(k)] - '0'))) return false;
            if (keep < n && digits[size_t(keep)] >= '5' && !mulAdd(m, 1, 1)) return false;
        }
        if (topBit(m)) return false;
    }
    out.w_ = minus && !zero(m) ? negate(m) : m;
    return true;
}

PreciseTime PreciseTime::fromDouble(double ms) {
    PreciseTime t;
    if (!std::isfinite(ms)) return t;
    char b[48];
    for (int p = 1; p <= 17; ++p) {  // the shortest that reads back as the same double
        std::snprintf(b, sizeof b, "%.*g", p, ms);
        if (std::strtod(b, nullptr) == ms) break;
    }
    parse(b, t);
    return t;
}

PreciseTime PreciseTime::planck() {
    PreciseTime t;
    t.w_[0] = 5391247;  // 5.391247e-44 s = 5,391,247 x 10^-50 s
    return t;
}

PreciseTime PreciseTime::pow10ms(int p) {
    PreciseTime t;
    p = std::clamp(p, -kDecimals, 29);
    t.w_[0] = 1;
    for (int k = 0; k < p + kDecimals; ++k) mulAdd(t.w_, 10, 0);
    return t;
}

std::string PreciseTime::str() const {
    const bool minus = negative();
    W m = magnitude(w_);
    std::string rev;  // the digits, least significant first
    while (!zero(m)) {
        uint64_t r = divSmall(m, 10000000000000000000ull);  // 10^19 at a time
        for (int k = 0; k < 19; ++k) {
            rev += char('0' + r % 10);
            r /= 10;
        }
    }
    while (!rev.empty() && rev.back() == '0') rev.pop_back();
    if (rev.size() < size_t(kDecimals) + 1) rev.append(size_t(kDecimals) + 1 - rev.size(), '0');
    std::string frac(rev.begin(), rev.begin() + kDecimals), whole(rev.begin() + kDecimals, rev.end());
    std::reverse(frac.begin(), frac.end());
    std::reverse(whole.begin(), whole.end());
    while (!frac.empty() && frac.back() == '0') frac.pop_back();
    return (minus ? "-" : "") + whole + (frac.empty() ? std::string() : "." + frac);
}

double PreciseTime::toMs() const { return std::strtod(str().c_str(), nullptr); }

PreciseTime PreciseTime::operator+(const PreciseTime& o) const {
    PreciseTime t;
    t.w_ = add(w_, o.w_);
    return t;
}
PreciseTime PreciseTime::operator-(const PreciseTime& o) const {
    PreciseTime t;
    t.w_ = sub(w_, o.w_);
    return t;
}
PreciseTime PreciseTime::operator-() const {
    PreciseTime t;
    t.w_ = negate(w_);
    return t;
}

PreciseTime PreciseTime::times(int64_t k, bool* ok) const {
    const bool minus = negative() != (k < 0);
    W m = magnitude(w_);
    const uint64_t f = k < 0 ? uint64_t(-(k + 1)) + 1 : uint64_t(k);
    const bool good = mulAdd(m, f, 0) && !topBit(m);
    if (ok) *ok = good;
    PreciseTime t;
    t.w_ = minus && !zero(m) ? negate(m) : m;
    return t;
}

PreciseTime PreciseTime::roundTo(const PreciseTime& step) const {
    if (step.negative() || step.isZero()) return *this;
    const bool minus = negative();
    const W m = magnitude(w_);
    const W r = modulo(m, step.w_);
    W res = sub(m, r);
    if (compare(add(r, r), step.w_) >= 0) res = add(res, step.w_);  // half way or more: up
    PreciseTime t;
    t.w_ = minus && !zero(res) ? negate(res) : res;
    return t;
}

std::strong_ordering PreciseTime::operator<=>(const PreciseTime& o) const {
    const bool a = negative(), b = o.negative();
    if (a != b) return a ? std::strong_ordering::less : std::strong_ordering::greater;
    const int c = compare(w_, o.w_);  // one sign: two's complement keeps the order
    return c < 0 ? std::strong_ordering::less : c > 0 ? std::strong_ordering::greater : std::strong_ordering::equal;
}

}  // namespace gh
