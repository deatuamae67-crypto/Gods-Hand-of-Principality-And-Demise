// Pulseforge Rewrite. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

// A line of text being typed (issue #194): a cursor anywhere in it, a
// selection, and the keys and the mouse of a text box - LEFT / RIGHT (CTRL:
// a word at a time; SHIFT: selecting), HOME / END, BACKSPACE / DELETE (held:
// again and again; CTRL: a word), CTRL+A all of it, CTRL+C / CTRL+X / CTRL+V
// the clipboard; a click puts the cursor there, a drag selects, a double
// click selects a word. Every text box of the game types through one: the
// chart editor's and the other editors' fields, the searches, the options'
// texts, the modifiers' values.
#pragma once

#include <cstddef>
#include <functional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "gfx.hpp"
#include "raylib.h"

namespace gh {

class Input;

class LineEdit {
public:
    // Which letters it takes (a number's: digits and signs); all by default.
    using Accept = std::function<bool(char32_t)>;
    // How wide a piece of the text is drawn, and drawing it at (x, y).
    using Width = std::function<float(const std::string&)>;
    using Draw = std::function<void(const std::string&, float, float)>;
    // Lines of a wrapped text: [first, end) of its bytes.
    using Lines = std::vector<std::pair<size_t, size_t>>;

    std::string text;

    // A new text, the cursor at its end (selectAll: all of it selected,
    // so the first letter typed replaces it).
    void set(std::string t, bool selectAll = false);
    void selectAll() {
        anchor_ = 0;
        cursor_ = text.size();
    }
    size_t cursor() const { return cursor_; }
    bool hasSelection() const { return cursor_ != anchor_; }
    size_t selStart() const { return cursor_ < anchor_ ? cursor_ : anchor_; }
    size_t selEnd() const { return cursor_ < anchor_ ? anchor_ : cursor_; }
    // What is typed or pasted goes where the cursor is, over the selection.
    void insert(std::string_view s);
    // The keys of this frame; true when the text changed. maxBytes: the
    // most it holds (0: any length).
    bool keys(const Input& in, const Accept& accept = {}, size_t maxBytes = 0);
    // The mouse over the box (`box`, its text drawn from `textX` - the
    // scroll is taken off here): a press in it puts the cursor there (SHIFT:
    // selects to there), holding it down selects, a double click selects a
    // word. `pressed` and `down` are the left button's this frame.
    void mouse(Vector2 at, bool pressed, bool down, Rectangle box, float textX, const Width& width);
    // The mouse, over where it was drawn last (not drawn yet: nothing).
    void mouseDrawn(const Input& in);
    // The mouse over a box drawn some other way: indexAt says which byte
    // of the text a point is at.
    void mouseWith(Vector2 at, bool pressed, bool down, Rectangle box, const std::function<size_t(Vector2)>& indexAt);
    // The byte of [from, to) nearest to x past `from`'s left edge.
    size_t indexIn(size_t from, size_t to, float x, const Width& width) const;
    bool dragging() const { return dragging_; }

    // Drawing: the scroll that keeps the cursor in a box `room` wide, and
    // where the text starts drawn from `x` (the scroll taken off).
    float scrolledX(float x, float room, const Width& width) const;
    // The selection's band and the cursor (blinking), the text drawn from `textX`.
    void drawMarks(float textX, float y, float h, const Width& width, Color selection, Color caret) const;
    // On one line from x, scrolled to keep the cursor within `room`, at y
    // (h: the letters' height): the selection, the text, the cursor. As
    // typed: not translated.
    void drawWith(const Width& width, const Draw& draw, float x, float y, float h, float room, Color caret,
                  Color selection = {70, 140, 255, 130}) const;
    // In the game's letters (gfx::text).
    void drawText(gfx::FontId f, float x, float y, float size, float room, Color ink, float outline = 0,
                  Color outlineColor = {10, 6, 18, 255}, Color selection = {70, 140, 255, 130}) const;
    // The text in lines no wider than `room`, cut between letters.
    Lines wrap(const Width& width, float room) const;
    // Those lines from (x, y), `lineH` apart: the selection, the text, the cursor.
    void drawLines(const Lines& lines, const Width& width, const Draw& draw, float x, float y, float h, float lineH, Color caret,
                   Color selection = {70, 140, 255, 130}) const;

private:
    size_t prevLetter(size_t at) const;
    size_t nextLetter(size_t at) const;
    size_t prevWord(size_t at) const;
    size_t nextWord(size_t at) const;
    void erase(size_t from, size_t to);
    bool repeat(const Input& in, int key);

    size_t cursor_ = 0, anchor_ = 0;
    mutable float scroll_ = 0;
    bool dragging_ = false;
    double lastClick_ = -10;
    float lastClickX_ = -1000;
    int heldKey_ = 0;
    double nextRepeat_ = 0;
    // Where it was drawn last, for mouseDrawn: one line from drawnX_, or
    // lines_ from (drawnX_, drawnY_) lineH_ apart.
    mutable bool drawn_ = false, wrapped_ = false;
    mutable Width drawnWidth_;
    mutable float drawnX_ = 0, drawnY_ = 0, lineH_ = 0;
    mutable Rectangle drawnBox_{};
    mutable Lines lines_;
};

}  // namespace gh
