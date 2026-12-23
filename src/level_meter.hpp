// Pulseforge Rewrite. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

// Issue #201: how loud a sound is, in decibels of full scale (0 dB: the
// loudest a sample can be), as the audio visualizer shows it - its peak, held
// and let fall 20 dB a second as a meter's needle, and its RMS level, the mean
// square over about 300 ms (a VU meter's).
#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>

namespace gh {

struct LevelMeter {
    static constexpr float kFloor = -120.0f;  // silence
    float peakDb = kFloor;
    double meanSq = 0;

    // The samples heard since the last call, dt seconds after it.
    void feed(const float* s, size_t n, double dt) {
        fall(dt);
        if (!s || n == 0) return;
        float pk = 0;
        double sq = 0;
        for (size_t i = 0; i < n; ++i) {
            pk = std::max(pk, std::fabs(s[i]));
            sq += double(s[i]) * double(s[i]);
        }
        if (pk > 1e-6f) peakDb = std::max(peakDb, 20.0f * std::log10(pk));
        meanSq += (sq / double(n) - meanSq) * settle(dt);
    }
    // Nothing heard for dt seconds (paused, stopped).
    void idle(double dt) {
        fall(dt);
        meanSq -= meanSq * settle(dt);
    }
    float rmsDb() const { return meanSq > 1e-12 ? float(10.0 * std::log10(meanSq)) : kFloor; }

private:
    static double settle(double dt) { return 1.0 - std::exp(-std::max(0.0, dt) / 0.3); }
    void fall(double dt) { peakDb = std::max(kFloor, peakDb - float(std::max(0.0, dt)) * 20.0f); }
};

}  // namespace gh
