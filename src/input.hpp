// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

// Timestamped keyboard/gamepad input. The main loop polls far more often than
// it renders, so every press carries a ~1 ms accurate timestamp that gameplay
// converts into song time.
#pragma once

#include <string>
#include <vector>

#include "settings.hpp"
#include "keys.hpp"

namespace gh {

// On-screen lanes (touchscreens) press these codes: kTouchLane + lane.
constexpr int kTouchLane = kPadBase + 20;

struct InputEvent {
    int code;
    bool down;
    double t;  // nowSec() at poll
};

class Input {
public:
    static constexpr int kMaxCodes = kTouchLane + kMaxKeys + 4;

    void poll(double now);   // call right after raylib's PollInputEvents()
    void beginFrame(double dt);
    void clear();
    // This frame's presses, clicks, wheel and typing taken by the media
    // player's panel (issue #114): what is held stays held, and keys let go
    // are still let go.
    void swallow();
    // On-screen buttons: hold or release a key as if it were pressed for real.
    void setVirtual(int code, bool down, double now);
    // Testing (--click): a press and release of a mouse button, or wheel notches, this frame.
    void injectClick(int button) {
        if (button >= 0 && button < 3) mousePend_[button] |= 3;
    }
    void injectWheel(float notches) { wheelPend_ += notches; }
    // Menus (issue #104): the mouse wheel moves the selection as UP and DOWN.
    void setWheelNav(bool on) { wheelNav_ = on; }
    // Testing (--type): text typed this frame, as the keyboard's characters.
    void injectText(const std::string& text) {
        for (unsigned char c : text) charsPend_.push_back(char32_t(c));  // ASCII
    }

    const std::vector<InputEvent>& events() const { return frame_; }
    bool pressed(int code) const;
    bool isDown(int code) const { return code > 0 && code < kMaxCodes && down_[code]; }
    int firstPressed() const;  // first code pressed this frame, 0 if none

    // Mouse buttons and wheel, gathered over every poll since the last frame
    // (raylib only reports a click for the one poll it happened in).
    bool mousePressed(int button) const { return button >= 0 && button < 3 && (mouse_[button] & 1); }
    bool mouseReleased(int button) const { return button >= 0 && button < 3 && (mouse_[button] & 2); }
    float wheel() const { return wheel_; }
    // Text typed since the last frame (Unicode code points), for text fields.
    const std::u32string& typed() const { return chars_; }

    // How long up, down, left or right (0 to 3) has been held down, in seconds.
    double heldFor(int dir) const { return dir >= 0 && dir < 4 ? held_[dir] : 0.0; }
    bool up() const { return nav_[0]; }
    bool down() const { return nav_[1]; }
    bool left() const { return nav_[2]; }
    bool right() const { return nav_[3]; }
    bool accept() const;
    bool back() const;
    // Screens whose letters are shortcuts (SNIFF, AutoChart): the arrows and
    // the gamepad alone - not W/A/S/D - and ENTER without SPACE.
    bool arrowUp() const { return arrow_[0]; }
    bool arrowDown() const { return arrow_[1]; }
    bool arrowLeft() const { return arrow_[2]; }
    bool arrowRight() const { return arrow_[3]; }
    bool enter() const;

private:
    std::vector<InputEvent> pending_, frame_;
    bool down_[kMaxCodes] = {};
    bool virt_[kMaxCodes] = {};  // held by an on-screen button
    bool nav_[4] = {};
    bool arrow_[4] = {};  // nav_ from the arrows and the gamepad (not the letters)
    unsigned char mousePend_[3] = {}, mouse_[3] = {};
    float wheelPend_ = 0, wheel_ = 0;
    bool wheelNav_ = false;
    std::u32string charsPend_, chars_;
    double held_[4] = {};
    double repeatAcc_[4] = {};
};

}  // namespace gh
