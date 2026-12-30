// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

// End-of-song results.
#include <cmath>

#include "app.hpp"
#include "hud_text.hpp"
#include "i18n.hpp"
#include "pulseforge_ui.hpp"
#include "common.hpp"
#include "gfx.hpp"
#include "raylib.h"

namespace gh {

using gfx::Align;
using gfx::FontId;
using gfx::fade;

namespace {

Color rankColor(const std::string& r) {
    if (r == "S+" || r == "S") return Color{255, 214, 100, 255};
    if (r == "A") return Color{120, 230, 150, 255};
    if (r == "B") return Color{120, 190, 255, 255};
    if (r == "C") return Color{190, 150, 255, 255};
    return Color{255, 90, 100, 255};
}
const Color kRatingCols[4] = {{255, 215, 100, 255}, {120, 220, 255, 255}, {205, 205, 220, 255}, {205, 120, 150, 255}};
}  // namespace

class ResultsState : public State {
public:
    explicit ResultsState(ResultData r) : r_(std::move(r)) {}
    void presence(discord::Activity& a) const override {
        a.details = "Results: " + r_.title;
        const auto fit = [](std::string t, const std::string& shorter) { return t.size() > 32 ? shorter : t; };
        a.state = "Score " + fit(fmtScore(r_.score), r_.score.shown(24)) + " | Misses " + fit(fmtCount(r_.misses), r_.misses.shown(24));
    }
    TouchLayout touchLayout() const override {
        TouchLayout t;
        if (!r_.replayPath.empty()) t.keys = {{"WATCH REPLAY", KEY_R}};
        return t;
    }
    void enter() override {
        t0_ = app().now;
        sfxPlay(r_.rank == "S" || r_.rank == "S+" ? Sfx::Unlock : Sfx::Confirm);
        double sum = 0, sq = 0;
        for (const auto& e : r_.errors) { sum += e.err; sq += double(e.err) * e.err; }
        const double n = double(std::max<size_t>(1, r_.errors.size()));
        mean_ = sum / n;
        sd_ = std::sqrt(std::max(0.0, sq / n - mean_ * mean_));
    }
    void update(double) override {
        App& a = app();
        if (a.autoRun.enabled && a.autoRun.quitAfter < 0 && a.now - t0_ > 2.5) a.quit = true;
        if (a.now - t0_ < 0.6) return;
        if (!r_.replayPath.empty() && a.input.pressed(KEY_R)) {
            sfxPlay(Sfx::Confirm);
            PlayRequest n;
            n.songId = r_.req.songId;
            n.diff = r_.req.diff;
            n.replayPath = r_.replayPath;
            a.change(makePlay(n));
            return;
        }
        if (a.input.accept() || a.input.back()) {
            sfxPlay(Sfx::Confirm);
            if (r_.req.story && !r_.req.storyQueue.empty()) {
                PlayRequest n = r_.req;
                n.songId = n.storyQueue.front();
                n.storyQueue.erase(n.storyQueue.begin());
                a.change(makePlay(n));
            } else if (r_.req.mp) {
                a.change(makeMultiplayer());  // a room's song: back to the room (issue #206)
            } else {
                a.change(r_.req.story ? makeStory() : makeFreeplay());
            }
        }
    }
    void draw() override { drawForge(); }  // the engine's own look (issue #114), with Psych's menus too

private:
    // PulseForge's look: the rank big at the left of its panel, the figures
    // as rows with their values, the timing of every hit along the bottom.
    void drawForge() {
        App& a = app();
        const double now = a.now;
        const float t = float(now - t0_);
        const pf::Palette p = pf::palette();
        gfx::beginCanvas();
        pf::background(now);
        pf::surface(pf::Surface::Results, now);
        pf::title("RESULTS");
        const bool next = r_.req.story && !r_.req.storyQueue.empty();
        std::string keys = std::string(a.touchMode ? "OK" : "ENTER") + (next ? " next song" : r_.req.mp ? " back to the room" : " continue");
        if (!r_.replayPath.empty() && !a.touchMode) keys += "   R watch replay";
        if (r_.replay) keys = "REPLAY   " + keys;
        pf::hint(keys);
        pf::volume();
        pf::panel({150, 118, 980, 546});
        // The rank, popping in.
        const float pop = std::min(1.0f, t * 2.0f);
        const Color rc = rankColor(r_.rank);
        {
            i18n::Untranslated asIs;
            pf::text(r_.rank, 290, 180 + (1 - pop) * 30, 10.0f * std::max(0.2f, pop), gfx::fade(rc, std::min(1.0f, t * 3)), Align::Center);
        }
        float ly = 290;
        if (!r_.clear.empty()) { pf::text(pf::upper(i18n::trText(r_.clear)), 290, ly, 1.45f, p.title, Align::Center); ly += 28; }
        if (r_.newBest && std::fmod(t * 2.0f, 2.0f) < 1.5f) { pf::text("NEW BEST!", 290, ly, 1.6f, pf::kGood, Align::Center); ly += 28; }
        if (r_.botplay) pf::text("Botplay - not saved", 290, ly, 1.0f, p.muted, Align::Center), ly += 24;
        else if (r_.practice) pf::text("Practice - not saved", 290, ly, 1.0f, p.muted, Align::Center), ly += 24;
        else if (r_.cpu || r_.spamAll)  // issues #243, #245 and #262: saved, as the song's score or apart
            pf::text((r_.cpu && r_.cpuOwn) || (r_.spamAll && r_.spamOwn)
                         ? (r_.cpu && r_.spamAll ? "CPU control and Spam all keys - bests of their own"
                            : r_.cpu             ? "CPU control - bests of its own"
                                                 : "Spam all keys - bests of its own")
                         : (r_.cpu && r_.spamAll ? "CPU control and Spam all keys - the song's score"
                            : r_.cpu             ? "CPU control - the song's score"
                                                 : "Spam all keys - the song's score"),
                     290, ly, 1.0f, p.muted, Align::Center),
                ly += 24;
        if (r_.renderSeconds >= 0) {  // Render Mode: how long recording the song took
            i18n::Untranslated asIs;
            pf::text(std::string(i18n::tr("RENDER TIME")) + "  " + fmtDurationDec(r_.renderSeconds, app().settings.timeDecimals), 290, ly, 1.15f,
                     p.accent, Align::Center);
            ly += 22;
            if (r_.renderSeconds > 0.01 && r_.renderVideoSeconds > 0)
                pf::text(TextFormat(i18n::trf("%s of video, %.2fx real time"), fmtDuration(r_.renderVideoSeconds).c_str(),
                                    r_.renderVideoSeconds / r_.renderSeconds),
                         290, ly, 0.95f, p.muted, Align::Center);
            // Issue #263: the video's own frame rate, and the frames made each
            // real second on average (short: the column is 280 pixels wide).
            if (a.settings.resultsFps && r_.renderFps > 0 && r_.renderSeconds > 0 && r_.renderFrames) {
                ly += 20;
                pf::text(TextFormat(i18n::trf("%d FPS video, made at %.1f FPS"), r_.renderFps,
                                    double(r_.renderFrames) / r_.renderSeconds),
                         290, ly, 0.95f, p.muted, Align::Center);
            }
        }
        if (r_.req.story && r_.req.storyQueue.empty()) {
            const std::string w = std::string(i18n::tr("WEEK COMPLETE")) + "  " + fmtScore(r_.req.storyScore);
            i18n::Untranslated asIs;
            pf::text(w, 290, 420, 1.15f, p.accent, Align::Center);
        }
        // The figures.
        const float shown = std::min(1.0f, t * 1.5f);
        Count hit, total = r_.totalNotes;
        for (const Count& c : r_.counts) hit += c;
        const bool both = a.settings.noteCounter == 2;
        if (both) {
            hit += r_.opponentHits;
            total += r_.opponentNotes;
        }
        std::vector<pf::Row> rows = {
            {std::string(i18n::tr("SCORE")), shown >= 1 || !r_.score.gained.fits64() ? fmtThousands(r_.score)
                                                                                     : fmtScore((long long)(r_.score.toDouble() * shown)), false},
            {std::string(i18n::tr("ACCURACY")), TextFormat("%.2f%%", r_.acc * 100.0 * shown), false},
            {"SICK!", fmtThousands(r_.counts[0]), false},
            {"GOOD", fmtThousands(r_.counts[1]), false},
            {"BAD", fmtThousands(r_.counts[2]), false},
            {"WACK", fmtThousands(r_.counts[3]), false},
            {std::string(i18n::tr("MISSES")), fmtThousands(r_.misses), false},
            {std::string(i18n::tr("MAX COMBO")), fmtThousands(r_.maxCombo), false},
            {std::string(i18n::tr("TIMING")), TextFormat("%+.1f / %.1f ms", mean_, sd_), false},
            {std::string(i18n::tr(both ? "NOTES (BOTH)" : "NOTES")), fmtThousands(hit) + " / " + fmtThousands(total), false},
        };
        for (pf::Row& r : rows) r.value = pf::fit(r.value, 1.15f, 330);
        pf::rows(int(rows.size()), [&](int i) { return rows[size_t(i)]; }, -1, {440, 130, 670, 10 * 28.0f + 10}, 28, 1.15f, now);
        if (r_.req.mp) {  // a room's song (issue #206): the room's ranking where the hits' timing goes
            drawRoomScores(470, 440, 620, 1.2f);
            const std::string bar = r_.title + "  //  " + std::string(i18n::trText(r_.diff));
            i18n::Untranslated asIs;
            pf::statusBar(pf::fit(bar, 1.45f, gfx::W - 84), pf::kGood);
            gfx::endCanvas();
            return;
        }
        // Every hit: early above the line, late under it, in its rating's colour.
        const Rectangle g{470, 440, 620, 200};
        DrawRectangleRec(g, p.top);
        DrawRectangleLinesEx(g, 1, Color{p.accent.r, p.accent.g, p.accent.b, 90});
        const float cy = g.y + g.height * 0.5f;
        DrawRectangleRec({g.x, cy, g.width, 1}, gfx::fade(p.accent, 0.6f));
        const size_t n = r_.errors.size();
        const size_t stride = std::max<size_t>(1, n / 5000);
        const size_t upto = size_t(double(n) * std::min(1.0f, t * 1.2f));
        for (size_t i = 0; i < upto; i += stride) {
            const auto& e = r_.errors[i];
            const float px = g.x + float(e.t / r_.lengthMs) * g.width;
            const float py = cy + clampv(e.err, -166.0f, 166.0f) / 166.0f * g.height * 0.5f;
            const float ae = std::fabs(e.err);
            DrawRectangleRec({px - 1, py - 1, 3, 3}, kRatingCols[ae <= 45 ? 0 : ae <= 90 ? 1 : ae <= 135 ? 2 : 3]);
        }
        pf::text("early", g.x + 6, g.y + 6, 1.0f, p.muted);
        pf::text("late", g.x + 6, g.y + g.height - 14, 1.0f, p.muted);
        const std::string bar = r_.title + "  //  " + std::string(i18n::trText(r_.diff)) + (r_.rate != 1.0 ? std::string(TextFormat("  //  %.2fx", r_.rate)) : std::string());
        {
            i18n::Untranslated asIs;
            pf::statusBar(pf::fit(bar, 1.45f, gfx::W - 84), pf::kGood);
        }
        gfx::endCanvas();
    }

    ResultData r_;
    double t0_ = 0, mean_ = 0, sd_ = 0;
};

std::unique_ptr<State> makeResults(const ResultData& r) { return std::make_unique<ResultsState>(r); }

}  // namespace gh
