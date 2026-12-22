// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

// Options > Shader resolution: Auto. The screen's shaders (a camera's, and the
// cameras with shaders on their sprites) are drawn on fewer pixels while the
// game cannot keep its frame rate because of them, and on more again once it
// can: a fast device never loses a pixel, a slow one plays instead of lagging.
// A step down that does not make the frames faster (the notes, the scripts or
// the processor are what is slow) is taken back.
#pragma once

#include <algorithm>

namespace gh {

class AutoShaderRes {
public:
    static constexpr float kSteps[] = {1.0f, 0.85f, 0.7f, 0.6f, 0.5f};
    static constexpr int kCount = int(sizeof(kSteps) / sizeof(kSteps[0]));

    // Of the shaders' resolution (1: all of it).
    float scale() const { return kSteps[step_]; }
    void reset() { *this = AutoShaderRes{}; }

    // One frame: how long it took (seconds), how long a frame may take, and
    // whether shaders were drawn in it.
    void frame(double dt, double budget, bool shaders) {
        if (!shaders || dt <= 0 || dt > 0.5) return;  // a hitch (loading a picture) is not the shaders
        hold_ -= dt;
        upIn_ -= dt;
        sum_ += dt;
        ++n_;
        if (sum_ < 0.5 || n_ < 8) return;
        const double avg = sum_ / n_;
        sum_ = 0;
        n_ = 0;
        // Lagging: under 50 frames a second (or under the frame limit's 5/6).
        const double target = std::max(budget, 1.0 / 60.0);
        const bool slow = avg > target * 1.2, onTime = avg <= target * 1.08;
        // Two slow windows in a row: the second is all at this resolution (the
        // first may have begun before the heavy part did).
        slowRun_ = slow ? slowRun_ + 1 : 0;
        if (probe_ == Probe::Down) {  // did the step down help?
            probe_ = Probe::None;
            if (avg > before_ * 0.95) {  // no: something else is slow; back, and not again for a while
                --step_;
                hold_ = 8;
                slowRun_ = 0;
            }
            return;
        }
        if (probe_ == Probe::Up) {  // could the frames take the step up?
            probe_ = Probe::None;
            if (slow) {
                ++step_;
                upWait_ = std::min(30.0, upWait_ * 2);
                slowRun_ = 0;
            } else {
                upWait_ = 4;
            }
            upIn_ = upWait_;
            return;
        }
        if (slowRun_ >= 2 && step_ + 1 < kCount && hold_ <= 0) {
            before_ = avg;
            ++step_;
            probe_ = Probe::Down;
        } else if (onTime && step_ > 0 && upIn_ <= 0) {
            --step_;
            probe_ = Probe::Up;
        }
    }

private:
    enum class Probe { None, Down, Up };
    int step_ = 0;
    double sum_ = 0;
    int n_ = 0;
    double before_ = 0;  // the frames' time before the last step down
    Probe probe_ = Probe::None;
    double hold_ = 0;    // seconds before another step down may be tried
    double upWait_ = 4;  // seconds on time before a step up is tried
    double upIn_ = 4;
    int slowRun_ = 0;    // slow windows in a row
};

}  // namespace gh
