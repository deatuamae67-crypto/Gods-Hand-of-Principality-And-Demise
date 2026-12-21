// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

#include "input.hpp"

#include <algorithm>

#include "raylib.h"

namespace gh {

void Input::poll(double now) {
    for (int k = GetKeyPressed(); k != 0; k = GetKeyPressed()) {
        if (k <= 0 || k >= kPadBase) continue;
        pending_.push_back({k, true, now});
        down_[k] = true;
    }
    for (int k = 1; k < 400 && k < kPadBase; ++k) {
        if (!down_[k] || virt_[k]) continue;
        if (!IsKeyDown(k)) {
            pending_.push_back({k, false, now});
            down_[k] = false;
        }
    }
    for (int b = 0; b < 3; ++b) {
        if (IsMouseButtonPressed(b)) mousePend_[b] |= 1;
        if (IsMouseButtonReleased(b)) mousePend_[b] |= 2;
    }
    wheelPend_ += GetMouseWheelMove();
    for (int c = GetCharPressed(); c != 0; c = GetCharPressed()) charsPend_.push_back(char32_t(c));
    if (IsGamepadAvailable(0)) {
        for (int b = 1; b < 18; ++b) {
            const int code = kPadBase + b;
            const bool d = IsGamepadButtonDown(0, b) || virt_[code];
            if (d != down_[code]) {
                pending_.push_back({code, d, now});
                down_[code] = d;
            }
        }
    }
}

void Input::setVirtual(int code, bool down, double now) {
    if (code <= 0 || code >= kMaxCodes || virt_[code] == down) return;
    virt_[code] = down;
    bool physical = false;
    if (code < kPadBase) physical = IsKeyDown(code);
    else if (code < kPadBase + 18) physical = IsGamepadAvailable(0) && IsGamepadButtonDown(0, code - kPadBase);
    const bool d = down || physical;
    if (d == down_[code]) return;
    pending_.push_back({code, d, now});
    down_[code] = d;
}

void Input::beginFrame(double dt) {
    frame_.swap(pending_);
    pending_.clear();
    for (int b = 0; b < 3; ++b) {
        mouse_[b] = mousePend_[b];
        mousePend_[b] = 0;
    }
    wheel_ = wheelPend_;
    wheelPend_ = 0;
    chars_.swap(charsPend_);
    charsPend_.clear();
    static const int navKeys[4][3] = {
        {KEY_UP, KEY_W, kPadBase + GAMEPAD_BUTTON_LEFT_FACE_UP},
        {KEY_DOWN, KEY_S, kPadBase + GAMEPAD_BUTTON_LEFT_FACE_DOWN},
        {KEY_LEFT, KEY_A, kPadBase + GAMEPAD_BUTTON_LEFT_FACE_LEFT},
        {KEY_RIGHT, KEY_D, kPadBase + GAMEPAD_BUTTON_LEFT_FACE_RIGHT},
    };
    for (int d = 0; d < 4; ++d) {
        nav_[d] = arrow_[d] = false;
        bool anyDown = false, arrowDown = false;
        for (int i = 0; i < 3; ++i) {
            const int c = navKeys[d][i];
            const bool letter = i == 1;  // W, S, A, D
            if (pressed(c)) {
                nav_[d] = true;
                arrow_[d] |= !letter;
            }
            anyDown |= isDown(c);
            arrowDown |= !letter && isDown(c);
        }
        if (anyDown) {
            held_[d] += dt;
            if (held_[d] > 0.38) {
                repeatAcc_[d] += dt;
                if (repeatAcc_[d] >= 0.065) {
                    repeatAcc_[d] = 0;
                    nav_[d] = true;
                    arrow_[d] |= arrowDown;
                }
            }
        } else {
            held_[d] = 0;
            repeatAcc_[d] = 0;
        }
    }
    // A notch of the wheel is a press of UP (away) or DOWN (towards you) where the screen asks for it.
    if (wheelNav_ && wheel_ != 0) {
        const int d = wheel_ > 0 ? 0 : 1;
        nav_[d] = arrow_[d] = true;
    }
}

void Input::clear() {
    pending_.clear();
    frame_.clear();
    for (int b = 0; b < 3; ++b) mouse_[b] = mousePend_[b] = 0;
    wheel_ = wheelPend_ = 0;
    for (bool& n : nav_) n = false;
    for (bool& n : arrow_) n = false;
}

void Input::swallow() {
    frame_.erase(std::remove_if(frame_.begin(), frame_.end(), [](const InputEvent& e) { return e.down; }), frame_.end());
    for (int b = 0; b < 3; ++b) mouse_[b] = (unsigned char)(mouse_[b] & 2);  // releases kept: drags end
    wheel_ = 0;
    for (bool& n : nav_) n = false;
    for (bool& n : arrow_) n = false;
    chars_.clear();
}

bool Input::pressed(int code) const {
    for (const InputEvent& e : frame_)
        if (e.down && e.code == code) return true;
    return false;
}

int Input::firstPressed() const {
    for (const InputEvent& e : frame_)
        if (e.down) return e.code;
    return 0;
}

bool Input::enter() const {
    return pressed(KEY_ENTER) || pressed(KEY_KP_ENTER) || pressed(kPadBase + GAMEPAD_BUTTON_RIGHT_FACE_DOWN) ||
           pressed(kPadBase + GAMEPAD_BUTTON_MIDDLE_RIGHT);
}

bool Input::accept() const { return enter() || pressed(KEY_SPACE); }

bool Input::back() const {
    return pressed(KEY_ESCAPE) || pressed(KEY_BACKSPACE) || pressed(KEY_BACK) || pressed(kPadBase + GAMEPAD_BUTTON_RIGHT_FACE_RIGHT);
}

}  // namespace gh
