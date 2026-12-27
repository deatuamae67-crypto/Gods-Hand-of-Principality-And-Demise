// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

// The texts of the time bar (Psych's and JS Engine's Time Bar types), the
// song percentage and the render time (issue #104), with the decimals of
// Options > Time text precision.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>

#include "common.hpp"
#include "settings.hpp"

namespace gh {

// Issue #236: a text colour too dark for a black outline to set it off (a
// dark health bar colour on a dark stage) - its relative luminance (sRGB, as
// WCAG measures it) under 0.179, where white stands out from it more than
// black does. Showcase Mode outlines such counts in white.
inline bool darkTextColour(unsigned char r, unsigned char g, unsigned char b) {
    auto lin = [](unsigned char v) {
        const double x = v / 255.0;
        return x <= 0.04045 ? x / 12.92 : std::pow((x + 0.055) / 1.055, 2.4);
    };
    return 0.2126 * lin(r) + 0.7152 * lin(g) + 0.0722 * lin(b) < 0.179;
}

// fmtTime with `decimals` (0 to 3) digits of the second after it, cut as
// Psych cuts the seconds ("1:07.2" for 67.29 s and one decimal).
inline std::string fmtTimeDec(double sec, int decimals) {
    if (decimals <= 0) return fmtTime(sec);
    if (!std::isfinite(sec)) return "--:--";
    if (sec < 0) sec = 0;
    if (sec > 1e12) return fmtTime(sec);
    static constexpr long long kPow[4] = {1, 10, 100, 1000};
    const int d = std::min(decimals, 3);
    // A hair over: 67.3 s is 672.99999 tenths in doubles.
    const long long t = (long long)std::floor(sec * double(kPow[d]) + 1e-6);
    const long long s = t / kPow[d], f = t % kPow[d];
    char buf[48];
    std::snprintf(buf, sizeof buf, "%lld:%02lld.%0*lld", s / 60, s % 60, d, f);
    return buf;
}

// fmtDuration ("4:05", "1:02:09") with decimals, for the render time.
inline std::string fmtDurationDec(double sec, int decimals) {
    if (decimals <= 0 || !(sec > 0) || sec > 3.6e9) return fmtDuration(sec);
    static constexpr long long kPow[4] = {1, 10, 100, 1000};
    const int d = std::min(decimals, 3);
    const long long t = (long long)std::floor(sec * double(kPow[d]) + 1e-6);
    const long long s = t / kPow[d], f = t % kPow[d];
    char buf[64];
    if (s < 3600) std::snprintf(buf, sizeof buf, "%lld:%02lld.%0*lld", s / 60, s % 60, d, f);
    else std::snprintf(buf, sizeof buf, "%lld:%02lld:%02lld.%0*lld", s / 3600, s / 60 % 60, s % 60, d, f);
    return buf;
}

// The time bar's text of Options > Time bar (TimeBarType): `elapsed` seconds
// of a song `length` seconds long named `name`. Modern Time "0:12 / 1:07";
// Song Name + Time "Name (0:12 / 1:07)", as JS Engine's.
inline std::string timeBarText(int type, const std::string& name, double elapsed, double length, int decimals) {
    elapsed = std::max(0.0, elapsed);
    const double left = std::max(0.0, length - elapsed);
    switch (type) {
        case kTimeLeft:
        case kTimeLeftNoBar: return fmtTimeDec(left, decimals);
        case kTimeElapsed:
        case kTimeElapsedNoBar: return fmtTimeDec(elapsed, decimals);
        case kTimeSongName: return name;
        case kTimeModern:
        case kTimeModernNoBar: return fmtTimeDec(elapsed, decimals) + " / " + fmtTimeDec(std::max(0.0, length), decimals);
        case kTimeNameAndTime:
            return name + " (" + fmtTimeDec(elapsed, decimals) + " / " + fmtTimeDec(std::max(0.0, length), decimals) + ")";
        default: return "";
    }
}

// The audio visualizer's time (Options > Visualizer time): "1:07 / 3:40",
// the seconds with Visualizer time precision's decimals (issue #217:
// "1:07.25 / 3:40.00"), cut as the time bar cuts them.
inline std::string visualizerTimeText(double elapsed, double length, int decimals) {
    length = std::max(0.0, length);
    return fmtTimeDec(std::clamp(elapsed, 0.0, length), decimals) + " / " + fmtTimeDec(length, decimals);
}

// The song percentage (Options > Song percentage): how far the song is, cut
// to `decimals` (0 to 3) places as the time is - "42%", "42.57%".
inline std::string songPercentText(double frac, int decimals) {
    if (!std::isfinite(frac)) frac = 0;
    frac = std::clamp(frac, 0.0, 1.0);
    static constexpr double kPow[4] = {1, 10, 100, 1000};
    const int d = std::clamp(decimals, 0, 3);
    const double v = std::floor(frac * 100.0 * kPow[d] + 1e-6) / kPow[d];
    char buf[32];
    std::snprintf(buf, sizeof buf, "%.*f%%", d, v);
    return buf;
}

}  // namespace gh
