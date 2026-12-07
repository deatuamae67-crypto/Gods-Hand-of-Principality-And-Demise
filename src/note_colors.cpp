// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

#include "note_colors.hpp"

#include <cmath>
#include <cstddef>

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


// JS Engine's divisions (CoolUtil.checkNoteQuant), coarsest first, and its
// colours for them (ClientPrefs.quantRGB: the main colour of each).
constexpr int kQuants[] = {4, 8, 12, 16, 24, 32, 48, 64, 96, 128, 192, 256, 384, 512, 768, 1024, 1536, 2048, 3072, 6144};
constexpr uint32_t kQuantColors[] = {0xF9393F, 0x3A48F5, 0xB200FF, 0xFFD800, 0xFF00DC, 0xFF6A00, 0x00FFFF,
                                     0x12FA05, 0xFF7F7F, 0xD67FFF, 0x00FF90, 0x7F3300, 0x007F0E, 0x230093,
                                     0xE7E7E7, 0x00AB64, 0x000000, 0xA69C52, 0xFFF9AB, 0xFF6A00};
static_assert(sizeof kQuants / sizeof kQuants[0] == sizeof kQuantColors / sizeof kQuantColors[0]);

}  // namespace

int quantOf(double beatsSinceChange) {
    if (!std::isfinite(beatsSinceChange) || std::fabs(beatsSinceChange) > 1e12) return 4;
    // The beat in 1536ths (JS Engine: "really stupid but allows the game to
    // register every single quant"): a d-th note is 6144 / d of them.
    const long long k = std::llround(beatsSinceChange * 1536.0);
    for (const int d : kQuants)
        if (k % (6144 / d) == 0) return d;
    return 6144;
}

uint32_t quantColor(int quant) {
    for (size_t i = 0; i < sizeof kQuants / sizeof kQuants[0]; ++i)
        if (kQuants[i] == quant) return kQuantColors[i];
    return kQuantColors[0];
}

double rainbowTurns(double ms, double beat, double cycleSeconds) {
    return cycleSeconds > 0 ? ms / (cycleSeconds * 1000.0) : beat;
}

uint32_t of(int preset, int side, int lane, double beatsSinceChange, uint32_t singerColor, double rainbowTurns, double hueStep) {
    switch (preset) {
        case kCharacter: return singerColor & 0xFFFFFFu;
        case kQuant: return quantColor(quantOf(beatsSinceChange));
        case kGrayscale: return 0xA0A0A0;  // JS Engine's grey
        case kRainbow: {
            // As JS Engine: every note at one time has one hue, red at the
            // song's start and round once a turn (hue = time / rainbowTime x
            // 360). hueStep: in steps (the CPU note renderer keeps a picture a colour).
            (void)side;
            (void)lane;
            double hue = (rainbowTurns - std::floor(rainbowTurns)) * 360.0;
            if (hueStep > 0) hue = std::floor(hue / hueStep + 1e-9) * hueStep;
            return hueColor(hue);
        }
        default: return kOwn;
    }
}

}  // namespace gh::notecolor
