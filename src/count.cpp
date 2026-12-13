// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

#include "count.hpp"

#include <algorithm>
#include <bit>
#include <cfloat>
#include <climits>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <new>
#include <stdexcept>
#include <string>

namespace gh {

namespace {

// a * b as a 128-bit (hi, lo) pair.
inline void mul64(uint64_t a, uint64_t b, uint64_t& hi, uint64_t& lo) {
#if defined(__SIZEOF_INT128__)
    const unsigned __int128 p = static_cast<unsigned __int128>(a) * b;
    lo = uint64_t(p);
    hi = uint64_t(p >> 64);
#else  // MSVC and 32-bit builds: in 32-bit halves
    const uint64_t a0 = a & 0xFFFFFFFFu, a1 = a >> 32, b0 = b & 0xFFFFFFFFu, b1 = b >> 32;
    const uint64_t p00 = a0 * b0, p01 = a0 * b1, p10 = a1 * b0, p11 = a1 * b1;
    const uint64_t mid = (p00 >> 32) + (p01 & 0xFFFFFFFFu) + (p10 & 0xFFFFFFFFu);
    lo = (mid << 32) | (p00 & 0xFFFFFFFFu);
    hi = p11 + (p01 >> 32) + (p10 >> 32) + (mid >> 32);
#endif
}

// a + b + carry, the carry out in carry.
inline uint64_t addc(uint64_t a, uint64_t b, uint64_t& carry) {
    const uint64_t s = a + b;
    const uint64_t c1 = s < a ? 1 : 0;
    const uint64_t r = s + carry;
    carry = c1 | (r < s ? 1 : 0);
    return r;
}

// a - b - borrow, the borrow out in borrow.
inline uint64_t subb(uint64_t a, uint64_t b, uint64_t& borrow) {
    const uint64_t d = a - b;
    const uint64_t b1 = a < b ? 1 : 0;
    const uint64_t r = d - borrow;
    borrow = b1 | (d < borrow ? 1 : 0);
    return r;
}

constexpr double kLog10Of2 = 0.30102999566398119521;

}  // namespace

Count Count::allOnes(size_t n) {
    Count c;
    if (n == 0) return c;
    const size_t words = (n + 63) / 64;
    c.grow(std::max(kInline, words));
    for (size_t i = 0; i < words; ++i) c.at(i) = UINT64_MAX;
    if (n % 64) c.at(words - 1) = (uint64_t(1) << (n % 64)) - 1;
    c.trim();
    return c;
}

size_t Count::bits() const {
    if (!hi.empty()) return (kInline + hi.size() - 1) * 64 + size_t(64 - std::countl_zero(hi.back()));
    for (size_t i = kInline; i-- > 0;)
        if (w[i]) return i * 64 + size_t(64 - std::countl_zero(w[i]));
    return 0;
}

long long Count::satLL() const { return fits64() && w[0] <= uint64_t(LLONG_MAX) ? (long long)w[0] : LLONG_MAX; }

uint64_t Count::bitsFrom(size_t pos) const {
    const size_t i = pos / 64, off = pos % 64;
    const uint64_t lo = word(i) >> off;
    return off ? lo | word(i + 1) << (64 - off) : lo;
}

double Count::toDouble() const {
    const size_t b = bits();
    if (b <= 64) return double(w[0]);
    if (b > 1024) return DBL_MAX;
    const size_t shift = b - 64;
    const double v = std::ldexp(double(bitsFrom(shift)), int(shift));
    return std::isinf(v) ? DBL_MAX : v;
}

Count Count::fromDouble(double v) {
    if (!(v >= 1.0)) return Count();
    if (std::isinf(v)) v = DBL_MAX;  // the largest a script's number says
    if (v < 18446744073709551616.0) return Count(uint64_t(v));
    int e = 0;
    const double m = std::frexp(v, &e);  // v = m * 2^e, m in [0.5, 1)
    Count c(uint64_t(std::ldexp(m, 53)));
    c.shiftLeft(size_t(e - 53));
    return c;
}

double Count::ratio(const Count& a, const Count& b) {
    if (b.isZero()) return a.isZero() ? 0.0 : HUGE_VAL;
    const size_t ab = a.bits(), bb = b.bits();
    const size_t sa = ab > 64 ? ab - 64 : 0, sb = bb > 64 ? bb - 64 : 0;
    const double ma = double(sa ? a.bitsFrom(sa) : a.w[0]), mb = double(sb ? b.bitsFrom(sb) : b.w[0]);
    return std::ldexp(ma / mb, int(sa) - int(sb));
}

double Count::log10() const {
    const size_t b = bits();
    if (b == 0) return -HUGE_VAL;
    if (b <= 64) return std::log10(double(w[0]));
    const size_t shift = b - 64;
    return std::log10(double(bitsFrom(shift))) + double(shift) * kLog10Of2;
}

uint64_t Count::hash() const {
    uint64_t h = 1469598103934665603ull;
    const auto mix = [&h](uint64_t v) {
        h ^= v;
        h *= 1099511628211ull;
        h ^= h >> 29;
    };
    for (uint64_t v : w) mix(v);
    for (uint64_t v : hi) mix(v);
    return h;
}

Count& Count::operator+=(const Count& o) {
    uint64_t carry = 0;
    for (size_t i = 0; i < kInline; ++i) w[i] = addc(w[i], o.w[i], carry);
    if (o.hi.empty() && hi.empty()) {
        if (carry) hi.push_back(1);
        return *this;
    }
    if (o.hi.size() > hi.size()) hi.resize(o.hi.size(), 0);
    size_t j = 0;
    for (; j < o.hi.size(); ++j) hi[j] = addc(hi[j], o.hi[j], carry);
    for (; carry && j < hi.size(); ++j) carry = ++hi[j] == 0 ? 1 : 0;
    if (carry) hi.push_back(1);
    return *this;
}

Count& Count::operator-=(const Count& o) {
    if (*this < o) return *this = Count();
    uint64_t borrow = 0;
    for (size_t i = 0; i < kInline; ++i) w[i] = subb(w[i], o.w[i], borrow);
    size_t j = 0;
    for (; j < o.hi.size(); ++j) hi[j] = subb(hi[j], o.hi[j], borrow);
    for (; borrow && j < hi.size(); ++j) borrow = hi[j]-- == 0 ? 1 : 0;
    trim();
    return *this;
}

Count& Count::addTimes(const Count& k, uint64_t m) {
    if (m == 0 || k.isZero()) return *this;
    if (m == 1) return *this += k;
    const size_t kn = k.words();
    grow(kn);
    uint64_t carry = 0;
    for (size_t i = 0; i < kn; ++i) {
        uint64_t ph = 0, pl = 0;
        mul64(i < kInline ? k.w[i] : k.hi[i - kInline], m, ph, pl);
        uint64_t& x = at(i);
        const uint64_t s = pl + carry;
        ph += s < pl ? 1 : 0;
        const uint64_t t = s + x;
        ph += t < s ? 1 : 0;
        x = t;
        carry = ph;
    }
    for (size_t i = kn; carry; ++i) {
        if (i >= words()) {
            hi.push_back(carry);
            break;
        }
        uint64_t& x = at(i);
        x += carry;
        carry = x < carry ? 1 : 0;
    }
    trim();
    return *this;
}

Count Count::times(uint64_t m) const {
    if (m == 1) return *this;
    Count r;
    r.addTimes(*this, m);
    return r;
}

Count& Count::shiftLeft(size_t n) {
    if (n == 0 || isZero()) return *this;
    const size_t b = bits();
    const size_t ws = n / 64, bs = n % 64;
    grow(std::max(kInline, (b + n + 63) / 64));
    for (size_t i = words(); i-- > 0;) {
        const uint64_t lo = i >= ws ? word(i - ws) : 0;
        const uint64_t below = bs && i >= ws + 1 ? word(i - ws - 1) : 0;
        at(i) = bs ? (lo << bs) | (below >> (64 - bs)) : lo;
    }
    trim();
    return *this;
}

uint32_t Count::divSmall(uint32_t d) {
    uint64_t rem = 0;
    for (size_t i = words(); i-- > 0;) {
        uint64_t& x = at(i);
        const uint64_t hiPart = (rem << 32) | (x >> 32);
        const uint64_t qh = hiPart / d;
        rem = hiPart % d;
        const uint64_t loPart = (rem << 32) | (x & 0xFFFFFFFFu);
        const uint64_t ql = loPart / d;
        rem = loPart % d;
        x = (qh << 32) | ql;
    }
    trim();
    return uint32_t(rem);
}

void Count::mulAddSmall(uint64_t m, uint64_t a) {
    uint64_t carry = a;
    const size_t n = words();
    for (size_t i = 0; i < n; ++i) {
        uint64_t ph = 0, pl = 0;
        mul64(at(i), m, ph, pl);
        pl += carry;
        ph += pl < carry ? 1 : 0;
        at(i) = pl;
        carry = ph;
    }
    if (carry) hi.push_back(carry);
    trim();
}

bool operator<(const Count& a, const Count& b) {
    if (a.hi.size() != b.hi.size()) return a.hi.size() < b.hi.size();
    for (size_t j = a.hi.size(); j-- > 0;)
        if (a.hi[j] != b.hi[j]) return a.hi[j] < b.hi[j];
    for (size_t i = Count::kInline; i-- > 0;)
        if (a.w[i] != b.w[i]) return a.w[i] < b.w[i];
    return false;
}

#if defined(__SIZEOF_INT128__)
uint64_t Count::divTen19() {
    constexpr uint64_t d = 10000000000000000000ull;  // 10^19: its top bit is set, as the method wants
    // Each word divided by multiplying with 10^19's reciprocal (Moeller and
    // Granlund, "Improved division by invariant integers", 2011), not by a
    // hardware division: a number of millions of digits turns to text some
    // ten times faster.
    using u128 = unsigned __int128;
    static const uint64_t v = uint64_t(~u128(0) / d);  // floor((2^128 - 1) / d) - 2^64
    uint64_t rem = 0;
    for (size_t i = words(); i-- > 0;) {
        uint64_t& x = at(i);
        const u128 q = u128(v) * rem + ((u128(rem) << 64) | x);
        uint64_t q1 = uint64_t(q >> 64) + 1;
        uint64_t r = x - q1 * d;
        if (r > uint64_t(q)) {
            --q1;
            r += d;
        }
        if (r >= d) {
            ++q1;
            r -= d;
        }
        x = q1;
        rem = r;
    }
    trim();
    return rem;
}
#endif

std::string Count::str() const {
    if (fits64()) return std::to_string(w[0]);
    Count x = *this;
    std::string out;
    out.reserve(size_t(double(bits()) * kLog10Of2) + 24);
#if defined(__SIZEOF_INT128__)
    while (!x.isZero()) {
        uint64_t chunk = x.divTen19();  // nineteen digits at a time
        for (int k = 0; k < 19; ++k) {
            out += char('0' + chunk % 10);
            chunk /= 10;
            if (x.isZero() && chunk == 0) break;
        }
    }
#else
    while (!x.isZero()) {
        uint32_t chunk = x.divSmall(1000000000u);  // nine digits at a time
        for (int k = 0; k < 9; ++k) {
            out += char('0' + chunk % 10);
            chunk /= 10;
            if (x.isZero() && chunk == 0) break;
        }
    }
#endif
    while (out.size() > 1 && out.back() == '0') out.pop_back();
    std::reverse(out.begin(), out.end());
    return out;
}

std::string Count::grouped(char sep) const {
    const std::string s = str();
    std::string out;
    out.reserve(s.size() + s.size() / 3);
    for (size_t i = 0; i < s.size(); ++i) {
        if (i > 0 && (s.size() - i) % 3 == 0) out += sep;
        out += s[i];
    }
    return out;
}

std::string Count::shown(size_t maxDigits, char sep) const {
    // A number of b bits has at most floor(b log10 2) + 1 digits.
    if (double(bits()) * kLog10Of2 < double(maxDigits)) return sep ? grouped(sep) : str();
    const double l = log10();
    double e = std::floor(l);
    char buf[64];
    std::snprintf(buf, sizeof buf, "%.5f", std::pow(10.0, l - e));
    if (buf[0] == '1' && buf[1] == '0') {  // 9.999996 rounds up to the next power of ten
        e += 1;
        std::snprintf(buf, sizeof buf, "%.5f", 1.0);
    }
    return std::string(buf) + "e" + std::to_string((long long)e);
}

bool Count::parse(std::string_view s, Count& out) {
    if (s.empty()) return false;
    for (char c : s)
        if (c < '0' || c > '9') return false;
    Count x;
    // Eighteen digits at a time (10^18 < 2^63).
    size_t i = 0;
    const size_t first = s.size() % 18 ? s.size() % 18 : 18;
    for (size_t len = first; i < s.size(); i += len, len = 18) {
        uint64_t v = 0, p = 1;
        for (size_t k = 0; k < len; ++k) {
            v = v * 10 + uint64_t(s[i + k] - '0');
            p *= 10;
        }
        x.mulAddSmall(p, v);
    }
    out = std::move(x);
    return true;
}

bool Count::parseExpr(std::string_view s, Count& out) {
    std::string t;
    t.reserve(s.size());
    for (char c : s)
        if (c != ',' && c != '_' && c != ' ' && c != '\'') t += c;
    const size_t caret = t.find('^');
    if (caret == std::string::npos) return parse(t, out);
    // base ^ exponent, then + or - a number.
    const size_t sign = t.find_first_of("+-", caret + 1);
    const size_t expEnd = sign == std::string::npos ? t.size() : sign;
    Count base, exp, add;
    if (!parse(std::string_view(t).substr(0, caret), base) || !parse(std::string_view(t).substr(caret + 1, expEnd - caret - 1), exp) ||
        !base.fits64() || base.w[0] > 0xFFFFFFFFu || !exp.fits64())
        return false;
    if (sign != std::string::npos && !parse(std::string_view(t).substr(sign + 1), add)) return false;
    const uint64_t b = base.w[0], e = exp.w[0];
    try {
        Count x(1);
        if (b == 0) {
            x = Count(e == 0 ? 1 : 0);
        } else if (b > 1 && (b & (b - 1)) == 0) {  // a power of two: a shift, of any size the memory holds
            const uint64_t step = uint64_t(std::countr_zero(b));
            if (e > uint64_t(SIZE_MAX / 2) / step) return false;  // past any memory
            x.shiftLeft(size_t(e * step));
        } else if (b > 1) {
            // Other bases multiply their way up, which takes the square of the
            // number's length: up to 2^21 bits (some 631,000 digits, under a
            // second), so that a typed number never stops the game.
            if (std::log2(double(b)) * double(e) > double(uint64_t(1) << 21)) return false;
            // As many bases at once as a 64-bit number holds, then the rest.
            uint64_t chunk = 1, k = 0;
            while (chunk <= UINT64_MAX / b) {
                chunk *= b;
                ++k;
            }
            for (uint64_t i = e / k; i > 0; --i) x.mulAddSmall(chunk, 0);
            uint64_t r = 1;
            for (uint64_t i = e % k; i > 0; --i) r *= b;
            x.mulAddSmall(r, 0);
        }
        if (sign != std::string::npos) {
            if (t[sign] == '+') {
                x += add;
            } else {
                if (x < add) return false;  // below 0
                x -= add;
            }
        }
        out = std::move(x);
    } catch (const std::bad_alloc&) {
        return false;  // more than the memory holds
    } catch (const std::length_error&) {
        return false;
    }
    return true;
}

void Count::appendVarint(std::string& out) const {
    const size_t b = bits();
    if (b == 0) {
        out += '\0';
        return;
    }
    out.reserve(out.size() + (b + 6) / 7);
    for (size_t pos = 0; pos < b; pos += 7) {
        const uint64_t g = bitsFrom(pos) & 0x7F;
        out += char(pos + 7 < b ? g | 0x80 : g);
    }
}

Count::Read Count::readVarint(const unsigned char*& p, const unsigned char* end, Count& out) {
    Count x;
    for (size_t shift = 0;; shift += 7) {
        if (p >= end) return Read::Truncated;
        const unsigned char b = *p++;
        const uint64_t bits = b & 0x7F;
        if (bits) {
            const size_t word = shift / 64, off = shift % 64;
            const uint64_t up = off > 57 ? bits >> (64 - off) : 0;
            x.grow(word + (up ? 2 : 1));
            x.at(word) |= bits << off;
            if (up) x.at(word + 1) |= up;
        }
        if (!(b & 0x80)) break;
    }
    x.trim();
    out = std::move(x);
    return Read::Ok;
}

uint32_t CountTable::intern(const Count& c) {
    const uint64_t h = c.hash();
    for (auto [a, b] = index_.equal_range(h); a != b; ++a)
        if (values_[a->second] == c) return a->second;
    const uint32_t i = uint32_t(values_.size());
    values_.push_back(c);
    index_.emplace(h, i);
    return i;
}

long long ScoreCount::satLL() const {
    const long long m = magnitude().satLL();
    return negative() ? -m : m;
}

void ScoreCount::set(double v) {
    gained = v > 0 ? Count::fromDouble(v) : Count();
    lost = v < 0 ? Count::fromDouble(-v) : Count();
}

// --- Counts written for people (issue #104) ---

CountFormat& countFormat() {
    static CountFormat f;
    return f;
}

namespace {

std::string groupDigits(const std::string& d, char sep) {
    if (!sep || d.size() <= 3) return d;
    std::string out;
    out.reserve(d.size() + d.size() / 3);
    for (size_t i = 0; i < d.size(); ++i) {
        if (i > 0 && (d.size() - i) % 3 == 0) out += sep;
        out += d[i];
    }
    return out;
}

// The first `want` digits of c, cut (never rounded up: a count is never shown
// above what it is), and the power of ten of the first one (c = d.ddd x 10^exp).
// From the digits themselves while c is small enough to write out quickly;
// past that from the logarithm, right to far more digits than are shown.
constexpr size_t kExactBits = 8192;  // about 2,466 digits
void leadDigits(const Count& c, int want, long long& exp, std::string& first) {
    if (c.bits() <= kExactBits) {
        first = c.str();
        exp = (long long)first.size() - 1;
        first.resize(size_t(want), '0');
        return;
    }
    double l = c.log10();
    l += std::max(1e-12, std::fabs(l) * 8e-16);  // an exact power of ten must not read 9.99...
    const double e = std::floor(l);
    double m = std::pow(10.0, l - e);  // [1, 10)
    if (m >= 10.0) m = 9.99999999;
    exp = (long long)e;
    first.clear();
    for (int i = 0; i < want; ++i) {
        const int d = std::clamp(int(m), 0, 9);
        first += char('0' + d);
        m = (m - d) * 10.0;
    }
}

// "d.dd": `whole` digits, a point and up to `decimals` more, without the zeros at the end.
std::string pointed(const std::string& first, int whole, int decimals) {
    std::string out = first.substr(0, size_t(whole));
    std::string dec = first.substr(size_t(whole), size_t(decimals));
    while (!dec.empty() && dec.back() == '0') dec.pop_back();
    if (!dec.empty()) out += '.' + dec;
    return out;
}

struct LatinPart {
    const char* name;
    const char* marks;  // the letters a unit before it takes: tre -> tres (s, x), se -> ses / sex, septe, nove -> -m / -n
};
constexpr const char* kUnits[10] = {"", "un", "duo", "tre", "quattuor", "quinqua", "se", "septe", "octo", "nove"};
constexpr LatinPart kTens[10] = {{"", ""},          {"deci", "n"},        {"viginti", "ms"},    {"triginta", "ns"},
                                 {"quadraginta", "ns"}, {"quinquaginta", "ns"}, {"sexaginta", "n"}, {"septuaginta", "n"},
                                 {"octoginta", "mx"},  {"nonaginta", ""}};
constexpr LatinPart kHundreds[10] = {{"", ""},          {"centi", "nx"},      {"ducenti", "n"},    {"trecenti", "ns"},
                                     {"quadringenti", "ns"}, {"quingenti", "ns"}, {"sescenti", "n"}, {"septingenti", "n"},
                                     {"octingenti", "mx"},  {"nongenti", ""}};
constexpr const char* kSmallRoots[10] = {"n", "m", "b", "tr", "quadr", "quint", "sext", "sept", "oct", "non"};

// 10 to 999 in Conway and Wechsler's Latin: units, tens, hundreds, the unit
// taking the letter its neighbour asks for; the last vowel dropped.
std::string latinRoot(unsigned v) {
    const unsigned u = v % 10, t = v / 10 % 10, h = v / 100;
    std::string out = kUnits[u];
    if (u && (t || h)) {
        const char* marks = t ? kTens[t].marks : kHundreds[h].marks;
        const auto has = [&](char m) { return std::strchr(marks, m) != nullptr; };
        if (u == 3 && (has('s') || has('x'))) out += 's';
        else if (u == 6 && has('x')) out += 'x';
        else if (u == 6 && has('s')) out += 's';
        else if ((u == 7 || u == 9) && has('m')) out += 'm';
        else if ((u == 7 || u == 9) && has('n')) out += 'n';
    }
    out += kTens[t].name;
    out += kHundreds[h].name;
    if (!out.empty() && (out.back() == 'a' || out.back() == 'i')) out.pop_back();
    return out;
}

std::string groupRoot(unsigned g) { return g < 10 ? kSmallRoots[g] : latinRoot(g); }

// Every digit of a count. Turning a count of thousands of words into digits
// takes milliseconds (2^65,536 - 1: 3.3 ms), and the HUD writes the same
// counts again every frame (the score, the note counters, each combo popup's
// combo): the last ones written are kept, the least used giving way.
std::string everyDigit(const Count& c, char sep) {
    if (c.words() <= 8) return sep ? c.grouped(sep) : c.str();  // up to 154 digits: microseconds
    struct Kept {
        Count c;
        char sep;
        std::string text;
        uint64_t used;
    };
    static thread_local std::vector<Kept> kept;
    static thread_local uint64_t clock = 0;
    ++clock;
    for (Kept& k : kept)
        if (k.sep == sep && k.c == c) {
            k.used = clock;
            return k.text;
        }
    std::string text = sep ? c.grouped(sep) : c.str();
    if (kept.size() < 32) kept.push_back({c, sep, text, clock});
    else *std::min_element(kept.begin(), kept.end(), [](const Kept& a, const Kept& b) { return a.used < b.used; }) = {c, sep, text, clock};
    return text;
}

// A count's text: every digit while below `from` (or Full, however many
// digits: #104), the style's short form past it.
std::string formatCount(const Count& c, char sep, uint64_t from) {
    const CountFormat& f = countFormat();
    if (c.isZero()) return "0";
    const bool shorten = f.style != CountFormat::kFull;
    if (c.fits64() && (!shorten || c.w[0] < from)) return groupDigits(std::to_string(c.w[0]), sep);
    if (!shorten) return everyDigit(c, sep);
    long long exp = 0;
    std::string first;
    if (f.style == CountFormat::kScientific) {
        leadDigits(c, 3, exp, first);
        return pointed(first, 1, 2) + "e" + std::to_string(exp);
    }
    leadDigits(c, 5, exp, first);
    const long long group = exp / 3;  // c >= 10^(3 group), group >= 1
    return pointed(first, int(exp - 3 * group) + 1, 2) + " " + illionName(uint64_t(group - 1));
}

constexpr uint64_t kTrillion = 1000000000000ull;

}  // namespace

std::string illionName(uint64_t n) {
    static constexpr const char* kNames[10] = {"thousand",    "million",    "billion",   "trillion", "quadrillion",
                                               "quintillion", "sextillion", "septillion", "octillion", "nonillion"};
    if (n < 10) return kNames[n];
    if (n < 1000) return latinRoot(unsigned(n)) + "illion";
    std::vector<unsigned> groups;  // base 1000, the highest first
    for (uint64_t v = n; v; v /= 1000) groups.insert(groups.begin(), unsigned(v % 1000));
    std::string out;
    for (size_t i = 0; i < groups.size(); ++i) out += groupRoot(groups[i]) + (i + 1 < groups.size() ? "illi" : "illion");
    return out;
}

std::string fmtCount(const Count& c, bool grouped, char sep) {
    return formatCount(c, grouped ? sep : 0, countFormat().fromThousand ? 1000 : kTrillion);
}

std::string fmtScore(const ScoreCount& s) {
    const CountFormat& f = countFormat();
    return (s.negative() ? "-" : "") + formatCount(s.magnitude(), f.grouped && f.groupedScore ? ',' : 0, kTrillion);
}

std::string fmtScore(long long v) {
    const CountFormat& f = countFormat();
    const unsigned long long u = v < 0 ? 0ull - (unsigned long long)v : (unsigned long long)v;
    return (v < 0 ? "-" : "") + formatCount(Count(uint64_t(u)), f.grouped && f.groupedScore ? ',' : 0, kTrillion);
}

std::string fmtCountLL(long long v) {
    const unsigned long long u = v < 0 ? 0ull - (unsigned long long)v : (unsigned long long)v;
    return (v < 0 ? "-" : "") + fmtCount(Count(uint64_t(u)));
}

std::string fmtInt(long long v) {
    const unsigned long long u = v < 0 ? 0ull - (unsigned long long)v : (unsigned long long)v;
    return (v < 0 ? "-" : "") + groupDigits(std::to_string(u), countFormat().grouped ? ',' : 0);
}

std::string groupNumbersInText(const std::string& text, char sep) {
    const auto digit = [](char c) { return c >= '0' && c <= '9'; };
    const auto letter = [](char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_'; };
    // Most texts have no run of four digits: they come back as they are.
    size_t run = 0;
    bool any = false;
    for (char c : text) {
        run = digit(c) ? run + 1 : 0;
        if (run >= 4) {
            any = true;
            break;
        }
    }
    if (!any) return text;
    std::string out;
    out.reserve(text.size() + text.size() / 3);
    bool changed = false;
    for (size_t i = 0; i < text.size();) {
        if (!digit(text[i])) {
            out += text[i++];
            continue;
        }
        size_t j = i;
        while (j < text.size() && digit(text[j])) ++j;
        const size_t len = j - i;
        bool group = len >= 4;
        if (group && i > 0) {
            const char p = text[i - 1];
            if (p == '.' || p == '#') group = false;                                  // a fraction, a colour
            else if (p == ',' && i >= 2 && digit(text[i - 2])) group = false;         // already grouped
            else if (letter(p)) {                                                     // part of a word, unless "x1000"
                const bool lonelyX = (p == 'x' || p == 'X') && (i < 2 || !letter(text[i - 2])) && !(i >= 2 && digit(text[i - 2]));
                if (!lonelyX) group = false;
            }
        }
        if (group && j < text.size() && letter(text[j])) {  // "1080p", "2048px"; "1000x" stays a count
            const bool lonelyX = (text[j] == 'x' || text[j] == 'X') && (j + 1 >= text.size() || !letter(text[j + 1]));
            if (!lonelyX) group = false;
        }
        if (group) {
            out += groupDigits(text.substr(i, len), sep);
            changed = true;
        } else {
            out.append(text, i, len);
        }
        i = j;
    }
    return changed ? out : text;
}

std::string scriptFormatNumber(double v) {
    if (!std::isfinite(v)) return v != v ? "NaN" : v > 0 ? "Infinity" : "-Infinity";
    const double a = std::floor(std::fabs(v));
    return (v <= -1 ? "-" : "") + fmtCount(Count::fromDouble(a));
}

std::string flxFormatMoney(double amount, bool showDecimal, bool englishStyle) {
    if (!std::isfinite(amount)) return amount != amount ? "NaN" : amount > 0 ? "Infinity" : "-Infinity";
    const bool negative = amount < 0;
    amount = std::fabs(amount);
    std::string out = groupDigits(Count::fromDouble(std::floor(amount)).str(), englishStyle ? ',' : '.');
    if (showDecimal) {
        const int cents = int(std::floor(amount * 100) - std::floor(amount) * 100);
        out += englishStyle ? '.' : ',';
        out += char('0' + std::clamp(cents, 0, 99) / 10);
        out += char('0' + std::clamp(cents, 0, 99) % 10);
    }
    return (negative ? "-" : "") + out;
}

std::string flxFormatTime(double seconds, bool showMs) {
    if (!std::isfinite(seconds) || seconds < 0) seconds = 0;
    const long long whole = (long long)seconds;
    std::string out = std::to_string(whole / 60) + ":";
    const int sec = int(whole % 60);
    out += char('0' + sec / 10);
    out += char('0' + sec % 10);
    if (showMs) {  // flixel's two digits of hundredths
        const int cs = int((seconds - double(whole)) * 100.0);
        out += '.';
        out += char('0' + std::clamp(cs, 0, 99) / 10);
        out += char('0' + std::clamp(cs, 0, 99) % 10);
    }
    return out;
}

std::string compactNumber(double v) {
    if (!std::isfinite(v)) return v != v ? "NaN" : v > 0 ? "Infinity" : "-Infinity";
    const bool negative = v < 0;
    const double a = std::fabs(v);
    if (a < 1000) {  // the number itself, cut to two decimals
        char b[64];
        std::snprintf(b, sizeof b, "%.2f", std::floor(a * 100) / 100);
        std::string t = b;
        while (t.back() == '0') t.pop_back();
        if (t.back() == '.') t.pop_back();
        return (negative && t != "0" ? "-" : "") + t;
    }
    long long exp = 0;
    std::string first;
    leadDigits(Count::fromDouble(std::floor(a)), 5, exp, first);
    const long long group = exp / 3;
    return (negative ? "-" : "") + pointed(first, int(exp - 3 * group) + 1, 2) + " " + illionName(uint64_t(group - 1));
}

}  // namespace gh
