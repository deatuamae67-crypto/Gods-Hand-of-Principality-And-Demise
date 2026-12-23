// Pulseforge Rewrite. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

// The Game Modifiers panel (issue #104), Freeplay's and the pause menu's
// (issue #190): see modifiers_panel.hpp.
#include "modifiers_panel.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>

#include "app.hpp"
#include "audio.hpp"
#include "common.hpp"
#include "gfx.hpp"
#include "i18n.hpp"
#include "platform.hpp"
#include "raylib.h"

namespace gh {

using gfx::Align;
using gfx::FontId;
using gfx::fade;

namespace {

const Color kGold{118, 241, 255, 255};   // the accent: PulseForge's cyan, the engine's look (issue #114)
const Color kIvory{224, 216, 239, 255};  // text: PulseForge's lavender white

bool numberRow(int r) {
    return r == ModifiersPanel::kRate || r == ModifiersPanel::kScrollValue || r == ModifiersPanel::kDrainLevel || r == ModifiersPanel::kHealthGain || r == ModifiersPanel::kHealthLoss ||
           r == ModifiersPanel::kJacks || r == ModifiersPanel::kPerHit;
}
// A step of the arrows: finer near 1x, coarser far from it.
double modStep(double v, int dir, double fine, double mid, double coarse, double midFrom, double coarseFrom) {
    const double at = dir < 0 ? v - 1e-9 : v + 1e-9;
    return at < midFrom ? fine : at < coarseFrom ? mid : coarse;
}
double stepped(double v, int dir, double step, double lo, double hi) {
    if (dir > 0 && v >= hi) return v;  // typed past the most: the arrows leave it
    const double n = std::round((v + step * dir) / step) * step;
    return clampv(n, lo, std::max(hi, dir < 0 ? std::min(v, hi) : hi));
}
// The least and the most a typed value takes.
void typedRange(int r, const Modifiers& m, double& lo, double& hi) {
    switch (r) {
        case ModifiersPanel::kRate: lo = kRateMin, hi = kRateTyped; break;
        case ModifiersPanel::kScrollValue: lo = m.scrollType == 1 ? kScrollMultMin : kScrollConstMin, hi = kScrollTyped; break;
        case ModifiersPanel::kDrainLevel: lo = -1, hi = 10; break;
        case ModifiersPanel::kHealthGain: case ModifiersPanel::kHealthLoss: lo = kHealthMultMin, hi = kHealthMultMax; break;
        case ModifiersPanel::kJacks: lo = 0, hi = kJacksMax; break;
        case ModifiersPanel::kPerHit: lo = 1, hi = kNotesPerHitTyped; break;
        default: lo = hi = 0;
    }
}

}  // namespace

bool ModifiersPanel::restarts(int row) const {
    if (!inSong_) return false;
    switch (row) {
        case kRate: case kMirror: case kNoMult: case kBothSides: case kJacks: case kPerHit: return true;
        case kScrollType: case kScrollValue: case kSpeedChanges: return scrollRestarts_;
        default: return false;
    }
}

void ModifiersPanel::typed(int r, const std::string& text) {
    Modifiers& m = app().mods;
    std::string t = text;
    for (char& c : t) if (c == ',') c = '.';
    char* endp = nullptr;
    const double v = std::strtod(t.c_str(), &endp);
    if (t.empty() || endp == t.c_str() || !std::isfinite(v)) { sfxPlay(Sfx::Cancel); return; }
    double lo, hi;
    typedRange(r, m, lo, hi);
    const double c = clampv(v, lo, hi);
    switch (r) {
        case kRate: m.rate = c; break;
        case kScrollValue: if (m.scrollType != 0) m.scrollValue = c; break;
        case kDrainLevel: m.drainLevel = c; break;
        case kHealthGain: m.healthGain = c; break;
        case kHealthLoss: m.healthLoss = c; break;
        case kJacks: m.jacks = int(std::round(c)); break;
        case kPerHit: m.notesPerHit = int(std::round(c)); break;
        default: break;
    }
    sfxPlay(Sfx::Confirm);
    save();
}
void ModifiersPanel::save() {
    App& a = app();
    const Modifiers& m = a.mods;
    // Kept for the next time the game starts, like the options.
    Settings& s = a.settings;
    s.modRate = float(m.rate);
    s.modBotplay = m.botplay;
    s.modPractice = m.practice;
    s.modMirror = m.mirror;
    s.modNoMultipliers = m.noMultipliers;
    s.modOpponentDrain = m.opponentDrain;
    s.modDrainLevel = float(m.drainLevel);
    s.modDenpaBug = m.denpaBug;
    s.modScrollType = m.scrollType;
    s.modScrollValue = float(m.scrollValue);
    s.modHealthGain = float(m.healthGain);
    s.modHealthLoss = float(m.healthLoss);
    s.modInstakill = m.instakill;
    s.modBothSides = m.bothSides;
    s.modNoSpeedChanges = m.noSpeedChanges;
    s.modJacks = m.jacks;
    s.modNotesPerHit = m.notesPerHit;
    a.saveSettings();
}
void ModifiersPanel::update() {
    App& a = app();
    Input& in = a.input;
    Modifiers& m = a.mods;
    if (asking_ >= 0) {  // phones: the system's text box, until it is answered
        std::string text;
        const platform::TextAsk st = platform::textStatus(&text);
        if (st == platform::TextAsk::Done || st == platform::TextAsk::Cancelled) {
            platform::resetText();
            if (st == platform::TextAsk::Done) typed(asking_, text);
            asking_ = -1;
        }
        return;
    }
    if (typing_) {
        // The cursor, the selection and the clipboard (issue #194); a minus
        // only first.
        edit_.keys(in, [this](char32_t c) {
            return (c >= '0' && c <= '9') || c == '.' || c == ',' || (c == '-' && edit_.selStart() == 0 && edit_.text.find('-') == std::string::npos);
        }, 24);
        edit_.mouseDrawn(in);
        text_ = edit_.text;
        if (in.pressed(KEY_ESCAPE)) {
            typing_ = false;
            sfxPlay(Sfx::Cancel);
        } else if (in.pressed(KEY_ENTER) || in.pressed(KEY_KP_ENTER)) {
            typing_ = false;
            typed(sel_, text_);
        }
        return;
    }
    if (in.up()) { sel_ = (sel_ + kRows - 1) % kRows; sfxPlay(Sfx::Scroll); }  // the wheel too (wheelMoves)
    if (in.down()) { sel_ = (sel_ + 1) % kRows; sfxPlay(Sfx::Scroll); }
    const int dir = in.left() ? -1 : (in.right() ? 1 : 0);
    if (in.accept() && numberRow(sel_) && !(sel_ == kScrollValue && m.scrollType == 0)) {
        // A value typed in: past the arrows' most, as JS Engine and H-Slice let it be.
        sfxPlay(Sfx::Scroll);
        text_.clear();
        if (platform::textBoxes() && platform::askText(std::string(i18n::tr("Type a value")), "")) {
            asking_ = sel_;
        } else {
            typing_ = true;
            edit_.set("");
        }
        return;
    }
    if (dir || in.accept()) {
        const int d = dir ? dir : 1;
        sfxPlay(Sfx::Scroll);
        switch (sel_) {
            case kRate: m.rate = stepped(m.rate, d, modStep(m.rate, d, 0.05, 0.25, 1.0, 2.0, 10.0), kRateMin, kRateMax); break;
            case kBotplay: m.botplay = !m.botplay; break;
            case kPractice: m.practice = !m.practice; break;
            case kMirror: m.mirror = !m.mirror; break;
            case kScrollType:
                m.scrollType = (m.scrollType + d + 3) % 3;
                m.scrollValue = m.scrollType == 2 ? 2.5 : 1.0;
                break;
            case kScrollValue:
                if (m.scrollType == 1)
                    m.scrollValue = stepped(m.scrollValue, d, modStep(m.scrollValue, d, 0.05, 0.25, 1.0, 2.0, 10.0), kScrollMultMin,
                                            kScrollMultMax);
                else if (m.scrollType == 2)
                    m.scrollValue = stepped(m.scrollValue, d, modStep(m.scrollValue, d, 0.1, 0.5, 0.5, 10.0, 10.0), kScrollConstMin,
                                            kScrollConstMax);
                break;
            case kNoMult: m.noMultipliers = !m.noMultipliers; break;
            case kDrain: m.opponentDrain = !m.opponentDrain; break;  // JS Engine's Opponent Health Drain (issue #65)
            case kDrainLevel: m.drainLevel = stepped(m.drainLevel, d, 0.1, -1.0, 10.0); break;  // -1 to 10, a tenth at a time
            case kDenpa: m.denpaBug = !m.denpaBug; break;
            case kHealthGain:
                m.healthGain = stepped(m.healthGain, d, modStep(m.healthGain, d, 0.1, 0.5, 1.0, 2.0, 10.0), kHealthMultMin, kHealthMultMax);
                break;
            case kHealthLoss:
                m.healthLoss = stepped(m.healthLoss, d, modStep(m.healthLoss, d, 0.1, 0.5, 1.0, 2.0, 10.0), kHealthMultMin, kHealthMultMax);
                break;
            case kInstakill: m.instakill = !m.instakill; break;
            case kBothSides: m.bothSides = !m.bothSides; break;
            case kJacks: m.jacks = clampv(m.jacks + d, 0, kJacksMax); break;
            case kPerHit:
                if (!(d > 0 && m.notesPerHit >= kNotesPerHitMax)) m.notesPerHit = clampv(m.notesPerHit + d, 1, std::max(kNotesPerHitMax, d < 0 ? m.notesPerHit : 1));
                break;
            case kSpeedChanges: m.noSpeedChanges = !m.noSpeedChanges; break;
            default: break;
        }
        save();
    }
    if (in.back() || in.pressed(KEY_TAB)) {
        open_ = false;
        sfxPlay(Sfx::Cancel);
    }
}
std::string ModifiersPanel::rowText(int r) const {
    const Modifiers& m = app().mods;
    const bool wr = app().settings.wrMode;
    auto onOff = [](bool b) { return std::string(i18n::tr(b ? "ON" : "OFF")); };
    static const char* scrollTypes[3] = {"the chart's", "multiplied", "constant"};
    switch (r) {
        case kRate: return TextFormat(i18n::trf("Playback rate   %.2fx"), m.rate);
        case kBotplay: return std::string(i18n::tr("Botplay   ")) + onOff(m.botplay);
        case kPractice: return std::string(i18n::tr("Practice (no death)   ")) + onOff(m.practice);
        case kMirror: return std::string(i18n::tr("Play as the opponent   ")) + onOff(m.mirror);
        case kScrollType: return std::string(i18n::tr("Scroll speed   ")) + std::string(i18n::tr(scrollTypes[m.scrollType]));
        case kScrollValue:
            return m.scrollType == 0 ? std::string(i18n::tr("Scroll value   -"))
                                     : std::string(TextFormat(i18n::trf(m.scrollType == 1 ? "Scroll value   x%.2f" : "Scroll value   %.1f"), m.scrollValue));
        case kNoMult: return std::string(i18n::tr("Note multipliers   ")) + onOff(!(m.noMultipliers || wr));
        case kDrain: return std::string(i18n::tr("Opponent health drain   ")) + onOff(m.opponentDrain);
        case kDrainLevel: return TextFormat(i18n::trf("Health drain level   %.1f"), m.drainLevel);
        case kDenpa: return std::string(i18n::tr("Denpa Engine health bug   ")) + onOff(m.denpaBug);
        case kHealthGain: return TextFormat(i18n::trf("Health gain   x%.2f"), m.healthGain);
        case kHealthLoss: return TextFormat(i18n::trf("Health loss   x%.2f"), m.healthLoss);
        case kInstakill: return std::string(i18n::tr("Instakill on miss   ")) + onOff(m.instakill);
        case kBothSides: return std::string(i18n::tr("Play both sides   ")) + onOff(m.bothSides && !wr);
        case kJacks: return TextFormat(i18n::trf("Jack amount   %d"), wr ? 0 : m.jacks);
        case kPerHit: return std::string(i18n::tr("Notes per hit   ")) + fmtCount(Count(uint64_t(wr ? 1 : m.notesPerHit)));
        case kSpeedChanges: return std::string(i18n::tr("Scroll speed changes   ")) + onOff(!m.noSpeedChanges);
        default: return "";
    }
}
const char* ModifiersPanel::help(int r) {
    switch (r) {
        case kRate: return "The song's speed: 0.05x to 100x with the arrows, ENTER to type more";
        case kScrollType: case kScrollValue:
            return "Multiplied: 0.05x to 125x the chart's speed; constant: 0.5 to 50 (ENTER types more)";
        case kNoMult: return "Note multipliers OFF: no multiplier events, compressed spam counted note by note";
        case kDrain: case kDrainLevel: return "Health drain: each note the opponent hits takes some of your health (the level times it)";
        case kDenpa: return "With the health drain: the bar drains, then goes back to your health (Denpa Engine's bug: it takes none)";
        case kHealthGain: return "What hits and held notes give: 0.1x to 100x";
        case kHealthLoss: return "What misses, mines and ghost taps take: 0.1x to 100x";
        case kInstakill: return "Any miss ends the song (not in practice or botplay)";
        case kBothSides: return "Both sides' notes are yours, in the middle; the opponent sings its own (not in WR mode)";
        case kJacks: return "Each note again this many times, a step apart (not in WR mode)";
        case kPerHit: return "Each note that many real notes at its time: 2 doubles them (ENTER types any number; not in WR mode)";
        case kSpeedChanges: return "OFF: scroll speed events and scripts leave the speed as the song starts";
        default: return "Scores are only saved at 1.00x or faster, without botplay or practice";
    }
}
void ModifiersPanel::draw() {
    const Modifiers& m = app().mods;
    DrawRectangleRec({0, 0, gfx::W, gfx::H}, Color{0, 0, 0, 150});
    DrawRectangleRounded({330, 110, 620, 540}, 0.06f, 12, Color{16, 10, 30, 245});
    gfx::text(FontId::Title, "MODIFIERS", 640, 126, 38, kGold, Align::Center, 2.0f);
    constexpr int kShown = 11;
    constexpr float kRowH = 36, kTop = 186;
    top_ = clampv(top_, std::max(0, sel_ - kShown + 1), std::min(sel_, kRows - kShown));
    for (int k = 0; k < kShown; ++k) {
        const int i = top_ + k;
        if (i >= kRows) break;
        std::string row = rowText(i);
        if (typing_ && i == sel_) {  // the row's name, then what is typed with its cursor and selection (issue #194)
            const size_t cut = row.rfind("   ");
            const std::string head = cut == std::string::npos ? row + "   " : row.substr(0, cut + 3);
            const auto width = [](const std::string& t) { return gfx::measure(FontId::Ui, t, 24).x; };
            float hw;
            {
                const i18n::Untranslated asTyped;
                hw = width(std::string(i18n::trText(head)));
            }
            const float x = 640 - (hw + std::max(60.0f, width(edit_.text))) * 0.5f;
            gfx::text(FontId::Ui, head, x, kTop + k * kRowH, 24, kGold, Align::Left, 1.5f);
            edit_.drawText(FontId::Ui, x + hw, kTop + k * kRowH, 24, 600 - hw - 20, kGold, 1.5f);
            continue;
        }
        const bool dim = i == kScrollValue && m.scrollType == 0;
        gfx::text(FontId::Ui, row, 640, kTop + k * kRowH, 24, i == sel_ ? kGold : (dim ? fade(kIvory, 0.4f) : kIvory), Align::Center,
                  1.5f);
    }
    if (top_ > 0) gfx::text(FontId::Ui, "...", 640, kTop - 26, 20, fade(kIvory, 0.5f), Align::Center);
    if (top_ + kShown < kRows) gfx::text(FontId::Ui, "...", 640, kTop + kShown * kRowH - 10, 20, fade(kIvory, 0.5f), Align::Center);
    const char* line = typing_ ? "Type a value: ENTER keeps it, ESC leaves it"
                       : !inSong_      ? "Scores are only saved at 1.00x or faster, without botplay or practice"
                       : restarts(sel_) ? "Changed: the song starts again when you leave"
                                        : "Changed: the song goes on with it";
    gfx::text(FontId::Ui, line, 640, 600, 18, restarts(sel_) && inSong_ && !typing_ ? kGold : fade(kIvory, 0.6f), Align::Center);
    gfx::text(FontId::Ui, help(sel_), 640, 622, 16, fade(kIvory, 0.5f), Align::Center);
}

}  // namespace gh
