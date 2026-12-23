// Pulseforge Rewrite. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

// A line of text being typed, its cursor, selection and clipboard (issue
// #194): see line_edit.hpp.
#include "line_edit.hpp"

#include <algorithm>
#include <cmath>

#include "i18n.hpp"
#include "input.hpp"

namespace gh {

namespace {

bool contByte(unsigned char b) { return (b & 0xC0) == 0x80; }

void putUtf8(std::string& out, char32_t c) {
    if (c < 0x80) {
        out += char(c);
    } else if (c < 0x800) {
        out += char(0xC0 | (c >> 6));
        out += char(0x80 | (c & 0x3F));
    } else if (c < 0x10000) {
        out += char(0xE0 | (c >> 12));
        out += char(0x80 | ((c >> 6) & 0x3F));
        out += char(0x80 | (c & 0x3F));
    } else {
        out += char(0xF0 | (c >> 18));
        out += char(0x80 | ((c >> 12) & 0x3F));
        out += char(0x80 | ((c >> 6) & 0x3F));
        out += char(0x80 | (c & 0x3F));
    }
}

// The letters of a UTF-8 text (a broken byte stands for itself).
template <class F>
void eachLetter(std::string_view s, F&& f) {
    for (size_t i = 0; i < s.size();) {
        const unsigned char b = static_cast<unsigned char>(s[i]);
        size_t n = b >= 0xF0 ? 4 : b >= 0xE0 ? 3 : b >= 0xC0 ? 2 : 1;
        if (i + n > s.size()) n = 1;
        char32_t c = n == 1 ? char32_t(b) : char32_t(b & (0xFF >> (n + 1)));
        for (size_t k = 1; k < n; ++k) c = (c << 6) | char32_t(static_cast<unsigned char>(s[i + k]) & 0x3F);
        f(c, s.substr(i, n));
        i += n;
    }
}

bool spaceAt(const std::string& t, size_t i) { return i < t.size() && (t[i] == ' ' || t[i] == '\t'); }

constexpr Color kNoColor{0, 0, 0, 0};

}  // namespace

void LineEdit::set(std::string t, bool all) {
    text = std::move(t);
    cursor_ = anchor_ = text.size();
    scroll_ = 0;
    dragging_ = false;
    if (all) selectAll();
}

size_t LineEdit::prevLetter(size_t at) const {
    if (at == 0) return 0;
    --at;
    while (at > 0 && contByte(static_cast<unsigned char>(text[at]))) --at;
    return at;
}

size_t LineEdit::nextLetter(size_t at) const {
    if (at >= text.size()) return text.size();
    ++at;
    while (at < text.size() && contByte(static_cast<unsigned char>(text[at]))) ++at;
    return at;
}

// A word: the letters between spaces (the spaces before it go with it).
size_t LineEdit::prevWord(size_t at) const {
    while (at > 0 && spaceAt(text, at - 1)) --at;
    while (at > 0 && !spaceAt(text, at - 1)) at = prevLetter(at);
    return at;
}

size_t LineEdit::nextWord(size_t at) const {
    while (at < text.size() && !spaceAt(text, at)) at = nextLetter(at);
    while (at < text.size() && spaceAt(text, at)) ++at;
    return at;
}

void LineEdit::erase(size_t from, size_t to) {
    from = std::min(from, text.size());
    to = std::min(to, text.size());
    if (to <= from) return;
    text.erase(from, to - from);
    cursor_ = anchor_ = from;
}

void LineEdit::insert(std::string_view s) {
    cursor_ = std::min(cursor_, text.size());
    anchor_ = std::min(anchor_, text.size());
    const size_t a = selStart();
    erase(a, selEnd());
    text.insert(a, s.data(), s.size());
    cursor_ = anchor_ = a + s.size();
}

bool LineEdit::repeat(const Input& in, int key) {
    const double now = GetTime();
    if (in.pressed(key)) {
        heldKey_ = key;
        nextRepeat_ = now + 0.45;  // held: again after a moment, then quickly
        return true;
    }
    if (heldKey_ == key) {
        if (!in.isDown(key)) {
            heldKey_ = 0;
        } else if (now >= nextRepeat_) {
            nextRepeat_ = now + 0.035;
            return true;
        }
    }
    return false;
}

bool LineEdit::keys(const Input& in, const Accept& accept, size_t maxBytes) {
    cursor_ = std::min(cursor_, text.size());
    anchor_ = std::min(anchor_, text.size());
    const std::string before = text;
    const bool shift = in.isDown(KEY_LEFT_SHIFT) || in.isDown(KEY_RIGHT_SHIFT);
    const bool alt = in.isDown(KEY_LEFT_ALT) || in.isDown(KEY_RIGHT_ALT);
    // CTRL, not with ALT (AltGr is both: its letters type).
    const bool ctrl = (in.isDown(KEY_LEFT_CONTROL) || in.isDown(KEY_RIGHT_CONTROL)) && !alt;
    // What goes in: the letters it takes, as long as there is room.
    auto put = [&](std::string_view s) {
        std::string ok;
        eachLetter(s, [&](char32_t c, std::string_view bytes) {
            if (c < 32 || c == 127 || (accept && !accept(c))) return;
            ok.append(bytes.data(), bytes.size());
        });
        if (ok.empty()) return;
        if (maxBytes) {
            const size_t kept = text.size() - (selEnd() - selStart());
            const size_t room = maxBytes > kept ? maxBytes - kept : 0;
            if (ok.size() > room) {
                size_t cut = room;
                while (cut > 0 && contByte(static_cast<unsigned char>(ok[cut]))) --cut;
                ok.resize(cut);
            }
            if (ok.empty()) return;
        }
        insert(ok);
    };
    if (ctrl && in.pressed(KEY_A)) selectAll();
    if (ctrl && (in.pressed(KEY_C) || in.pressed(KEY_X)) && hasSelection()) {
        SetClipboardText(text.substr(selStart(), selEnd() - selStart()).c_str());
        if (in.pressed(KEY_X)) erase(selStart(), selEnd());
    }
    if (ctrl && in.pressed(KEY_V)) {
        if (const char* clip = GetClipboardText()) {
            std::string s = clip;
            for (char& c : s)
                if (c == '\n' || c == '\r' || c == '\t') c = ' ';  // one line: its breaks as spaces
            put(s);
        }
    }
    {
        std::string typed;
        for (char32_t c : in.typed())
            if (c <= 0x10FFFF && !(c >= 0xD800 && c <= 0xDFFF)) putUtf8(typed, c);  // whole letters only
        if (!typed.empty() && !ctrl) put(typed);
    }
    auto moveTo = [&](size_t at) {
        cursor_ = at;
        if (!shift) anchor_ = at;
    };
    if (in.arrowLeft()) {
        if (hasSelection() && !shift) moveTo(selStart());
        else moveTo(ctrl ? prevWord(cursor_) : prevLetter(cursor_));
    }
    if (in.arrowRight()) {
        if (hasSelection() && !shift) moveTo(selEnd());
        else moveTo(ctrl ? nextWord(cursor_) : nextLetter(cursor_));
    }
    if (in.pressed(KEY_HOME)) moveTo(0);
    if (in.pressed(KEY_END)) moveTo(text.size());
    if (repeat(in, KEY_BACKSPACE)) {
        if (hasSelection()) erase(selStart(), selEnd());
        else if (cursor_ > 0) erase(ctrl ? prevWord(cursor_) : prevLetter(cursor_), cursor_);
    }
    if (repeat(in, KEY_DELETE)) {
        if (hasSelection()) erase(selStart(), selEnd());
        else if (cursor_ < text.size()) erase(cursor_, ctrl ? nextWord(cursor_) : nextLetter(cursor_));
    }
    return text != before;
}

size_t LineEdit::indexIn(size_t from, size_t to, float x, const Width& width) const {
    to = std::min(to, text.size());
    size_t pos = std::min(from, to);
    float w = 0;
    while (pos < to) {
        const size_t q = std::min(nextLetter(pos), to);
        const float wq = width(text.substr(from, q - from));
        if (x < (w + wq) * 0.5f) return pos;
        pos = q;
        w = wq;
    }
    return to;
}

void LineEdit::mouseWith(Vector2 at, bool pressed, bool down, Rectangle box, const std::function<size_t(Vector2)>& indexAt) {
    cursor_ = std::min(cursor_, text.size());
    anchor_ = std::min(anchor_, text.size());
    if (pressed && CheckCollisionPointRec(at, box)) {
        const double now = GetTime();
        const size_t i = std::min(indexAt(at), text.size());
        if (now - lastClick_ < 0.35 && std::fabs(at.x - lastClickX_) < 6) {  // a double click: the word there
            size_t a = i, b = i;
            while (a > 0 && !spaceAt(text, a - 1)) a = prevLetter(a);
            while (b < text.size() && !spaceAt(text, b)) b = nextLetter(b);
            anchor_ = a;
            cursor_ = b;
            dragging_ = false;
            lastClick_ = -10;
            return;
        }
        cursor_ = i;
        if (!(IsKeyDown(KEY_LEFT_SHIFT) || IsKeyDown(KEY_RIGHT_SHIFT))) anchor_ = i;
        dragging_ = true;
        lastClick_ = now;
        lastClickX_ = at.x;
    } else if (dragging_ && down) {
        cursor_ = std::min(indexAt(at), text.size());
    }
    if (!down) dragging_ = false;
}

void LineEdit::mouse(Vector2 at, bool pressed, bool down, Rectangle box, float textX, const Width& width) {
    mouseWith(at, pressed, down, box, [&](Vector2 p) { return indexIn(0, text.size(), p.x - textX, width); });
}

void LineEdit::mouseDrawn(const Input& in) {
    if (!drawn_ || !drawnWidth_) return;
    const i18n::Untranslated asTyped;  // measured as drawn
    const Vector2 at = gfx::toCanvas(GetMousePosition());
    const bool pressed = in.mousePressed(MOUSE_BUTTON_LEFT), down = IsMouseButtonDown(MOUSE_BUTTON_LEFT);
    if (!wrapped_) {
        mouse(at, pressed, down, drawnBox_, drawnX_, drawnWidth_);
        return;
    }
    mouseWith(at, pressed, down, drawnBox_, [&](Vector2 p) -> size_t {
        if (lines_.empty()) return 0;
        const int k = std::clamp(int(std::floor((p.y - drawnY_) / std::max(1.0f, lineH_))), 0, int(lines_.size()) - 1);
        const auto [b, e] = lines_[size_t(k)];
        return indexIn(b, e, p.x - drawnX_, drawnWidth_);
    });
}

float LineEdit::scrolledX(float x, float room, const Width& width) const {
    const float total = width(text);
    if (total <= room - 2) {
        scroll_ = 0;
        return x;
    }
    const float caret = width(text.substr(0, std::min(cursor_, text.size())));
    if (caret - scroll_ > room - 2) scroll_ = caret - room + 2;
    if (caret - scroll_ < 0) scroll_ = caret;
    scroll_ = std::clamp(scroll_, 0.0f, std::max(0.0f, total - room + 2));
    return x - scroll_;
}

void LineEdit::drawMarks(float textX, float y, float h, const Width& width, Color selection, Color caret) const {
    const size_t c = std::min(cursor_, text.size());
    if (hasSelection() && selection.a > 0) {
        const float x0 = textX + width(text.substr(0, std::min(selStart(), text.size())));
        const float x1 = textX + width(text.substr(0, std::min(selEnd(), text.size())));
        DrawRectangleRec({x0, y, x1 - x0, h}, selection);
    }
    if (caret.a > 0 && (std::fmod(GetTime(), 1.0) < 0.5 || dragging_)) DrawRectangleRec({textX + width(text.substr(0, c)) - 1, y, 2, h}, caret);
}

void LineEdit::drawWith(const Width& width, const Draw& draw, float x, float y, float h, float room, Color caret, Color selection) const {
    const i18n::Untranslated asTyped;  // what the player typed, as typed
    const float tx = scrolledX(x, room, width);
    const bool scrolled = tx != x || width(text) > room;
    if (scrolled) {  // only the part in the box shows
        const Vector2 o = gfx::canvasOrigin();
        const float cs = gfx::canvasScale();
        BeginScissorMode(int(o.x + (x - 2) * cs), int(o.y + (y - 4) * cs), int((room + 6) * cs), int((h + 10) * cs));
    }
    drawMarks(tx, y - 1, h + 2, width, selection, kNoColor);
    draw(text, tx, y);
    drawMarks(tx, y - 1, h + 2, width, kNoColor, caret);
    if (scrolled) EndScissorMode();
    drawn_ = true;
    wrapped_ = false;
    drawnWidth_ = width;
    drawnX_ = tx;
    drawnBox_ = {x - 6, y - 6, room + 12, h + 12};
}

void LineEdit::drawText(gfx::FontId f, float x, float y, float size, float room, Color ink, float outline, Color outlineColor,
                        Color selection) const {
    drawWith([f, size](const std::string& t) { return gfx::measure(f, t, size).x; },
             [=](const std::string& t, float px, float py) { gfx::text(f, t, px, py, size, ink, gfx::Align::Left, outline, outlineColor); },
             x, y, size, room, ink, selection);
}

LineEdit::Lines LineEdit::wrap(const Width& width, float room) const {
    const i18n::Untranslated asTyped;
    Lines lines;
    size_t b = 0;
    for (size_t i = 0; i < text.size();) {
        const size_t q = nextLetter(i);
        if (i > b && width(text.substr(b, q - b)) > room) {
            lines.emplace_back(b, i);
            b = i;
        }
        i = q;
    }
    lines.emplace_back(b, text.size());
    return lines;
}

void LineEdit::drawLines(const Lines& lines, const Width& width, const Draw& draw, float x, float y, float h, float lineH, Color caret,
                         Color selection) const {
    const i18n::Untranslated asTyped;
    const size_t c = std::min(cursor_, text.size());
    const bool blinkOn = std::fmod(GetTime(), 1.0) < 0.5 || dragging_;
    for (size_t k = 0; k < lines.size(); ++k) {
        const auto [b, e] = lines[k];
        const float ly = y + lineH * float(k);
        const size_t s0 = std::max(selStart(), b), s1 = std::min(selEnd(), e);
        if (hasSelection() && s1 > s0) {
            const float x0 = x + width(text.substr(b, s0 - b)), x1 = x + width(text.substr(b, s1 - b));
            DrawRectangleRec({x0, ly - 1, x1 - x0, h + 2}, selection);
        }
        draw(text.substr(b, e - b), x, ly);
        // The cursor where a line is cut shows at the start of the next one.
        if (blinkOn && c >= b && (c < e || (c == e && k + 1 == lines.size())))
            DrawRectangleRec({x + width(text.substr(b, c - b)) - 1, ly - 1, 2, h + 2}, caret);
    }
    float wMax = 0;
    for (const auto& [b, e] : lines) wMax = std::max(wMax, width(text.substr(b, e - b)));
    drawn_ = true;
    wrapped_ = true;
    drawnWidth_ = width;
    drawnX_ = x;
    drawnY_ = y;
    lineH_ = lineH;
    lines_ = lines;
    drawnBox_ = {x - 10, y - 10, std::max(wMax, 200.0f) + 400, lineH * float(lines.size()) + 20};
}

}  // namespace gh
