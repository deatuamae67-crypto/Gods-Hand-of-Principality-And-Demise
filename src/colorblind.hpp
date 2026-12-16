// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

// Options > Colorblind filter (issue #104): the whole screen's colours, the
// last thing before the window shows them, made easier to tell apart for a
// player with protanopia (red-blind), deuteranopia (green-blind) or
// tritanopia (blue-blind) - or, with Simulate, shown as they see them, to
// check a mod's colours. One 3x3 matrix on linear RGB.
#pragma once

#include <array>

namespace gh::colorblind {

enum Kind { kOff = 0, kProtanopia, kDeuteranopia, kTritanopia, kKindCount };

using Matrix = std::array<float, 9>;  // a 3x3 matrix, row by row

inline constexpr Matrix kIdentity{1, 0, 0, 0, 1, 0, 0, 0, 1};

// How someone with `kind` sees a linear RGB colour: Machado, Oliveira and
// Fernandes (2009), at full severity - the matrices browsers' developer
// tools show colour blindness with. Each row adds up to 1: greys stay grey.
constexpr Matrix simulation(int kind) {
    switch (kind) {
        case kProtanopia:
            return {0.152286f, 1.052583f, -0.204868f, 0.114503f, 0.786281f, 0.099216f, -0.003882f, -0.048116f, 1.051998f};
        case kDeuteranopia:
            return {0.367322f, 0.860646f, -0.227968f, 0.280085f, 0.672501f, 0.047413f, -0.011820f, 0.042940f, 0.968881f};
        case kTritanopia:
            return {1.255528f, -0.076749f, -0.178779f, -0.078411f, 0.930809f, 0.147602f, 0.004733f, 0.691367f, 0.303900f};
        default: return kIdentity;
    }
}

// Daltonization: what the eye misses of a colour (the colour less what it
// sees, c - Sc) is added back where it can see it - the red-green part into
// green and blue for protanopia and deuteranopia, the blue-yellow part into
// red and green for tritanopia: c' = c + E(c - Sc) = (I + E(I - S)) c.
constexpr Matrix correction(int kind) {
    if (kind <= kOff || kind >= kKindCount) return kIdentity;
    const Matrix s = simulation(kind);
    const Matrix e = kind == kTritanopia ? Matrix{1, 0, 0.7f, 0, 1, 0.7f, 0, 0, 0} : Matrix{0, 0, 0, 0.7f, 1, 0, 0.7f, 0, 1};
    Matrix out{};
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 3; ++c) {
            float v = r == c ? 1.0f : 0.0f;
            for (int k = 0; k < 3; ++k) v += e[r * 3 + k] * ((k == c ? 1.0f : 0.0f) - s[k * 3 + c]);
            out[r * 3 + c] = v;
        }
    return out;
}

// What the filter does to the screen: the correction, or (simulate) the simulation.
constexpr Matrix screenMatrix(int kind, bool simulate) { return simulate ? simulation(kind) : correction(kind); }

}  // namespace gh::colorblind
