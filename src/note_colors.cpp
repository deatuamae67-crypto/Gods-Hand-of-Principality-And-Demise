// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

#include "note_colors.hpp"

#include <cmath>

namespace gh::notecolor {

namespace {

// One colour from a hue (degrees), full saturation and brightness.
uint32_t hueColor(double hue) {
    hue = std::fmod(hue, 360.0);
    if (hue < 0) hue += 360.0;
    const double h = hue / 60.0;
    const double x = 1.0 - std::fabs(std::fmod(h, 2.0) - 1.0);
    double r = 0, g = 0, b = 0;
    switch (int(h)) {
        case 0: r = 1, g = x; break;
        case 1: r = x, g = 1; break;
        case 2: g = 1, b = x; break;
        case 3: g = x, b = 1; break;
        case 4: r = x, b = 1; break;
        default: r = 1, b = x; break;
    }
    auto byte = [](double v) { return uint32_t(std::lround(v * 255.0)); };
    return byte(r) << 16 | byte(g) << 8 | byte(b);
}

}  // namespace

int quantOf(double beat, double toleranceBeats) {
    if (!std::isfinite(beat)) return 0;
    const double frac = beat - std::floor(beat);
    // The divisions of a beat, coarsest first: a note on the beat is a 4th
    // even though it is also on every finer line.
    static constexpr int kSteps[] = {1, 2, 3, 4, 6, 8, 12, 16};
    for (const int d : kSteps) {
        const double pos = frac * d;
        if (std::fabs(pos - std::round(pos)) <= toleranceBeats * d) return 4 * d;
    }
    return 0;
}

uint32_t quantColor(int quant) {
    switch (quant) {
        case 4: return 0xF23B3B;   // red
        case 8: return 0x3B6BF2;   // blue
        case 12: return 0xA23BF2;  // purple
        case 16: return 0xF2D43B;  // yellow
        case 24: return 0xF23BB4;  // pink
        case 32: return 0xF28C3B;  // orange
        case 48: return 0x3BD9F2;  // cyan
        case 64: return 0x3BF26B;  // green
        default: return 0x9C9CA8;  // finer: grey
    }
}

double rainbowTurns(double ms, double beat, double cycleSeconds) {
    return cycleSeconds > 0 ? ms / (cycleSeconds * 1000.0) : beat;
}

uint32_t of(int preset, int side, int lane, double beat, double toleranceBeats, uint32_t singerColor, double rainbowTurns) {
    switch (preset) {
        case kCharacter: return singerColor & 0xFFFFFFu;
        case kQuant: return quantColor(quantOf(beat, toleranceBeats));
        case kGrayscale: return 0xB4B4BE;
        case kRainbow: {
            // As JS Engine: every note at one time has one hue, from red round
            // and back once a turn; in 15 degree steps, so notes close
            // together share a colour (and a drawing).
            (void)side;
            (void)lane;
            const double turn = rainbowTurns - std::floor(rainbowTurns);
            return hueColor(std::floor(turn * 360.0 / 15.0 + 1e-9) * 15.0);
        }
        default: return kOwn;
    }
}

}  // namespace gh::notecolor
