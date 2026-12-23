// Pulseforge Rewrite. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

// The Game Modifiers (issue #104): Freeplay's (TAB), as Psych's and JS
// Engine's gameplay changers, and the pause menu's in a song (issue #190, as
// JS Engine's). The arrows go from each row's least to its most; ENTER on a
// number types one, which may go past the most. Each change goes into
// app().mods and is kept (Settings' mod* values) for the next start.
#pragma once

#include <string>

#include "line_edit.hpp"

namespace gh {

class ModifiersPanel {
public:
    enum Row {
        kRate, kBotplay, kPractice, kMirror, kScrollType, kScrollValue, kNoMult, kDrain, kDrainLevel, kDenpa,
        kHealthGain, kHealthLoss, kInstakill, kBothSides, kJacks, kPerHit, kSpeedChanges, kRows
    };
    // In a song (issue #190): its hints say which rows start the song again
    // once the panel closes (the chart, the side or the speed of the song
    // change; scrollRestarts: the scroll speed's rows too - a chart played
    // page by page reads ahead as far as its speed shows) and which change
    // it at once.
    void setInSong(bool inSong, bool scrollRestarts = false) {
        inSong_ = inSong;
        scrollRestarts_ = scrollRestarts;
    }
    bool open() const { return open_; }
    void show() { open_ = true; }
    void hide() {
        open_ = false;
        typing_ = false;
    }
    // A value is being typed (the keys type it).
    bool typing() const { return typing_ || asking_ >= 0; }
    // The keys while it is open: BACK or TAB closes it.
    void update();
    void draw();
    // Whether a change of `row` starts the song again (in a song).
    bool restarts(int row) const;
    // app().mods kept in Settings and saved.
    static void save();

private:
    void typed(int row, const std::string& text);
    std::string rowText(int row) const;
    static const char* help(int row);

    bool open_ = false, inSong_ = false, scrollRestarts_ = false;
    int sel_ = 0, top_ = 0;
    bool typing_ = false;  // a value being typed
    std::string text_;
    LineEdit edit_;  // text_ as typed: its cursor and selection (issue #194)
    int asking_ = -1;  // phones: the system's text box asks for this row's value
};

}  // namespace gh
