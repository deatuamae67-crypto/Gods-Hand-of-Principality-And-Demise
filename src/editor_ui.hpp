// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

// The editors' widgets (chart, character, stage and event editors): an
// immediate-mode panel toolkit drawn in canvas units. Each frame the editor
// fills in the mouse, clicks and wheel, then calls the widgets, which draw
// themselves and say what changed.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include "common.hpp"
#include "count.hpp"
#include "gfx.hpp"
#include "i18n.hpp"
#include "input.hpp"
#include "line_edit.hpp"
#include "platform.hpp"
#include "raylib.h"

namespace gh::edui {

using gfx::Align;
using gfx::FontId;

inline std::string jsonStr(const std::string& s) {
    std::string o = "\"";
    for (char c : s) {
        if (c == '"' || c == '\\') o += '\\', o += c;
        else if (c == '\n') o += "\\n";
        else if ((unsigned char)c >= 0x20) o += c;
    }
    return o + "\"";
}

inline std::string num(double v) {
    char b[40];
    if (v == std::floor(v) && std::fabs(v) < 1e15) std::snprintf(b, sizeof b, "%.1f", v);
    else std::snprintf(b, sizeof b, "%.6f", v);
    std::string s = b;
    if (s.find('.') != std::string::npos && s.find('e') == std::string::npos) {
        while (s.size() > 1 && s.back() == '0' && s[s.size() - 2] != '.') s.pop_back();
    }
    return s;
}

inline std::string utf8(char32_t c) {
    std::string o;
    if (c < 0x80) o += char(c);
    else if (c < 0x800) { o += char(0xC0 | (c >> 6)); o += char(0x80 | (c & 0x3F)); }
    else if (c < 0x10000) { o += char(0xE0 | (c >> 12)); o += char(0x80 | ((c >> 6) & 0x3F)); o += char(0x80 | (c & 0x3F)); }
    else { o += char(0xF0 | (c >> 18)); o += char(0x80 | ((c >> 12) & 0x3F)); o += char(0x80 | ((c >> 6) & 0x3F)); o += char(0x80 | (c & 0x3F)); }
    return o;
}

inline void popUtf8(std::string& s) {
    while (!s.empty()) {
        const unsigned char c = (unsigned char)s.back();
        s.pop_back();
        if ((c & 0xC0) != 0x80) break;
    }
}

// The editors' look (issue #114: "make the buttons be like those engines"):
// Psych Engine 1.0's PsychUI - boxes black at 60%, grey buttons going white
// under the mouse and black while held, white fields with black text, the
// tab chosen white - or the game's own, PulseForge's purple (Options >
// Editor look). The App sets it before each frame is drawn.
enum class Look { Psych, PulseForge };
inline Look gLook = Look::Psych;
inline bool psychLook() { return gLook == Look::Psych; }

// The game's look's colours, and Psych's.
inline const Color kPfPanel{12, 8, 20, 232}, kPfInk{232, 226, 246, 255}, kPfDim{170, 160, 196, 255};
inline const Color kPsGrey{170, 170, 170, 255};   // PsychUIButton's 0xFFAAAAAA
inline const Color kPsLight{178, 178, 178, 255};  // its pictures' greys
inline const Color kPsDark{102, 102, 102, 255};
inline const Color kPsPick{0, 102, 255, 255};     // a drop-down's item under the mouse (0xFF0066FF)

// What is chosen (notes, events, the play line), in both looks.
inline const Color kAccent{255, 214, 120, 255};
// The panels, their text, notes and headings, in the look in use.
inline Color kPanel{0, 0, 0, 153};
inline Color kInk{255, 255, 255, 255};
inline Color kDim{200, 200, 200, 255};
inline Color kHead{255, 255, 255, 255};

inline void setLook(Look l) {
    gLook = l;
    const bool p = l == Look::Psych;
    kPanel = p ? Color{0, 0, 0, 153} : kPfPanel;
    kInk = p ? Color{255, 255, 255, 255} : kPfInk;
    kDim = p ? Color{200, 200, 200, 255} : kPfDim;
    kHead = p ? Color{255, 255, 255, 255} : kAccent;
}

// A panel's background: Psych's square box, or the game's rounded one.
inline void panelBg(Rectangle r, float round = 0.03f) {
    if (psychLook()) DrawRectangleRec(r, kPanel);
    else DrawRectangleRounded(r, round, 6, kPanel);
}

struct Ui {
    Vector2 mouse{};
    bool click = false, rclick = false;
    float wheel = 0;
    const Input* in = nullptr;
    std::string focus;  // id of the text field being typed into
    // The field typed into (issue #194): its cursor, selection and the
    // clipboard's keys; editId: whose line it is (a new focus starts it).
    LineEdit edit;
    std::string editId;
    LineEdit& editOf(const std::string& id, const std::string& start, bool selectAll) {
        if (editId != id) {
            editId = id;
            edit.set(start, selectAll);
        }
        return edit;
    }
    // The focused field's line: its keys (only the letters `accept` takes),
    // the mouse over it, and drawn - its selection, the cursor and the text,
    // scrolled to keep the cursor in `f` (left: from f.x + 6). True when its
    // text changed this frame.
    bool editLine(const std::string& id, Rectangle f, std::string& s, bool selectAll, const LineEdit::Accept& accept = {}) {
        LineEdit& e = editOf(id, s, selectAll);
        const bool changed = in && e.keys(*in, accept);
        const i18n::Untranslated asTyped;  // what the player typed, as typed
        const auto width = [](const std::string& t) { return gfx::measure(FontId::Ui, t, 18).x; };
        float tx = e.scrolledX(f.x + 6, f.width - 14, width);
        e.mouse(mouse, click, IsMouseButtonDown(MOUSE_BUTTON_LEFT), f, tx, width);
        tx = e.scrolledX(f.x + 6, f.width - 14, width);
        const float ty = f.y + (f.height - 18) * 0.5f;
        scissor({f.x + 4, f.y, f.width - 8, f.height});
        e.drawMarks(tx, ty - 1, 20, width, Color{90, 160, 255, 110}, fieldInk());
        gfx::text(FontId::Ui, e.text, tx, ty, 18, fieldInk());
        unscissor();
        s = e.text;
        return changed;
    }
    static bool numberLetter(char32_t c) { return (c >= '0' && c <= '9') || c == '.' || c == '-' || c == '+' || c == 'e' || c == 'E'; }
    bool used = false;  // the mouse did something in the panel this frame
    // An open drop-down list (drawn over everything by overlays()).
    std::string dropId, dropChanged;
    Rectangle dropRect{};
    std::vector<std::string> dropOpts;
    int dropCur = 0, dropPicked = 0;  // the item shown when it opened (-1: none); the one clicked
    float dropScroll = 0;
    bool dropJustOpened = false;  // the click that opened it must not close it
    bool dropMenu = false;        // a menu's list: separators, ticks and shortcuts
    int dropRows = 12;            // rows shown at once
    static constexpr int kDropRows = 12;
    // A panel scrolled under a fixed part: the widgets are drawn within
    // `clip` and only see the mouse there.
    bool clipOn = false;
    Rectangle clip{};

