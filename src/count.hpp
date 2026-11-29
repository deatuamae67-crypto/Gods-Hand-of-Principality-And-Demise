// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

// Note counts of any size the engine plays (issue #36): unsigned integers,
// exact, up to 2^65,536 - 1 (about 2.0035e19728) - every count, sum and score
// of the game. Counts up to 2^256 - 1 live in the Count itself; larger ones
// take as many more 64-bit words as they need. Sums never wrap around: past
// the top they stay at the top.
//
// The top is as high as the game can go and still keep time: a hit adds its
// notes to the score, the combo and the ratings at once, and a chart can hit
// thousands of notes a second, so the largest count has to add up in a few
// microseconds on a phone. Charts store their counts with no limit at all
// (variable-length numbers, see appendVarint); one that counts more than the
// top says so instead of being played wrong.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace gh {

struct Count {
    static constexpr size_t kInline = 4;       // words kept in the Count itself: up to 2^256 - 1
    static constexpr size_t kMaxBits = 65536;  // the largest count is 2^kMaxBits - 1
    static constexpr size_t kMaxWords = kMaxBits / 64;

    std::array<uint64_t, kInline> w{};  // the low 256 bits, little-endian 64-bit words
    std::vector<uint64_t> hi;           // the words above them, as many as the number needs (never a 0 on top)

    Count() = default;
    Count(uint64_t v) : w{v, 0, 0, 0} {}  // NOLINT: counts mix with plain integers
    static const Count& max();

    size_t words() const { return kInline + hi.size(); }
    uint64_t word(size_t i) const { return i < kInline ? w[i] : i - kInline < hi.size() ? hi[i - kInline] : 0; }
    size_t bits() const;  // significant bits (0 for 0)
    bool isZero() const { return hi.empty() && (w[0] | w[1] | w[2] | w[3]) == 0; }
    bool fits64() const { return hi.empty() && (w[1] | w[2] | w[3]) == 0; }
    bool isMax() const;
    uint64_t sat64() const { return fits64() ? w[0] : UINT64_MAX; }
    long long satLL() const;  // for places that keep 64-bit numbers (scores saved, Lua integers)
    double toDouble() const;  // the nearest double; the largest double past 2^1024
    static Count fromDouble(double v);  // scripts setting a count (below 0: 0)
    // a / b to a double's precision, whatever their size (accuracy, shares).
    static double ratio(const Count& a, const Count& b);
    double log10() const;  // -inf for 0
    uint64_t hash() const;

    Count& operator+=(const Count& o);  // saturating
    Count& operator-=(const Count& o);  // floors at 0
    Count& operator++() { return *this += Count(1); }
    friend Count operator+(Count a, const Count& b) { return a += b; }
    friend Count operator-(Count a, const Count& b) { return a -= b; }
    Count times(uint64_t m) const;                 // saturating
    Count& addTimes(const Count& k, uint64_t m);   // += k * m (saturating), with no copy of k * m
    Count& shiftLeft(size_t bits);                 // saturating
    uint32_t divSmall(uint32_t d);                 // /= d (d > 0); the remainder

    friend bool operator==(const Count& a, const Count& b) { return a.w == b.w && a.hi == b.hi; }
    friend bool operator!=(const Count& a, const Count& b) { return !(a == b); }
    friend bool operator<(const Count& a, const Count& b);
    friend bool operator>(const Count& a, const Count& b) { return b < a; }
    friend bool operator<=(const Count& a, const Count& b) { return !(b < a); }
    friend bool operator>=(const Count& a, const Count& b) { return !(a < b); }

    std::string str() const;                    // "1234567", every digit
    std::string grouped(char sep = ',') const;  // "1,234,567", every digit
    // For the screen: every digit, grouped by sep (0: not grouped), while there
    // are at most maxDigits; past that, the first six and the power of ten
    // ("2.00353e19728").
    std::string shown(size_t maxDigits = 80, char sep = ',') const;
    // Decimal digits (and nothing else). False when empty, not a number or above max().
    static bool parse(std::string_view s, Count& out);

    // Unsigned LEB128 of any length: 7 bits a byte, low first. read() takes
    // numbers of any size and says when one is above max().
    void appendVarint(std::string& out) const;
    enum class Read { Ok, Truncated, TooLarge };
    static Read readVarint(const unsigned char*& p, const unsigned char* end, Count& out);

private:
    uint64_t& at(size_t i) { return i < kInline ? w[i] : hi[i - kInline]; }
    void grow(size_t n) {  // at least n words (new ones 0)
        if (n > words()) hi.resize(n - kInline, 0);
    }
    void trim() {
        while (!hi.empty() && hi.back() == 0) hi.pop_back();
    }
    uint64_t bitsFrom(size_t pos) const;  // the 64 bits from bit pos up
    bool mulAddSmall(uint64_t m, uint64_t a);  // *this = *this * m + a; false when it would pass max()
};

// What a chart reader says of a count above Count::max().
inline constexpr const char* kCountTooLarge = "a note counts for more than 2^65,536 - 1 notes, more than this game counts";

// Counts kept once each and found by value: the notes of a chart that count
// the same huge number share one copy of it (a max-notes chart's 356,004
// cells count two different numbers of 8 KB each).
class CountTable {
public:
    uint32_t intern(const Count& c);  // c's index, added when new
    const Count& operator[](size_t i) const { return values_[i]; }
    size_t size() const { return values_.size(); }
    bool empty() const { return values_.empty(); }
    const std::vector<Count>& values() const { return values_; }
    void clear() {
        values_.clear();
        index_.clear();
    }

private:
    std::vector<Count> values_;
    std::unordered_multimap<uint64_t, uint32_t> index_;  // hash -> index
};

// A score: it goes up with hits and down with misses (Psych takes 10 a miss),
// so it can be below zero. Exact at any size, as counts are.
struct ScoreCount {
    Count gained, lost;
    void add(const Count& c) { gained += c; }
    void sub(const Count& c) { lost += c; }
    void addTimes(const Count& c, uint64_t m) { gained.addTimes(c, m); }
    void subTimes(const Count& c, uint64_t m) { lost.addTimes(c, m); }
    bool negative() const { return lost > gained; }
    Count magnitude() const { return negative() ? lost - gained : gained - lost; }
    double toDouble() const {
        const double m = magnitude().toDouble();
        return negative() ? -m : m;
    }
    long long satLL() const;
    void set(double v);  // scripts setting songScore
    std::string str() const { return (negative() ? "-" : "") + magnitude().str(); }
    friend bool operator==(const ScoreCount& a, const ScoreCount& b) {
        return a.negative() == b.negative() && a.magnitude() == b.magnitude();
    }
    std::string grouped(char sep = ',') const { return (negative() ? "-" : "") + magnitude().grouped(sep); }
    std::string shown(size_t maxDigits = 80, char sep = ',') const { return (negative() ? "-" : "") + magnitude().shown(maxDigits, sep); }
};

}  // namespace gh
