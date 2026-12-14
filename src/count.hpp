// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

// Note counts of any size the engine plays (issue #36): unsigned integers,
// exact, with no top - every count, sum and score of the game, in the editor
// and in songs alike. Counts up to 2^256 - 1 live in the Count itself; larger
// ones take as many more 64-bit words as they need, as far as the memory
// goes (2^65,536 - 1 takes 8 KB). Sums never wrap around.
//
// A sum takes as long as its numbers are long: 2^65,536 - 1 still adds up in
// microseconds on a phone, and each word more costs about a nanosecond. Charts
// store their counts the same way (variable-length numbers, see appendVarint).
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
    static constexpr size_t kInline = 4;  // words kept in the Count itself: up to 2^256 - 1

    std::array<uint64_t, kInline> w{};  // the low 256 bits, little-endian 64-bit words
    std::vector<uint64_t> hi;           // the words above them, as many as the number needs (never a 0 on top)

    Count() = default;
    Count(uint64_t v) : w{v, 0, 0, 0} {}  // NOLINT: counts mix with plain integers
    static Count allOnes(size_t bits);  // 2^bits - 1

    size_t words() const { return kInline + hi.size(); }
    uint64_t word(size_t i) const { return i < kInline ? w[i] : i - kInline < hi.size() ? hi[i - kInline] : 0; }
    size_t bits() const;  // significant bits (0 for 0)
    bool isZero() const { return hi.empty() && (w[0] | w[1] | w[2] | w[3]) == 0; }
    bool fits64() const { return hi.empty() && (w[1] | w[2] | w[3]) == 0; }
    uint64_t sat64() const { return fits64() ? w[0] : UINT64_MAX; }
    long long satLL() const;  // for places that keep 64-bit numbers (scores saved, Lua integers)
    double toDouble() const;  // the nearest double; the largest double past 2^1024
    static Count fromDouble(double v);  // scripts setting a count (below 0: 0)
    // a / b to a double's precision, whatever their size (accuracy, shares).
    static double ratio(const Count& a, const Count& b);
    double log10() const;  // -inf for 0
    uint64_t hash() const;

    Count& operator+=(const Count& o);
    Count& operator-=(const Count& o);  // floors at 0
    Count& operator++() { return *this += Count(1); }
    friend Count operator+(Count a, const Count& b) { return a += b; }
    friend Count operator-(Count a, const Count& b) { return a -= b; }
    Count times(uint64_t m) const;
    Count& addTimes(const Count& k, uint64_t m);  // += k * m, with no copy of k * m
    Count& shiftLeft(size_t bits);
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
    // Decimal digits (and nothing else), any number of them. False when empty or not a number.
    static bool parse(std::string_view s, Count& out);
    // What a person types for a count: digits (commas, spaces, underscores and
    // apostrophes between them are let be), or a power with what is added or
    // taken away - "2^65536-1", "10^100", "3^1000+7" (a base up to
    // 4,294,967,295). False when it is no such number, below 0, or too large
    // for the memory.
    static bool parseExpr(std::string_view s, Count& out);

    // Unsigned LEB128 of any length: 7 bits a byte, low first.
    void appendVarint(std::string& out) const;
    enum class Read { Ok, Truncated };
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
    void mulAddSmall(uint64_t m, uint64_t a);  // *this = *this * m + a
#if defined(__SIZEOF_INT128__)
    uint64_t divTen19();  // /= 10^19, the remainder (str(): 19 digits a pass)
#endif
};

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

// Many counts added up (issue #123): the small ones in a machine word, and
// each big one (a count of a table, by where it is) once, times how many
// came - adding a count of thousands of words note by note costs that many
// words a note, 2^65,536 - 1 a millisecond on four lanes a whole frame. A few
// different big ones are kept apart; past that they are added as they come.
class CountTally {
public:
    void add(uint64_t n) {
        if (small_ > UINT64_MAX - n) {
            spill_ += Count(small_);
            small_ = 0;
        }
        small_ += n;
    }
    void addBig(const Count& c) {
        for (int i = 0; i < kept_; ++i)
            if (bigs_[size_t(i)].c == &c) {
                ++bigs_[size_t(i)].times;
                return;
            }
        if (kept_ < int(bigs_.size())) bigs_[size_t(kept_++)] = {&c, 1};
        else spill_ += c;
    }
    void addTo(Count& out) const {  // out += all of them
        if (small_) out += Count(small_);
        if (!spill_.isZero()) out += spill_;
        for (int i = 0; i < kept_; ++i) out.addTimes(*bigs_[size_t(i)].c, bigs_[size_t(i)].times);
    }
    Count total() const {
        Count t;
        addTo(t);
        return t;
    }

private:
    struct Big {
        const Count* c = nullptr;
        uint64_t times = 0;
    };
    uint64_t small_ = 0;
    Count spill_;
    std::array<Big, 8> bigs_{};
    int kept_ = 0;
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

// How counts are written for people (issue #104): every digit, or from a
// trillion on the first digits with the power of ten ("1.56e15") or with the
// -illion's name ("1.56 quadrillion", the short scale, as JS Engine shows counts
// that big; past the dictionary's names, Conway and Wechsler's, which name any
// power of a thousand); the digits grouped by three or not ("1,839,929",
// H-Slice's Three Digits Delimiter). The game sets it from its options; the
// counts on screen - the score line, the note counters, the showcase, combo
// numbers, the chart editor's totals - go through it.
struct CountFormat {
    enum Style : int { kFull, kScientific, kNames, kStyleCount };
    int style = kNames;
    bool grouped = true;        // Three digit delimiter
    bool groupedScore = true;   // the score too (its own switch)
    bool fromThousand = false;  // Scientific and Names simplify note counts from a thousand ("1.34 thousand", "7.45 billion")
    // Full writes every digit, however many: never a power of ten or a name.
};
CountFormat& countFormat();  // the game's

// A count written as countFormat() says, its digits grouped with sep or not.
std::string fmtCount(const Count& c, bool grouped, char sep = ',');
inline std::string fmtCount(const Count& c) { return fmtCount(c, countFormat().grouped); }
std::string fmtScore(const ScoreCount& s);   // the score: grouped only when groupedScore is on too
std::string fmtScore(long long v);           // a score kept in a plain integer (best scores, weeks)
std::string fmtCountLL(long long v);         // a count kept in a plain integer (below 0 for differences)
std::string fmtInt(long long v);             // other numbers (steps, sections, beats): grouped, never shortened
// The name of 10^(3n+3): "thousand" (n = 0), "million", "billion"...
// "decillion"... "millinillion" (n = 1000) - Conway and Wechsler's names, short scale.
std::string illionName(uint64_t n);
// The numbers of a text with their digits grouped by three (the delimiter on
// what scripts write on screen): runs of four digits or more that are not a
// fraction's ("3.14159"), part of a word ("1080p", "v2048") or hexadecimal
// ("0x1F40", "#FF0000"). The text itself when nothing changes.
std::string groupNumbersInText(const std::string& text, char sep = ',');

// What scripts call: JS Engine's PlayState.formatNumber (a count as the
// options write them), flixel's FlxStringUtil.formatMoney ("1,234.56";
// englishStyle false: "1.234,56") and formatTime ("1:07", "1:07.25"), and JS
// Engine's CoolUtil.formatCompactNumber ("1.34 thousand", "5.3 quadrillion").
std::string scriptFormatNumber(double v);
std::string flxFormatMoney(double amount, bool showDecimal = true, bool englishStyle = true);
std::string flxFormatTime(double seconds, bool showMs = false);
std::string compactNumber(double v);

}  // namespace gh