    // Widgets under an open list, or outside the panel's clip, do not see the mouse.
    bool hover(Rectangle r) const {
        return CheckCollisionPointRec(mouse, r) && !(!dropId.empty() && CheckCollisionPointRec(mouse, dropRect)) &&
               (!clipOn || CheckCollisionPointRec(mouse, clip));
    }
    // A widget's own clipping, within the panel's (raylib's scissor does not nest).
    void scissor(Rectangle r) const {
        if (clipOn) {
            const float x0 = std::max(r.x, clip.x), y0 = std::max(r.y, clip.y);
            const float x1 = std::min(r.x + r.width, clip.x + clip.width), y1 = std::min(r.y + r.height, clip.y + clip.height);
            r = {x0, y0, std::max(0.0f, x1 - x0), std::max(0.0f, y1 - y0)};
        }
        const Vector2 o = gfx::canvasOrigin();
        const float cs = gfx::canvasScale();
        BeginScissorMode(int(o.x + r.x * cs), int(o.y + r.y * cs), int(r.width * cs), int(r.height * cs));
    }
    void unscissor() const {
        if (clipOn) scissor(clip);
        else EndScissorMode();
    }
    void beginClip(Rectangle r) {
        clip = r;
        clipOn = true;
        scissor(r);
    }
    void endClip() {
        clipOn = false;
        EndScissorMode();
    }
    // The game's box (the screens with buttons of their own draw it too).
    void box(Rectangle r, bool on = false, bool hot = false) const {
        DrawRectangleRounded(r, 0.25f, 6, on ? Color{90, 66, 140, 255} : hot ? Color{58, 44, 88, 255} : Color{36, 28, 56, 255});
        DrawRectangleRoundedLinesEx(r, 0.25f, 6, 1.5f, on ? kAccent : Color{110, 92, 150, 200});
    }
    // Screens with big buttons of their own (SNIFF, AutoChart, JSON merging)
    // keep the game's look whatever the editors' is.
    bool gameLook = false;
    bool ps() const { return psychLook() && !gameLook; }
    Color ink() const { return ps() ? WHITE : kPfInk; }
    Color dim() const { return ps() ? Color{200, 200, 200, 255} : kPfDim; }
    static bool held(bool hot) { return hot && IsMouseButtonDown(MOUSE_BUTTON_LEFT); }
    // A button's face: PsychUIButton's - grey, white under the mouse, black
    // while held, and one that is on (a tool chosen) white in a black frame -
    // or the game's box.
    void face(Rectangle r, bool on, bool hot) const {
        if (!ps()) return box(r, on, hot);
        const bool down = held(hot);
        DrawRectangleRec(r, down ? BLACK : (on || hot) ? WHITE : kPsGrey);
        if (on && !down) DrawRectangleLinesEx(r, 2, BLACK);
    }
    Color faceInk(bool hot) const { return !ps() ? kPfInk : held(hot) ? WHITE : BLACK; }
    // A field typed or chosen in: PsychUIInputText's white in a black line, or the game's box.
    void field(Rectangle r, bool on, bool hot) const {
        if (!ps()) return box(r, on, hot);
        DrawRectangleRec(r, BLACK);
        DrawRectangleRec({r.x + 1, r.y + 1, r.width - 2, r.height - 2}, WHITE);
    }
    Color fieldInk() const { return ps() ? BLACK : kPfInk; }
    // PsychUI's check box: white in a grey frame, shaded black at the top and
    // left and lit at the bottom and right, its tick black.
    static void psCheckBox(Rectangle b, bool v) {
        const float s = b.width / 16.0f;  // the picture's 16 pixels
        DrawRectangleRec(b, kPsDark);
        DrawRectangleRec({b.x + s, b.y + s, 14 * s, 14 * s}, kPsLight);
        DrawRectangleRec({b.x + s, b.y + s, 13 * s, 13 * s}, BLACK);
        DrawRectangleRec({b.x + 2 * s, b.y + 2 * s, 12 * s, 12 * s}, WHITE);
        if (v) {
            const float t = 2.2f * s;
            DrawLineEx({b.x + 3.4f * s, b.y + 7.6f * s}, {b.x + 6.2f * s, b.y + 10.6f * s}, t, BLACK);
            DrawLineEx({b.x + 5.6f * s, b.y + 10.6f * s}, {b.x + 12.6f * s, b.y + 3.6f * s}, t, BLACK);
        }
    }
    // PsychUI's small square buttons (a stepper's + and -): light grey in a
    // black line, dark grey while held, the sign black.
    bool psSquare(Rectangle r, bool plus) {
        const bool h = hover(r);
        DrawRectangleRec(r, BLACK);
        DrawRectangleRec({r.x + 1, r.y + 1, r.width - 2, r.height - 2}, held(h) ? kPsDark : kPsLight);
        const float s = std::min(r.width, r.height) / 16.0f, cx = r.x + r.width * 0.5f, cy = r.y + r.height * 0.5f;
        DrawRectangleRec({cx - 3 * s, cy - s, 6 * s, 2 * s}, BLACK);
        if (plus) DrawRectangleRec({cx - s, cy - 3 * s, 2 * s, 6 * s}, BLACK);
        if (h && click) {
            used = true;
            focus.clear();
            return true;
        }
        return false;
    }
    bool stepButton(Rectangle r, bool plus) { return ps() ? psSquare(r, plus) : button(r, plus ? "+" : "-"); }
    // PsychUI's drop-down button: light grey, lit at the top and left (dark,
    // lit at the bottom and right, while its list is open), its arrow black.
    static void psDropButton(Rectangle r, bool open) {
        const float s = std::min(r.width, r.height) / 20.0f;
        DrawRectangleRec(r, BLACK);
        DrawRectangleRec({r.x + s, r.y + s, r.width - 2 * s, r.height - 2 * s}, open ? kPsLight : WHITE);
        DrawRectangleRec({r.x + 2 * s, r.y + 2 * s, r.width - 3 * s, r.height - 3 * s}, open ? BLACK : kPsDark);
        DrawRectangleRec({r.x + 2 * s, r.y + 2 * s, r.width - 4 * s, r.height - 4 * s}, open ? kPsDark : kPsLight);
        const float cx = r.x + r.width * 0.5f, top = r.y + r.height * 0.5f - 4 * s + (open ? s : 0);
        DrawRectangleRec({cx - 6 * s, top, 12 * s, 3 * s}, BLACK);
        DrawTriangle({cx - 6 * s, top + 3 * s}, {cx, top + 8 * s}, {cx + 6 * s, top + 3 * s}, BLACK);
    }
    bool button(Rectangle r, const std::string& label, bool on = false) {
        const bool h = hover(r);
        face(r, on, h);
        gfx::text(FontId::Ui, label, r.x + r.width * 0.5f, r.y + (r.height - 18) * 0.5f, 18, faceInk(h), Align::Center);
        if (h && click) {
            used = true;
            focus.clear();
            return true;
        }
        return false;
    }
    // A panel's tab: PsychUIBox's - white with black text when chosen, black
    // at 60% with white text, white at 60% under the mouse - or a button.
    void tabFace(Rectangle r, bool on, bool hot, const std::string& label) const {
        DrawRectangleRec(r, on ? WHITE : hot ? Color{255, 255, 255, 153} : Color{0, 0, 0, 153});
        gfx::text(FontId::Ui, label, r.x + r.width * 0.5f, r.y + (r.height - 18) * 0.5f, 18, on || hot ? BLACK : WHITE, Align::Center);
    }
    bool tab(Rectangle r, const std::string& label, bool on) {
        if (!ps()) return button(r, label, on);
        const bool h = hover(r);
        tabFace(r, on, h, label);
        if (h && click) {
            used = true;
            focus.clear();
            return true;
        }
        return false;
    }
    bool check(Rectangle r, const std::string& label, bool& v) {
        const Rectangle b{r.x, r.y + (r.height - 18) * 0.5f, 18, 18};
        const bool h = hover(r);
        if (ps()) {
            psCheckBox(b, v);
        } else {
            box(b, v, h);
            if (v) gfx::text(FontId::Ui, "x", b.x + 9, b.y - 1, 18, kAccent, Align::Center);
        }
        gfx::text(FontId::Ui, label, r.x + 28, r.y + (r.height - 18) * 0.5f, 18, ink());
        if (h && click) {
            v = !v;
            used = true;
            focus.clear();
            return true;
        }
        return false;
    }
    // label  [-] value [+]   (the wheel over it works too)
    // Where a stepper's parts are: PsychUINumericStepper's value, + and -,
    // or the game's - value +.
    void stepperParts(Rectangle r, Rectangle& minus, Rectangle& mid, Rectangle& plus) const {
        const float vx = r.x + r.width - 150;
        if (ps()) {
            const float bw = r.height;
            plus = {r.x + r.width - 2 * bw, r.y, bw, r.height};
            minus = {r.x + r.width - bw, r.y, bw, r.height};
            mid = {vx, r.y, plus.x - 2 - vx, r.height};
        } else {
            const float bw = 28;
            minus = {vx, r.y, bw, r.height};
            plus = {r.x + r.width - bw, r.y, bw, r.height};
            mid = {vx + bw + 2, r.y, 150 - 2 * bw - 4, r.height};
        }
    }
    bool stepper(Rectangle r, const std::string& label, double& v, double step, double lo, double hi, const char* fmt) {
        gfx::text(FontId::Ui, label, r.x, r.y + (r.height - 18) * 0.5f, 18, dim());
        Rectangle minus, mid, plus;
        stepperParts(r, minus, mid, plus);
        bool changed = false;
        const bool shift = in && (in->isDown(KEY_LEFT_SHIFT) || in->isDown(KEY_RIGHT_SHIFT));
        const double s = shift ? step * 10 : step;
        if (stepButton(minus, false)) { v -= s; changed = true; }
        if (stepButton(plus, true)) { v += s; changed = true; }
        // A click on the value types one in (ENTER or a click elsewhere
        // keeps it, ESC drops it); the wheel or the buttons step it.
        const std::string id = "num:" + label + "@" + std::to_string(int(r.x)) + "," + std::to_string(int(r.y));
        if (numId == id && focus != id) {  // left by a click elsewhere: keep what was typed
            changed = commitNumber(v) || changed;
            numId.clear();
        }
        if (hover(mid) && click && focus != id) {
            focus = numId = id;
            numText = TextFormat(fmt, v);  // all of it chosen: typing replaces it, the arrows edit it (issue #194)
            used = true;
            // Phones (and Options > System text box): the system's text box (issues #36 and #193).
            if (platform::textBoxes() && platform::askText(i18n::trText(label.empty() ? "Value" : label), TextFormat(fmt, v))) askId = id;
        }
        if (askId == id) {
            std::string t;
            const platform::TextAsk st = platform::textStatus(&t);
            if (st != platform::TextAsk::Asking) {
                if (st == platform::TextAsk::Done) {
                    numText = t;
                    changed = commitNumber(v) || changed;
                }
                focus.clear();
                numId.clear();
                askId.clear();
                platform::resetText();
            }
        }
        const bool typing = focus == id && askId != id;
        if (focus != id && editId == id) editId.clear();
        if (typing && in) {
            if (in->pressed(KEY_ESCAPE)) {
                focus.clear();
                numId.clear();
            } else if (in->pressed(KEY_ENTER) || in->pressed(KEY_KP_ENTER) || in->pressed(KEY_TAB)) {
                changed = commitNumber(v) || changed;
                focus.clear();
                numId.clear();
            }
        }
        if (hover(mid) && wheel != 0 && !typing) {
            v += (wheel > 0 ? s : -s);
            changed = true;
            used = true;
        }
        v = clampv(v, lo, hi);
        field(mid, typing, false);
        if (typing && focus == id) {
            editLine(id, mid, numText, true, numberLetter);
        } else {
            gfx::text(FontId::Ui, TextFormat(fmt, v), mid.x + mid.width * 0.5f, r.y + (r.height - 18) * 0.5f, 18, fieldInk(), Align::Center);
        }
        return changed;
    }
    // A count of any size (issue #36: the editor has no top): [-] value [+],
    // or typed - digits, as many as wanted, or a power and what is added or
    // taken away (2^65536-1, 10^100+7). At least 1.
    bool countStepper(Rectangle r, const std::string& label, Count& v) {
        gfx::text(FontId::Ui, label, r.x, r.y + (r.height - 18) * 0.5f, 18, dim());
        Rectangle minus, mid, plus;
        stepperParts(r, minus, mid, plus);
        bool changed = false;
        const bool shift = in && (in->isDown(KEY_LEFT_SHIFT) || in->isDown(KEY_RIGHT_SHIFT));
        const Count s(shift ? 10 : 1);
        auto down = [&] {
            v = v > s ? v - s : Count(1);
            changed = true;
        };
        if (stepButton(minus, false)) down();
        if (stepButton(plus, true)) {
            v += s;
            changed = true;
        }
        const std::string id = "cnt:" + label + "@" + std::to_string(int(r.x)) + "," + std::to_string(int(r.y));
        auto commit = [&] {
            Count c;
            if (Count::parseExpr(numText, c) && !c.isZero()) {  // digits, or 2^65536-1, 10^100...
                v = c;
                changed = true;
            }
        };
        if (numId == id && focus != id) {  // left by a click elsewhere: keep what was typed
            commit();
            numId.clear();
        }
        if (hover(mid) && click && focus != id) {
            focus = numId = id;
            numText.clear();
            used = true;
            if (platform::textBoxes() && platform::askText(i18n::trText(label.empty() ? "Value" : label), v.str())) askId = id;
        }
        if (askId == id) {
            std::string t;
            const platform::TextAsk st = platform::textStatus(&t);
            if (st != platform::TextAsk::Asking) {
                if (st == platform::TextAsk::Done) {
                    numText.clear();
                    for (char c : t)
                        if ((c >= '0' && c <= '9') || c == '^' || c == '+' || c == '-') numText += c;
                    commit();
                }
                focus.clear();
                numId.clear();
                askId.clear();
                platform::resetText();
            }
        }
        const bool typing = focus == id && askId != id;
        if (focus != id && editId == id) editId.clear();
        if (typing && in) {
            if (in->pressed(KEY_ESCAPE)) {
                focus.clear();
                numId.clear();
            } else if (in->pressed(KEY_ENTER) || in->pressed(KEY_KP_ENTER) || in->pressed(KEY_TAB)) {
                commit();
                focus.clear();
                numId.clear();
            }
        }
        if (hover(mid) && wheel != 0 && !typing) {
            if (wheel > 0) {
                v += s;
                changed = true;
            } else {
                down();
            }
            used = true;
        }
        field(mid, typing, false);
        // Typed digits scroll to the cursor (issue #194); a count shows its
        // first digits and its power of ten when it has more than fit.
        if (typing && focus == id) {
            editLine(id, mid, numText, false, [](char32_t c) { return (c >= '0' && c <= '9') || c == '^' || c == '+' || c == '-'; });
        } else {
            gfx::text(FontId::Ui, v.shown(8, 0), mid.x + mid.width * 0.5f, r.y + (r.height - 18) * 0.5f, 18, fieldInk(), Align::Center);
        }
        return changed;
    }
    std::string numId, numText;  // the number box being typed into, and what was typed
    std::string askId;           // phones: the field whose system text box is open
    bool commitNumber(double& v) {
        char* end = nullptr;
        const double d = std::strtod(numText.c_str(), &end);
        if (numText.empty() || end == numText.c_str() || !std::isfinite(d)) return false;
        v = d;
        return true;
    }
    // A text field: click to type, ENTER or a click elsewhere to finish.
    // A number typed in full (issue #114: a note's exact time, any number of
    // decimals): `shown` while not typed into; a click starts typing it over.
    // Enter, Tab or a click elsewhere hands what was typed to `typed` (true);
    // Escape drops it. The end shows when it is longer than the box.
    bool exactField(Rectangle r, const std::string& label, const std::string& shown, std::string& typed, float labelW = 92) {
        gfx::text(FontId::Ui, label, r.x, r.y + (r.height - 18) * 0.5f, 18, dim());
        const Rectangle f{r.x + labelW, r.y, r.width - labelW, r.height};
        const std::string id = "exact:" + label + "@" + std::to_string(int(r.x)) + "," + std::to_string(int(r.y));
        bool done = false;
        if (numId == id && focus != id) {  // left by a click elsewhere: keep what was typed
            typed = numText;
            done = true;
            numId.clear();
        }
        const bool h = hover(f);
        if (h && click && focus != id) {
            focus = numId = id;
            numText = shown;
            used = true;
            if (platform::textBoxes() && platform::askText(i18n::trText(label), shown)) askId = id;
        }
        if (askId == id) {
            std::string t;
            const platform::TextAsk st = platform::textStatus(&t);
            if (st != platform::TextAsk::Asking) {
                if (st == platform::TextAsk::Done) {
                    typed = t;
                    done = true;
                }
                focus.clear();
                numId.clear();
                askId.clear();
                platform::resetText();
            }
        }
        const bool on = focus == id && askId != id;
        if (focus != id && editId == id) editId.clear();
        if (on && in) {
            if (in->pressed(KEY_ESCAPE)) {
                focus.clear();
                numId.clear();
            } else if (in->pressed(KEY_ENTER) || in->pressed(KEY_KP_ENTER) || in->pressed(KEY_TAB)) {
                typed = numText;
                done = true;
                focus.clear();
                numId.clear();
            }
        }
        field(f, on, h);
        if (on && focus == id) {
            editLine(id, f, numText, true, numberLetter);  // all of it chosen at first (issue #194)
        } else {
            scissor({f.x + 4, f.y, f.width - 8, f.height});
            const i18n::Untranslated asTyped;  // digits
            const float tw = gfx::measure(FontId::Ui, shown, 18).x;
            gfx::text(FontId::Ui, shown, std::min(f.x + 6, f.x + f.width - 8 - tw), f.y + (f.height - 18) * 0.5f, 18, fieldInk());
            unscissor();
        }
        return done;
    }
    bool text(const std::string& id, Rectangle r, const std::string& label, std::string& s, float labelW = 92) {
        float fx = r.x;
        if (!label.empty()) {
            gfx::text(FontId::Ui, label, r.x, r.y + (r.height - 18) * 0.5f, 18, dim());
            fx = r.x + labelW;
        }
        const Rectangle f{fx, r.y, r.x + r.width - fx, r.height};
        const bool h = hover(f);
        bool changed = false;
        if (h && click && focus != id) {
            focus = id;
            used = true;
            // Phones (and Options > System text box): the system's text box (issues #36 and #193).
            if (platform::textBoxes() && platform::askText(i18n::trText(label.empty() ? "Text" : label), s)) askId = id;
        } else if (h && click) {
            used = true;  // a click in the field typed into: the cursor goes there (editLine)
        }
        if (askId == id) {
            std::string t;
            const platform::TextAsk st = platform::textStatus(&t);
            if (st != platform::TextAsk::Asking) {
                if (st == platform::TextAsk::Done && t != s) {
                    s = t;
                    changed = true;
                }
                focus.clear();
                askId.clear();
                platform::resetText();
            }
        }
        const bool on = focus == id && askId != id;
        if (focus != id && editId == id) editId.clear();
        field(f, on, h);
        if (on) {
            // The cursor, the selection and the clipboard (issue #194).
            changed = editLine(id, f, s, false) || changed;
            if (in && (in->pressed(KEY_ENTER) || in->pressed(KEY_KP_ENTER) || in->pressed(KEY_TAB))) focus.clear();
        } else {
            scissor({f.x + 4, f.y, f.width - 8, f.height});
            const i18n::Untranslated asTyped;  // what the player typed, as typed
            const float tw = gfx::measure(FontId::Ui, s, 18).x;
            gfx::text(FontId::Ui, s, std::min(f.x + 6, f.x + f.width - 8 - tw), f.y + (f.height - 18) * 0.5f, 18, fieldInk());
            unscissor();
        }
        return changed;
    }
    // label  [option  v]   A click opens the list (wheel to scroll it); a click
    // on an item picks it. True on the frame after a new pick.
    bool dropdown(const std::string& id, Rectangle r, const std::string& label, const std::vector<std::string>& opts, int& idx,
                  float labelW = 92) {
        if (opts.empty()) return false;
        bool changed = false;
        if (dropChanged == id) {  // picked in the list last frame
            dropChanged.clear();
            idx = dropPicked;
            changed = true;
        }
        gfx::text(FontId::Ui, label, r.x, r.y + (r.height - 18) * 0.5f, 18, dim());
        const Rectangle f{r.x + labelW, r.y, r.width - labelW, r.height};
        idx = clampv(idx, 0, int(opts.size()) - 1);
        const bool open = dropId == id;
        const bool h = hover(f);
        field(f, open, h);
        const std::string& o = opts[size_t(idx)];
        const float bw = ps() ? f.height : 30;  // PsychUIDropDownMenu's button at the right
        scissor({f.x + 4, f.y, f.width - bw - 4, f.height});
        gfx::text(FontId::Ui, o.empty() ? "(normal)" : o, f.x + 8, f.y + (f.height - 18) * 0.5f, 18, fieldInk());
        unscissor();
        if (ps()) psDropButton({f.x + f.width - bw, f.y, bw, f.height}, open);
        else gfx::text(FontId::Ui, open ? "^" : "v", f.x + f.width - 14, f.y + (f.height - 18) * 0.5f, 18, kAccent, Align::Center);
        if (h && click) {
            used = true;
            focus.clear();
            if (open) {
                dropId.clear();
            } else {
                dropId = id;
                dropOpts = opts;
                dropCur = idx;
                dropJustOpened = true;
                dropMenu = false;
                dropRows = kDropRows;
                const int rows = std::min(kDropRows, int(opts.size()));
                const float rh = 24, listH = rows * rh + 6;
                const float below = f.y + f.height + 2;
                dropRect = {f.x, below + listH <= gfx::H - 8 ? below : std::max(8.0f, f.y - 2 - listH), f.width, listH};
                dropScroll = float(std::clamp(idx - rows / 2, 0, int(opts.size()) - rows));
            }
        }
        return changed;
    }
    // A menu bar's button: a click opens its items ("-" a line between
    // groups; "[x] " or "[ ] " first: a ticked or unticked item; "\t" puts
    // a shortcut on the right). While one menu is open, going over another
    // opens that one. The item picked comes back the frame after (-1: none).
    int menu(const std::string& id, Rectangle r, const std::string& label, const std::vector<std::string>& items, float listW = 300) {
        const int picked = listPicked(id);
        const bool open = dropId == id;
        const bool h = CheckCollisionPointRec(mouse, r) && (!clipOn || CheckCollisionPointRec(mouse, clip));
        if (ps()) {  // Psych's File, Edit and View: the tabs of a box
            tabFace(r, open, h, label);
        } else {
            box(r, open, h);
            gfx::text(FontId::Ui, label, r.x + r.width * 0.5f, r.y + (r.height - 18) * 0.5f, 18, kPfInk, Align::Center);
        }
        const bool switchTo = h && !open && dropMenu && !dropId.empty();
        if ((h && click) || switchTo) {
            used = used || click;
            focus.clear();
            if (open) dropId.clear();
            else openList(id, {r.x, r.y + r.height + 2, listW, 0}, items, true);
        }
        return picked;
    }
    // Opens a list under `at` (a menu's, or one an action opens: the autosaves to choose from).
    void openList(const std::string& id, Rectangle at, const std::vector<std::string>& items, bool menuStyle) {
        if (items.empty()) return;
        dropId = id;
        dropOpts = items;
        dropCur = -1;
        dropMenu = menuStyle;
        dropJustOpened = true;
        dropRows = std::min(menuStyle ? 26 : kDropRows, int(items.size()));
        const float listH = dropRows * 24.0f + 6;
        dropRect = {at.x, std::max(4.0f, std::min(at.y, gfx::H - 8 - listH)), at.width, listH};
        dropScroll = 0;
    }
    // The item picked in the list `id` last frame (-1: none).
    int listPicked(const std::string& id) {
        if (dropChanged != id) return -1;
        dropChanged.clear();
        return dropPicked;
    }
    // Draws the open list (after the rest of the panel) and handles its clicks.
    void overlays() {
        if (dropId.empty()) return;
        const int n = int(dropOpts.size()), rows = std::min(dropRows, n);
        const bool over = CheckCollisionPointRec(mouse, dropRect);
        if (over && wheel != 0) dropScroll = std::clamp(dropScroll - wheel * 3, 0.0f, float(std::max(0, n - rows)));
        const bool p = ps();
        if (p) {  // Psych's lists: white items (a menu's grey buttons) in a black frame
            DrawRectangleRec({dropRect.x - 1, dropRect.y - 1, dropRect.width + 2, dropRect.height + 2}, BLACK);
            DrawRectangleRec(dropRect, dropMenu ? Color{20, 20, 20, 255} : WHITE);
        } else {
            DrawRectangleRec({dropRect.x - 2, dropRect.y - 2, dropRect.width + 4, dropRect.height + 4}, Color{6, 4, 12, 255});
            DrawRectangleLinesEx(dropRect, 1.5f, kAccent);
        }
        const float rh = 24;
        const int first = int(dropScroll);
        for (int k = 0; k < rows && first + k < n; ++k) {
            const int i = first + k;
            const Rectangle it{dropRect.x + 3, dropRect.y + 3 + k * rh, dropRect.width - 6, rh};
            const std::string& o = dropOpts[size_t(i)];
            if (dropMenu && o == "-") {  // a line between groups
                DrawRectangleRec({it.x + 6, it.y + rh * 0.5f - 0.5f, it.width - 12, 1}, p ? kPsDark : Color{110, 92, 150, 200});
                continue;
            }
            const bool h = CheckCollisionPointRec(mouse, it);
            // Psych: a menu's items are grey buttons going white under the
            // mouse; a list's white, blue under it (the one shown light grey).
            Color txt = kPfInk, keyC = kPfDim;
            if (p) {
                const Rectangle row{it.x - 2, it.y + 0.5f, it.width + 4, rh - 1};
                if (dropMenu) DrawRectangleRec(row, held(h) ? BLACK : h ? WHITE : kPsGrey);
                else if (h) DrawRectangleRec(row, kPsPick);
                else if (i == dropCur) DrawRectangleRec(row, Color{214, 214, 214, 255});
                txt = dropMenu ? (held(h) ? WHITE : BLACK) : h ? WHITE : BLACK;
                keyC = dropMenu && !held(h) ? Color{60, 60, 60, 255} : Color{230, 230, 230, 255};
            } else if (i == dropCur || h) {
                DrawRectangleRec(it, i == dropCur ? Color{90, 66, 140, 255} : Color{58, 44, 88, 255});
            }
            if (dropMenu) {
                std::string label = o, keys;
                float tx = it.x + 8;
                if (label.rfind("[x] ", 0) == 0 || label.rfind("[ ] ", 0) == 0) {
                    const Rectangle b{it.x + 6, it.y + 4, 16, 16};
                    if (p) {
                        psCheckBox(b, label[1] == 'x');
                    } else {
                        DrawRectangleRoundedLinesEx(b, 0.25f, 4, 1.5f, Color{150, 130, 200, 230});
                        if (label[1] == 'x') DrawRectangleRounded({b.x + 4, b.y + 4, 8, 8}, 0.3f, 4, kAccent);
                    }
                    label.erase(0, 4);
                    tx = it.x + 30;
                }
                if (const size_t tab = label.find('\t'); tab != std::string::npos) {
                    keys = label.substr(tab + 1);
                    label.erase(tab);
                }
                gfx::text(FontId::Ui, label, tx, it.y + 3, 18, txt);
                if (!keys.empty()) gfx::text(FontId::Ui, keys, it.x + it.width - 8, it.y + 5, 15, keyC, Align::Right);
            } else {
                gfx::text(FontId::Ui, o.empty() ? "(normal)" : o, it.x + 6, it.y + 3, 18, txt);
            }
            if (h && click) {
                dropPicked = i;
                dropChanged = dropId;
                dropId.clear();
                used = true;
                return;
            }
        }
        if (n > rows) {  // where the list is
            const float bh = dropRect.height * rows / n, by = dropRect.y + (dropRect.height - bh) * (dropScroll / float(n - rows));
            DrawRectangleRec({dropRect.x + dropRect.width - 5, by, 3, bh}, p ? kPsDark : kPfDim);
        }
        if (over && click) used = true;
        if ((click && !over && !dropJustOpened) || (in && in->pressed(KEY_ESCAPE))) {
            if (dropMenu && click) used = true;  // the click that closes a menu does nothing else
            dropId.clear();
        }
        dropJustOpened = false;
    }

