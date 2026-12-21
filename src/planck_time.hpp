// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

// Times to a Planck time (issue #114: "Allow a precision of planck time"):
// a time in milliseconds held exactly to 10^-47 ms (10^-50 s), finer than a
// Planck time (5.391247 x 10^-44 s: 5,391,247 of these units), as a signed
// 256-bit count of those units - about 5.8 x 10^26 seconds either way. The
// chart editor keeps a note's time this way when it is finer than a double
// holds; the game plays the nearest double.
#pragma once

#include <array>
#include <compare>
#include <cstdint>
#include <string>
#include <string_view>

namespace gh {

class PreciseTime {
public:
    static constexpr int kDecimals = 47;  // of a millisecond

    PreciseTime() = default;
    // Milliseconds as written: "1000", "-12.5", "1.0000000000000000000000000000000000000000539e3",
    // "5.391247e-41". Digits past the 47th decimal are rounded (half away
    // from zero). False: not a number, or past the range.
    static bool parse(std::string_view text, PreciseTime& out);
    // A double as JSON writers write it (its shortest decimal), exactly.
    static PreciseTime fromDouble(double ms);
    // A Planck time: 5.391247e-44 s (CODATA 2018), 5,391,247 units.
    static PreciseTime planck();
    // A power of ten of a millisecond: 10^p ms (p from -47 to 29).
    static PreciseTime pow10ms(int p);

    // Exact, without an exponent or trailing zeros: "1000", "0.5", "-0.25".
    std::string str() const;
    // The nearest double.
    double toMs() const;

    bool isZero() const { return w_[0] == 0 && w_[1] == 0 && w_[2] == 0 && w_[3] == 0; }
    bool negative() const { return (w_[3] >> 63) != 0; }
    PreciseTime operator+(const PreciseTime& o) const;
    PreciseTime operator-(const PreciseTime& o) const;
    PreciseTime operator-() const;
    // k times this (k may be negative); false in `ok` past the range.
    PreciseTime times(int64_t k, bool* ok = nullptr) const;
    // The nearest multiple of `step` (step > 0), ties away from zero.
    PreciseTime roundTo(const PreciseTime& step) const;
    bool operator==(const PreciseTime& o) const = default;
    std::strong_ordering operator<=>(const PreciseTime& o) const;

private:
    std::array<uint64_t, 4> w_{};  // two's complement, least significant word first
};

}  // namespace gh