    // label  < option >   (click the arrows, or the wheel over it)
    bool choice(Rectangle r, const std::string& label, const std::vector<std::string>& opts, int& idx, float labelW = 92) {
        if (opts.empty()) return false;
        gfx::text(FontId::Ui, label, r.x, r.y + (r.height - 18) * 0.5f, 18, dim());
        const float x0 = r.x + labelW, bw = 28;
        const Rectangle prev{x0, r.y, bw, r.height}, next{r.x + r.width - bw, r.y, bw, r.height};
        const Rectangle mid{x0 + bw + 2, r.y, r.width - labelW - 2 * bw - 4, r.height};
        const int n = int(opts.size());
        int d = 0;
        if (button(prev, "<")) d = -1;
        if (button(next, ">")) d = 1;
        if (hover(mid) && wheel != 0) {
            d = wheel > 0 ? -1 : 1;
            used = true;
        }
        if (d) idx = ((idx + d) % n + n) % n;
        idx = clampv(idx, 0, n - 1);
        field(mid, false, false);
        const std::string& o = opts[size_t(idx)];
        gfx::text(FontId::Ui, o.empty() ? "(normal)" : o, mid.x + mid.width * 0.5f, r.y + (r.height - 18) * 0.5f, 18, fieldInk(),
                  Align::Center);
        return d != 0;
    }
};

}  // namespace gh::edui
