// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

// The duel: game flow, input, judgement events, classic visuals and the HUD.
// Psych-mode scene and scripting live in play_psych.cpp.
#include "state_play.hpp"
#include "vfs.hpp"
#include "ghx_psych_policy.hpp"
#include "ghx_lane_batch.hpp"

#include "autochart.hpp"
#include "chart_tools.hpp"
#include "hud_text.hpp"
#include "bigit_chart.hpp"
#include "chart_binary.hpp"
#include "count_charts.hpp"
#include "ghx_listed.hpp"
#include "psych_menus.hpp"
#include "i18n.hpp"
#include "mp_room.hpp"
#include "pulseforge_ui.hpp"
#include "note_colors.hpp"
#include "psych_ui.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <functional>
#include <limits>
#include <string_view>

#include "audio_decode.hpp"
#include "common.hpp"
#include <filesystem>
#include "rlgl.h"

#include "display_version.hpp"

namespace gh {

using gfx::Align;
using gfx::FontId;
using gfx::fade;

namespace {

// The outline gfx::text draws in the game's own letters (its dark, not black).
constexpr Color kOwnEdge{10, 6, 18, 255};

// fn(line, index) for each line of a text.
template <class Fn>
void forEachLine(const std::string& text, Fn&& fn) {
    size_t from = 0;
    for (int i = 0;; ++i) {
        const size_t to = text.find('\n', from);
        fn(text.substr(from, to == std::string::npos ? std::string::npos : to - from), i);
        if (to == std::string::npos) return;
        from = to + 1;
    }
}
// A HUD line too wide for the screen goes on to more lines at the same size
// (issue #36: a count is never shrunk to fit): it breaks after a space or
// between a number's groups of digits; a run with neither is cut where the
// width ends.
template <class Width>
std::vector<std::string> wrapHud(const std::string& line, float maxW, Width width) {
    std::vector<std::string> out;
    if (line.empty() || width(line) <= maxW) {
        out.push_back(line);
        return out;
    }
    std::string cur;
    auto flush = [&] {
        while (!cur.empty() && cur.back() == ' ') cur.pop_back();
        if (!cur.empty()) out.push_back(cur);
        cur.clear();
    };
    for (size_t i = 0; i < line.size();) {
        size_t j = i;
        while (j < line.size() && line[j] != ' ' && line[j] != ',') ++j;
        if (j < line.size()) ++j;  // the space or comma ends the piece
        while (j < line.size() && line[j] == ' ') ++j;
        std::string piece = line.substr(i, j - i);
        i = j;
        if (!cur.empty() && width(cur + piece) > maxW) flush();
        if (cur.empty()) piece.erase(0, piece.find_first_not_of(' ') == std::string::npos ? piece.size() : piece.find_first_not_of(' '));
        while (cur.empty() && !piece.empty() && width(piece) > maxW) {  // longer than a line on its own
            size_t lo = 1, hi = piece.size();
            while (lo < hi) {
                const size_t mid = (lo + hi + 1) / 2;
                if (width(piece.substr(0, mid)) <= maxW) lo = mid;
                else hi = mid - 1;
            }
            out.push_back(piece.substr(0, lo));
            piece.erase(0, lo);
        }
        cur += piece;
    }
    flush();
    return out;
}

// A line of text from y, h high: above the screen (-1), on it (0), under it (1).
// Lines of counts of thousands of digits are only drawn where they show.
int offScreenLine(float y, float h) { return y + h < -8.0f ? -1 : y > gfx::H + 8.0f ? 1 : 0; }

const Color kGold{255, 222, 64, 255};   // the accent: a bright, cartoon yellow
const Color kIvory{242, 244, 255, 255};  // text: a cool white
const Color kMissColor{255, 70, 80, 255};
const Color kPerfectColor{255, 222, 80, 255};  // Options > Perfect judgement (#104): "Perfect!!!"

Color ratingColor(Rating r) {
    switch (r) {
        case kDivine: return Color{255, 215, 100, 255};
        case kGrace: return Color{120, 220, 255, 255};
        case kMortal: return Color{205, 205, 220, 255};
        default: return Color{205, 120, 150, 255};
    }
}

int singDir(int keys, int lane) {
    const int d = gfx::laneDir(keys, lane);
    return d == gfx::kCenter ? 2 : d;
}

Color rgbColor(uint32_t rgb) { return Color{(unsigned char)(rgb >> 16), (unsigned char)(rgb >> 8), (unsigned char)rgb, 255}; }

// Psych Engine's rating names and full-combo labels (its interface style).
std::string psychRatingName(double acc, long long judged) {
    if (judged == 0) return "?";
    static const std::pair<double, const char*> names[] = {{0.2, "You Suck!"}, {0.4, "Shit"}, {0.5, "Bad"}, {0.6, "Bruh"},
                                                           {0.69, "Meh"}, {0.7, "Nice"}, {0.8, "Good"}, {0.9, "Great"},
                                                           {1.0, "Sick!"}};
    if (acc >= 1.0) return "Perfect!!";
    for (const auto& [limit, name] : names)
        if (acc < limit) return name;
    return "Sick!";
}

std::string psychFcLabel(const Session& s) {
    if (s.misses > 0) return s.misses < 10 ? "SDCB" : "Clear";
    if (s.counts[kMortal] + s.counts[kSinful] > 0) return "FC";
    if (s.counts[kGrace] > 0) return "GFC";
    return "SFC";
}
}  // namespace

PlayState::PlayState(PlayRequest r) : req_(std::move(r)) {
    if (req_.preview) quietMixer_ = std::make_unique<Mixer>();
}

PlayState::~PlayState() {
    if (wrCountsTag_) app().wrCountsTag = false;
    scene::Character::setPoseLengths(0, 0);  // menus' characters keep Psych's
    if (pixelNotes_) psychUi().usePixelNotes(false, "");
    stopRendering();
    if (titleSet_ && IsWindowReady()) SetWindowTitle(kWindowTitle);  // the game's own name again
    if (uiFromMod_) app().psychUiForSong({});  // the interface as it was
    stopPauseMusic();
    freePauseShot();
    scripts_.reset();
    if (views3d_ && IsWindowReady()) views3d_->clear(&renderer_);
    views3d_.reset();
    releaseAudio();
    if (hudRt_.id && IsWindowReady()) UnloadRenderTexture(hudRt_);
    if (camRt_.id && IsWindowReady()) UnloadRenderTexture(camRt_);
    unloadSplashShaders();
}

void PlayState::enter() {
    App& a = app();
    if (!req_.preview) {  // the editor's preview leaves the editor's sound alone
        a.stopMenuMusic();
        mixer().clear();
    }
    if (!req_.preview && a.blueballedSong != req_.songId) {
        a.blueballedSong = req_.songId;
        a.blueballed = 0;
    }
    entry_ = a.library.find(req_.songId);
    if (!entry_) {
        phase_ = Phase::Error;
        error_ = "Song not found: " + req_.songId;
        return;
    }
    // The song's mod's loading tips and window name (Threadripper Lite's
    // data/funnyTips.txt and data/windowTitleBase.txt).
    tipSeed_ = unsigned(std::fmod(nowSec() * 1000.0, 1e9));
    if (!req_.preview) {
        if (a.settings.loadingTips == 2) modTips_ = readTextLines(modDataFile(entry_->modRoot, "funnyTips.txt"), 1000, 240);
        if (a.settings.modWindowTitle)
            if (auto t = readTextLines(modDataFile(entry_->modRoot, "windowTitleBase.txt"), 1, 200); !t.empty()) modTitle_ = t[0];
    }
    rate_ = req_.story || req_.preview ? 1.0 : a.mods.rate;
    bool mirror = !req_.story && a.mods.mirror && !a.mods.bothSides;  // JS Engine: Play Both Sides plays as BF
    if (!req_.replayPath.empty()) {
        if (!playback_.load(req_.replayPath)) {
            phase_ = Phase::Error;
            error_ = "Cannot read replay " + req_.replayPath;
            return;
        }
        replaying_ = true;
        rate_ = playback_.rate;
        mirror = playback_.mirror;
    }
    // Recorded to a video: RENDER MODE on the main menu, --render, or Options >
    // Rendering Mode (issue #263) for the songs of Freeplay and Story Mode -
    // not the chart editor's tries, a room's songs or a replay watched.
    renderAsked_ = !replaying_ && (req_.render || a.wantsRender() ||
                                   (a.settings.renderingMode && !req_.preview && !req_.mp && !platform::kIOS));
    const SongEntry copy = *entry_;
    const std::string diff = req_.diff, chartFile = req_.chartFile;
    const std::shared_ptr<const Chart> chart = req_.chart;
    const bool extraKeys = app().settings.extraKeys;
    const bool autoChart = req_.autoChart;
    useAutoChartModel(a.userDir + "autochart-model.txt", a.settings.autoChartTrained);
    setGhxCheckMode(a.settings.ghxCheck);  // Options > GHX notes check (issue #228)
    if (req_.preview) mirror = false;
    // Opt into paging only for ordinary Freeplay. Editor/replay/story/render keep their old path.
    const bool pagedGhx = !req_.preview && !req_.story && !renderAsked_ &&
                          req_.replayPath.empty() && !autoChart && chartFile.empty() && !chart;
    // Play split charts together: the song's own charts only (not one given,
    // an AutoChart or a replay, which keep the chart they had).
    const std::string layerCache = a.settings.splitCharts && !autoChart && chartFile.empty() && !chart && req_.replayPath.empty()
                                       ? a.userDir + "cache/split/"
                                       : std::string();
    job_ = std::async(std::launch::async, [copy, diff, mirror, extraKeys, autoChart, chartFile, pagedGhx, chart, layerCache] {
        return app().library.prepare(copy, diff, mirror, extraKeys, autoChart, chartFile, pagedGhx, chart.get(), layerCache);
    });
    loadStart_ = a.now;
    loadStartReal_ = nowSec();
}

void PlayState::update(double dt) {
    {  // Show Info's Video Info: the frame's time so far, the time between frames
        const double t = nowSec();
        infoFrameGap_ = infoFrameStart_ > 0 ? t - infoFrameStart_ : 0.0;
        infoFrameStart_ = t;
        ++infoFrames_;
        if (showcase_ == kShowcaseThreadV2 && infoFrameGap_ > 0) {
            threadFrameTimes_.push_back(infoFrameGap_);
            if (threadFrameTimes_.size() > 2000) threadFrameTimes_.pop_front();
            if (t - threadStatsAt_ >= 0.5) {
                threadStatsAt_ = t;
                std::vector<double> times(threadFrameTimes_.begin(), threadFrameTimes_.end());
                std::sort(times.rbegin(), times.rend());
                auto low = [&](size_t divisor) {
                    const size_t count = (times.size() + divisor - 1) / divisor;
                    double duration = 0;
                    for (size_t i = 0; i < count; ++i) duration += times[i];
                    return double(count) / duration;
                };
                lowOne_ = low(100);
                lowTenth_ = low(1000);
            }
        }
    }
    // Poses as long in the song at any rate, and JS Engine's singDurMult:
    // the GF speed from 500 BPM (issue #167).
    scene::Character::setPoseTiming(
        rate_, chart_.bpmAt(std::max(0.0, songMs_)) >= 500 && scene_ ? std::max(1.0, double(scene_->gfSpeed)) : 1.0);
    // Note renderer: pictures of the notes for the processor, made here where
    // no camera or render target is active.
    noteRaster_.setMode(app().settings.noteRenderer);
    noteRaster_.setSmooth(app().settings.antialiasing);
    noteRaster_.prepare();
    App& a = app();
    const double now = a.now;
    scene::setFrameStamp(now);  // one sing pose start a frame (issues #153 and #163)
    if (phase_ == Phase::Loading) {
        if (job_.valid() && job_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            prep_ = job_.get();
            if (!prep_.ok) {
                phase_ = Phase::Error;
                error_ = prep_.error;
            } else {
                const double prepMs = (nowSec() - loadStartReal_) * 1000.0, t0 = nowSec();
                try {setup();}
                catch(const std::exception& ex) {
                    phase_=Phase::Error;error_=ex.what();mixer().stop();
                }
                // godshand --perf: where the loading time went.
                if (a.perf)
                    std::printf("[load] chart and audio %.0f ms (in the background), setup %.0f ms (%d pictures in %.0f ms, %d kept from the last song)\n",
                                prepMs, (nowSec() - t0) * 1000.0, renderer_.lastPreloadCount, renderer_.lastPreloadMs,
                                renderer_.lastPreloadKept);
            }
        }
        return;
    }
    if (phase_ == Phase::Error) {
        if (!req_.preview && (a.input.accept() || a.input.back())) exitToMenu();
        return;
    }
    if (req_.mp && mpTick()) return;
    for (auto it = debug_.begin(); it != debug_.end();)
        it = now - it->t > 8.0 ? debug_.erase(it) : it + 1;
    stage_.update(float(dt), now);
    fx_.update(float(dt));
    if (phase_ == Phase::Paused) { updatePause(); return; }
    if (phase_ == Phase::Dead) { updateDead(); return; }
    // Psych's Auto Pause: the song pauses when the window loses focus (Android
    // pauses on its own when the app goes to the background).
    if (a.settings.autoPause && !req_.preview && phase_ == Phase::Playing && !rendering_ && !a.autoRun.enabled && !platform::kMobile &&
        IsWindowReady() && !IsWindowFocused()) {
        if (!(scripts_ && scripts_->callStops("onPause"))) {
            pause();
            return;
        }
    }
    // The media player's panel opened mid-song (issue #114): the song waits
    // under it, in the pause menu.
    if (a.media.shown() && !req_.preview && phase_ == Phase::Playing && !rendering_) {
        if (!(scripts_ && scripts_->callStops("onPause"))) {
            pause();
            return;
        }
    }
    if (psych_ && updateVideos(dt)) return;  // a cutscene holds the game
    if (views3d_) views3d_->update(dt);      // the 3D models' animations
    if (psych_ && dialogue_) updateDialogue(dt);
    if (psych_ && substate_.active) {
        const std::string name = substate_.name;
        if (scripts_) scripts_->call("onCustomSubstateUpdate", {scene::Value(name), scene::Value(dt)});
        if (substate_.active && substate_.pausesGame) {
            scene_->update(dt, chart_.stepMs(std::max(0.0, songMs_)), false);  // tweens on its objects keep going
            if (scripts_) {
                scripts_->dispatchCompletions();
                scripts_->call("onCustomSubstateUpdatePost", {scene::Value(name), scene::Value(dt)});
            }
            return;
        }
        if (scripts_) scripts_->call("onCustomSubstateUpdatePost", {scene::Value(name), scene::Value(dt)});
    }
    if (popupHold_) {  // "Popup" event: the song waits for OK
        // While recording nobody presses OK: the popup stays two seconds.
        const bool recordedLongEnough =
            rendering_ && std::any_of(notices_.begin(), notices_.end(), [&](const Notice& n) { return n.kind == 2 && now - n.t0 > 2.0; });
        if (req_.preview || a.input.accept() || a.input.back() || recordedLongEnough) {
            popupHold_ = false;
            notices_.erase(std::remove_if(notices_.begin(), notices_.end(), [](const Notice& n) { return n.kind == 2; }),
                           notices_.end());
            mixer().resume();
        }
        return;
    }
    if (phase_ == Phase::Waiting && req_.mp) {
        // A room's song (issue #206): the countdown when the room starts it,
        // whatever the scripts wait for (everyone's at the same moment).
        if (a.input.back()) {
            exitToMenu();
            return;
        }
        if (mp::steadyNow() >= req_.mpStartAt) beginCountdown();
        return;
    }
    if (phase_ == Phase::Waiting) {
        // A script stopped the countdown (cutscene, dialogue, a character
        // selector): keep the scripts running. One that reads keys (a selector,
        // a menu) waits as long as Psych would, until it starts the countdown
        // itself; any other starts after 6 s, or with ENTER, in case the game
        // cannot play what it waits for.
        if (psych_) psychUpdate(dt);
        if (phase_ != Phase::Waiting) return;  // a script started it
        if (dialogue_) return;                 // the dialogue starts it when it ends
        if (req_.preview) { startPreview(); return; }
        const auto asked = [&](int code) { return std::find(scriptKeys_.begin(), scriptKeys_.end(), code) != scriptKeys_.end(); };
        if (a.input.back() && !asked(KEY_ESCAPE) && !asked(KEY_BACKSPACE)) { exitToMenu(); return; }
        if (scriptKeys_.empty() ? now - waitStart_ > 6.0 || a.input.accept() : a.input.pressed(KEY_ENTER) && !asked(KEY_ENTER))
            beginCountdown();
        return;
    }
    if (phase_ == Phase::Ending) {
        if (psych_) psychUpdate(dt);
        if (dialogue_) return;  // the song's closing dialogue ends it
        if (!req_.preview && (now - endWaitStart_ > 8.0 || a.input.accept())) { endRequested_ = true; finish(); }
        return;
    }

    // The audio offset is for the player's ears; a recording is in sync by
    // itself, unless Adjust Delay moves its notes as the offset does here
    // (issue #260); the editor's preview follows the editor's clock.
    // A jump ahead in the editor: the notes in between pass by, unjudged.
    // Psych 1.0: the chart's time is the audio's plus the song's offset.
    if (req_.preview && previewMs_ - songMs_ > 1500.0) session_.skipTo(previewMs_);
    const double songOff = chart_.songOffsetMs;
    // Recording, the offset only when Adjust Delay moves the notes (issue #260),
    // as in a song played with it.
    songMs_ = req_.preview ? previewMs_
                           : mixer().time(now) * 1000.0 + songOff -
                                 (rendering_ ? renderClockOffsetMs(a.renderer.options(), rate_) : a.settings.offsetMs * rate_);
    // The mixer clock can jitter backwards slightly: the paged simulation is forward-only.
#ifdef GH_ENABLE_GHX
    if(paged_) songMs_=std::max(songMs_,pagedClock_);
#endif
    if(pagedMode())ghxCheckGraphicalClock(chart_,songMs_);
    if (!bgVideoConverting_.empty()) pollBackgroundVideo();
    if (bgVideo_ && !bgHidden_) bgVideo_->syncTo(std::max(0.0, songMs_ - songOff) / 1000.0);  // not decoded when not shown
    if (rendering_) {
        a.renderSongAt = std::max(0.0, songMs_) / 1000.0;
        a.renderSongLen = std::max(songEndMs(), chart_.lengthMs) / 1000.0;
        const int dec = a.settings.timeDecimals;  // Time text precision (#104)
        a.renderLabel = fmtTimeDec(std::max(0.0, songMs_) / 1000.0, dec) + " / " + fmtTimeDec(std::max(songEndMs(), chart_.lengthMs) / 1000.0, dec);
    }
    if (!req_.preview) handleInput();
    if (phase_ != Phase::Playing) return;
    if (!songStarted_ && songMs_ >= songOff) {  // the music starts
        songStarted_ = true;
        songStartAt_ = now;
        // JS Engine: the song's credit (songCredit) slides in as it starts.
        if (const std::string credit = edtools::extraText(chart_.songExtras, "songCredit"); !credit.empty() && !req_.preview)
            notices_.push_back({chart_.title.empty() && entry_ ? entry_->title : chart_.title, credit, now, 0});
        // Psych's song takes the place of the music a script played before it
        // (FlxG.sound.music): a character selector's tune stops here.
        if (psych_) soundCommand("__music", "stop", 0, 0, 0);
        if (scripts_) scripts_->call("onSongStart");
    }
    spamTicks();  // Spam all keys' Hold to spam (issue #245): the presses due by now
#ifdef GH_ENABLE_GHX
    if(paged_) {if(!pagingCall(songMs_))return;}
    else
#endif
    session_.update(songMs_);
    handleNoteEvents();
    if (songStarted_) processChartEvents();
#ifdef GH_ENABLE_GHX
    // Earlier note/event callbacks may have queried the pre-event scroll window.
    if(paged_){pagedScriptDirty_=true;pagedScriptRefs_.clear();}
#endif
    adaptNoteGap();
    if (scripts_ || (a.settings.npsText && (a.settings.noteCounter > 0 || showcase_ != kShowcaseOff || boxHud_ != 0))) {
        npsWindow_.push_back({now, session_.judged(), session_.opponentHits});
        while (npsWindow_.size() > 1 && now - npsWindow_.front().t > 1.0) npsWindow_.pop_front();
        nps_ = session_.judged() - npsWindow_.front().player;
        npsOpp_ = session_.opponentHits - npsWindow_.front().opponent;
        maxNps_ = std::max(maxNps_, nps_);
        maxNpsOpp_ = std::max(maxNpsOpp_, npsOpp_);
        maxNpsBoth_ = std::max(maxNpsBoth_, nps_ + npsOpp_);
    }
    // Rendered/Skipped: each lane's notes from its first unplayed one to as
    // far as H-Slice spawns them (1500 ms at a scroll speed of 1: the screen).
    skippedNow_ = session_.takeSkipped();
    if (a.settings.renderedNotes > 0 || showcase_ == kShowcaseThreadV2) {
        const double ahead = songMs_ + 1500.0 * rate_ / std::max(1e-3, scrollSpeed());
        rendered_ = session_.pendingUntil(0, ahead);
        rendered_ += session_.pendingUntil(1, ahead);
        if (a.settings.maxNotesShown > 0) {  // Max notes shown (#104): no more come on screen
            const Count most = Count(uint64_t(a.settings.maxNotesShown))
                                   .times(uint64_t(std::max(session_.noteMultiplier(0), session_.noteMultiplier(1))));
            if (most < rendered_) rendered_ = most;
        }
        if (maxRendered_ < rendered_) maxRendered_ = rendered_;
        if (maxSkipped_ < skippedNow_) maxSkipped_ = skippedNow_;
    }
    if (scripts_) updateChartGlobals();

    // Psych order: onBeatHit, then onStepHit, then onSectionHit.
    // The clocks go past 2^53 at 10^24 BPM: the far clock then (common.hpp).
    const int64_t beat = chart_.clockAt(songMs_, 1.0);
    if (beat != lastBeat_) {
        for (int64_t b = clockFirstTick(lastBeat_, beat, 4); b <= beat; ++b) onBeat(b);
        lastBeat_ = beat;
    }
    // The countdown counts to the music's start (the song's offset away), or
    // the chart's when the music comes after it.
    if (const int64_t cb = chart_.clockAt(songMs_ - countdownToMs(), 1.0); cb != lastCount_) {
        for (int64_t b = clockFirstTick(lastCount_, cb, 4); b <= cb; ++b)
            if (b >= -4 && b <= -1) {
                const Sfx tick = Sfx(int(Sfx::Count3) + int(b + 4));
                sfxPlay(tick);
                // Render mode videos (#104, Include countdown audio): in the
                // video's sound too, on its very beat.
                if (rendering_ && a.settings.renderCountdown && a.settings.renderAudio)
                    mixer().cueAt((chart_.msAtBeat(double(b)) + countdownToMs() - chart_.songOffsetMs) / 1000.0,
                                  std::make_shared<const std::vector<float>>(sfxSamples(tick)), sfxVolume());
                if (b == -1) tauntOnGo();  // "Go!"
                if (scripts_) scripts_->call("onCountdownTick", {scene::Value(double(b + 4))});
            }
        lastCount_ = cb;
    }
    const int64_t step = chart_.clockAt(songMs_, 4.0);
    if (step != lastStep_) {
        for (int64_t s = clockFirstTick(lastStep_, step, 9); s <= step; ++s) onStep(s);
        lastStep_ = step;
    }
    if (chart_.hasSections()) {  // the chart's own sections (any length)
        const int64_t sec = chart_.sectionAt(songMs_);
        if (sec > lastSection_) onSection(sec);
    }
    const bool holdOnce = a.settings.sustainAnim == 1;
    const bool rainbow = a.settings.colorPreset() == notecolor::kRainbow;
    for (int side = 0; side < 2; ++side)
        for (int l = 0; l < chart_.keys; ++l)
            if (session_.isHolding(side, l)) {
                const long long h = session_.activeHold(side, l);
                // Rainbow (#104): the receptor lit in the colour of the hold's
                // piece passing it now - each step of a hold has its own, as JS
                // Engine's hold pieces light the receptor one after another.
                if (rainbow && h >= 0 && size_t(h) < session_.lane(side, l).size()) {
                    const LaneNote& n = session_.lane(side, l)[size_t(h)];
                    const double stepMs = std::max(1.0, chart_.stepMs(n.t));
                    const double piece = n.t + std::floor(std::max(0.0, songMs_ - n.t) / stepMs) * stepMs;
                    confirmColor_[side][l] = presetColor(side, l, std::min(piece, n.t + std::max(0.0, n.len)), n.flags);
                }
                // Psych hits a hold's pieces one step apart, each starting the
                // receptor's animation over; JS Engine's own style (Sustain
                // animation: Once) keeps the first one lit to the end.
                if (holdOnce) strumKeepLit(side, l, h);
                else if (now - confirmAt_[side][l] >= chart_.stepMs(songMs_) / 1000.0 / rate_) strumConfirm(side, l);
                CharacterState& c = charOf(side);
                c.singUntil = std::max(c.singUntil, now + 0.12);
            }
    const int focus = chart_.focusAt(songMs_);
    if (focus != lastFocus_) {
        lastFocus_ = focus;
        // Charts with sections move the camera at each section (onSection).
        // (V-Slice charts move it with their FocusCamera events, offsets and eases included.)
        if (psych_ && !chart_.hasSections() && !scene_->camForced && !vsliceFocus_) psychFocus(focus);
    }
    if (!psych_) {
        if (fileChar_[0] || fileChar_[1]) fileCharsUpdate(dt);
        updateIconBounce(dt);
        const bool focusLeft = (focus == 1) == playerLeft_;
        // Options > Camera movement (issue #241): H-Slice+JS's, faster with a higher BPM.
        const float k = a.settings.cameraMovement == 1 ? float(camBpmFactor(chart_.stepMs(std::max(0.0, songMs_)))) : 1.0f;
        camFocus_.x = approach(camFocus_.x, focusLeft ? 540.0f : 740.0f, 2.4f * k, float(dt));
        camFocus_.y = approach(camFocus_.y, 370.0f, 2.4f * k, float(dt));
        if (zoomingOn_) {  // zoom events stay until the first note is hit
            camZoom_ = approach(camZoom_, 1.0f, 4.0f * k, float(dt));
            hudZoom_ = approach(hudZoom_, 1.0f, 5.0f * k, float(dt));
        }
    } else {
        psychHoldRefresh();
        psychUpdate(dt);
        if (phase_ != Phase::Playing) return;
    }
    updateJsEngine(dt);
    updateVisualizer(dt);
    beatPulse_ = std::max(0.0f, beatPulse_ - float(dt) * 4.0f);
    minePulse_ = std::max(0.0f, minePulse_ - float(dt) * 3.0f);
    // The bar shows what is inside it. Over Health (issue #140, H-Slice's):
    // the frame's health past either end (with its side's Over Health) takes
    // the icons past it, then the health comes back to the end.
    // Options > Smooth health bar (issue #104, JS Engine's Health Tweening): eased, else where the health is.
    // Denpa Engine's health bug: what the opponent's hits took from the bar alone, going back to the health.
    const float barTop = float(std::max(0.0, session_.maxHealth));
    if (drainShown_ != 0) {
        drainShown_ = std::clamp(approach(drainShown_, 0.0f, 6.0f, float(dt)), -barTop, barTop);
        if (std::fabs(drainShown_) < 1e-5f) drainShown_ = 0;
    }
    const float lowest = cfg_.overOpp ? -kOverShown * barTop : 0.0f, highest = cfg_.overBf ? kOverShown * barTop : barTop;
    const double frameHealth = session_.settleOver();
    frameHealth_ = frameHealth;
    const float healthNow = std::clamp(float(std::clamp(frameHealth, double(lowest), double(highest))) - drainShown_, lowest, highest);
    healthShown_ = a.settings.smoothHealth ? approach(healthShown_, healthNow, 10.0f, float(dt)) : healthNow;
    if (speedTweenDur_ > 0) {
        speedTweenT_ = std::min(speedTweenDur_, speedTweenT_ + dt);
        const double k = psych::ease(speedTweenEase_, speedTweenT_ / speedTweenDur_);
        speedMult_ = speedTweenFrom_ + (speedTweenTo_ - speedTweenFrom_) * k;
        if (speedTweenT_ >= speedTweenDur_) speedTweenDur_ = 0;
    }

    if (session_.dead) {
        if (scripts_ && scripts_->callStops("onGameOver")) {
            session_.dead = false;
            session_.setHealth(0.001);
        } else {
            die();
            return;
        }
    }
    // The song ends with its audio, as in Psych (issue #36), not some time
    // after the last note; without audio, or with notes past its end, just
    // after the last note.
    const double endAt = std::max(songEndMs(), chart_.lengthMs + 800.0 * rate_);
    if ((songMs_ >= endAt && session_.allResolved()) || (!pagedMode() && songMs_ > endAt + 20000.0)) finish();
}

void PlayState::draw() {
    App& a = app();
    const double now = a.now;
    SceneRenderer::smoothScaling = a.settings.antialiasing;
    if (phase_ == Phase::Loading || phase_ == Phase::Error) {
        drawLoading();
        return;
    }
    // Paused: the game stands still, so the scene is drawn once and its
    // picture shown under the menu - a phone keeps its frame rate in the
    // pause menu however heavy the stage, characters and shaders are.
    const bool shotFits = pauseShot_.id && pauseShot_.width == int(GetScreenWidth() * GetWindowScaleDPI().x) &&
                          pauseShot_.height == int(GetScreenHeight() * GetWindowScaleDPI().y);
    if (phase_ == Phase::Paused && !rendering_ && shotFits) {
        DrawTexturePro(pauseShot_, {0, 0, float(pauseShot_.width), float(pauseShot_.height)},
                       {0, 0, float(GetScreenWidth()), float(GetScreenHeight())}, {0, 0}, 0, WHITE);
    } else if (psych_) {
        gfx::setViewWidth(gameW_);
        psychDraw();
        gfx::beginCanvas();
        drawNotices();
        drawBotEnergy();
        gfx::endCanvas();
        if (gameW_ < gfx::W) {
            gfx::drawLetterbox();  // the part of the picture past FlxG.width is not shown
            gfx::setViewWidth(gfx::W);
        }
    } else {
        if (bgHidden_) {  // Showcase Mode's green screen (issue #69), or Characters and BG off: no stage, no characters
            gfx::beginCanvas();
            DrawRectangleRec(gfx::visibleRect(), greenScreen_ ? kShowcaseGreen : BLACK);
            gfx::endCanvas();
        } else if (bgVideo_) {  // the song's video in place of the stage and the characters
            gfx::beginCanvas();
            drawBackgroundVideo();
            gfx::endCanvas();
        } else {
            gfx::beginCanvas(0.94f * camZoom_, camFocus_);
            stage_.drawBack(now);
            const bool demise = left_.id == CharId::Demise;
            // As large as FNF's cast on its stages (issue #36); characters
            // from files (Options > Characters...) at their own size.
            for (int i = 0; i < 2; ++i)
                if (fileChar_[i]) drawFloorShadow(fileShadow_[i].at, fileShadow_[i].look);
            if (fileChar_[0]) renderer_.drawLoose(*fileChar_[0]);
            else drawCharacter(left_, {320, 640}, demise ? 1.14f : 1.2f, now, false);
            if (fileChar_[1]) renderer_.drawLoose(*fileChar_[1]);
            else drawCharacter(right_, {960, 652}, 1.2f, now, true);
            stage_.drawFront(now);
            gfx::endCanvas();
        }

        gfx::beginCanvas();
        if (!bgVideo_ && !bgHidden_) stage_.drawOverlay();
        if (minePulse_ > 0) DrawRectangleRec(gfx::visibleRect(), fade(Color{200, 0, 30, 255}, minePulse_ * 0.35f));
        gfx::endCanvas();

        gfx::beginCanvas(hudZoom_);
        drawUnderNotes();
        drawLanes();
        fx_.draw(true);
        drawOverNotes();
        drawHud();
        gfx::endCanvas();
        gfx::beginCanvas();
        drawNotices();
        drawBotEnergy();
        gfx::endCanvas();
    }
    if (phase_ == Phase::Paused && !rendering_ && !shotFits) {  // the first paused frame (or a new window size)
        freePauseShot();
        Image shot = gfx::loadScreenImage();
        if (shot.data) pauseShot_ = LoadTextureFromImage(shot);
        UnloadImage(shot);
    }

    gfx::beginCanvas();
    // HaxePixel's boxes (issue #96): over the whole picture, as the
    // watermark - the HUD camera's fades, alpha, zoom and shaders, and
    // whatever camOther covers the screen with, leave them be. Before the
    // visualizer, which steps aside for them.
    if (!cutscene_ && (showcase_ == kShowcaseThreadV1 || showcase_ == kShowcaseThreadV2)) {
        const bool compact = showcase_ == kShowcaseThreadV1;
        const int bf = playerLeft_ ? 0 : 1, opp = 1 - bf;
        const Count hits[] = {session_.opponentHits, session_.judged(), session_.opponentHits + session_.judged()};
        const Count rate[] = {npsOpp_, nps_, npsOpp_ + nps_};
        const Count peak[] = {maxNpsOpp_, maxNps_, maxNpsBoth_};
        const auto& prefs = app().settings;
        auto pairText = [&](int i) { return fmtThousands(rate[i]) + " / " + fmtThousands(peak[i]); };
        auto row = [&](const char* label, int i) {
            std::string t = label;
            if (prefs.npsText) t += " NPS: " + pairText(i);
            return t + "  Notes: " + fmtThousands(hits[i]);
        };
        std::vector<std::string> rows;
        if (compact) rows = {row("Opp", opp), row("BF", bf), row("Total", 2)};
        else {
            rows = {TextFormat("FPS: %d   Frame: %.2f ms", GetFPS(), GetFrameTime() * 1000.0),
                    TextFormat("1%% low: %.1f   0.1%% low: %.1f", lowOne_, lowTenth_),
                    "NOTES", "Passed: " + fmtThousands(hits[2]),
                    "BF: " + fmtThousands(hits[bf]) + "   Opp: " + fmtThousands(hits[opp])};
            if (prefs.npsText) {
                rows.insert(rows.end(), {"NPS / MAX", "BF: " + pairText(bf), "Opp: " + pairText(opp), "Total: " + pairText(2)});
            }
            rows.push_back("RENDER / MAX");
            rows.push_back("Drawn heads: " + std::to_string(drawnNotes_));
            rows.insert(rows.end(), {"Rendered: " + fmtThousands(rendered_) + " / " + fmtThousands(maxRendered_),
                "Skipped: " + fmtThousands(skippedNow_) + " / " + fmtThousands(maxSkipped_)});
            rows.push_back("STREAM");
#ifdef GH_ENABLE_GHX
            if (paged_) {
                rows.push_back("Buffer: " + std::to_string(paged_->activeNotes()) + " notes");
                rows.emplace_back(TextFormat("Ahead target: %.0f ms", threadAheadMs_));
            } else
#endif
            rows.push_back("Buffer: -   Ahead: -");
            rows.insert(rows.end(), {"SYSTEM",
                TextFormat("RAM: %.1f MiB   CPU: %.1f%%", app().processMiB(), double(app().processCpuPercent()))});
            if (app().graphicsPercent() >= 0) rows.emplace_back(TextFormat("GPU: %.1f%%", app().graphicsPercent()));
        }
        if (showcaseNm(0) || showcaseNm(1)) rows.push_back("NM: " + fmtThousands(session_.noteMultiplier(opp)) + " / " + fmtThousands(session_.noteMultiplier(bf)));
        float y = compact ? gfx::H - 12 - float(rows.size()) * 21 : 100;
        for (const auto& t : rows) {
            const float w = gfx::measure(FontId::Ui, t, 17).x;
            const float px = 17 * std::min(1.0f, (gfx::W - 32.0f) / std::max(1.0f, w));
            gfx::text(FontId::Ui, t, 16, y, px, WHITE, Align::Left, 2.0f, BLACK);
            y += 21;
        }
    }
    if (showcase_ == kShowcaseHaxePixel && !cutscene_) drawShowcaseBoxes();
    if (showcaseMega() && !cutscene_) drawShowcaseMega();  // MegaOllz's Version too (issue #109)
    // The box HUDs too (HUD.lua's script draws them on camOther); while you
    // play, Hide HUD hides them with the rest.
    if (boxHud_ != kBoxHudOff && !cutscene_ && (showcase_ != kShowcaseOff || !app().settings.hideHud)) drawBoxHud();
    drawVisualizer();
    drawWatermark();
    drawYtWatermark();
    drawShameWatermark();
    if (req_.mp) drawRoom();
    if (phase_ == Phase::Paused) drawPause();
    if (phase_ == Phase::Paused && modsPanel_.open()) modsPanel_.draw();  // issue #190
    if (phase_ == Phase::Dead) drawDead();
    drawDebugLog();
    if (debugOverlay_) drawDebugOverlay();
    gfx::endCanvas();
}

// ------------------------------------------------------------------- setup --

// Options > Camera zoom on beat, and After the last note (issue #224): the
// beat's bops, on to the song's end (as Psych) or until every note has been
// played. Zoom events from charts and scripts are not bops: they always work.
bool PlayState::beatBops() const {
    const Settings& s = app().settings;
    return s.camZoom && (s.camBopAfterNotes || !session_.allResolved());
}

bool PlayState::noMultipliers() const {
    if (chart_.explicitWr) return true;
    if(pagedMode())return true;
    // A replay plays as it was recorded: the chart's totals, its Change Note
    // Multiplier events and so its score follow the run's own mode.
    if (replaying_ && playback_.noMultipliers >= 0) return playback_.noMultipliers != 0;
    return !req_.preview && (app().settings.wrMode || app().mods.noMultipliers);
}

bool PlayState::canSkipTime() const {
    return songStarted_ && !req_.preview && !replaying_ && !rendering_ && !pagedMode() && shownLengthMs() > 1000;
}

// "1:23 / 3:40": where Skip Time would start the song, and its length.
std::string PlayState::skipTimeText() const {
    auto mmss = [](double ms) {
        const long long s = (long long)std::floor(std::max(0.0, ms) / 1000.0);
        return std::to_string(s / 60) + ":" + (s % 60 < 10 ? "0" : "") + std::to_string(s % 60);
    };
    return mmss(skipTimeMs_) + " / " + mmss(shownLengthMs());
}

std::vector<std::string> PlayState::pauseItems(bool psychNames) const {
    if (req_.mp) return {"Resume", "Back to the room"};  // a room's song goes on for the others (issue #206)
    std::vector<std::string> v = {"Resume", psychNames ? "Restart Song" : "Restart"};
    if (canSkipTime()) v.push_back("Skip Time");  // H-Slice's, after Restart Song (issue #104)
    v.push_back("Options");
    if (modsInPause()) v.push_back("Game Modifiers");  // issue #190, as JS Engine's
    if (chartHasMultipliers_ && !app().settings.wrMode)
        v.push_back(app().mods.noMultipliers ? "Keep Note Multipliers" : "Remove Note Multipliers");
#ifdef GH_ENABLE_GHX
    if(paged_ && !psych_ && chart_.events.empty() && cfg_.practice && songStarted_) {
        v.push_back("GHX -10 seconds (reset score)");
        v.push_back("GHX +10 seconds (reset score)");
    }
#endif
    v.push_back("Exit to menu");
    return v;
}

void PlayState::setup() {
    App& a = app();
    chart_ = std::move(prep_.chart);
    layered_ = !prep_.layeredFile.empty();
    // Options > Rating names: the list read once, as the song starts.
    {
        const std::string& want = a.settings.ratingNames;
        ratingKind_ = equalsI(want, "Psych") ? 1 : equalsI(want, "Ranks") ? 2 : 0;
        ratingList_ = RatingList();
        if (!want.empty() && !ratingKind_ && loadRatingList(want, findRatingLists(a.ratingRoots()), ratingList_)) ratingKind_ = 3;
    }
    // Note multipliers and compressed spam (issues #58 and #68): with WR mode
    // or Note multipliers OFF the chart plays as if it had neither -
    // Change Note Multiplier events do nothing (event()), and each note of a
    // file that packs notes into counts counts once: compressed spam, and
    // the runs a .ghc, .ghn or .ghb of 2.5.0 to 2.8.x saves as counts, as
    // record lists count them (3.0.5) - unless Options > Counts saved in a
    // file says Every note (2.8.0 to 3.0.4's way, issue #124), which WR mode's
    // tags then say ("WR Mode (counts)"). A replay counts as it was played.
    chartNmEvents_ = wrModeRefusal(chart_) == WrRefusal::kMultipliers;
    const int wrCounts = replaying_ ? (playback_.wrCounts >= 0 ? int(playback_.wrCounts) : kWrCountsEvery)
                                    : a.settings.wrCounts;
    wrCounts_ = wrCounts;
    chartHasMultipliers_ = countsEachOnce(chart_, wrCounts) || chartNmEvents_;
    if (noMultipliers() && countsEachOnce(chart_, wrCounts)) chart_.countEachOnce();
    wrCountsTag_ = !req_.preview && a.settings.wrMode && noMultipliers() && wrCountsTagged(chart_, wrCounts);
    a.wrCountsTag = wrCountsTag_;
    // Game Modifiers that change the chart (issue #104), as Freeplay's other
    // modifiers (not in story mode or the editor's preview; a WR run plays
    // the chart as it is); a replay: as it was played. Jack Amount stops
    // short of kMaxJackNotes notes. A chart played page by page keeps its
    // notes as the file has them.
    const bool freeplayMods = !req_.story && !req_.preview;
    bool pagedChart = false;
#ifdef GH_ENABLE_GHX
    pagedChart = bool(prep_.paged);
#endif
    const bool chartMods = freeplayMods && !a.settings.wrMode && !pagedChart;
    bothSides_ = replaying_ ? playback_.bothSides && !pagedChart : chartMods && a.mods.bothSides;
    jacks_ = replaying_ ? playback_.jacks : chartMods ? a.mods.jacks : 0;
    notesPerHit_ = replaying_ ? playback_.notesPerHit : chartMods ? a.mods.notesPerHit : 1;
    if (pagedChart || chart_.explicitWr) jacks_ = 0, notesPerHit_ = 1;
    if (bothSides_) chart_.playBothSides();
    if (jacks_ > 0) {
        const int want = jacks_;
        jacks_ = chart_.addJacks(want, kMaxJackNotes);
        if (jacks_ < want)
            std::printf("[modifiers] Jack Amount %d would pass %zu notes: %d copies a note\n", want, kMaxJackNotes, jacks_);
    }
    if (notesPerHit_ > 1) chart_.multiplyNotes(uint64_t(notesPerHit_));
    // JS Engine's CrossFade (issue #74): the sections with crossFade on, and
    // the Cross Fade note types.
    crossFadeSections_.clear();
    // Disk timelines retain the interpreted flag; no dense bitmap needed.
    if (!chart_.sectionTimeline) for (size_t i = 0; i < chart_.sections.size(); ++i)
        if (chart_.sections[i].extras.find("crossFade") != std::string::npos &&
            edtools::sectionFlag(chart_.sections[i].extras, "crossFade")) {
            crossFadeSections_.resize(chart_.sections.size(), 0);
            crossFadeSections_[i] = 1;
        }
    crossFadeTypes_[0] = crossFadeTypes_[1] = -1;
    for (size_t i = 1; i < chart_.noteTypes.size(); ++i) {
        if (chart_.noteTypes[i] == "Cross Fade") crossFadeTypes_[0] = int(i);
        if (chart_.noteTypes[i] == "GF Cross Fade") crossFadeTypes_[1] = int(i);
    }
    cfg_.ghostTapping = a.settings.ghostTapping;
    cfg_.botplay = (!req_.story && a.mods.botplay) || req_.preview;  // the editor's preview plays itself
    cfg_.practice = !req_.story && !req_.preview && a.mods.practice;
    cfg_.rate = rate_;
    // Psych's hit windows, Safe Frames (frames of 1/60 s) and Rating Offset.
    cfg_.windows[kDivine] = a.settings.sickWindow;
    cfg_.windows[kGrace] = a.settings.goodWindow;
    cfg_.windows[kMortal] = a.settings.badWindow;
    cfg_.windows[kSinful] = a.settings.safeFrames / 60.0 * 1000.0;
    cfg_.ratingOffset = a.settings.ratingOffset;
    cfg_.ezSpam = a.settings.ezSpam && !a.settings.wrMode;  // WR runs hit notes one press at a time
    cfg_.healthGain = freeplayMods ? a.mods.healthGain : 1.0;
    cfg_.healthLoss = freeplayMods ? a.mods.healthLoss : 1.0;
    cfg_.instakill = freeplayMods && a.mods.instakill;
    // Options > Over health (issue #104): which side's health may pass the bar's end.
    const int over = replaying_ ? playback_.overHealth : a.settings.overHealth;
    cfg_.overBf = over == kOverHealthBf || over == kOverHealthBoth;
    cfg_.overOpp = over == kOverHealthOpp || over == kOverHealthBoth;
    // Options > Act as one hit for holds (issue #104); off, held notes give
    // health a step of the song at a time.
    cfg_.holdsOneHit = replaying_ ? playback_.holdsOneHit : a.settings.holdsOneHit;
    cfg_.holdAutoHits = replaying_ ? playback_.holdAutoHits : std::clamp(a.settings.holdAutoHits, 0, 3);  // issue #242
    cfg_.cpuSpreadMs = replaying_ ? playback_.cpuSpread : double(std::clamp(a.settings.cpuSpread, 0, 160));  // issue #243
    cfg_.stepMsAt = [this](double ms) { return chart_.stepMs(ms); };
    playerLeft_ = freeplayMods && a.mods.mirror && !bothSides_;
    // Showcase Mode (issue #69): the song plays itself, as JS Engine's did
    // (a replay keeps its own presses); the chart editor's preview shows it
    // too, as the song will look (issue #114).
    showcase_ = a.settings.showcase;
    // The box HUDs: Options > Box HUD while you play; in Showcase Mode only
    // their own presets (each preset has its own look).
    boxHud_ = showcase_ == kShowcaseHudLua  ? kBoxHudLua
              : showcase_ == kShowcaseAndre ? kBoxHudAndre
              : showcase_ != kShowcaseOff   ? kBoxHudOff
                                            : std::clamp(a.settings.boxHud, 0, kBoxHudCount - 1);
    greenScreen_ = showcase_ != kShowcaseOff && a.settings.showcaseGreen;
    bgHidden_ = greenScreen_ || !a.settings.charsAndBg;
    if (showcase_ != kShowcaseOff) cfg_.botplay = true;
    if (replaying_) {
        cfg_.botplay = false;
        cfg_.practice = true;  // a replay never ends early
        cfg_.ghostTapping = playback_.ghostTapping;
        for (int k = 0; k < kRatingCount; ++k) cfg_.windows[k] = playback_.windows[k];  // judged as it was played
        cfg_.ratingOffset = playback_.ratingOffset;
        cfg_.ezSpam = playback_.ezSpam;
        cfg_.healthGain = playback_.healthGain;
        cfg_.healthLoss = playback_.healthLoss;
        cfg_.instakill = playback_.instakill;
        playerLeft_ = playback_.mirror;
    }
    // Rendering mode: the song plays by itself and is recorded from here on.
    if (renderAsked_) {
        rendering_ = a.startRender(entry_->title, req_.diff);
        if (rendering_) cfg_.botplay = true;
    }
    // Options > CPU control (issue #243): your own songs (not a week's, a
    // room's or the editor's preview), with no bot playing; a replay turns
    // it on and off where its run did. Options > Spam all keys (issue #245).
    cpuAllowed_ = !req_.story && !req_.preview && !req_.mp && !cfg_.botplay;
    cpuKey_ = cpuAllowed_ && !replaying_ && a.settings.cpuControl == 1 ? a.settings.cpuKey : 0;
    spamMode_ = !replaying_ && !cfg_.botplay && !req_.preview ? std::clamp(a.settings.spamAll, 0, 2) : 0;
    spamKey_ = spamMode_ ? a.settings.spamKey : 0;
    spamStep_ = 1000.0 / double(std::clamp(a.settings.spamRate, 2, 60));
    const CharId opp = entry_->builtin ? charFromName(entry_->opponent) : CharId::Shade;
    left_ = CharacterState{};
    left_.id = opp;
    left_.tint = gfx::rgb(entry_->color);
    right_ = CharacterState{};
    right_.id = CharId::Herald;
    leftColor_ = opp == CharId::Shade ? gfx::rgb(entry_->color) : charColor(opp);
    rightColor_ = charColor(CharId::Herald);
    stage_.init(entry_->builtin ? entry_->def->stage : 3, gfx::rgb(entry_->color), a.settings.lowDetail, a.settings.flashing);
    keyLane_.assign(Input::kMaxCodes, -1);
    const auto lk = a.settings.laneKeys(chart_.keysOf(1));  // the player's keys (Leather Engine: its own count)
    for (int l = 0; l < int(lk.size()); ++l)
        for (int code : lk[size_t(l)])
            if (code > 0 && code < Input::kMaxCodes) keyLane_[size_t(code)] = l;
    for (int l = 0; l < chart_.keysOf(1) && l < kMaxKeys; ++l) keyLane_[size_t(kTouchLane + l)] = l;  // on-screen lanes
    // Lanes no key reaches (a chart of more keys than the keyboard has): the
    // bot plays them, unless the lanes are touched (each one is a column then).
    cfg_.keylessLanes.reset();
    if (!a.touchMode)
        for (int l = 0; l < chart_.keysOf(1) && l < kMaxKeys; ++l)
            if (size_t(l) >= lk.size() || lk[size_t(l)].empty()) cfg_.keylessLanes.set(size_t(l));

    // The notes are ready before the scripts run: what onCreate and
    // onCreatePost change on them (noAnimation, noteType, hitCausesMiss...
    // through unspawnNotes) stays when the song starts, as in Psych.
#ifdef GH_ENABLE_GHX
    pagedLenient_=prep_.pagedLenient;
    if(prep_.paged) {
        ghxCheckScriptIdentityRange(chart_,prep_.paged->count());
        ghxCheckGraphicalClock(chart_,chart_.lengthMs);
        cfg_.practice=true; // experimental; never submit a record
        cfg_.ezSpam=false;  // one press per note (except ordinary botplay)
        const double pxPerMs=0.45*scrollSpeed()/rate_;
        const double reach=(gfx::H*1.5+noteSize())/(pxPerMs*ghxMinScrollMultiplier(chart_,pagedLenient_));
        if(!std::isfinite(reach)||reach<=0||reach>30000)
            throw std::runtime_error("Paged GHX: unsupported scroll speed (viewport exceeds 30 seconds)");
        GhxPagingConfig paging;
        // Prepared source has already passed the explicit admission budget.
        paging.sourceOptions.maxNotes=std::max(paging.sourceOptions.maxNotes,prep_.paged->count());
        paging.lookAheadMs=std::max(2000.0,reach+100);
        threadAheadMs_ = paging.lookAheadMs;
        paging.retentionMs=std::max(500.0,reach*0.5+100);
        paged_=std::make_unique<GhxPagedSession>(std::move(prep_.paged),session_,cfg_,paging);
        notices_.push_back({"GHX experimental",pagedLenient_?"Paged practice; no saved scores. The song's scripts run on the notes near the screen.":"Paged practice; no saved scores. Adapted scripts only.",a.now,1});
    } else
#endif
    session_.init(chart_, cfg_);
    sessionFresh_ = true;
    // Script note ids: every note in chart order.
    noteOrder_.clear();
    {
        std::vector<NoteRef> refs(chart_.notes.size(), NoteRef{0, 0, 0});
        for (int side = 0; side < 2; ++side)
            for (int l = 0; l < chart_.keys; ++l) {
                const auto& v = session_.lane(side, l);
                for (size_t i = 0; i < v.size(); ++i)
                    if (v[i].id < refs.size()) refs[v[i].id] = NoteRef{uint8_t(side), uint16_t(l), uint32_t(i)};
            }
        noteOrder_ = std::move(refs);
    }

    findGfSections();
    // The audio's length as Psych counts it (the instrumental's, or the
    // longest voice track's without one), known before the scripts start.
    audioLenMs_ = 0;
    if (prep_.inst) audioLenMs_ = double(prep_.inst->frames()) * 1000.0 / Mixer::kRate;
    else
        for (const PcmPtr* t : {&prep_.voiceP, &prep_.voiceO})
            if (*t) audioLenMs_ = std::max(audioLenMs_, double((*t)->frames()) * 1000.0 / Mixer::kRate);
    if(pagedMode())ghxCheckGraphicalClock(chart_,std::max(chart_.lengthMs,audioLenMs_+chart_.songOffsetMs));
    openBackgroundVideo();
    creating_ = true;  // onCreate / onCreatePost: no note has come yet
    psych_ = !entry_->builtin && (!pagedMode() || ghxNeedsPsych(chart_)) && setupPsych();
    if(pagedMode() && ghxNeedsPsych(chart_) && !psych_)throw std::runtime_error("Paged GHX: Psych scene unavailable");
    creating_ = false;
#ifdef GH_ENABLE_GHX
    if(paged_){pagedScriptDirty_=true;pagedScriptRefs_.clear();}
#endif
    if (!splashReady_) setupSplashes();  // the built-in songs: Psych's splashes from the Psych copy
    if (!psych_) {
        // After the splashes: they look where the song's scene looks, which
        // the characters' folders would change.
        setupFileCharacters();
        if (fileChar_[0]) leftColor_ = rgbColor(fileChar_[0]->barColor);
        if (fileChar_[1]) rightColor_ = rgbColor(fileChar_[1]->barColor);
    }
    updateDrain();  // Freeplay's Opponent Health Drain, or the opponent's health_drain
    if (!psych_) layoutStrums();  // Psych mode laid them out before its scripts ran
    if (psych_) {
        leftColor_ = rgbColor(barColor_[0]);
        rightColor_ = rgbColor(barColor_[1]);
    }
    if (!req_.preview) {
        mixer().setTracks(prep_.inst, prep_.voiceP, prep_.voiceO);
        mixer().setRate(rate_);
    }
    if (a.settings.preDrawNotes) preDrawNotes();
    restart();
}

// Options > GODS HAND OPTIMIZATION > Pre-draw notes (issue #263): while the
// song loads, every picture its notes use - the note skin in use and each
// other skin its note types, sides and receptors take, under each shader
// that colours them (the lane's, a preset's, three colours of its own, 0.6.3's
// swap), the game's own notes, and the splashes' pictures - is drawn once to a
// small picture out of sight. A graphics driver may make a picture or a
// shader ready only when it is first used (on some phones a frame or more):
// the first notes, and the first spam, no longer wait for that.
void PlayState::preDrawNotes() {
    if (!IsWindowReady()) return;
    RenderTexture2D rt = LoadRenderTexture(128, 128);
    if (!rt.id) return;
    refreshNoteLooks();
    const PsychUi& ui = psychUi();
    std::vector<int> skins{-1};
    for (const NoteLook& L : noteLooks_) skins.push_back(L.skin);
    for (const int sk : sideSkin_) skins.push_back(sk);
    for (const auto& kv : skinOfKey_) skins.push_back(kv.second);
    std::sort(skins.begin(), skins.end());
    skins.erase(std::unique(skins.begin(), skins.end()), skins.end());
    std::vector<int> dirs;
    for (int side = 0; side < 2; ++side)
        for (int lane = 0; lane < chart_.keysOf(side); ++lane) dirs.push_back(gfx::laneDir(chart_.keysOf(side), lane));
    std::sort(dirs.begin(), dirs.end());
    dirs.erase(std::unique(dirs.begin(), dirs.end()), dirs.end());
    const Vector2 c{64, 64};
    const float size = 64;
    const uint32_t colours[3] = {0xF9393Fu, 0xFFFFFFu, 0x651038u};
    const float swap[3] = {0.1f, 0.0f, 0.0f};
    BeginTextureMode(rt);
    ClearBackground(BLANK);
    for (const int dir : dirs) {
        for (const int sk : skins) {
            if (sk >= 0 && !ui.hasPiece(sk, dir, 0) && !ui.hasPiece(sk, dir, 1) && !ui.hasPiece(sk, dir, 2)) continue;
            for (int pass = 0; pass < 5; ++pass) {  // as it is, the lane's, a preset's, its own three, swapped
                if (pass == 1) ui.beginDir(dir);
                else if (pass == 2) ui.beginTinted(dir);
                else if (pass == 3) ui.beginColours(colours);
                else if (pass == 4) ui.beginSwap(swap);
                const uint32_t rgb = pass == 2 ? colours[0] : notecolor::kOwn;
                ui.note(dir, c, size, 1.0f, 0.0f, rgb, sk);
                for (int state = 0; state < 3; ++state) ui.strum(dir, c, size, state, 1.0f, 0.0f, 0.0, rgb, sk);
                ui.hold(dir, c.x, 8, 120, size * 0.3f, 1.0f, rgb, true, sk);
                if (pass == 1 || pass == 2) ui.endDir();
                else if (pass > 2) ui.endColours();
            }
        }
        gfx::drawNote(dir, c, size);  // the game's own
        gfx::drawReceptor(dir, c, size, WHITE);
        gfx::drawSustain(dir, c.x, 8, 120, size * 0.3f, 1.0f, true);
    }
    for (const SplashSheet& sheet : splashSheets_)
        for (const std::string& file : sheet.files)
            if (const Texture2D* t = renderer_.texture(file); t && t->id)
                DrawTexturePro(*t, {0, 0, float(t->width), float(t->height)}, {0, 0, 128, 128}, {0, 0}, 0, WHITE);
    EndTextureMode();
    UnloadRenderTexture(rt);
}

void PlayState::layoutStrums() {
    App& a = app();
    const Settings& s = a.settings;
    const bool middlescroll = middle();  // Play Both Sides: in the middle too
    const int K = chart_.keys;
    scene::Scene& sc = *scene_;
    sc.keys = K;
    sc.strums.assign(size_t(2 * K), scene::Strum{});
    for (int side = 0; side < 2; ++side) {
        // Each side's own lanes (Leather Engine charts: a key count per side).
        const int Ks = chart_.keysOf(side);
        const float w = laneWidth(Ks);
        for (int lane = 0; lane < K; ++lane) {
            scene::Strum& st = strum(side, lane);
            st.visible = lane < Ks && (side == 1 || !bothSides_);  // JS Engine: Play Both Sides hides the opponent's
            st.downScroll = s.downscroll;
            float cx, cy = s.downscroll ? gfx::H - 112.0f : 112.0f;
            if (psych_ && K == 4) {
                // Psych Engine's own strum positions, so scripts line up.
                const float baseX = middlescroll ? -278.0f : 42.0f;
                float x = baseX + 50 + 112.0f * float(lane) + (side == 1 ? gameW_ * 0.5f : 0.0f);
                if (middlescroll && side == 0) {
                    x += 310;
                    if (lane > 1) x += gameW_ * 0.5f + 25;
                }
                st.x = x;
                st.y = s.downscroll ? gfx::H - 150.0f : 50.0f;
                if (middlescroll && side == 0) st.alpha = 0.35f;
            } else {
                if (middlescroll) {
                    if (side == 1) cx = 640.0f + (float(lane) - (Ks - 1) * 0.5f) * w;
                    else {
                        const int half = (Ks + 1) / 2;
                        cx = lane < half ? 90.0f + lane * w * 0.8f : gfx::W - 90.0f - float(Ks - 1 - lane) * w * 0.8f;
                        st.alpha = 0.35f;
                        st.scaleX = st.scaleY = 0.7f * 0.8f;
                    }
                } else {
                    const bool left = (side == 1) == playerLeft_;
                    cx = (left ? 320.0f : 960.0f) + (float(lane) - (Ks - 1) * 0.5f) * w;
                }
                st.x = cx - 56.0f;
                st.y = cy - 56.0f;
            }
            if (psych_ && playerLeft_ && K == 4 && !middlescroll) {
                // Playing as the opponent: the player's lanes are on the left.
                st.x = 42.0f + 50 + 112.0f * float(lane) + (side == 0 ? gameW_ * 0.5f : 0.0f);
            }
            st.defX = st.x;
            st.defY = st.y;
            st.defScale = st.scaleX;
        }
    }
}

scene::Strum& PlayState::strum(int side, int lane) { return scene_->strums[size_t(side == 0 ? lane : chart_.keys + lane)]; }
const scene::Strum& PlayState::strum(int side, int lane) const {
    return scene_->strums[size_t(side == 0 ? lane : chart_.keys + lane)];
}

Vector2 PlayState::strumCenter(int side, int lane) const {
    const scene::Strum& s = strum(side, lane);
    return {s.x + 56.0f, s.y + 56.0f};
}

// One lane's width: up to 9 keys the lanes share 500 pixels a side; from 10
// keys on, the widths of the extra keys scripts (18 keys: 33 pixels).
float PlayState::laneWidth(int keys) const {
    const int K = std::clamp(keys > 0 ? keys : chart_.keys, 1, kMaxKeys);
    if (K > ek::kTableKeys) return ek::manyLaneWidth(K);
    return K >= 10 ? ek::kLaneWidth[K] : std::min(112.0f, 500.0f / float(K));
}

float PlayState::noteSize() const { return laneWidth() * 0.94f; }

double PlayState::scrollSpeed() const {
    const App& a = app();
    const Settings& s = a.settings;
    double base = s.scrollSpeed > 0.001f ? s.scrollSpeed : chart_.speed;
    if (!req_.preview && a.mods.scrollType == 1) base *= a.mods.scrollValue;  // Freeplay modifiers
    else if (!req_.preview && a.mods.scrollType == 2) return a.mods.scrollValue;  // constant: scroll speed events do nothing (Psych)
    if (!req_.preview && a.mods.noSpeedChanges) return base;  // no scroll speed changes (issue #104): events and scripts neither
    return base * speedMult_;
}

void PlayState::restart() {
    App& a = app();
    scene::Character::setPoseLengths(a.settings.poseLengthBf, a.settings.poseLengthOpp);  // Options: Sing pose length (#104)
    if (psych_ && scene_ && scene_->stage.pixel && a.settings.pixelNotes && !pixelNotes_)
        pixelNotes_ = psychUi().usePixelNotes(true, a.userDir + "cache/");  // Psych's pixel notes on a pixel stage (#104)
    if (!sessionFresh_) {
#ifdef GH_ENABLE_GHX
        if(paged_) {
            try {paged_->restart(cfg_);} catch(const std::exception& ex) {
                phase_=Phase::Error;error_=ex.what();mixer().stop();return;
            }
        } else
#endif
        session_.init(chart_, cfg_);
    }
    sessionFresh_ = false;
    popups_.clear();
    fx_.clear();
    splashes_.clear();
    for (auto& side : holdCovers_)
        for (HoldCover& h : side) h = HoldCover{};
    std::fill(&burstAt_[0][0][0], &burstAt_[0][0][0] + 2 * kMaxKeys * kBurstSlots, 0.0);
    std::fill(std::begin(boxW_), std::end(boxW_), 0.0f);  // HaxePixel's boxes start as wide as their counts
    boxAt_ = -1;
    if (scene_) {  // no ghosts left from the last try (issue #74)
        scene_->ghosts.clear();
        for (scene::Character* c : {scene_->bf.get(), scene_->dad.get(), scene_->gf.get()})
            if (c) c->ghostRow = -(1LL << 62);
    }
    splashSeed_ = 1;  // the same splashes each time the song is played (or rendered)
    for (int s = 0; s < 2; ++s)
        for (int l = 0; l < kMaxKeys; ++l) {
            confirmAt_[s][l] = confirmUntil_[s][l] = 0;
            keptHold_[s][l] = -1;
            confirmColor_[s][l] = notecolor::kOwn;
        }
    for (bool& b : confirmHeld_) b = false;
    for (int& h : heldCount_) h = 0;
    record_.events.clear();
    replayIdx_ = 0;
    // CPU control's Always (issue #243): on from the start (a replay turns
    // it on and off where its run did, among its presses).
    cpuUsed_ = spamUsed_ = spamDown_ = false;
    if (!replaying_ && cpuAllowed_ && a.settings.cpuControl == 2) setCpu(true, kCpuFromStart);
    leadMs_ = 60000.0 / chart_.bpmAt(0) * 5.0;
    lastBeat_ = clockPrev(chart_.clockAt(countdownToMs() - leadMs_, 1.0));  // where the clock starts (beginCountdown)
    lastStep_ = clockLastStepOfBeat(lastBeat_);
    lastCount_ = clockPrev(chart_.clockAt(-leadMs_, 1.0));
    lastSection_ = !chart_.hasSections() ? -100000 : 0;  // Psych: sectionHit from section 1 on
    lastFocus_ = -1;
    eventIdx_ = 0;
    presetNoteMultipliers();
    if (!req_.preview) {
        for (int t = 0; t < Mixer::kTrackCount; ++t) mixer().setTrackVolume(t, 1.0f);
        mixer().fadeTo(1.0f, 0.0f);
    }
    songMs_ = countdownToMs() - leadMs_;
#ifdef GH_ENABLE_GHX
    pagedClock_=songMs_;pagedScriptDirty_=true;pagedScriptRefs_.clear();
#endif
    healthShown_ = 1.0f;
    drainShown_ = 0;
    forgetSingers(-1);  // the multi-color health bar starts over (issue #104)
    camFocus_ = {640, 370};
    camZoom_ = hudZoom_ = 1.0f;
    zoomingOn_ = false;
    camTwist_ = twisted_ = false;  // JS Engine's Camera Twist starts over
    twistIntensity_ = 0;
    twistIntensity2_ = 3;
    twistAmount_ = twistShit_ = 1;
    npsWindow_.clear();
    nps_ = maxNps_ = npsOpp_ = maxNpsOpp_ = maxNpsBoth_ = Count();
    rendered_ = skippedNow_ = maxRendered_ = maxSkipped_ = Count();
    speedMult_ = 1.0;
    speedTweenDur_ = 0;
    left_.singUntil = right_.singUntil = -10;
    left_.dead = right_.dead = false;
    for (const scene::CharacterPtr& c : fileChar_)
        if (c) {
            c->specialAnim = c->stunned = false;
            c->holdTimer = c->heyTimer = 0;
            c->dance();
        }
    finished_ = songStarted_ = countdownStarted_ = endRequested_ = false;
    scriptKeys_.clear();
    if (!req_.preview) a.input.clear();
    // JS Engine: the song names the window (windowName), as long as it plays;
    // else its mod does (Threadripper Lite's data/windowTitleBase.txt).
    if (std::string wn = edtools::extraText(chart_.songExtras, "windowName"); (!wn.empty() || !modTitle_.empty()) && !req_.preview)
        setWindowTitle((wn.empty() ? modTitle_ : wn) + " - " + (chart_.title.empty() && entry_ ? entry_->title : chart_.title) +
                       (req_.story ? " (Story Mode)" : " (Freeplay)"));
    if (psych_ && scripts_ && scripts_->callStops("onStartCountdown")) {
        if (!req_.preview) mixer().stop();
        phase_ = Phase::Waiting;
        waitStart_ = a.now;
        return;
    }
    if (req_.preview) startPreview();
    else if (req_.mp) {  // a room's song: the countdown when the room's starts, for everyone at once (issue #206)
        phase_ = Phase::Waiting;
        waitStart_ = a.now;
    } else beginCountdown();
}

// The chart editor's preview starts where the editor is, as Psych's playtest
// from here: the notes before it pass by unjudged, and the events before it
// fire at once on the first update (Psych fires them as it reaches them).
void PlayState::startPreview() {
    countdownStarted_ = true;
    songMs_ = previewMs_ = req_.previewFromMs;
    session_.skipTo(req_.previewFromMs);
    lastBeat_ = clockPrev(chart_.clockAt(std::max(0.0, req_.previewFromMs), 1.0));
    lastCount_ = 0;  // no countdown
    lastStep_ = clockPrev(chart_.clockAt(std::max(0.0, req_.previewFromMs), 4.0));
    phase_ = Phase::Playing;
    if (scripts_) {
        scripts_->setGlobal("startedCountdown", true);
        scripts_->call("onCountdownStarted");
    }
}

void PlayState::beginCountdown() {
    if (countdownStarted_ && phase_ == Phase::Playing) return;
    if (req_.startOnMs >= 0 && !req_.preview) {
        startOnTime();
        return;
    }
    countdownStarted_ = true;
    platform::log("song " + req_.songId + " " + req_.diff);
    // A script's skipCountdown (Psych's; skipcountdown.lua): no countdown, nor
    // its sounds and pictures - the song from its start at once.
    if (skipCountdown_ && !req_.preview) {
        const double at = countdownToMs();
        mixer().play((at - chart_.songOffsetMs) / 1000.0);
        songMs_ = at;
        lastBeat_ = clockPrev(chart_.clockAt(std::max(0.0, at), 1.0));
        lastCount_ = chart_.clockAt(0.0, 1.0);  // no ticks left
        lastStep_ = clockPrev(chart_.clockAt(std::max(0.0, at), 4.0));
        phase_ = Phase::Playing;
        if (scripts_) {
            scripts_->setGlobal("startedCountdown", true);
            scripts_->call("onCountdownStarted");
        }
        return;
    }
    // Five beats before what comes first, the music or the chart: a positive
    // song offset (the music after the chart's start) adds its time to the
    // audio's lead-in, so no note comes before the player can play it.
    const double from = countdownToMs() - leadMs_;
    mixer().play((from - chart_.songOffsetMs) / 1000.0);
    songMs_ = from;
    phase_ = Phase::Playing;
    if (scripts_) {
        scripts_->setGlobal("startedCountdown", true);
        scripts_->call("onCountdownStarted");
    }
}

// Skip Time (issue #104, H-Slice's): the song from startOnMs, as Psych's
// startOnTime - no countdown, the notes before it passed by unjudged (Psych
// clears them), the music from 350 ms before it; the events before it fire
// at once on the first update, as in the chart editor's preview.
void PlayState::startOnTime() {
    countdownStarted_ = true;
    const double at = std::max(0.0, req_.startOnMs);
    platform::log(TextFormat("song %s %s from %.1f s", req_.songId.c_str(), req_.diff.c_str(), at / 1000.0));
    session_.skipTo(at);
    const double from = at - 350.0;
    mixer().play((from - chart_.songOffsetMs) / 1000.0);
    songMs_ = from;
    lastBeat_ = clockPrev(chart_.clockAt(std::max(0.0, from), 1.0));
    lastCount_ = 0;  // no countdown
    lastStep_ = clockPrev(chart_.clockAt(std::max(0.0, from), 4.0));
    phase_ = Phase::Playing;
    if (scripts_) {
        scripts_->setGlobal("startedCountdown", true);
        scripts_->call("onCountdownStarted");
    }
}

// ------------------------------------------------------------------- input --

void PlayState::handleInput() {
    App& a = app();
    for (const InputEvent& e : a.input.events()) {
        const bool pauseKey = e.code == KEY_ESCAPE || e.code == KEY_BACK || e.code == kPadBase + GAMEPAD_BUTTON_MIDDLE_RIGHT ||
                              (e.code == KEY_ENTER && !a.input.isDown(KEY_LEFT_ALT) && !a.input.isDown(KEY_RIGHT_ALT));
        if (e.down && pauseKey && (e.code <= 0 || e.code >= Input::kMaxCodes || keyLane_[size_t(e.code)] < 0)) {
            if (rendering_) {  // stops the recording: the video keeps what was recorded
                stopRendering();
                exitToMenu();
                return;
            }
            if (scripts_ && scripts_->callStops("onPause")) continue;
            pause();
            return;
        }
        // F3: the debug overlay (unless F3 is a lane).
        if (e.down && e.code == KEY_F3 && !keyReserved(e.code)) {
            debugOverlay_ = !debugOverlay_;
            continue;
        }
        // Show Info's Debug Info (issue #220): PAGE UP/PAGE DOWN turn its
        // pages - UP/DOWN too while the bot plays, as in H-Slice.
        if (e.down && a.settings.showInfo == kShowInfoDebug) {
            const bool pageKey = (e.code == KEY_PAGE_UP || e.code == KEY_PAGE_DOWN) && !keyReserved(e.code);
            const bool botKey = (cfg_.botplay || replaying_) && (e.code == KEY_UP || e.code == KEY_DOWN);  // no lane is played then
            if (pageKey || botKey) {
                const int step = e.code == KEY_PAGE_UP || e.code == KEY_UP ? -1 : 1;
                infoPage_ = (infoPage_ + step + kInfoPages) % kInfoPages;
                continue;
            }
        }
        // 7: this song in the chart editor, as in Psych (unless 7 is a lane),
        // or what the song makes it do (JS Engine's event7).
        if (e.down && (e.code == KEY_SEVEN || e.code == KEY_KP_7) && !keyReserved(e.code) && !replaying_ && !cutscene_) {
            if (!songKey7()) openChartEditor();
            return;
        }
        // R: Psych's Reset button, an instant loss (unless R is a lane, Options:
        // Disable reset button, practice mode, a replay or before the song starts).
        if (e.down && e.code == KEY_R && !keyReserved(e.code) && !a.settings.noReset && !replaying_ && !cfg_.practice && !rendering_ &&
            songMs_ >= 0 && !cutscene_) {
            session_.setHealth(0);
            session_.dead = true;
            return;
        }
        // CPU control's key (issue #243) and Spam all keys' (issue #245), or
        // their touch buttons - unless a lane has the key.
        if (!replaying_ && e.code > 0 && e.code < Input::kMaxCodes && keyLane_[size_t(e.code)] < 0 &&
            ((cpuKey_ && e.code == cpuKey_) || (spamKey_ && e.code == spamKey_))) {
            const double t = std::min(songMs_, songMs_ - (a.now - e.t) * 1000.0 * rate_);
            if (cpuKey_ && e.code == cpuKey_) {
                if (e.down && !cutscene_) setCpu(!session_.cpu(), t);
            } else if (phase_ == Phase::Playing || !e.down) {
                spamPress(e.down, t);
            }
            continue;
        }
        if (e.code <= 0 || e.code >= Input::kMaxCodes || replaying_) continue;
        const int lane = keyLane_[size_t(e.code)];
        if (lane < 0) continue;
        if(phase_!=Phase::Playing)return;
        const double t = std::min(songMs_, songMs_ - (a.now - e.t) * 1000.0 * rate_);
        if (e.down) {
            if (heldCount_[lane]++ == 0) laneDown(lane, t);
        } else if (heldCount_[lane] > 0 && --heldCount_[lane] == 0) {
            laneUp(lane, t);
        }
    }
    // Replays feed the recorded presses at their song times.
    while (replaying_ && replayIdx_ < playback_.events.size() && playback_.events[replayIdx_].t <= songMs_) {
        const ReplayEvent& ev = playback_.events[replayIdx_++];
        if (ev.lane == kReplayCpu) {  // CPU control turned on or off (issue #243)
            setCpu(ev.down, ev.t);
            continue;
        }
        if (ev.lane >= chart_.keys) continue;
        if (ev.down) { heldCount_[ev.lane] = 1; laneDown(ev.lane, ev.t); }
        else { heldCount_[ev.lane] = 0; laneUp(ev.lane, ev.t); }
    }
}

void PlayState::strumHit(int side, int lane, double noteMs, uint8_t flags) {
    if (lane < 0 || lane >= kMaxKeys) return;
    confirmColor_[side][lane] = presetColor(side, lane, noteMs, flags);
    strumConfirm(side, lane);
}

// A part of the health bar (0 the left one): its own colour, then the
// colours of the others who sang its notes, in 11-pixel stripes from the
// bar's start (Options > Multi-color health bar, issue #104).
void PlayState::barPart(Rectangle r, float stripesFrom, int part, Color own, float alpha) const {
    if (!(r.width > 0)) return;
    const std::vector<uint32_t>& more = singerColors_[part & 1];
    if (more.empty() || !app().settings.multiColorBar) {
        DrawRectangleRec(r, gfx::fade(own, alpha));
        return;
    }
    constexpr float kStripe = 11.0f;
    const long long n = (long long)more.size() + 1;
    long long k = (long long)std::floor((r.x - stripesFrom) / kStripe);
    for (float x = r.x, right = r.x + r.width; x < right; ++k) {
        const float end = std::min(right, stripesFrom + float(k + 1) * kStripe);
        if (!(end > x)) break;
        const long long i = ((k % n) + n) % n;
        DrawRectangleRec({x, r.y, end - x, r.height}, gfx::fade(i == 0 ? own : rgbColor(more[size_t(i - 1)]), alpha));
        x = end;
    }
}

uint32_t PlayState::presetColor(int side, int lane, double noteMs, uint8_t flags) const {
    const int preset = app().settings.colorPreset();
    if (preset == notecolor::kNormal) return notecolor::kOwn;
    // Char-Based: the singer's health bar colour (Girlfriend's for her notes).
    uint32_t singerRgb = 0;
    if (preset == notecolor::kCharacter) {
        if ((flags & kFlagGF) && psych_ && scene_->gf) {
            singerRgb = scene_->gf->barColor & 0xFFFFFFu;
        } else if (const uint32_t other = lastSinger_[(side == 1) == playerLeft_ ? 0 : 1]) {
            singerRgb = other;  // another character sings the side's notes now (issue #104)
        } else {
            const Color singer = (side == 1) == playerLeft_ ? leftColor_ : rightColor_;
            singerRgb = uint32_t(singer.r) << 16 | uint32_t(singer.g) << 8 | uint32_t(singer.b);
        }
    }
    // Quant-Based: the beat division from the tempo change before the note
    // (JS Engine's). Rainbow: any hue, or 6 degree steps when the processor
    // draws the notes (a picture each colour). A skin with colours of its
    // own: JS Engine 0.6.3's colours for its red arrow (issue #174).
    const double turns = preset == notecolor::kRainbow ? notecolor::rainbowTurns(noteMs, chart_.beatAt(noteMs), app().settings.rainbowTime) : 0;
    return notecolor::of(preset, side, lane, preset == notecolor::kQuant ? chart_.beatsSinceTempoChange(noteMs) : 0, singerRgb, turns,
                         noteRaster_.cpu() ? 6.0 : 0.0, psychUi().presetArrows());
}

void PlayState::strumConfirm(int side, int lane) {
    if (lane < 0 || lane >= kMaxKeys) return;
    const double now = app().now;
    confirmAt_[side][lane] = now;
    // A note hit by the player's own key: lit while the key stays down. The
    // opponent's, the bot's and lanes with no key: 1.25 steps of the song's
    // tempo (Psych: Conductor.stepCrochet * 1.25 / 1000 / playbackRate) -
    // or, with Options > Strum light up style on Full-Anim (issue #54, as JS
    // Engine's), at least until the hit animation has played through, however
    // fast the song.
    if (side == 1 && heldCount_[lane] > 0 && !cfg_.botplay) {
        confirmHeld_[lane] = true;
        return;
    }
    double lit = chart_.stepMs(songMs_) * 1.25 / 1000.0 / rate_;
    if (app().settings.strumLitStyle == 1) {
        const double anim = psychUi().confirmSeconds(gfx::laneDir(chart_.keysOf(side), lane));
        lit = std::max(lit, anim > 0 ? anim : 1.0 / 6.0);  // God's Hand's own look: its flash (confirmGlow)
    }
    confirmUntil_[side][lane] = now + lit;
}

// A held note's receptor stays lit without starting its hit over (Sustain
// animation: Once, JS Engine's): its hit plays once and its last picture
// stays to the end of the hold. A frame slower than the light (a dense
// chart) never starts it over while the same hold goes on (issue #160).
void PlayState::strumKeepLit(int side, int lane, long long hold) {
    if (lane < 0 || lane >= kMaxKeys) return;
    const double now = app().now;
    if (side == 1 && heldCount_[lane] > 0 && !cfg_.botplay) {
        confirmHeld_[lane] = true;
        keptHold_[side][lane] = hold;
        return;
    }
    if (now >= confirmUntil_[side][lane] && keptHold_[side][lane] != hold) {  // not lit (a script, a new hold): lit as a hit
        strumConfirm(side, lane);
        keptHold_[side][lane] = hold;
        return;
    }
    keptHold_[side][lane] = hold;
    confirmUntil_[side][lane] = std::max(confirmUntil_[side][lane], now + chart_.stepMs(songMs_) * 1.25 / 1000.0 / rate_);
}

float PlayState::confirmGlow(int side, int lane, double* since) const {
    const double now = app().now;
    const bool lit = (side == 1 && confirmHeld_[lane] && heldCount_[lane] > 0) || now < confirmUntil_[side][lane];
    if (!lit) return 0;
    const double t = now - confirmAt_[side][lane];
    if (since) *since = t;
    return 0.65f + 0.35f * float(std::max(0.0, 1.0 - t * 6.0));  // a flash at the hit, then steady
}

#ifdef GH_ENABLE_GHX
bool PlayState::pagingCall(double eventMs,int lane,int input) {
    try {
        pagedClock_=std::max(pagedClock_,songMs_);
        pagedScriptDirty_=true;pagedScriptRefs_.clear();
        if(input==1)paged_->pressAt(lane,std::min(eventMs,pagedClock_),pagedClock_);
        else if(input==2)paged_->releaseAt(lane,std::min(eventMs,pagedClock_),pagedClock_);
        else paged_->update(pagedClock_);
        return true;
    } catch(const std::exception& ex) {
        phase_=Phase::Error;error_=ex.what();mixer().stop();return false;
    }
}
#endif
void PlayState::laneDown(int lane, double t) {
#ifdef GH_ENABLE_GHX
    if(paged_) {if(!pagingCall(t,lane,1))return;}
    else
#endif
    session_.press(lane, t);
    if (!pagedMode() && !replaying_ && !cfg_.botplay) record_.events.push_back({t, uint16_t(lane), true});
    if (scripts_) scripts_->call("onKeyPress", {scene::Value(double(lane))});
}

void PlayState::laneUp(int lane, double t) {
#ifdef GH_ENABLE_GHX
    if(paged_) {if(!pagingCall(t,lane,2))return;}
    else
#endif
    session_.release(lane, t);
    if (lane >= 0 && lane < kMaxKeys) confirmHeld_[lane] = false;  // Psych: back to static on release
    if (!pagedMode() && !replaying_ && !cfg_.botplay) record_.events.push_back({t, uint16_t(lane), false});
    if (scripts_) scripts_->call("onKeyRelease", {scene::Value(double(lane))});
}

// Options > CPU control (issue #243): the CPU plays the player's lanes from
// t on, or stops; the run keeps its score (the song's, or with bests of its
// own: CPU control scores, issue #262) and its replay turns it on and off at
// the same times.
void PlayState::setCpu(bool on, double t) {
    if (on == session_.cpu()) return;
    session_.setCpu(on, t);
    if (on) {
        cpuUsed_ = true;
        usingBotEnergy_ = false;
        session_.setAutoLanes(LaneMask());  // every lane the CPU's (Bot Energy waits)
    }
    if (!pagedMode() && !replaying_) record_.events.push_back({t, kReplayCpu, on});
    refreshCpuText();
}

bool PlayState::cpuShown() const {
    return session_.cpu() && !cfg_.botplay && !replaying_ && app().settings.cpuText > 0;
}

// Psych songs: BOTPLAY's object says CPU (or BOTPLAY) while the CPU plays,
// unless Options > CPU text is Silent.
void PlayState::refreshCpuText() {
    if (cfg_.botplay || replaying_ || showcase_ != kShowcaseOff) return;  // BOTPLAY or REPLAY is there
    if (scene::Sprite* o = hudObject("botplayTxt")) {
        o->visible = cpuShown();
        o->text.text = botEngineText_ = app().settings.cpuText == 1 ? "CPU" : "BOTPLAY";
    }
}

// Options > Spam all keys (issue #245): its key held is every lane's key held.
void PlayState::spamPress(bool down, double t) {
    if (down == spamDown_) return;
    spamDown_ = down;
    const int keys = std::min(chart_.keysOf(1), kMaxKeys);
    if (down) {
        spamUsed_ = true;
        spamNext_ = t + spamStep_ * rate_;
        for (int l = 0; l < keys; ++l)
            if (heldCount_[l]++ == 0) laneDown(l, t);
    } else {
        for (int l = 0; l < keys; ++l)
            if (heldCount_[l] > 0 && --heldCount_[l] == 0) laneUp(l, t);
    }
}

// Hold to spam: while the key is held, every lane only it holds is let go and
// pressed again each step of Options > Spam speed - not a lane holding a note.
void PlayState::spamTicks() {
    if (spamMode_ != 2 || !spamDown_ || phase_ != Phase::Playing) return;
    const double step = std::max(1.0, spamStep_ * rate_);
    const int keys = std::min(chart_.keysOf(1), kMaxKeys);
    for (int guard = 0; spamNext_ <= songMs_ && guard < 256; ++guard) {
        for (int l = 0; l < keys; ++l)
            if (heldCount_[l] == 1 && !session_.isHolding(1, l)) {
                laneUp(l, spamNext_);
                laneDown(l, spamNext_);
            }
        spamNext_ += step;
    }
    if (spamNext_ <= songMs_) spamNext_ = songMs_ + step;  // a long stall: on from now
}

// Touchscreens (the on-screen buttons): the whole screen is split into the
// player's lanes, with a PAUSE button in the corner.
TouchLayout PlayState::touchLayout() const {
    TouchLayout t;
    // A script holding the countdown that reads keys (EZ Edition's character
    // selector: LEFT, RIGHT, SPACE to choose, X to skip): a button for each.
    if (phase_ == Phase::Waiting && !scriptKeys_.empty() && !(substate_.active && substate_.pausesGame)) {
        t.pad = false;
        t.keys = {{"PAUSE", KEY_ESCAPE}};
        std::vector<int> order = scriptKeys_;  // the arrows first, then the others as the script asks for them
        std::stable_partition(order.begin(), order.end(),
                              [](int c) { return c == KEY_LEFT || c == KEY_DOWN || c == KEY_UP || c == KEY_RIGHT; });
        for (int code : order)
            if (code != KEY_ESCAPE) {
                std::string label = keyName(code);
                for (char& ch : label) ch = char(std::toupper(static_cast<unsigned char>(ch)));
                t.keys.push_back({label, code});
            }
        return t;
    }
    if (phase_ != Phase::Playing || (substate_.active && substate_.pausesGame)) return t;  // menus: arrows, OK, BACK
    t.pad = false;
    t.keysLeft = true;
    if (cutscene_) {
        t.keys = {{"SKIP", KEY_ENTER}};
        return t;
    }
    if (popupHold_) {  // a "Popup" window: tap anywhere to close it
        t.tapCode = KEY_ENTER;
        return t;
    }
    if (rendering_) {  // Render Mode: the song plays itself; the button ends the video
        t.keys = {{"STOP", KEY_ESCAPE}};
        return t;
    }
    t.keys = {{"PAUSE", KEY_ESCAPE}};
    // The chart editor on this song, as 7 does on a keyboard.
    if (!replaying_) t.keys.push_back({"CHART", KEY_SEVEN});
    if (botEnergyOn_ && !cfg_.botplay) t.keys.push_back({"BOT", KEY_LEFT_CONTROL});
    if (cpuKey_ && !replaying_ && !cfg_.botplay) t.keys.push_back({"CPU", cpuKey_});  // issue #243
    if (spamKey_ && !replaying_ && !cfg_.botplay) t.keys.push_back({"ALL", spamKey_});  // issue #245
    if (!replaying_ && !cfg_.botplay) {
        t.lanes = chart_.keysOf(1);
        // Options > Space hitbox (issue #221): a strip that holds SPACE, for
        // mods that dodge or attack with it.
        t.stripPlace = app().settings.hitboxSpace;
        t.stripCode = t.stripPlace > 0 ? KEY_SPACE : 0;
    }
    return t;
}

// Back from the background: wait in the pause menu instead of throwing notes at the player.
void PlayState::onResume() {
    // Recording (issue #223): the video is made frame by frame on its own
    // clock, so it waited while the app was away and goes on where it was -
    // unless Options > Render: Pause when the app returns asks for the pause
    // menu, as before.
    if (rendering_ && !app().settings.renderPauseOnResume) {
        platform::log("recording: on after the background");
        return;
    }
    if (phase_ == Phase::Playing && !cutscene_) pause();
}

void PlayState::popup(const std::string& text, Color c, const std::string& timing, bool perfect, bool opponent) {
    App& a = app();
    const double now = a.now;
    int rating = -1;
    for (int k = 0; k < kRatingCount; ++k)
        if (text == ratingInfo(Rating(k)).name) rating = k;
    if (popupFrame_ != now) {
        popupBudget_ = std::min(8.0, popupBudget_ + std::max(0.0, now - popupFrame_) * kPopupsPerSecond);
        popupFrame_ = now;
    }
    const Count count = popupCount();
    // Combo stack method (with Combo stacking): BPM Based - hits less than
    // 30 ms apart update the last popup instead of stacking; No Limit - each
    // its own, as Psych's popUpScore, while the budget lasts (spam: more
    // would only be hidden under them).
    const bool noLimit = a.settings.comboStacking && a.settings.comboStackMethod == 1;
    if (!popups_.empty() && (noLimit ? popupBudget_ < 1.0 : now - popups_.back().t0 < 0.03)) {
        Popup& p = popups_.back();
        if (p.text == "MISS" && text != "MISS") return;
        if (opponent && !p.opponent) {  // the opponent's hit with yours: your rating stays, the count goes on
            if (p.combo != count) {
                p.combo = count;
                p.shown = popupDigits(p.combo);
            }
            return;
        }
        p.opponent = opponent;
        p.text = text;
        p.timing = timing;
        p.c = c;
        if (p.combo != count) {
            p.combo = count;
            p.shown = popupDigits(p.combo);
        }
        p.rating = opponent ? 0 : rating;  // the opponent's after the opponent's: still its count alone
        p.perfect = perfect;
        return;
    }
    // Combo stacking off (Psych's option): the new one replaces the others.
    if (!a.settings.comboStacking) popups_.clear();
    while (popups_.size() >= (noLimit ? kMaxPopups : size_t(16))) popups_.pop_front();
    Popup p{text, timing, c, now, count};  // the combo as it is, any size
    p.rating = opponent ? 0 : rating;  // the opponent's: its count alone (drawn without a rating)
    p.perfect = perfect;
    p.opponent = opponent;
    p.seed = uint32_t(GetRandomValue(1, 0x7FFFFFFF));
    // Options > Pop-up speed (#104): a beat, as Psych's, or the whole fall, or set times.
    p.beat = popupBeat(a.settings.popupSpeed, chart_.bpmAt(std::max(0.0, songMs_)));
    p.shown = popupDigits(p.combo);
    popups_.push_back(std::move(p));
    if (noLimit) popupBudget_ -= 1.0;
}

// What the popups' number counts: the combo, or (Options > Combo <-> Notes,
// H-Slice+JS's) the notes of both sides - your combo and the opponent's hits.
Count PlayState::popupCount() const {
    return app().settings.comboNotes ? session_.combo + session_.opponentHits : session_.combo;
}

// Options > Simple rating popups (#104): JS Engine's JudgeText - the hit's
// words ("Sick!!") over the combo, in vcr.ttf at 20 with a black outline,
// in the rating's colour, in the middle of the screen 60 pixels under
// BOTPLAY's place (over it in downscroll; Options: rating position moves
// it); 1.075 times its size, back in 0.1 s, a second shown and gone in 0.1 s
// (Options > Pop-up speed: twice its beat). Misses show too.
void PlayState::drawSimplePopup(const Popup& p, float alpha) const {
    const App& a = app();
    const Settings& s = a.settings;
    const PsychUi& ui = psychUi();
    if (!s.hitPopups) return;  // JS Engine: with rating popups on only
    const float age = float((a.now - p.t0) * rate_);
    const float hold = s.popupSpeed == kPopupBpm ? 1.0f : 2.0f * p.beat;
    if (age > 0.1f + hold + 0.1f) return;
    const float k = age < 0.1f ? 1.075f - 0.075f * age / 0.1f : age < 0.1f + hold ? 1.0f : std::max(0.0f, 1.0f - (age - 0.1f - hold) / 0.1f);
    if (k <= 0.01f) return;
    // JS Engine's hitStrings and colours (FlxColor YELLOW, CYAN, LIME, ORANGE, RED; misses 204, 66, 66).
    static const char* kWords[4] = {"Sick!!", "Good!", "Bad.", "Shit."};
    static const Color kColours[4] = {{0, 255, 255, 255}, {0, 255, 0, 255}, {255, 165, 0, 255}, {255, 0, 0, 255}};
    const int r = std::min(p.rating, 3);
    const bool miss = r < 0;
    const std::string words = p.perfect ? std::string("Perfect!!!") : !miss ? std::string(kWords[r]) : p.text == "MISS" ? std::string("Miss..") : p.text;
    const Color c = fade(p.perfect ? Color{255, 255, 0, 255} : !miss ? kColours[r] : Color{204, 66, 66, 255}, alpha);
    const std::string count = fmtCount(p.combo);
    const PsychHudLayout L = psychHudLayout();
    const bool vcr = ui.active() && ui.font();
    // BOTPLAY's place: the object's in Psych songs (scripts may move it); the
    // game's own look writes its BOTPLAY at 150 (560 in downscroll), bigger.
    float botY = L.botY;
    if (const scene::Sprite* bo = hudObject("botplayTxt")) botY = bo->y;
    if (!vcr) botY += (s.downscroll ? 560.0f : 150.0f) - L.botY;
    const float x = gfx::W * 0.5f + s.comboOffset[0];
    const float y = (s.downscroll ? botY - 60.0f : botY + (vcr ? 60.0f : 70.0f)) - s.comboOffset[1];
    const float size = 20 * k;
    const float lh = vcr ? ui.lineHeight(size) : size + 2;
    auto line = [&](const std::string& t, float ly) {
        if (!(vcr && ui.text(t, x, ly, size, c, 0, 1.5f))) gfx::text(FontId::Ui, t, x, ly, size, c, Align::Center, 1.5f);
    };
    // Scaled about its middle, as Flixel scales the text.
    const float top = y + (20.0f + lh) * 0.5f * (1.0f - k);
    if (!p.opponent) line(words, top);  // the opponent's hits (Combo <-> Notes): the count alone, as H-Slice+JS's
    // The count on the line under it - more lines when it does not fit (none under the screen).
    auto width = [&](const std::string& t) { return vcr ? ui.textWidth(t, size) : gfx::measure(FontId::Ui, t, size).x; };
    const std::vector<std::string> lines = wrapHud(count, gfx::W - 40.0f, width);
    for (size_t i = 0; i < lines.size() && top + lh * float(i + 1) < gfx::H; ++i) line(lines[i], top + lh * float(i + 1));
}

// The combo as a popup's digits show it: grouped as Options say, three digits at least.
std::string PlayState::popupDigits(const Count& combo) const {
    std::string shown = fmtCount(combo);
    if (shown.find_first_not_of("0123456789,") == std::string::npos)
        while (shown.size() < 3) shown.insert(shown.begin(), '0');  // Psych shows three digits at least
    return shown;
}

void PlayState::splash(int side, int lane) {
    // In the colour the hit note had (Options > Note color preset).
    const uint32_t hitColor = lane >= 0 && lane < kMaxKeys ? confirmColor_[side & 1][lane] : notecolor::kOwn;
    const Color c = hitColor == notecolor::kOwn ? gfx::dirColor(gfx::laneDir(chart_.keysOf(side), lane)) : rgbColor(hitColor);
    const Vector2 p = strumCenter(side, lane);
    gfx::Particle ring{};
    ring.p = p;
    ring.kind = 2;
    ring.c = c;
    ring.c.a = (unsigned char)(255 * clampv(app().settings.splashAlpha, 0.0f, 1.0f));  // Options: note splash opacity
    ring.size = noteSize() * 0.75f;
    ring.life = ring.maxLife = 0.3f;
    fx_.add(ring);
    for (int i = 0; i < 8; ++i) {
        gfx::Particle s{};
        const float ang = gfx::randf(0, 6.2831853f), sp = gfx::randf(260, 520);
        s.p = p;
        s.v = {std::cos(ang) * sp, std::sin(ang) * sp};
        s.kind = 1;
        s.c = gfx::brighten(c, 0.3f);
        s.c.a = ring.c.a;
        s.size = 3.5f;
        s.life = s.maxLife = gfx::randf(0.2f, 0.35f);
        fx_.add(s);
    }
}

void PlayState::handleNoteEvents() {
    App& a = app();
    const double now = a.now;
    // Keep an independent batch during callbacks, but recycle ordinary
    // frame capacity instead of allocating and freeing it every frame.
    auto& evs=noteEventScratch_;
    evs.clear();evs.swap(session_.events);
    // Only the native paged path, without Psych callbacks: scripts can
    // change audio state between individual events, so keep their old path.
    const bool batchHits=pagedMode()&&!psych_;
    std::array<Mixer::HitRequest,Mixer::kHitBatch> hitRequests;
    size_t hitCount=0;
    auto flushHits=[&]{
        if(hitCount){mixer().hitAtBatch(hitRequests.data(),hitCount);hitCount=0;}
    };
    // Recording with Adjust Delay moving the notes (issue #260): a hit's sound
    // where the note is hit in the picture, that much after its song sample.
    const double hitShiftMs = rendering_ ? renderClockOffsetMs(a.renderer.options(), rate_) : 0.0;
    for (const GameEvent& ev : evs) {
        const int dir = singDir(chart_.keysOf(ev.type == GameEvent::OpponentHit ? 0 : 1), ev.lane);
        if (ev.type == GameEvent::PlayerHit || ev.type == GameEvent::OpponentHit) zoomingOn_ = true;
        switch (ev.type) {
            case GameEvent::PlayerHit: {
                const int who = singerOf(ev.flags);  // Play Both Sides: the opponent sings its own notes
                strumHit(1, ev.lane, ev.time, ev.flags);
                vis_.hit(int(ev.rating));
                if (!(ev.flags & kFlagNoAnim)) charOf(who).sing(dir, now, ev.length / 1000.0 / rate_, ev.time);
                fileCharSing(who, ev, 1);
                mixer().setTrackVolume(who == 1 ? Mixer::kVoicePlayer : Mixer::kVoiceOpponent, 1.0f);
                const RatingInfo& ri = ratingInfo(ev.rating);
                // Psych: the score text zooms; BOTPLAY's too (#104, as JS Engine's bot hits do).
                if (cfg_.botplay || !cfg_.practice || replaying_) scoreBopAt_ = now;
                // Options > Perfect judgement (#104, JS Engine's): a Sick within its window says "Perfect!!!".
                const bool perfect = a.settings.perfectJudge && ev.rating == kDivine && std::fabs(ev.errMs) <= a.settings.perfectWindow;
                popup(ri.name, ratingColor(ev.rating), a.settings.showTimings && !cfg_.botplay ? TextFormat("%+.0f ms", ev.errMs) : "",
                      perfect);
                if (ev.rating == kDivine && a.settings.noteSplashes && now - lastSplash_[ev.lane] > 0.06) {
                    // Psych's splash (its picture, rules and colours), else God's Hand's burst.
                    if (!psychSplash(1, ev.lane, ev.noteType, confirmColor_[1][ev.lane]) && burstRoom(1, ev.lane, now)) splash(1, ev.lane);
                    lastSplash_[ev.lane] = now;
                }
                // Options > Hold note splashes (#104): on the receptor while the note is held.
                if (ev.length > 0 && a.settings.noteSplashes && a.settings.holdSplashes)
                    startHoldCover(1, ev.lane, ev.time + ev.length, confirmColor_[1][ev.lane]);
                // Every note its own hitsound, on its sample of the song
                // (the moment of the press; the note's own time for bots).
                if (a.settings.hitsoundVol > 0 && !req_.preview){
                    const double time=(ev.time-chart_.songOffsetMs+ev.errMs*rate_+hitShiftMs)/1000.0;
                    if(batchHits){
                        hitRequests[hitCount++]={time,0,a.settings.hitsoundVol,double(ev.stack)};
                        if(hitCount==hitRequests.size())flushHits();
                    }else mixer().hitAt(time,0,a.settings.hitsoundVol,double(ev.stack));
                }
                if (psych_) psychNoteHit(ev, false);
                scoreDirty_ = true;
                scoreDirtyMiss_ = false;
                break;
            }
            case GameEvent::PlayerMiss:
            case GameEvent::HoldDrop:
            case GameEvent::GhostMiss:
                if (ev.type == GameEvent::HoldDrop && ev.lane < kMaxKeys) dropHoldCover(1, ev.lane);  // let go of: no end burst
                charOf(singerOf(ev.flags)).miss(dir, now);
                fileCharMiss(ev);
                vis_.miss();
                mixer().setTrackVolume(Mixer::kVoicePlayer, 0.0f);
                if (now - lastMissSfx_ > 0.05) {
                    sfxPlay(Sfx::Miss, 0.55f, gfx::randf(0.9f, 1.1f));
                    lastMissSfx_ = now;
                }
                popup("MISS", kMissColor, "");
                if (psych_) psychMiss(ev, ev.type == GameEvent::GhostMiss);
                scoreDirty_ = scoreDirtyMiss_ = true;
                break;
            case GameEvent::PlayerMine:
                charOf(singerOf(ev.flags)).miss(dir, now);
                fileCharMiss(ev);
                vis_.miss();
                sfxPlay(Sfx::Mine);
                minePulse_ = 1.0f;
                // Psych: a note that hurts splashes when hit, whatever the rating (Hurt Note: the electric one).
                if (a.settings.noteSplashes && splashRules_ >= 0 && now - lastSplash_[ev.lane] > 0.06) {
                    psychSplash(1, ev.lane, ev.noteType, presetColor(1, ev.lane, ev.time));
                    lastSplash_[ev.lane] = now;
                }
                popup("CURSED", kMissColor, "");
                if (psych_) psychMiss(ev, false);
                break;
            case GameEvent::OpponentHit:
                strumHit(0, ev.lane, ev.time, ev.flags);
                if (denpaDrain_ != 0) drainShown_ += float(denpaDrain_ * double(session_.noteMultiplier(0)));  // the bar alone
                vis_.opponentHit();
                // Options > Combo <-> Notes (#104): the opponent's hits pop up too, counting both sides' notes.
                if (a.settings.comboNotes && a.settings.comboPopups) popup("", WHITE, "", false, true);
                // Options > Opponent note splashes and Opponent hold splashes (#104, H-Slice+JS's).
                if (a.settings.noteSplashes && oppStrumsShown() && ev.lane < kMaxKeys) {
                    if (a.settings.opponentSplashes && now - lastOppSplash_[ev.lane] > 0.06) {
                        if (!psychSplash(0, ev.lane, ev.noteType, confirmColor_[0][ev.lane]) && burstRoom(0, ev.lane, now)) splash(0, ev.lane);
                        lastOppSplash_[ev.lane] = now;
                    }
                    if (ev.length > 0 && a.settings.opponentHoldSplashes)
                        startHoldCover(0, ev.lane, ev.time + ev.length, confirmColor_[0][ev.lane]);
                }
                if (!(ev.flags & kFlagNoAnim)) charOf(0).sing(dir, now, ev.length / 1000.0 / rate_, ev.time);
                fileCharSing(0, ev);
                if (psych_) psychNoteHit(ev, true);
                break;
            default: break;
        }
    }
    flushHits();
    if (psych_ && !evs.empty()) updateStatGlobals();
    evs.clear();
    // Do not retain enormous one-off bursts in both buffers.
    if(evs.capacity()>65536)std::vector<GameEvent>().swap(evs);
    if(session_.events.empty()&&session_.events.capacity()<evs.capacity())evs.swap(session_.events);
    // Psych's updateScore: scoreTxt's text, once a frame however many notes were judged.
    if (psych_ && scoreDirty_) {
        updateScoreText(scoreDirtyMiss_);
        scoreDirty_ = false;
    }
}

void PlayState::processChartEvents() {
    if (songMs_ < 0) return;  // defer chart events until the song starts (#273)
    while (eventIdx_ < chart_.events.size() && chart_.events[eventIdx_].timeMs <= songMs_) {
        const psych::ChartEvent e = chart_.events[eventIdx_++];
        handleBuiltinEvent(e);
        if (scripts_)
            scripts_->call("onEvent", {scene::Value(e.name), scene::Value(e.v1), scene::Value(e.v2), scene::Value(e.timeMs)});
    }
}

void PlayState::onBeat(int64_t b) {
    App& a = app();
    left_.beat(a.now);
    right_.beat(a.now);
    if (!psych_) fileCharsBeat(b);
    stage_.onBeat(b);
    beatPulse_ = 1.0f;
    if (b >= 0) vis_.beat();
    if (b >= 0 && songStartAt_ >= 0) timeBopAt_ = a.now;  // Options > Time text bounce (#104)
    if (!chart_.hasSections()) syncScriptBpm();
    if (psych_) {
        psychBeat(b);
        return;
    }
    if (b >= 1) bopIcons(b);
    if (b >= 0 && b % 4 == 0 && beatBops() && zoomingOn_) {
        camZoom_ += 0.015f;
        hudZoom_ += 0.03f;
    }
}

void PlayState::onStep(int64_t s) {
    if (!scripts_) return;
    const double decStep = chart_.beatAt(songMs_) * 4.0;
    const double shown = clockShown(s, decStep);
    scripts_->setGlobal("curStep", shown);
    scripts_->setGlobal("curDecStep", decStep);
    if (s > 0) {  // Psych only fires stepHit for curStep > 0: nothing runs during the countdown (#273)
        scripts_->call("onStepHit", {scene::Value(shown)});
        if (scripts_->kadeMode) scripts_->call("stepHit", {scene::Value(shown)});
    }
    if (!chart_.hasSections() && s >= 0 && s < kFarClock && s % 16 == 0) onSection(s / 16);
}

// Psych's sectionHit: a change of tempo reaches the scripts' curBpm, crochet
// and stepCrochet (bpm stays the song's own). Scripts that move things with
// curBpm (taimuresu-overkill: 250 then 1000 BPM) otherwise run slow. Charts
// without sections (V-Slice) get it on each beat.
void PlayState::syncScriptBpm() {
    if (!scripts_) return;
    const double bpm = chart_.bpmAt(std::max(0.0, songMs_ + 1));
    if (!(bpm > 0) || bpm == scriptBpm_) return;
    scriptBpm_ = bpm;
    scripts_->setGlobal("curBpm", bpm);
    scripts_->setGlobal("crochet", 60000.0 / bpm);
    scripts_->setGlobal("stepCrochet", 15000.0 / bpm);
}

void PlayState::onSection(int64_t s) {
    if (s == lastSection_) return;
    lastSection_ = s;
    SectionInfo value;
    const SectionInfo* info=nullptr;
    if(s>=0&&uint64_t(s)<chart_.sectionCount()){
        if(chart_.sectionTimeline){value=chart_.sectionInfo(uint64_t(s));info=&value;}
        else info=&chart_.sections[size_t(s)];
    }
    // Psych sectionHit: the camera goes to the section's singer unless a
    // script or "Camera Follow Pos" holds it.
    if (psych_ && info && !scene_->camForced) moveCameraSection(s);
    boxGfSection_ = info && info->gf;  // the box HUDs' opponent colours: GF's in her sections
    if (!scripts_) return;
    syncScriptBpm();
    scripts_->setGlobal("curSection", double(s));
    scripts_->setGlobal("mustHitSection", info ? info->mustHit : chart_.focusAt(songMs_ + 1) == 1);
    scripts_->setGlobal("gfSection", info && info->gf);
    scripts_->setGlobal("altAnim", info && info->alt);
    scripts_->call("onSectionHit");
}

// ------------------------------------------------------------- pause/death --

void PlayState::pause() {
    if (req_.preview) return;  // the editor's preview never leaves or stops
    App& a = app();
    const long presses = std::count_if(record_.events.begin(), record_.events.end(), [](const ReplayEvent& e) { return e.down; });
    platform::log(TextFormat("paused at %.1f s: %ld presses, %s hits, %s misses", songMs_ / 1000.0, presses,
                             session_.judged().shown().c_str(), session_.misses.shown().c_str()));
    phase_ = Phase::Paused;
    pauseSel_ = 0;
    pauseScroll_ = 0;
    pausedAt_ = a.now;
    skipTimeMs_ = std::max(0.0, songMs_);  // Skip Time starts where the song is
    mixer().pause();
    // Psych's pause music (Options: pause screen song), from a random point, fading in.
    const PsychUi& ui = psychUi();
    if (const std::string song = ui.active() ? ui.pauseMusic(a.settings.pauseMusic) : std::string(); !song.empty()) {
        stopPauseMusic();
        if (vfs::inZip(song)) {  // a mod read inside its zips: played from memory
            const size_t dot = song.find_last_of('.');
            if (dot != std::string::npos && vfs::read(song, pauseMusicData_, uint64_t(256) << 20))
                pauseMusic_ = LoadMusicStreamFromMemory(song.substr(dot).c_str(),
                                                        reinterpret_cast<const unsigned char*>(pauseMusicData_.data()),
                                                        int(pauseMusicData_.size()));
        } else {
            pauseMusic_ = LoadMusicStream(song.c_str());
        }
        if (pauseMusic_.stream.buffer) {
            pauseMusic_.looping = true;
            pauseMusicVol_ = 0;
            SetMusicVolume(pauseMusic_, 0);
            PlayMusicStream(pauseMusic_);
            const float len = GetMusicTimeLength(pauseMusic_);
            if (len > 1) SeekMusicStream(pauseMusic_, float(GetRandomValue(0, int(len * 0.5f))));
        }
    }
    for (auto& kv : sounds_)
        if (kv.second.started && !kv.second.paused) PauseMusicStream(kv.second.mus);
    sfxPlay(Sfx::Scroll);
}

void PlayState::stopPauseMusic() {
    if (!pauseMusic_.stream.buffer) return;
    if (IsAudioDeviceReady()) {
        StopMusicStream(pauseMusic_);
        UnloadMusicStream(pauseMusic_);
    }
    pauseMusic_ = Music{};
    pauseMusicData_.clear();
}

// The song's background video (Background.mpg beside its audio or chart):
// no sound of its own, in time with the song (bgVideo_->syncTo each frame).
bool PlayState::openBackgroundFile(const std::string& path) {
    auto v = std::make_unique<VideoPlayer>();
    if (!v->open(path, false, false)) return false;
    v->syncTo(std::max(0.0, songMs_ - chart_.songOffsetMs) / 1000.0);
    bgVideo_ = std::move(v);
    return true;
}

void PlayState::openBackgroundVideo() {
    bgVideo_.reset();
    bgVideoConverting_.clear();
    if (!entry_ || entry_->builtin || req_.preview) return;
    const std::string path = findBackgroundVideo({entry_->inst, entry_->dataDir});
    if (path.empty()) return;
    if (openBackgroundFile(path)) return;
    // Issue #219: Background.mp4, .webm, .mkv... that nothing here plays as
    // it is: ffmpeg's MPEG-1 copy (made once, into cache/videos/).
    if (!endsWithI(path, ".mpg") && !endsWithI(path, ".mpeg")) {
        bgVideoConverting_ = path;
        bgVideoPoll_ = 0;
        pollBackgroundVideo();
        return;
    }
    debugNotice("background video does not play: " + path, true, false);
}

void PlayState::pollBackgroundVideo() {
    App& a = app();
    if (bgVideoConverting_.empty() || a.now < bgVideoPoll_) return;
    bgVideoPoll_ = a.now + 0.25;
    const VideoSource s = playableMedia(bgVideoConverting_, true, a.base);
    if (s.converting) return;
    const std::string path = bgVideoConverting_;
    bgVideoConverting_.clear();
    if (!s.error.empty() || s.playable.empty() || !openBackgroundFile(s.playable))
        debugNotice("background video does not play: " + path + (s.error.empty() ? std::string() : " (" + s.error + ")"), true, false);
}

void PlayState::drawBackgroundVideo() {
    if (!bgVideo_ || !bgVideo_->texture().id) return;
    const Texture2D& t = bgVideo_->texture();
    // As large as it takes to fill the picture (what is past its edges is
    // cut) - with Render Mode's Fit, the whole frame (issue #216).
    const Rectangle v = gfx::visibleRect();
    const float s = std::max(v.width / float(t.width), v.height / float(t.height));
    const float w = float(t.width) * s, h = float(t.height) * s;
    DrawTexturePro(t, {0, 0, float(t.width), float(t.height)}, {v.x + (v.width - w) / 2, v.y + (v.height - h) / 2, w, h}, {0, 0}, 0, WHITE);
}

void PlayState::freePauseShot() {
    if (pauseShot_.id && IsWindowReady()) UnloadTexture(pauseShot_);
    pauseShot_ = Texture2D{};
}

void PlayState::resume() {
    App& a = app();
    stopPauseMusic();
    freePauseShot();
    platform::log("resumed");
    mixer().resume();
    for (auto& kv : sounds_)
        if (kv.second.started && !kv.second.paused) ResumeMusicStream(kv.second.mus);
    phase_ = Phase::Playing;
    a.input.clear();
    if (spamDown_) {  // Spam all keys (issue #245): let go while paused
        spamDown_ = false;
        for (int l = 0; l < chart_.keysOf(1) && l < kMaxKeys; ++l)
            if (heldCount_[l] > 0 && --heldCount_[l] == 0) laneUp(l, songMs_);
    }
    const auto lk = a.settings.laneKeys(chart_.keysOf(1));
    for (int l = 0; l < chart_.keysOf(1); ++l) {
        if (heldCount_[l] <= 0) continue;
        bool down = a.input.isDown(kTouchLane + l);
        for (int code : lk[size_t(l)]) down |= a.input.isDown(code);
        if (!down) {
            heldCount_[l] = 0;
#ifdef GH_ENABLE_GHX
            if(paged_) {if(!pagingCall(songMs_,l,2))return;}
            else
#endif
            session_.release(l, songMs_);
        }
    }
    if (scripts_) scripts_->call("onResume");
}

#ifdef GH_ENABLE_GHX
void PlayState::seekPagedPractice(double deltaMs) {
    if(!paged_||psych_||!chart_.events.empty()||!cfg_.practice||!songStarted_||phase_!=Phase::Paused)return;
    App& a=app();
    const double offset=chart_.songOffsetMs-a.settings.offsetMs*rate_;
    const double end=std::max(offset,std::min(chart_.lengthMs,songEndMs()));
    const double target=std::clamp(songMs_+deltaMs,offset,end);
    if(!std::isfinite(target))return;
    try {
        stopPauseMusic();freePauseShot();mixer().stop();
        // Reset classic presentation and input state, then position the verified
        // source. This is a new practice attempt, not restoration of old score.
        restart();
        if(phase_==Phase::Error)return;
        paged_->seekPractice(target,cfg_);
        songMs_=pagedClock_=target;
        pagedScriptRefs_.clear();pagedScriptDirty_=true;
        lastBeat_=clockPrev(chart_.clockAt(target,1.0));
        lastStep_=clockPrev(chart_.clockAt(target,4.0));
        lastCount_=chart_.clockAt(target-countdownToMs(),1.0);
        lastSection_=chart_.sectionAt(target)-1;lastFocus_=-1;
        songStarted_=countdownStarted_=true;songStartAt_=a.now;
        mixer().play((target-offset)/1000.0);
        phase_=Phase::Playing;
        notices_.push_back({"GHX practice","Score reset; skipped "+std::to_string(paged_->skippedNotes())+" earlier records.",a.now,1});
    }catch(const std::exception& e){phase_=Phase::Error;error_=e.what();mixer().stop();}
}
#endif

// The pause menu's Game Modifiers (issue #190): a song of Freeplay played
// (not story mode, the editor's preview, a replay or Render Mode).
bool PlayState::modsInPause() const {
    return !req_.story && !req_.preview && !replaying_ && !rendering_ && !app().wantsRender();
}

// The panel closed: what changes the chart, the side or the speed starts the
// song again, from its start (JS Engine's restartSong), and so does the
// scroll speed of a chart played page by page (it reads ahead as far as the
// speed shows); the rest plays on at once - botplay, practice, the health's
// gain, loss and drain, instakill, and the scroll speed (scrollSpeed() reads
// it each frame).
void PlayState::modifiersClosed() {
    App& a = app();
    const Modifiers& m = a.mods;
    const Modifiers& b = modsBefore_;
    const bool scroll = m.scrollType != b.scrollType || m.scrollValue != b.scrollValue || m.noSpeedChanges != b.noSpeedChanges;
    if (m.rate != b.rate || m.mirror != b.mirror || m.noMultipliers != b.noMultipliers || m.bothSides != b.bothSides ||
        m.jacks != b.jacks || m.notesPerHit != b.notesPerHit || (pagedMode() && scroll)) {
        mixer().stop();
        req_.startOnMs = -1;
        a.change(makePlay(req_));
        return;
    }
    const bool live = m.botplay != b.botplay || m.practice != b.practice || m.healthGain != b.healthGain || m.healthLoss != b.healthLoss ||
                      m.instakill != b.instakill || m.opponentDrain != b.opponentDrain || m.drainLevel != b.drainLevel ||
                      m.denpaBug != b.denpaBug;
    if (!live) return;
    cfg_.botplay = m.botplay;
    if (!pagedMode()) cfg_.practice = m.practice;  // a paged chart plays as practice whatever it says
    cfg_.healthGain = m.healthGain;
    cfg_.healthLoss = m.healthLoss;
    cfg_.instakill = m.instakill;
    session_.setBotplay(cfg_.botplay);
    session_.setPractice(cfg_.practice);
    session_.setHealthGain(cfg_.healthGain);
    session_.setHealthLoss(cfg_.healthLoss);
    session_.setInstakill(cfg_.instakill);
    updateDrain();  // the opponent's drain, its level and Denpa's bug, from a.mods
    if (scripts_) {  // what Psych's scripts read (PlayState's own values)
        scripts_->setGlobal("botPlay", cfg_.botplay);
        scripts_->setGlobal("practice", cfg_.practice);
        scripts_->setGlobal("healthGainMult", cfg_.healthGain);
        scripts_->setGlobal("healthLossMult", cfg_.healthLoss);
        scripts_->setGlobal("instakillOnMiss", cfg_.instakill);
    }
    if (cfg_.botplay || cfg_.practice) modsAssisted_ = true;
    modsChangedLive_ = true;
    notices_.push_back({"Game Modifiers",
                        modsAssisted_ ? "Changed in the song: this run keeps no score and no replay." : "Changed in the song: this run keeps no replay.",
                        a.now, 1});
}

void PlayState::updatePause() {
    App& a = app();
    const std::vector<std::string> items = pauseItems(false);
    const int n = int(items.size());
    pauseSel_ = clampv(pauseSel_, 0, n - 1);
    pauseScroll_ = approach(pauseScroll_, float(pauseSel_), 12.0f, float(a.dt));
    if (pauseMusic_.stream.buffer) {
        pauseMusicVol_ = std::min(0.5f, pauseMusicVol_ + 0.01f * float(a.dt));  // as slowly as Psych's
        SetMusicVolume(pauseMusic_, std::max(pauseMusicVol_, 0.05f));
        UpdateMusicStream(pauseMusic_);
    }
    if (modsPanel_.open()) {  // the Game Modifiers over the menu (issue #190)
        modsPanel_.update();
        if (!modsPanel_.open()) modifiersClosed();
        return;
    }
    if (a.input.up()) { pauseSel_ = (pauseSel_ + n - 1) % n; sfxPlay(Sfx::Scroll); }
    if (a.input.down()) { pauseSel_ = (pauseSel_ + 1) % n; sfxPlay(Sfx::Scroll); }
    if (a.input.back()) { resume(); return; }
    // Skip Time (H-Slice's): left and right a second at a time; held past
    // half a second, 45 seconds a second; past either end, round to the other
    // (left at 0:00 goes to the end).
    if (items[size_t(pauseSel_)] == "Skip Time") {
        const double len = shownLengthMs();
        const int dir = a.input.isDown(KEY_LEFT) || a.input.isDown(KEY_A) || a.input.isDown(kPadBase + GAMEPAD_BUTTON_LEFT_FACE_LEFT) ? -1
                        : a.input.isDown(KEY_RIGHT) || a.input.isDown(KEY_D) || a.input.isDown(kPadBase + GAMEPAD_BUTTON_LEFT_FACE_RIGHT) ? 1
                                                                                                                                         : 0;
        const double held = dir < 0 ? a.input.heldFor(2) : dir > 0 ? a.input.heldFor(3) : 0.0;
        bool moved = false;
        if ((a.input.left() || a.input.right()) && held < 0.38) {
            skipTimeMs_ += a.input.left() ? -1000.0 : 1000.0;
            sfxPlay(Sfx::Scroll);
            moved = true;
        } else if (dir != 0 && held > 0.5) {
            skipTimeMs_ += 45000.0 * a.dt * dir;
            moved = true;
        }
        if (moved && len > 0) {
            if (skipTimeMs_ >= len) skipTimeMs_ -= len;
            else if (skipTimeMs_ < 0) skipTimeMs_ += len;
            skipTimeMs_ = clampv(skipTimeMs_, 0.0, len);
        }
    }
    if (a.input.accept()) {
        sfxPlay(Sfx::Confirm);
        const std::string& it = items[size_t(pauseSel_)];
        if (it == "Resume") resume();
        else if (it == "Restart") restartSong();
        else if (it == "Skip Time") {  // the song again from there, as H-Slice's restartSong(true) with startOnTime
            PlayRequest r = req_;
            r.startOnMs = skipTimeMs_;
            mixer().stop();
            a.change(makePlay(r));
        }
        else if (it == "Options") openOptions();
        else if (it == "Game Modifiers") {
            modsBefore_ = a.mods;
            modsPanel_.setInSong(true, pagedMode());
            modsPanel_.show();
        }
#ifdef GH_ENABLE_GHX
        else if (it == "GHX -10 seconds (reset score)") seekPagedPractice(-10000);
        else if (it == "GHX +10 seconds (reset score)") seekPagedPractice(10000);
#endif
        else if (it == "Remove Note Multipliers" || it == "Keep Note Multipliers") {
            // The song again from the start, with the multipliers off (or back on).
            a.mods.noMultipliers = !a.mods.noMultipliers;
            a.settings.modNoMultipliers = a.mods.noMultipliers;
            a.saveSettings();
            mixer().stop();
            req_.startOnMs = -1;
            a.change(makePlay(req_));
        } else exitToMenu();
    }
}

void PlayState::die() {
    if (req_.preview) return;  // the editor's preview never leaves or stops
    App& a = app();
    ++a.blueballed;
    phase_ = Phase::Dead;
    deadAt_ = a.now;
    deadSel_ = 0;
    mixer().fadeTo(0.0f, 0.5f);
    // Psych: the game over's sounds can be the song's own (gameOverSound...) or a script's.
    if (const std::string s = gameOverName("deathSoundName"); psych_ && s != "fnf_loss_sfx") playSound(s, 1.0, "", false);
    else sfxPlay(Sfx::Death);
    deadLoop_ = false;
    if (req_.mp) mpSend(2);  // out of the room's song
    charOf(1).miss(1, a.now);
    charOf(1).dead = true;
    if (scene::Character* c = fileCharOf(1); c && c->hasAnim("singDOWNmiss")) c->playAnim("singDOWNmiss", true);
    if (scripts_) scripts_->call("onGameOverStart");
}

void PlayState::updateDead() {
    App& a = app();
    // A loop of the song's own (gameOverLoop) once the death has played, as Psych does.
    if (!deadLoop_ && psych_ && a.now - deadAt_ >= 2.5) {
        deadLoop_ = true;
        if (const std::string s = gameOverName("loopSoundName"); s != "gameOver") playSound(s, 1.0, "__gameover", true);
    }
    if (a.now - deadAt_ < 0.8) return;
    if (req_.mp && (a.input.accept() || a.input.back())) {  // a room's song: back to the room (no retry alone)
        soundCommand("__gameover", "stop", 0, 0, 0);
        exitToMenu();
        return;
    }
    if (a.input.accept()) {
        soundCommand("__gameover", "stop", 0, 0, 0);
        if (const std::string s = gameOverName("endSoundName"); psych_ && s != "gameOverEnd") playSound(s, 1.0, "", false);
        else sfxPlay(Sfx::Confirm);
        restartSong();
    } else if (a.input.back()) exitToMenu();
}

// The game over's names (GameOverSubstate): a script's, else the song's
// (Psych 1.0's gameOverChar, gameOverSound, gameOverLoop, gameOverEnd), else Psych's.
std::string PlayState::gameOverName(std::string_view var) const {
    const std::string cls = "GameOverSubstate." + std::string(var);
    if (auto it = classVars_.find(cls); it != classVars_.end()) {
        const std::string v = scene::toStr(it->second);
        if (!v.empty()) return v;
    }
    const char* key = var == "characterName" ? "gameOverChar" : var == "deathSoundName" ? "gameOverSound"
                    : var == "loopSoundName" ? "gameOverLoop" : "gameOverEnd";
    std::string v = edtools::extraText(chart_.songExtras, key);
    while (!v.empty() && std::isspace(static_cast<unsigned char>(v.back()))) v.pop_back();
    if (!v.empty()) return v;
    return var == "characterName" ? "bf-dead" : var == "deathSoundName" ? "fnf_loss_sfx" : var == "loopSoundName" ? "gameOver" : "gameOverEnd";
}

// JS Engine's event7: what 7 does in this song instead of opening the chart
// editor (false: nothing, the editor opens).
bool PlayState::songKey7() {
    const std::string what = edtools::extraText(chart_.songExtras, "event7");
    const std::string value = edtools::extraText(chart_.songExtras, "event7Value");
    if (what.empty() || what == "None" || what == "---") return false;
    App& a = app();
    if (what == "Game Over") {
        if (!cfg_.practice) {
            session_.setHealth(0);
            session_.dead = true;
        }
        return true;
    }
    if (what == "Go to Song") {  // that song of the same mod, at this difficulty
        std::string id = toLower(trim(value));
        std::replace(id.begin(), id.end(), ' ', '-');
        const size_t slash = req_.songId.rfind('/');
        id = (slash == std::string::npos ? std::string() : req_.songId.substr(0, slash + 1)) + id;
        const SongEntry* to = id.empty() ? nullptr : a.library.find(id);
        if (!to) {
            notices_.push_back({"Go to Song", "No song \"" + value + "\" here.", a.now, 1});
            return true;
        }
        PlayRequest r = req_;
        r.songId = id;
        r.replayPath.clear();
        if (std::find(to->diffs.begin(), to->diffs.end(), r.diff) == to->diffs.end() && !to->diffs.empty()) r.diff = to->diffs.front();
        stopRendering();
        if (scripts_) scripts_->call("onDestroy");
        mixer().stop();
        a.change(makePlay(r));
        return true;
    }
    if (what == "Close Game") {
        a.quit = true;
        return true;
    }
    if (what == "Play Video") {  // the song stops, the video plays, then the game closes
        mixer().stop();
        if (startVideo(value, false)) closeAfterVideo_ = true;
        else a.quit = true;
        return true;
    }
    return false;
}

void PlayState::setWindowTitle(const std::string& title) {
    if (platform::kMobile || req_.preview || !IsWindowReady()) return;
    SetWindowTitle(title.c_str());
    titleSet_ = true;
}

void PlayState::stopRendering() {
    if (!rendering_) return;
    rendering_ = false;
    app().stopRender();
}

void PlayState::exitToMenu() {
    if (req_.preview) return;  // the editor's preview never leaves or stops
    App& a = app();
    stopRendering();
    if (scripts_) scripts_->call("onDestroy");
    mixer().stop();
    mixer().clear();
    if (req_.mp) {  // the room (issue #206): out of its song
        if (!mpEnded_) mpSend(2);
        a.change(makeMultiplayer());
        return;
    }
    a.change(req_.story ? makeStory() : makeFreeplay());
}

// A room's song (issue #206): the score to the room five times a second
// while it is played; the room's leader stopping it ends it here too.
bool PlayState::mpTick() {
    App& a = app();
    if (mp::client().takeAbort()) {
        a.notify(std::string(i18n::tr("The room's leader stopped the song.")));
        mpEnded_ = true;
        exitToMenu();
        return true;
    }
    if (!countdownStarted_ || finished_ || mpEnded_ || a.now - mpSentAt_ < 0.2) return false;
    mpSentAt_ = a.now;
    mpSend(0);
    return false;
}

void PlayState::mpSend(int state) {
    if (mpEnded_) return;
    const double len = std::max(1.0, chart_.lengthMs);
    const long long combo = session_.combo.satLL();
    mp::client().score(session_.score.str(), session_.misses.str(), float(session_.accuracy() * 100.0),
                       uint32_t(clampv(combo, 0LL, 4000000000LL)), float(clampv(songMs_ / len, 0.0, 1.0)), state);
    if (state != 0) mpEnded_ = true;
}

void PlayState::drawRoom() {
    App& a = app();
    if (phase_ == Phase::Waiting) {
        const double left = req_.mpStartAt - mp::steadyNow();
        if (left > 0) {
            DrawRectangleRounded({gfx::W * 0.5f - 260, gfx::H * 0.5f - 40, 520, 80}, 0.3f, 8, Color{8, 6, 18, 200});
            gfx::text(gfx::FontId::Ui, TextFormat(i18n::trf("The room starts in %.1f s"), left), gfx::W * 0.5f, gfx::H * 0.5f - 18, 32, WHITE,
                      gfx::Align::Center, 1.5f);
        }
    }
    if (a.settings.mpScoreboard && !a.settings.hideHud) drawRoomScores(gfx::visibleLeft() + 8, 240, 330, 1.0f);
}

void PlayState::openChartEditor() {
    if(pagedMode()) {notices_.push_back({"GHX experimental","Editor unavailable during paged gameplay.",app().now,1});return;}
    if (req_.preview || req_.mp) return;  // the editor's preview never leaves or stops; a room's song goes on
    App& a = app();
    stopRendering();
    if (scripts_) scripts_->call("onDestroy");
    mixer().stop();
    mixer().clear();
    sfxPlay(Sfx::Confirm);
    a.change(makeChartEditor(req_.songId, req_.diff));
}

// Options from the pause menu: leaving them starts this song again, as in Psych.
void PlayState::openOptions() {
    if (req_.preview) return;  // the editor's preview never leaves or stops
    App& a = app();
    stopRendering();
    if (scripts_) scripts_->call("onDestroy");
    mixer().stop();
    mixer().clear();
    a.optionsReturn = std::make_unique<PlayRequest>(req_);
    a.change(makeOptions());
}

void PlayState::finish() {
    if (req_.preview) return;  // the editor's preview never leaves or stops
    if(pagedMode()&&!session_.allResolved())return;
    if (finished_) return;
    App& a = app();
    if (scripts_ && !endRequested_) {
        if (scripts_->callStops("onEndSong")) {
            if (phase_ != Phase::Ending) {
                phase_ = Phase::Ending;
                endWaitStart_ = a.now;
            }
            return;
        }
    }
    finished_ = true;
    const bool recorded = rendering_;
    stopRendering();  // the video ends with the song
    if (scripts_) scripts_->call("onDestroy");
    ResultData r;
    r.req = req_;
    if (recorded) {
        r.renderSeconds = a.lastRenderReal;
        r.renderVideoSeconds = a.lastRenderVideo;
        r.renderFps = a.lastRenderFps;
        r.renderFrames = a.lastRenderFrames;
    }
    r.title = chart_.title.empty() ? entry_->title : chart_.title;
    r.diff = req_.diff;
    r.score = session_.score;  // exact; what is saved (scores, replays) is 64-bit
    r.acc = session_.accuracy();
    r.misses = session_.misses;
    r.maxCombo = session_.maxCombo;
    r.counts = session_.counts;
    r.totalNotes = session_.totalPlayerNotes;
    r.opponentHits = session_.opponentHits;
    r.opponentNotes = session_.totalOpponentNotes;
    r.rank = session_.rank();
    r.clear = session_.clearLabel();
    r.errors = session_.hitErrors;
    r.lengthMs = std::max(1.0, chart_.lengthMs);
    r.botplay = cfg_.botplay;
    r.cpu = cpuUsed_;
    r.spamAll = spamUsed_;
    r.cpuOwn = a.settings.cpuScores == 1;
    r.spamOwn = a.settings.spamScores == 1;
    r.practice = cfg_.practice && !replaying_;
    r.replay = replaying_;
    r.rate = rate_;
    r.color = entry_->color;
    // A chart of its own (AutoChart's or the SNIFF screen's PLAY CHART) is
    // not the song's: no score and no replay under the song's difficulty.
    const bool ownChart = !req_.chartFile.empty() || req_.chart;
    const bool saveable = !pagedMode() && !cfg_.botplay && !cfg_.practice && !replaying_ && !ownChart && rate_ >= 1.0 &&
                          req_.startOnMs < 0 && !modsAssisted_;  // a song started with Skip Time keeps no score
    if (saveable) {
        ScoreEntry e{r.score.satLL(), r.acc, r.misses.satLL(), r.rank, r.clear};
        // Charts the modifiers changed keep their own bests (Play Both Sides, Jack Amount).
        // Hold auto hits (issue #257), CPU control and Spam all keys (issue
        // #262): the song's own score, unless their runs keep bests of their own.
        RunScoreTags t;
        t.opponent = playerLeft_;
        t.autoChart = req_.autoChart;
        t.bothSides = bothSides_;
        t.split = layered_;
        t.jacks = jacks_;
        t.notesPerHit = notesPerHit_;
        t.holdAutoHits = cfg_.holdAutoHits;
        t.holdAutoOwn = a.settings.holdAutoScores == 1;
        t.cpu = cpuUsed_;
        t.cpuOwn = a.settings.cpuScores == 1;
        t.spam = spamUsed_;
        t.spamOwn = a.settings.spamScores == 1;
        r.newBest = a.scores.submit(Scores::key(runScoreId(entry_->id, t), req_.diff), e);
    }
    if (!pagedMode() && !replaying_ && !cfg_.botplay && !ownChart && !layered_ && !record_.events.empty() && req_.startOnMs < 0 &&
        !modsChangedLive_) {
        record_.songId = entry_->id;
        record_.diff = req_.diff;
        record_.title = r.title;
        record_.rate = rate_;
        record_.mirror = playerLeft_;
        record_.ghostTapping = cfg_.ghostTapping;
        record_.keys = chart_.keys;
        for (int k = 0; k < kRatingCount; ++k) record_.windows[k] = cfg_.windows[k];
        record_.ratingOffset = cfg_.ratingOffset;
        record_.ezSpam = cfg_.ezSpam;
        record_.opponentDrain = !req_.story && !req_.preview && a.mods.opponentDrain;
        record_.drainLevel = !req_.story && !req_.preview ? a.mods.drainLevel : 1.0;
        record_.denpaBug = record_.opponentDrain && a.mods.denpaBug;
        record_.practice = cfg_.practice;
        record_.noMultipliers = noMultipliers() ? 1 : 0;
        record_.wrCounts = int8_t(wrCounts_ ? 1 : 0);
        record_.healthGain = cfg_.healthGain;
        record_.healthLoss = cfg_.healthLoss;
        record_.instakill = cfg_.instakill;
        record_.overHealth = (cfg_.overBf ? 1 : 0) + (cfg_.overOpp ? 2 : 0);
        record_.holdsOneHit = cfg_.holdsOneHit;
        record_.holdAutoHits = cfg_.holdAutoHits;
        record_.cpuSpread = cpuUsed_ ? cfg_.cpuSpreadMs : 0.0;
        record_.bothSides = bothSides_;
        record_.jacks = jacks_;
        record_.notesPerHit = notesPerHit_;
        record_.score = r.score.satLL();
        record_.acc = r.acc;
        record_.misses = r.misses.satLL();
        const std::string dir = a.userDir + "replays/";
        const std::string last = dir + replayFileName(entry_->id, req_.diff, "last");
        if (record_.save(last)) r.replayPath = last;
        if (r.newBest) record_.save(dir + replayFileName(entry_->id, req_.diff, "best"));
    } else if (replaying_) {
        r.replayPath = req_.replayPath;
    }
    if (req_.story) {
        r.req.storyScore += r.score.satLL();
        r.req.storyMisses += r.misses.satLL();
        r.req.storyAccSum += r.acc;
        r.req.storySongs += 1;
        if (r.req.storyQueue.empty()) {
            ScoreEntry w{r.req.storyScore, r.req.storyAccSum / r.req.storySongs, r.req.storyMisses, "", ""};
            a.scores.submit(Scores::key("week:" + req_.storyWeek, req_.diff), w);
        }
    }
#ifdef GH_ENABLE_GHX
    if(paged_ && a.autoRun.enabled)
        std::printf("[ghx-paged] complete=%d loaded=%llu resident_chart=%zu peak_active=%zu score=%s misses=%s\n",
                    int(paged_->allResolved()),static_cast<unsigned long long>(paged_->loadedNotes()),
                    chart_.notes.size(),paged_->peakActiveNotes(),session_.score.str().c_str(),session_.misses.str().c_str());
#endif
    if (a.autoRun.enabled) {
        if (a.autoRun.quitOnResults) a.quit = true;
        const auto resolved = session_.judged() + session_.opponentHits;
        const auto expected = session_.totalPlayerNotes + session_.totalOpponentNotes;
        std::printf("[auto-totals] processed=%s expected=%s misses=%s\n",
                    resolved.str().c_str(), expected.str().c_str(), session_.misses.str().c_str());
    }
    if (a.autoRun.enabled)
        std::printf("[auto] %s (%s): score %s, accuracy %.2f%%, misses %s, max combo %s, notes %s%s\n", r.title.c_str(),
                    r.diff.c_str(), r.score.shown(80, 0).c_str(), r.acc * 100.0, r.misses.shown(80, 0).c_str(), r.maxCombo.shown(80, 0).c_str(),
                    session_.totalPlayerNotes.shown(80, 0).c_str(), psych_ ? " [psych scene]" : "");
    if (req_.mp) mpSend(1);  // finished: the room's ranking has it
    a.change(makeResults(r));
}

// ------------------------------------------------------------------- lanes --

void PlayState::drawMine(Vector2 c, float size, float alpha, float rot) {
    const float t = float(app().now);
    gfx::glow(c, size * 0.7f, fade(Color{255, 30, 60, 255}, 0.5f * alpha));
    DrawPoly(c, 8, size * 0.36f, t * 90.0f + rot, fade(Color{150, 20, 40, 255}, alpha));
    DrawCircleV(c, size * 0.27f, fade(Color{30, 6, 12, 255}, alpha));
    DrawRing(c, size * 0.24f, size * 0.29f, 0, 360, 32, fade(Color{255, 60, 80, 255}, alpha));
    const float r = size * 0.12f;
    DrawLineEx({c.x - r, c.y - r}, {c.x + r, c.y + r}, 3, fade(Color{255, 90, 100, 255}, alpha));
    DrawLineEx({c.x - r, c.y + r}, {c.x + r, c.y - r}, 3, fade(Color{255, 90, 100, 255}, alpha));
}

std::string PlayState::perfInfo() const {
    std::string s = std::string("notes ") + std::to_string(drawnNotes_) + " drawn, renderer " + noteRaster_.name();
    if (noteRaster_.cpu())
        s += TextFormat(" (%d on the CPU, %.2f Mpx, %.2f ms)", noteRaster_.lastNotes(), double(noteRaster_.lastPixels()) / 1e6,
                        noteRaster_.lastMs());
    if (app().settings.shaderRes == 3 && autoRes_.scale() < 1.0f) s += TextFormat(", shaders at %.0f%%", autoRes_.scale() * 100.0f);
    return s;
}

void PlayState::adaptNoteGap() {
    App& a = app();
    if (a.settings.noteDetail != 0) {
        // Full (issue #202): the density as the chart has it, whatever it
        // costs - a note is left out only when it is less than one of the
        // screen's pixels from the one drawn (the two could not be told
        // apart), at any scroll speed; on a big screen that is less than a
        // pixel of the 1280x720 picture.
        noteGap_ = 1.0f / std::max(0.25f, gfx::canvasScale());
        return;
    }
    drawnSum_ += drawnNotes_;
    candidateSum_ += candidateNotes_;
    gapTime_ += a.dt;
    ++gapFrames_;
    if (gapTime_ < 0.5) return;
    const double fps = gapFrames_ / gapTime_;
    const double drawn = drawnSum_ / gapFrames_, cand = candidateSum_ / gapFrames_;
    drawnSum_ = candidateSum_ = gapTime_ = 0;
    gapFrames_ = 0;
    // Smooth play needs about 60 frames per second (a lower frame limit asks for less).
    double target = 60;
    if (!a.settings.vsync && a.settings.fpsCap > 0) target = std::min(target, double(a.settings.fpsCap));
    int k = 0;  // noteGap_ = 2^k
    while (k < 5 && float(1 << k) < noteGap_) ++k;
    // Never coarser than an eighth of a note (issue #152): notes further apart
    // than that show as notes of their own, so a dense lane keeps its look at
    // a high scroll speed (a 100-pixel note: 8 pixels at most, not 32).
    int most = 0;
    while (most < 5 && float(2 << most) <= noteSize() * 0.125f) ++most;
    if (k > most) noteGap_ = float(1 << (k = most));
    if (fps < target * 0.85 && drawn > 600 && k < most) {
        gapTooMuch_[k] = cand;  // this many notes were too many with this gap
        noteGap_ = float(1 << (k + 1));
    } else if (k > 0 && cand < gapTooMuch_[k - 1] * 0.6) {
        noteGap_ = float(1 << (k - 1));  // clearly fewer notes now: try the finer gap again
    }
}

void PlayState::drawLanes() {
    // Psych makes the strums when the countdown starts: none while a script holds it.
    if (phase_ == Phase::Waiting && !countdownStarted_) return;
    App& a = app();
    const Settings& s = a.settings;
    const PsychUi& ui = psychUi();
    const float ns = noteSize();
    const double pxPerMs = 0.45 * scrollSpeed() / rate_;
    const double reach = (gfx::H * 1.5 + ns) / pxPerMs;
    drawnNotes_ = candidateNotes_ = 0;
    // Note renderer: CPU modes collect the note heads into one picture,
    // drawn over the lanes at the end.
    const bool cpuNotes = noteRaster_.cpu();
    if (cpuNotes) noteRaster_.beginFrame(gfx::canvasScale());
    // Options > Note color preset (issue #50): a colour for each note
    // (presetColor), or kOwn (its direction's). A Psych colour-template skin
    // then draws each lane in its direction's colours, or in the colour each
    // note brings (the tinted shader: no break between notes of two colours).
    const int preset = app().settings.colorPreset();
    auto beginLane = [&](int laneDir) {
        if (preset == notecolor::kNormal) ui.beginDir(laneDir);
        else ui.beginTinted(laneDir);
    };
    // Note types' own looks (issue #79): the shader a lane's notes are drawn
    // under - the lane's (beginLane: the note skin in use), none (a picture
    // in its own colours), a note type's fixed colours or Psych 0.6.3's
    // colour swap - changed only between notes that need another one.
    refreshNoteLooks();
    const bool anyLooks = !noteLooks_.empty();
    const bool mainTmpl = ui.skinTemplate(-1);
    // A skin with colours of its own (Psych 0.6.3's) takes the preset's
    // colours, or Note colors', through a shader too (issue #104).
    const bool fixedShaded = ui.fixedSkinShaded(preset != notecolor::kNormal);
    enum class LaneSh : uint8_t { Off, Lane, None, Colours, Swap };
    LaneSh cur = LaneSh::Off;
    int curDir = -1;
    uint32_t curC[3] = {0, 0, 0};
    float curH[3] = {0, 0, 0};
    auto shLeave = [&] {
        if (cur == LaneSh::Lane) ui.endDir();
        else if (cur == LaneSh::Colours || cur == LaneSh::Swap) ui.endColours();
    };
    auto shEnter = [&] {
        if (cur == LaneSh::Lane) beginLane(curDir);
        else if (cur == LaneSh::Colours) ui.beginColours(curC);
        else if (cur == LaneSh::Swap) ui.beginSwap(curH);
    };
    auto useSh = [&](LaneSh want, const uint32_t* c = nullptr, const float* h = nullptr) {
        if (want == LaneSh::None && !mainTmpl && !fixedShaded) want = LaneSh::Lane;  // no shader in either
        if (want == cur && (want != LaneSh::Colours || std::equal(c, c + 3, curC)) && (want != LaneSh::Swap || std::equal(h, h + 3, curH)))
            return;
        shLeave();
        cur = want;
        if (c) std::copy(c, c + 3, curC);
        if (h) std::copy(h, h + 3, curH);
        shEnter();
    };
    // A note's three colours on a template: its direction's (Note colors...),
    // or a preset's colour with a white highlight and an outline a third as
    // bright; a note type's fixed parts over them.
    auto lookColours = [&](int laneDir, uint32_t nc, const NoteLook& L, uint32_t c[3]) {
        if (nc > 0xFFFFFFu) {
            for (int k = 0; k < 3; ++k) c[k] = ui.paletteColor(laneDir, k);
        } else if (preset != notecolor::kQuant || !notecolor::quantPalette(nc, c)) {  // Quant-Based: the division's own three
            c[0] = nc;
            c[1] = 0xFFFFFF;
            c[2] = ((((nc >> 16) & 255) * 3 / 10) << 16) | ((((nc >> 8) & 255) * 3 / 10) << 8) | ((nc & 255) * 3 / 10);
        }
        for (int k = 0; k < 3; ++k)
            if (L.rgb[k] >= 0) c[k] = uint32_t(L.rgb[k]);
    };
    // The shader for a note of look L (nullptr: the usual one); gives the
    // skin to draw it from and the colour to pass (nc only under the lane's).
    auto prepare = [&](const NoteLook* L, int laneDir, uint32_t nc, uint32_t& rgbOut) -> int {
        rgbOut = notecolor::kOwn;
        if (!L) {
            useSh(LaneSh::Lane);
            rgbOut = nc;
            return -1;
        }
        if (!L->tmpl) {  // its own colours, swapped as Psych 0.6.3's colorSwap does
            if (L->swap && (L->hsb[0] != 0.0f || L->hsb[1] != 0.0f || L->hsb[2] != 0.0f)) useSh(LaneSh::Swap, nullptr, L->hsb);
            else useSh(LaneSh::None);
            return L->skin;
        }
        if (L->own) {
            useSh(LaneSh::None);
            return L->skin;
        }
        if (L->rgb[0] < 0 && L->rgb[1] < 0 && L->rgb[2] < 0 && mainTmpl) {
            useSh(LaneSh::Lane);
            rgbOut = nc;
            return L->skin;
        }
        uint32_t c[3];
        lookColours(laneDir, nc, *L, c);
        useSh(LaneSh::Colours, c);
        return L->skin;
    };
    // A note's look; a mine takes only one of its own type's (the game's
    // mine otherwise), not its side's.
    auto lookFor = [&](int sd, const LaneNote& n) -> const NoteLook* {
        if (!anyLooks) return nullptr;
        const NoteLook* L = noteLookOf(sd, n.type);
        if (L && n.kind == kMine && sideLook_[sd & 1] >= 0 && L == &noteLooks_[size_t(sideLook_[sd & 1])]) return nullptr;
        return L;
    };
    // With a CPU note renderer, what the GPU draws over notes collected
    // earlier (a receptor, a hold, a mine, a turned note) puts those notes on
    // screen first, so what covers what stays as before (no shader may be
    // active while the notes go).
    auto keepOrder = [&](Rectangle r) {
        if (!cpuNotes || !noteRaster_.covers(r)) return;
        shLeave();
        noteRaster_.flush();
        shEnter();
    };
    // A receptor as this frame draws it: its picture (sstate: 0 idle, 1
    // pressed, 2 lit), skin, colour and shader (sh: 0 none, 1 the lane's, or
    // the tinted one for a preset's colour, 2 its skin's own three colours).
    struct Rec {
        int side, lane, dir, sstate, sk, sh;
        Vector2 c;
        float size, alpha, angle, conf;
        double since;
        uint32_t lit;
        uint32_t cc[3];
        bool pressed;
    };
    auto recOf = [&](int side, int lane, const scene::Strum& st, Vector2 c, float size, int dir, float recAngle) {
        Rec r{};
        r.side = side, r.lane = lane, r.dir = dir, r.c = c, r.size = size, r.alpha = st.alpha, r.angle = recAngle;
        r.conf = confirmGlow(side, lane, &r.since);
        if (side == 0 ? !s.opponentStrums : !(cfg_.botplay ? s.botStrums : s.playerStrums)) r.conf = 0;
        r.pressed = side == 1 && heldCount_[lane] > 0 && !cfg_.botplay;
        r.sstate = r.conf > 0.01f ? 2 : r.pressed ? 1 : 0;
        // Lit in the hit note's preset colour; pressed in the lane's
        // colour now (Quant-Based: a key down is on no division).
        r.lit = r.sstate == 2 ? confirmColor_[side][lane]
                : r.sstate == 1 && preset != notecolor::kQuant ? presetColor(side, lane, songMs_)
                                                                 : notecolor::kOwn;
        // Its own skin (a script's texture, its character's
        // noteskin...); lit in the note colours when that is a
        // template, its own colours when not.
        r.sk = anyLooks || !st.texture.empty() ? strumSkin(side, st) : -1;
        if (r.sk >= 0 && !ui.hasPiece(r.sk, dir, 1)) r.sk = -1;
        const bool skOwn = chart_.disableNoteRGB || (r.sk >= 0 && (!ui.skinTemplate(r.sk) || (st.texture.empty() && sideOwn_[side])));
        r.sh = !r.sstate || skOwn ? 0 : r.sk < 0 || mainTmpl ? 1 : 2;  // idle receptors stay grey
        if (r.sh == 2) lookColours(dir, r.lit, NoteLook{}, r.cc);
        return r;
    };
    auto recBegin = [&](const Rec& r) {
        if (r.sh == 1) {
            if (r.lit == notecolor::kOwn) ui.beginDir(r.dir);
            else ui.beginTinted(r.dir);
        } else if (r.sh == 2) {
            ui.beginColours(r.cc);
        }
    };
    auto recEnd = [&](const Rec& r) {
        if (r.sh == 1) ui.endDir();
        else if (r.sh == 2) ui.endColours();
    };
    // Under its shader: the Psych Engine interface's picture (false: none).
    auto recPicture = [&](const Rec& r) {
        return ui.strum(r.dir, r.c, r.size, r.sstate, r.alpha, r.angle, r.since, r.sh == 1 ? r.lit : notecolor::kOwn, r.sk);
    };
    // The game's own look (no picture from the Psych Engine interface): a
    // lit one's glow (added light) under its note, else its receptor.
    auto recGlow = [&](const Rec& r) {  // under BLEND_ADDITIVE
        const Color litCol = r.lit == notecolor::kOwn ? gfx::dirColor(r.dir) : rgbColor(r.lit);
        gfx::softCircle(r.c, r.size * 0.95f * r.conf, fade(litCol, 0.6f * r.alpha));
    };
    auto recBody = [&](const Rec& r) {
        const Color litCol = r.lit == notecolor::kOwn ? gfx::dirColor(r.dir) : rgbColor(r.lit);
        if (r.conf > 0.01f) {
            if (r.lit == notecolor::kOwn) gfx::drawNote(r.dir, r.c, r.size, r.alpha, 1.0f + 0.06f * r.conf, r.angle);
            else gfx::drawNoteColored(r.dir, r.c, r.size, litCol, r.alpha, 1.0f + 0.06f * r.conf, r.angle);
        } else if (r.pressed) {
            gfx::drawReceptor(r.dir, r.c, r.size, fade(gfx::mix(WHITE, litCol, 0.6f), r.alpha), 0.9f, r.angle);
        } else {
            gfx::drawReceptor(r.dir, r.c, r.size, fade(WHITE, r.alpha), 1.0f, r.angle);
        }
    };
    auto recDraw = [&](const Rec& r) {
        recBegin(r);
        const bool drawn = recPicture(r);
        recEnd(r);
        if (drawn) return;  // the Psych Engine interface drew it
        if (r.conf > 0.01f) {
            BeginBlendMode(BLEND_ADDITIVE);
            recGlow(r);
            EndBlendMode();
        }
        recBody(r);
    };
    // Issue #136: a lit or pressed receptor took a shader of its own (the
    // game's own look: added light for its glow), and every change of shader
    // or blending sends what was drawn so far to the graphics card - two more
    // a receptor, 16 a frame with eight lit, each costly on phones. Now the
    // receptors taking the same shader and colours are drawn together, and
    // those whose pictures overlap still one after another in Psych's order,
    // so the screen is the same: on four keys with the Psych Engine
    // interface, the opponent's and the player's of each direction together.
    // (Turned lanes, drawn in their own turned space, and more than 256
    // receptors are drawn one by one as before.)
    bool groupRecs = true;
    for (int side = 0, n = 0; side < 2 && groupRecs; ++side) {
        if (side == 0 && !s.opponentNotes) continue;
        for (int lane = 0; lane < chart_.keysOf(side); ++lane) {
            const scene::Strum& st = strum(side, lane);
            if (!st.visible || st.alpha <= 0.001f) continue;
            if (std::fabs(st.direction - 90.0f) > 0.01f || ++n > 256) {
                groupRecs = false;
                break;
            }
        }
    }
    static std::vector<Rec> recs;
    recs.clear();
    auto drawRecGroups = [&] {
        // Each receptor one piece, or two in the game's own look when lit
        // (its glow, then its note), with the state it is drawn under - kind
        // 0: none, 1: the lane's colours (a: the direction), 2: tinted (each
        // its own colour), 3: three colours (a, b, c), 4: added light - and
        // where it may draw: a square about its centre holding its biggest
        // picture (idle, pressed or any frame lit) turned any way.
        struct Piece {
            int rec;
            bool glow;
            int kind;
            uint32_t a, b, c;
            Rectangle box;
        };
        static std::vector<Piece> pcs;
        static std::vector<int> groupOf, groupFirst;
        static std::vector<std::vector<int>> members;
        pcs.clear();
        for (size_t i = 0; i < recs.size(); ++i) {
            const Rec& r = recs[i];
            auto square = [&](float half) { return Rectangle{r.c.x - half, r.c.y - half, half * 2, half * 2}; };
            if (ui.hasPiece(r.sk, r.dir, 1)) {
                Piece p{int(i), false, 0, 0, 0, 0, square(std::max(r.size * 0.5f, ui.strumReach(r.dir, r.size, r.sk)))};
                if (r.sh == 1 && (ui.colourTemplate() || fixedShaded)) {
                    // A skin with colours of its own swaps from each direction's: a group a
                    // direction (all from the red arrow under a 0.6.3 preset, issue #174).
                    if (r.lit != notecolor::kOwn) p.kind = 2, p.a = ui.colourTemplate() ? 0u : ui.presetArrows() ? 3u : uint32_t(r.dir);
                    else if (r.dir >= 0 && r.dir <= 3) p.kind = 1, p.a = uint32_t(r.dir);
                } else if (r.sh == 2) {
                    p.kind = 3, p.a = r.cc[0], p.b = r.cc[1], p.c = r.cc[2];
                }
                pcs.push_back(p);
            } else {
                if (r.conf > 0.01f) pcs.push_back(Piece{int(i), true, 4, 0, 0, 0, square(r.size)});
                pcs.push_back(Piece{int(i), false, 0, 0, 0, 0, square(r.size * 0.8f)});
            }
        }
        const size_t n = pcs.size();
        groupOf.assign(n, -1);
        groupFirst.clear();
        for (auto& m : members) m.clear();
        for (size_t i = 0; i < n; ++i) {
            const Piece& p = pcs[i];
            // After every group holding an earlier piece it overlaps...
            int after = 0;
            for (size_t j = 0; j < i; ++j)
                if (CheckCollisionRecs(p.box, pcs[j].box)) after = std::max(after, groupOf[j]);
            // ...into the first group of its kind and colours there is, else a new one.
            int g = -1;
            for (int k = after; k < int(groupFirst.size()) && g < 0; ++k) {
                const Piece& q = pcs[size_t(groupFirst[size_t(k)])];
                if (q.kind == p.kind && q.a == p.a && q.b == p.b && q.c == p.c) g = k;
            }
            if (g < 0) {
                g = int(groupFirst.size());
                groupFirst.push_back(int(i));
                if (members.size() < groupFirst.size()) members.emplace_back();
            }
            groupOf[i] = g;
            members[size_t(g)].push_back(int(i));
        }
        for (size_t g = 0; g < groupFirst.size(); ++g) {
            const Piece& first = pcs[size_t(groupFirst[g])];
            const uint32_t cc[3] = {first.a, first.b, first.c};
            if (first.kind == 1) ui.beginDir(int(first.a));
            else if (first.kind == 2) ui.beginTinted(int(first.a));
            else if (first.kind == 3) ui.beginColours(cc);
            else if (first.kind == 4) BeginBlendMode(BLEND_ADDITIVE);
            for (int i : members[g]) {
                const Piece& p = pcs[size_t(i)];
                const Rec& r = recs[size_t(p.rec)];
                if (p.glow) recGlow(r);
                else if (!recPicture(r)) recBody(r);
            }
            if (first.kind == 1 || first.kind == 2) ui.endDir();
            else if (first.kind == 3) ui.endColours();
            else if (first.kind == 4) EndBlendMode();
        }
        recs.clear();
    };
    // Psych's layers: every receptor, then the note splashes, then the notes;
    // with Holds under receptors (issue #91) the held notes' trails first.
    const bool holdsUnder = s.holdsUnder;
    psychUi().holdAlpha = s.holdsOpaque ? 1.0f : 0.6f;
    // Options > Splashes over notes (#104): JS Engine's layers, the splashes
    // (and the hold splashes) over the notes; off, Psych's, under them.
    const bool splashesOver = s.splashesOverNotes;
    // Options > Max notes shown (#104, H-Slice+JS's and JS Engine's): only the
    // nearest notes still to play, that many over every lane, are drawn; the
    // next ones come on as these go. Every note is still played and counted.
    const bool limited = s.maxNotesShown > 0 && nearestNotes(size_t(s.maxNotesShown), songMs_ + reach);
    // Options > Sort notes (#104, H-Slice+JS's): the order of each lane's
    // heads this frame. Normal: the farthest first, the nearer ones over them;
    // Reversed: the nearest first; Chaotic: the two in turn, a frame each;
    // Random: one of the two at random; Shuffle: an order of the frame's own.
    // A frame's choice comes from its number, so a recording is the same each time.
    const int sortMode = s.sortNotes;
    auto mix64 = [](uint64_t x) {
        x += 0x9E3779B97F4A7C15ull;
        x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ull;
        x = (x ^ (x >> 27)) * 0x94D049BB133111EBull;
        return x ^ (x >> 31);
    };
    const uint64_t frameSeed = mix64(frameNo_);
    const bool reversedNow = sortMode == 1 || (sortMode == 2 && (frameNo_ & 1u)) || (sortMode == 4 && (frameSeed >> 63));
    for (int pass = holdsUnder ? -1 : 0; pass < 2; ++pass) {
        if (pass == 1) {
            if (!recs.empty()) drawRecGroups();
            if (!splashesOver) {
                drawSplashes();
                drawHoldCovers();
            }
        }
        for (int side = 0; side < 2; ++side) {
            if (side == 0 && !oppStrumsShown()) continue;  // Options: opponent notes (Psych hides their receptors and notes); Play Both Sides
            for (int lane = 0; lane < chart_.keysOf(side); ++lane) {
                const scene::Strum& st = strum(side, lane);
                const Vector2 c = strumCenter(side, lane);
                const float sc = st.scaleX / 0.7f;
                const float size = ns * std::fabs(sc);
                const float alphaStrum = st.alpha;
                const int dir = s.multikeySkin && chart_.keysOf(side) > 4 ? lane % 4 : gfx::laneDir(chart_.keysOf(side), lane);
                const bool rotated = std::fabs(st.direction - 90.0f) > 0.01f;
                // Notes come along the strum's direction (Psych's noteTweenDirection);
                // the receptor itself keeps its own angle.
                const float recAngle = st.angle - (rotated ? st.direction - 90.0f : 0.0f);
                if (rotated) {
                    if (cpuNotes) noteRaster_.flush();  // the notes so far go on screen unturned
                    rlDrawRenderBatchActive();
                    rlPushMatrix();
                    rlTranslatef(c.x, c.y, 0);
                    rlRotatef(st.direction - 90.0f, 0, 0, 1);
                    rlTranslatef(-c.x, -c.y, 0);
                }
                if (pass == 0 && st.visible && alphaStrum > 0.001f) {
                    keepOrder({c.x - size * 0.5f, c.y - size * 0.5f, size, size});
                    const Rec r = recOf(side, lane, st, c, size, dir, recAngle);
                    if (groupRecs) recs.push_back(r);
                    else recDraw(r);
                }
                // Which way the notes come: the strum's downScroll (Psych 0.7 and
                // later); along a turned direction, the game's scroll setting, as
                // JS Engine does, so a script turning the direction and setting
                // downScroll together (Change Scrolltype) does not turn them twice.
                const float dirSign = (rotated ? s.downscroll : st.downScroll) ? -1.0f : 1.0f;
                const auto& v = session_.lane(side, lane);
                if (pass != 0 && !v.empty()) {
                    cur = LaneSh::Lane;  // this lane's colours (Psych colour-template skins)
                    curDir = dir;
                    beginLane(dir);
                    const double tStart = songMs_ - reach * 0.5 - session_.maxSustain(side, lane);
                    const double tEnd = songMs_ + reach;
                    auto lo = std::lower_bound(v.begin(), v.end(), tStart, [](const LaneNote& n, double t) { return n.t < t; });
                    auto hi = std::upper_bound(lo, v.end(), tEnd, [](double t, const LaneNote& n) { return t < n.t; });
                    if (limited && size_t(lane) < drawEnd_[side].size())
                        hi = std::max(lo, std::min(hi, v.begin() + long(std::min(drawEnd_[side][size_t(lane)], v.size()))));
                    const bool anyVis = !noteVis_.empty();
                    GhxLaneBatch batch(chart_.preserveIndividualNotes, s.noteDetail == 0, anyVis);
                    auto visOf = [&](const LaneNote& n) -> const NoteVis* {
                        if (!anyVis) return nullptr;
                        auto it = noteVis_.find(n.id);
                        return it == noteVis_.end() ? nullptr : &it->second;
                    };
                    const float offY = (gfx::H + size) * 0.5f;
                    auto nextTrailCandidate = [&](size_t index) {
#ifdef GH_ENABLE_GHX
                        // With per-note visual modifiers, retain the original
                        // search. Otherwise use a deliberately conservative
                        // time bound (twice the actual offscreen margin).
                        if (pagedMode() && !anyVis && pxPerMs > 0 && std::isfinite(pxPerMs) &&
                            std::isfinite(offY) && offY > 0) {
                            const double from = songMs_ - 2.0 * double(offY) / double(pxPerMs);
                            // The old exact pixel test below remains authoritative.
                            // Clamp to hi: the index can skip past the viewport.
                            return std::min(size_t(hi-v.begin()),
                                session_.nextOverlapCandidate(side,lane,index,from));
                        }
#endif
                        return index;
                    };
                    // One hold's trail, as the chart and the scripts place it.
                    auto drawTrail = [&](const LaneNote& n) {
                        const NoteVis* nv = visOf(n);
                        if (nv && !nv->visible) return;
                        const double mult = nv ? nv->multSpeed : 1.0;
                        const double endT = n.t + n.len;
                        const bool active = n.state == kHolding;
                        const double startT = active ? std::max(n.t, songMs_) : n.t;
                        const float y0 = active ? c.y : c.y + dirSign * float((startT - songMs_) * pxPerMs * mult);
                        const float y1 = c.y + dirSign * float((endT - songMs_) * pxPerMs * mult);
                        if ((dirSign > 0 && y1 < c.y - offY) || (dirSign < 0 && y1 > c.y + offY)) return;
                        const float al = (n.state == kMissed || n.state == kDropped ? 0.35f : 1.0f) * alphaStrum * (nv ? nv->alpha : 1.0f);
                        const float hx = c.x + (nv ? nv->offsetX : 0.0f);
                        keepOrder({hx - size * 0.3f, std::min(y0, y1) - size * 0.2f, size * 0.6f, std::fabs(y1 - y0) + size * 0.4f});
                        const NoteLook* look = lookFor(side, n);
                        if (look && !ui.hasPiece(look->skin, dir, 2)) look = nullptr;
                        const float ha = al * 0.85f + 0.15f * (al > 0);
                        if (preset == notecolor::kRainbow && mult > 0 && std::isfinite(mult)) {
                            // As JS Engine's hold pieces: each step of the hold in the
                            // rainbow's colour at its time; the ones on screen, a few
                            // pixels tall at least (and 256 at most).
                            const double pxMs = pxPerMs * mult;
                            double step = std::max(1.0, chart_.stepMs(n.t));
                            const double lo = std::max(startT, songMs_ - (gfx::H + size) / pxMs);
                            const double hi = std::min(endT, songMs_ + (gfx::H + size) / pxMs);
                            if (step * pxMs < 3.0) step *= std::ceil(3.0 / (step * pxMs));
                            if ((hi - lo) / step > 256.0) step = (hi - lo) / 256.0;
                            auto yAt = [&](double t) { return t <= startT ? y0 : c.y + dirSign * float((t - songMs_) * pxMs); };
                            // The hold's end whole (issue #156): the piece before
                            // a last one shorter than the end goes on to the end
                            // itself, so the end is never squashed into a sliver.
                            const float endPx = std::max(ui.holdEndLength(dir, size * 0.3f, look ? look->skin : -1), size * 0.15f);
                            for (double k = std::floor((lo - n.t) / step); hi > lo; k += 1.0) {
                                const double a = n.t + k * step, b = a + step;
                                if (a >= hi) break;
                                const bool cap = b >= endT || (endT - b) * pxMs < endPx;
                                const float ya = yAt(std::max(a, startT)), yb = cap ? y1 : yAt(b);
                                const uint32_t pc = presetColor(side, lane, a, n.flags);
                                uint32_t pr = pc;
                                const int sk = prepare(look, dir, pc, pr);
                                if (!ui.hold(dir, hx, ya, yb, size * 0.3f, al, pr, cap, sk))
                                    gfx::drawSustain(rgbColor(pc), hx, ya, yb, size * 0.3f, ha, cap);
                                if (cap) break;
                            }
                        } else {
                            const uint32_t hc = presetColor(side, lane, n.t, n.flags);
                            uint32_t hr = hc;
                            const int sk = prepare(look, dir, hc, hr);
                            if (!ui.hold(dir, hx, y0, y1, size * 0.3f, al, hr, true, sk)) {
                                if (hc == notecolor::kOwn) gfx::drawSustain(dir, hx, y0, y1, size * 0.3f, ha, true);
                                else gfx::drawSustain(rgbColor(hc), hx, y0, y1, size * 0.3f, ha, true);
                            }
                        }
                    };
                    // Holds of one look starting less than a millisecond apart
                    // (what a JSON chart stacks into one note; a .ghx keeps every
                    // note of it, issue #135) lie on each other: only the longest
                    // is drawn, not the same trail over and over. Each is still
                    // played and counted. Note detail "Full" draws each one (as
                    // main's GHX lanes do).
                    const bool adaptive = s.noteDetail == 0;
                    // Options > Show holds behind notes (#104): the trails over
                    // the heads (drawn after them), as H-Slice+JS's can show.
                    // Options > Holds in front of spam (issue #214): the holds'
                    // heads too, after the trails - a hold over every other
                    // note of its lane.
                    const bool holdsFront = s.holdsFront && pass == 1;
                    const bool trailsLast = (s.holdsOverNotes || s.holdsFront) && !holdsUnder && pass == 1;
                    // With Note detail "Adaptive", holds of one look that
                    // overlap in a lane are drawn as one trail, from the first
                    // one's start to the furthest end (issue #146: a spam
                    // chart's hundreds of holds on each lane, one over the
                    // other, cost a draw each for the same pixels).
                    auto drawTrails = [&, trailLo = lo, trailHi = hi] {
                        size_t stackBest = SIZE_MAX;
                        double stackT = 0, stackEnd = 0;
                        bool merged = false;
                        auto flush = [&] {
                            if (stackBest == SIZE_MAX) return;
                            if (!merged) return drawTrail(v[stackBest]);
                            LaneNote m = v[stackBest];
                            m.t = stackT;
                            m.len = stackEnd - stackT;
                            drawTrail(m);
                        };
                        for (size_t i = nextTrailCandidate(size_t(trailLo - v.begin()));
                             (pass == -1 || !holdsUnder) && i < size_t(trailHi - v.begin());
                             i = nextTrailCandidate(i + 1)) {
                            const LaneNote& n = v[i];
                            if (n.len <= 0) continue;
                            if (n.state == kHeldDone || n.state == kHit || n.state == kMineHit || n.state == kMinePassed) continue;
                            if (stackBest != SIZE_MAX && adaptive && !anyVis && (n.t - stackT < 1.0 || n.t < stackEnd)) {
                                const LaneNote& b = v[stackBest];
                                if (n.state == b.state && n.kind == b.kind && n.type == b.type && n.flags == b.flags) {
                                    if (n.t - stackT >= 1.0) merged = true;
                                    if (n.t + n.len > stackEnd) {
                                        stackBest = i;
                                        stackEnd = n.t + n.len;
                                    }
                                    continue;
                                }
                            }
                            flush();
                            stackBest = i;
                            stackT = n.t;
                            stackEnd = n.t + n.len;
                            merged = false;
                        }
                        flush();
                    };
                    if (!trailsLast) drawTrails();
                    // Notes less than a pixel apart look the same drawn once, so a
                    // lane never draws more notes than it has pixels (spam charts
                    // stay smooth); with Note detail "Adaptive" the gap grows
                    // while the frame rate is too low. Every note is still played
                    // and counted.
                    // A lane showing mines is drawn whole on the GPU (mines are
                    // drawn there), so notes over and under them keep their order.
                    bool laneCpu = cpuNotes && !rotated && st.angle == 0.0f;
                    if (pass == -1) hi = lo;  // the trails alone this time
                    // A long sustain extends the trail search into the past.
                    // Heads need only the viewport. Keep a conservative
                    // margin and leave the exact screen test below in place.
                    if (chart_.preserveIndividualNotes && !rotated && !anyVis && lo != hi &&
                        pxPerMs > 0 && std::isfinite(pxPerMs)) {
                        const double from = songMs_ - 2.0 * (gfx::H + size + std::fabs(c.y)) / pxPerMs;
                        if (lo->t < from)
                            lo = std::lower_bound(lo, hi, from, [](const LaneNote& n, double t) { return n.t < t; });
                    }
                    for (auto it = lo; laneCpu && it != hi; ++it)
                        if (it->kind == kMine && (it->state == kPending || it->state == kMissed)) laneCpu = false;
                    // One note in each minGap pixels of the chart - its own pixels,
                    // counted from its start, not the screen's: as it scrolls each
                    // keeps its notes, so the same ones stay drawn and a spam
                    // chart does not flicker (issue #104).
                    const double gapsPerMs = pxPerMs / std::max(1e-3f, noteGap_);
                    const float hideGap = s.invisibleOverlap / std::max(0.25f, gfx::canvasScale());
                    float headY = 0;
                    double lastGap = std::numeric_limits<double>::quiet_NaN();
                    float lastY1 = 1e9f;
                    // The last head drawn. The notes less than a millisecond from
                    // it are what a JSON chart stacks into one note with it (a
                    // .ghx keeps each one, issue #135): seen with it, so they are
                    // not "skipped", and, of its look, not drawn again (a hold's
                    // head too: its trail is drawn once above).
                    const LaneNote* head = nullptr;
                    auto drawSample = [&](const LaneNote& n, const NoteVis* nv, Vector2 p, float al) {
                        const NoteLook* look = lookFor(side, n);
                        if (look && !ui.hasPiece(look->skin, dir, 0)) look = nullptr;
                        if (n.kind == kMine && !look) {  // the game's own mine, in its own colours
                            keepOrder({p.x - size * 0.4f, p.y - size * 0.4f, size * 0.8f, size * 0.8f});
                            useSh(LaneSh::None);
                            drawMine(p, size, al, st.angle);
                        } else if (const uint32_t nc = presetColor(side, lane, n.t, n.flags);
                                   !look && laneCpu && !(nv && nv->angleFrame) && noteRaster_.note(dir, p, size, al, ui.active(), nc)) {
                        } else {
                            keepOrder({p.x - size * 0.5f, p.y - size * 0.5f, size, size});
                            uint32_t nr = nc;
                            const int sk = prepare(look, dir, nc, nr);
                            // A script's own angle for it (the lane is turned by the direction already).
                            const float na = nv && (nv->angleFrame == frameNo_ || (!nv->copyAngle && nv->angleFrame))
                                                 ? nv->angle - (st.direction - 90.0f)
                                                 : st.angle;
                            if (ui.note(dir, p, size, al, na, nr, sk)) {
                            } else if (nc == notecolor::kOwn) {
                                gfx::drawNote(dir, p, size, al, 1.0f, na);
                            } else {
                                gfx::drawNoteColored(dir, p, size, rgbColor(nc), al, 1.0f, na);
                            }
                        }
                    };
                    auto drawHead = [&](const LaneNote& n, const NoteVis* nv, Vector2 p, float al) {
                        if (s.noteMotion && n.kind != kMine) {
                            const bool trail = s.noteMotion == 1;
                            const float speed = float(pxPerMs * (nv ? nv->multSpeed : 1.0));
                            const float dy = dirSign * std::clamp(speed * (trail ? 18.f : 3.f), -size, size);
                            const int samples = trail ? 3 : 5;
                            for (int j = samples; j > 0; --j)
                                drawSample(n, nv, {p.x, p.y + dy * float(j)}, al * (trail ? 0.42f : 0.24f) * float(samples + 1 - j) / float(samples));
                        }
                        drawSample(n, nv, p, al);
                    };
                    sortedHeads_.clear();
                    for (auto it = hi; it != lo;) {
                        --it;
                        const LaneNote& n = *it;
                        if (n.state != kPending && n.state != kMissed) continue;
                        const NoteVis* nv = visOf(n);
                        if (nv && !nv->visible) continue;
                        const double mult = nv ? nv->multSpeed : 1.0;
                        const float y = c.y + dirSign * float((n.t - songMs_) * pxPerMs * mult);
                        if (n.state == kMissed && std::fabs(y - c.y) > 200) continue;
                        if (y < -size || y > gfx::H + size) {
                            if (!rotated) continue;
                        }
                        // The same head again (a .ghx's identical notes) shares
                        // the pixels of the one drawn (GhxLaneBatch).
                        if (batch.sharesHead(n)) {
                            session_.markRendered(side, lane, size_t(it - v.begin()));
                            continue;
                        }
                        const bool stacked = head && head->t - n.t < 1.0;
                        const bool matches = head && !anyVis && n.kind == head->kind && n.type == head->type &&
                                             n.state == head->state && n.flags == head->flags;
                        const float distance = std::fabs(y - headY);
                        // Time proximity alone is insufficient at high scroll speeds.
                        const bool sameLook = matches && stacked && distance < noteGap_ && (adaptive || n.len <= 0);
                        if (matches && distance < hideGap && n.len <= 0 && head->len <= 0) continue;
                        if (std::fabs(y - lastY1) >= 1.0f || (n.len > 0 && !sameLook)) {
                            ++candidateNotes_;  // what every pixel would draw
                            lastY1 = y;
                        }
                        const double gap = std::floor(n.t * gapsPerMs * mult);
                        // A hold's head shares its gap too with Note detail
                        // "Adaptive" (its trail is drawn above either way).
                        if ((gap == lastGap && (n.len <= 0 || adaptive)) || sameLook) {
                            if (stacked) session_.markRendered(side, lane, size_t(it - v.begin()));
                            continue;
                        }
                        lastGap = gap;
                        ++drawnNotes_;
                        const float al = (n.state == kMissed ? 0.35f : 1.0f) * alphaStrum * (nv ? nv->alpha : 1.0f);
                        const bool shown = al > 0.002f || !chart_.preserveIndividualNotes;
                        if (shown) session_.markRendered(side, lane, size_t(it - v.begin()));
                        head = shown ? &n : nullptr;  // the notes under a head not shown are not seen
                        headY = y;
                        if (al <= 0.002f) continue;
                        batch.submitted(n);
                        const Vector2 p{c.x + (nv ? nv->offsetX : 0.0f), y + (nv ? nv->offsetY : 0.0f)};
                        if (holdsFront && n.len > 0) frontHeads_.push_back({&n, nv, p, al});
                        else if (sortMode == 0) drawHead(n, nv, p, al);
                        else sortedHeads_.push_back({&n, nv, p, al});
                    }
                    if (!sortedHeads_.empty()) {  // Options > Sort notes: collected farthest first
                        if (sortMode == 3) {  // Shuffle
                            uint64_t r = frameSeed ^ mix64(uint64_t(side) << 32 | uint64_t(lane));
                            for (size_t i = sortedHeads_.size(); i > 1; --i) {
                                r = mix64(r);
                                std::swap(sortedHeads_[i - 1], sortedHeads_[size_t(r % i)]);
                            }
                        } else if (reversedNow) {
                            std::reverse(sortedHeads_.begin(), sortedHeads_.end());
                        }
                        for (const SortedHead& h : sortedHeads_) drawHead(*h.n, h.nv, h.p, h.al);
                        sortedHeads_.clear();
                    }
                    if (trailsLast) drawTrails();
                    if (!frontHeads_.empty()) {  // farthest first, as the other heads
                        if (reversedNow) std::reverse(frontHeads_.begin(), frontHeads_.end());
                        for (const SortedHead& h : frontHeads_) drawHead(*h.n, h.nv, h.p, h.al);
                        frontHeads_.clear();
                    }
                    shLeave();
                    cur = LaneSh::Off;
                }
                if (rotated) {
                    rlDrawRenderBatchActive();
                    rlPopMatrix();
                }
            }
        }
    }
    if (splashesOver) {
        if (cpuNotes) noteRaster_.flush();  // the notes collected so far go on screen under them
        drawSplashes();
        drawHoldCovers();
    }
    if (cpuNotes) noteRaster_.endFrame();
}

// Options > Max notes shown (#104): the `count` nearest notes still to play
// (from each lane's first unplayed one, up to untilMs), over every lane shown;
// drawEnd_ gets each lane's first note past them. False: no more than that
// many are coming, nothing to cut.
bool PlayState::nearestNotes(size_t count, double untilMs) {
    std::vector<const std::vector<LaneNote>*> lanes;
    std::vector<size_t> from, end;
    for (int side = 0; side < 2; ++side) {
        if (side == 0 && !oppStrumsShown()) continue;
        for (int lane = 0; lane < chart_.keysOf(side); ++lane) {
            lanes.push_back(&session_.lane(side, lane));
            from.push_back(session_.laneCursor(side, lane));
        }
    }
    if (!nearestNoteEnds(lanes, from, count, untilMs, end)) return false;
    size_t k = 0;
    for (int side = 0; side < 2; ++side) {
        drawEnd_[side].assign(size_t(std::max(0, chart_.keysOf(side))), SIZE_MAX);  // a side not shown: not cut
        if (side == 0 && !oppStrumsShown()) continue;
        for (size_t lane = 0; lane < drawEnd_[side].size() && k < end.size(); ++lane) drawEnd_[side][lane] = end[k++];
    }
    return true;
}

bool PlayState::hudShown(const char* name, float* alpha) const {
    if (alpha) *alpha = 1.0f;
    if (!psych_) return !showcaseHides(name);
    // Issue #244: in Showcase Mode what the preset hides stays hidden, whatever
    // a script or an event shows again (Options: Showcase hidden HUD; Until a
    // script shows it - as JS Engine - only from the start, below).
    if (showcase_ != kShowcaseOff && app().settings.showcaseHudLock == 0 && showcaseHides(name)) return false;
    auto it = scene_->hud.find(name);
    if (it == scene_->hud.end()) return !showcaseHides(name);
    if (alpha) *alpha = it->second->alpha;
    return it->second->visible && it->second->alpha > 0.002f;
}

// ------------------------------------------------------- Psych HUD objects --

scene::Sprite* PlayState::hudObject(const char* name) const {
    if (!psych_ || !scene_) return nullptr;
    auto it = scene_->hud.find(name);
    return it == scene_->hud.end() ? nullptr : it->second.get();
}

Vector2 PlayState::hudMoved(const char* name) const {
    const scene::Sprite* o = hudObject(name);
    auto it = hudHome_.find(name);
    if (!o || it == hudHome_.end()) return {0, 0};
    return {o->x - it->second.x, o->y - it->second.y};
}

// Psych 0.7.3's places: healthBar.png centred with its top at 89% of the
// height (11% in downscroll), the score text 40 pixels under it (36 in 0.6),
// the time text 19 pixels down (FlxG.height - 44 in downscroll) with the time
// bar a quarter of its height lower, BOTPLAY 55 under the time bar (78 over
// it in downscroll).
PlayState::PsychHudLayout PlayState::psychHudLayout() const {
    const Settings& s = app().settings;
    const PsychUi& ui = psychUi();
    PsychHudLayout L;
    const Vector2 hb = ui.healthBarSize();
    const bool picture = hb.x > 0;
    const Vector2 size = picture ? hb : Vector2{601, 19};
    L.bar = {(gfx::W - size.x) * 0.5f, gfx::H * (s.downscroll ? 0.11f : 0.89f), size.x, size.y};
    L.inset = picture ? ui.barInset() : 3.0f;
    L.scoreY = L.bar.y + (picture && !ui.barOnTop() ? 36.0f : 40.0f);
    L.timeTxtY = s.downscroll ? gfx::H - 44.0f : 19.0f;
    L.timeBarY = L.timeTxtY + (ui.lineHeight(32) + 4) * 0.25f;
    L.botY = s.downscroll ? L.timeBarY - 78 : L.timeBarY + 55;
    L.timeBarSize = ui.timeBarSize();
    return L;
}

void PlayState::initHudObjects() {
    const Settings& s = app().settings;
    const PsychHudLayout L = psychHudLayout();
    auto put = [&](const char* name, float x, float y, float w, float h) {
        scene::Sprite* o = hudObject(name);
        if (!o) return;
        o->x = x;
        o->y = y;
        o->width = o->frameW = w;
        o->height = o->frameH = h;
        o->centerOrigin();
        hudHome_[name] = {x, y};
    };
    put("healthBar", L.bar.x, L.bar.y, L.bar.width, L.bar.height);
    put("healthBarBG", L.bar.x, L.bar.y, L.bar.width, L.bar.height);
    put("iconP1", 0, L.bar.y - 75, 150, 150);
    put("iconP2", 0, L.bar.y - 75, 150, 150);
    put("scoreTxt", 0, L.scoreY, gfx::W, psychUi().lineHeight(20) * 2 + 4);
    put("timeBar", (gfx::W - L.timeBarSize.x) * 0.5f, L.timeBarY, L.timeBarSize.x, L.timeBarSize.y);
    put("timeBarBG", (gfx::W - L.timeBarSize.x) * 0.5f, L.timeBarY, L.timeBarSize.x, L.timeBarSize.y);
    put("timeTxt", 42 + gfx::W * 0.5f - 248, L.timeTxtY, 400, psychUi().lineHeight(32) + 4);
    put("botplayTxt", 400, L.botY, gfx::W - 800, psychUi().lineHeight(32) + 4);
    // What Psych's options do to them (Hide HUD, health bar opacity, time bar type).
    for (const char* n : {"healthBar", "iconP1", "iconP2"})
        if (scene::Sprite* o = hudObject(n)) {
            o->visible = !s.hideHud;
            o->alpha = s.healthBarAlpha;
        }
    if (scene::Sprite* o = hudObject("healthBarBG")) o->visible = !s.hideHud;
    if (scene::Sprite* o = hudObject("scoreTxt")) o->visible = !s.hideHud;
    if (scene::Sprite* o = hudObject("iconP1")) o->flipX = true;
    // The time bar's types (#104: JS Engine's too): the No Bar ones keep the text alone.
    for (const char* n : {"timeBar", "timeTxt"})
        if (scene::Sprite* o = hudObject(n)) {
            o->visible = std::string_view(n) == "timeTxt" ? s.timeBar != kTimeOff : timeBarHasBar(s.timeBar);
            o->alpha = 0;  // until the song starts
        }
    if (scene::Sprite* o = hudObject("timeBarBG")) o->visible = timeBarHasBar(s.timeBar);
    if (scene::Sprite* o = hudObject("timeTxt"); o && s.timeBar == kTimeSongName)
        o->text.text = timeEngineText_ = songNameShown_.empty() ? chart_.title : songNameShown_;
    if (scene::Sprite* o = hudObject("botplayTxt")) {
        o->visible = cfg_.botplay || replaying_;
        o->text.text = botEngineText_ = replaying_ ? "REPLAY" : "BOTPLAY";
    }
    // Showcase Mode (issues #69 and #85): the preset's objects hidden from
    // the start (a script can show them again, as in JS Engine, when Options
    // say so: issue #244 keeps them hidden, hudShown); JS (V1)
    // writes its counts in BOTPLAY's place, 60 pixels further from the time bar.
    for (const auto& kv : scene_->hud)
        if (showcaseHides(kv.first.c_str())) kv.second->visible = false;
    if (scene::Sprite* o = hudObject("botplayTxt"); o && showcaseJsV1()) {
        o->y += s.downscroll ? -60.0f : 60.0f;
        hudHome_["botplayTxt"].y = o->y;
        o->visible = true;
    }
    updateHudObjects(0);
    updateScoreText(false);
}

bool PlayState::showcaseHides(const char* n) const {
    auto any = [n](std::initializer_list<const char*> names) {
        return std::any_of(names.begin(), names.end(), [n](const char* x) { return std::strcmp(n, x) == 0; });
    };
    // Issue #85: JS (V1) keeps the time bar and BOTPLAY's place; JS (V2) the
    // time bar; HaxePixel's Version its boxes only. Issue #104: AMZ the notes
    // and the health bar (no ratings or combo). Issue #109: Notes Only the
    // notes alone, Notes and Time Only the time bar too; MegaOllz's Version
    // its counts only, as HaxePixel's; H-Slice+JS the time bar and the health
    // bar, with its own lines in the score line's place.
    // The box HUDs: the score line (HUD.lua hides scoreTxt; Andre's HUD has
    // its own box for the score while you play), and the time bar where their
    // boxes take its place along the top (upscroll); in Showcase Mode BOTPLAY too.
    if (boxHud_ != kBoxHudOff) {
        if (any({"scoreTxt"}) || (showcase_ != kShowcaseOff && any({"botplayTxt"}))) return true;
        if (boxRowOnTop() && !app().settings.downscroll && any({"timeBar", "timeBarBG", "timeTxt"})) return true;
        return false;
    }
    switch (showcase_) {
        case kShowcaseAmz: return any({"scoreTxt", "botplayTxt", "timeBar", "timeBarBG", "timeTxt", "comboGroup"});
        case kShowcaseNotesOnly:
            return any({"scoreTxt", "botplayTxt", "timeBar", "timeBarBG", "timeTxt", "healthBar", "healthBarBG", "iconP1", "iconP2",
                        "comboGroup"});
        case kShowcaseNotesTime:
            return any({"scoreTxt", "botplayTxt", "healthBar", "healthBarBG", "iconP1", "iconP2", "comboGroup"});
        case kShowcaseJsV1:
        case kShowcaseJsV1Colored: return any({"scoreTxt", "healthBar", "healthBarBG", "iconP1", "iconP2"});
        case kShowcaseJsV2:
        case kShowcaseJsV2White: return any({"scoreTxt", "botplayTxt", "healthBar", "healthBarBG", "iconP1", "iconP2"});
        case kShowcaseThreadV1:
        case kShowcaseThreadV2:
        case kShowcaseHaxePixel:
            return any({"scoreTxt", "botplayTxt", "timeBar", "timeBarBG", "timeTxt", "healthBar", "healthBarBG", "iconP1", "iconP2"});
        case kShowcaseMegaOllz:  // the time bar over its counts, as in MegaOllz's videos (issue #145)
        case kShowcaseMegaOllzWhite: return any({"scoreTxt", "botplayTxt", "healthBar", "healthBarBG", "iconP1", "iconP2"});
        case kShowcaseHSlice:
        case kShowcaseHSliceColored: return any({"scoreTxt", "botplayTxt"});
        default: return false;
    }
}

// JS Engine 1.39's showcase BOTPLAY text: the opponent's hits / yours, then
// each side's notes per second against its most, and the note multipliers
// when a Change Note Multiplier event set one ("opponent's/yours" when they
// differ).
// JS (V1) Colored (issue #109): each side's counts in its health bar colour.
std::vector<PlayState::Pieces> PlayState::showcaseBotLines(bool coloured) const {
    const Color opp = coloured ? sideColour(0) : WHITE, mine = coloured ? sideColour(1) : WHITE;
    std::vector<Pieces> v;
    v.push_back({{fmtThousands(session_.opponentHits), opp}, {"/", WHITE}, {fmtThousands(session_.judged()), mine}});
    if (app().settings.npsText) {
        v.push_back({{"NPS: " + fmtThousands(nps_) + "/" + fmtThousands(maxNps_), mine}});
        v.push_back({{"Opp NPS: " + fmtThousands(npsOpp_) + "/" + fmtThousands(maxNpsOpp_), opp}});
    }
    const long long o = session_.noteMultiplier(0), m = session_.noteMultiplier(1);
    if (o == m && m != 1) v.push_back({{"Note Multiplier: " + fmtThousands(m), WHITE}});
    else if (o != m) v.push_back({{"Note Multiplier: ", WHITE}, {fmtThousands(o), opp}, {"/", WHITE}, {fmtThousands(m), mine}});
    return v;
}

std::string PlayState::showcaseBotText() const {
    std::string t;
    for (const Pieces& line : showcaseBotLines(false)) {
        if (!t.empty()) t += '\n';
        for (const Piece& p : line) t += p.text;
    }
    return t;
}

// The line of rendered notes, as Options > Show rendered notes says: JS
// Engine's Rendered/Max, or H-Slice's Rendered/Skipped (now / hit unseen this
// frame / the most of each).
std::string PlayState::renderedLineText() const {
    return (app().settings.renderedNotes <= 2 ? "Rendered Notes: " + fmtThousands(rendered_) + "/" + fmtThousands(maxRendered_)
                                              : "Rendered/Skipped: " + fmtThousands(rendered_) + "/" + fmtThousands(skippedNow_) + "/" +
                                                    fmtThousands(maxRendered_) + "/" + fmtThousands(maxSkipped_)) +
           renderedTail(" | ");
}

// What follows the rendered notes (issue #104): the note multipliers ("NM:
// the left side's / the right side's" when they differ) unless the showcase
// has its own count of them, and "[WR Mode]" at the right in WR mode, as
// Threadripper's and H-Slice+JS's lines end.
std::string PlayState::renderedTail(const char* sep) const {
    std::string t;
    if ((showcase_ == kShowcaseOff || showcaseNotesAlone()) && (showcaseNm(0) || showcaseNm(1))) {
        const int L = playerLeft_ ? 1 : 0, R = 1 - L;
        const std::string m[2] = {fmtThousands(session_.noteMultiplier(0)), fmtThousands(session_.noteMultiplier(1))};
        t += sep + std::string("NM: ") + totalMultiplierText(m[L], m[R], " / ");
    }
    if (!req_.preview && app().settings.wrMode) t += wrCountsTag_ ? " [WR Mode (counts)]" : " [WR Mode]";
    return t;
}

// Pieces of a line one after the other, each in its colour: centred on x
// (align 0), from x (-1) or up to x (1); vcr.ttf with Psych's outline in its
// look (`size` as a FlxText's), else the game's `own` letters at ownSize.
float PlayState::piecesWidth(const Pieces& line, float size, gfx::FontId own, float ownSize) const {
    const PsychUi& ui = psychUi();
    const bool vcr = ui.active() && ui.font();
    float w = 0;
    for (const Piece& p : line) w += vcr ? ui.textWidth(p.text, size) : gfx::measure(own, p.text, ownSize).x;
    return w;
}

void PlayState::drawPieces(const Pieces& line, float x, float y, float size, int align, float border, gfx::FontId own, float ownSize,
                           float alpha) const {
    const PsychUi& ui = psychUi();
    const bool vcr = ui.active() && ui.font();
    const float total = piecesWidth(line, size, own, ownSize);
    float at = align == 0 ? x - total * 0.5f : align < 0 ? x : x - total;
    for (const Piece& p : line) {
        const float w = vcr ? ui.textWidth(p.text, size) : gfx::measure(own, p.text, ownSize).x;
        // ui.text's left edge is 2 pixels after x: the pieces meet.
        if (!(vcr && ui.text(p.text, at - 2, y, size, fade(p.colour, alpha), -1, border, showcaseEdge(p.colour))))
            gfx::text(own, p.text, at, y + 2, ownSize, fade(p.colour, alpha), Align::Left, 2.0f, showcaseEdge(p.colour, kOwnEdge));
        at += w;
    }
}

// Showcase Mode's own counts (issues #69, #85, #88 and #89), over the HUD.
// JS (V2): under each side's receptors (over them in downscroll), centred on
// them, its hits and its notes per second against its most, in vcr.ttf 24
// in the colour of its character's part of the health bar; both sides
// together in white in the middle of the screen, on the receptors' line,
// always there - wider counts get smaller letters to fit between the
// receptors - or under (over) yours when receptors are in the middle
// (middlescroll). With note multipliers, a block's "NM:" line goes under
// it (over it in downscroll) - the middle's while either side has one, a
// side's while its own is not 1. JS (V2 White Text): all of it in white.
// HaxePixel's Version (drawShowcaseBoxes, over the whole picture, not
// here): a row of dark boxes along the top of the screen, in downscroll
// too - the left character's notes per second against its most,
// its hits, all hits, the right character's hits and its notes per second
// against its most - in pixel letters, grouped with dots; the note
// multipliers in boxes under the hits, as wide as them. Centred, or after
// the FPS counter while it is on the window there (a recorded video has
// none); always along the top, all smaller when the counts are too wide.
// The green screen: JS Engine's hit counts on the left in vcr.ttf 42, from
// the middle of the screen down, with every preset.
void PlayState::drawShowcase() {
    if (showcase_ == kShowcaseOff) return;
    const Settings& s = app().settings;
    const PsychUi& ui = psychUi();
    const bool vcr = ui.active() && ui.font();
    if (showcase_ == kShowcaseJsV2 || showcase_ == kShowcaseJsV2White) drawShowcaseSides();
    // Every preset's (issue #104: AMZ's too; #109: Notes Only and Notes and
    // Time Only show them only here).
    if (greenScreen_) {
        const Count& mine = session_.judged();
        // Options > Note totals (issue #70): "/ the chart's total" after each count, or not.
        const bool totals = s.noteTotals;
        std::string t = "Notes Hit: " + fmtThousands(mine);
        if (totals) t += " / " + fmtThousands(session_.totalPlayerNotes);
        if (s.npsText) t += "\nNPS: " + fmtThousands(nps_) + "/" + fmtThousands(maxNps_);
        t += "\nOpponent Notes Hit: " + fmtThousands(session_.opponentHits);
        if (totals) t += " / " + fmtThousands(session_.totalOpponentNotes);
        if (s.npsText) t += "\nOpponent NPS: " + fmtThousands(npsOpp_) + "/" + fmtThousands(maxNpsOpp_);
        t += "\nTotal Note Hits: " + fmtThousands(mine + session_.opponentHits) + "\nVideo Speedup: " +
             TextFormat("%.15g", 1.0 / std::max(0.01, rate_)) + "x";
        const float lh = vcr ? ui.lineHeight(42) : 40.0f;
        const float y0 = (gfx::H - (lh + 4)) * 0.5f;  // centred as its first line was when it was made
        forEachLine(t, [&](const std::string& l, int i) { showcaseText(l, 0, y0 + lh * float(i), 42, WHITE, -1, 2.0f); });
    }
}

// A side's note multiplier count (issue #89): while its notes count more
// than once each - a multiplier of 1 is none, so it shows nothing - and not
// in WR mode or with the multipliers removed (every hit counts one note).
bool PlayState::showcaseNm(int side) const {
    return !noMultipliers() && session_.noteMultiplier(side) != 1;
}

// A line of the showcase's own text: vcr.ttf with a black outline in Psych's
// look, the game's own letters otherwise. align: -1 left, 0 centred.
void PlayState::showcaseText(const std::string& t, float x, float y, float size, Color c, int align, float border) const {
    const PsychUi& ui = psychUi();
    if (!(ui.active() && ui.font() && ui.text(t, x, y, size, c, align, border, showcaseEdge(c))))
        gfx::text(FontId::Ui, t, align < 0 ? x + 2 : x, y + 2, size * 0.8f, c, align < 0 ? Align::Left : Align::Center, 2.0f,
                  showcaseEdge(c, kOwnEdge));
}

// Issue #236: a side's colour can be as dark as the stage behind it (the
// opponent's in Piirangud (Remake)), and a black outline then hides it; JS
// Engine's showcase videos outline such counts in white.
Color PlayState::showcaseEdge(Color c, Color dark) const {
    if (app().settings.showcaseOutline != 0 || !darkTextColour(c.r, c.g, c.b)) return dark;
    return Color{255, 255, 255, 255};
}

// JS (V2)'s counts (issue #85): one block a side, where its receptors are
// now (scripts move them), and both sides' in the middle.
void PlayState::drawShowcaseSides() {
    const Settings& s = app().settings;
    const PsychUi& ui = psychUi();
    const bool vcr = ui.active() && ui.font();
    constexpr float kSize = 24, kGap = 8;
    auto lineH = [&](float size) { return vcr ? ui.lineHeight(size) : 26.0f * size / kSize; };
    auto width = [&](const std::string& t, float size) { return vcr ? ui.textWidth(t, size) : gfx::measure(FontId::Ui, t, size * 0.8f).x; };
    const float lh = lineH(kSize);
    // Each side's first group of receptors, left to right (middlescroll
    // splits the opponent's in two): its middle and its top and bottom.
    struct Group {
        bool shown = false;
        float x = 0, left = 0, right = 0, top = 0, bottom = 0, mid = 0;
    };
    Group g[2];
    const float ns = noteSize();
    struct Lane {
        float x, y, half;
    };
    static std::vector<Lane> lanes, all;  // kept from frame to frame: no allocation once they have grown
    all.clear();
    // Options (#104): following the receptors where scripts move, scale or
    // hide them, or where they start (their place before any script).
    const bool follow = s.showcaseFollow;
    for (int side = 0; side < 2; ++side) {
        if (side == 0 && !oppStrumsShown()) continue;  // Options: opponent notes off (or Play Both Sides) - no receptors to go under
        lanes.clear();
        for (int lane = 0; lane < chart_.keysOf(side); ++lane) {
            const scene::Strum& st = strum(side, lane);
            if (follow ? !st.visible || st.alpha <= 0.002f : side == 0 && bothSides_) continue;
            const Vector2 c = follow ? strumCenter(side, lane) : Vector2{st.defX + 56.0f, st.defY + 56.0f};
            lanes.push_back({c.x, c.y, ns * std::fabs((follow ? st.scaleX : st.defScale) / 0.7f) * 0.5f});
        }
        if (lanes.empty()) continue;
        all.insert(all.end(), lanes.begin(), lanes.end());
        std::sort(lanes.begin(), lanes.end(), [](const Lane& a, const Lane& b) { return a.x < b.x; });
        Group& G = g[side];
        G.shown = true;
        G.left = lanes[0].x - lanes[0].half;
        G.right = lanes[0].x + lanes[0].half;
        G.top = lanes[0].y - lanes[0].half;
        G.bottom = lanes[0].y + lanes[0].half;
        float ySum = lanes[0].y;
        int n = 1;
        for (size_t i = 1; i < lanes.size(); ++i) {
            if (lanes[i].x - lanes[i - 1].x > 3.0f * std::max(lanes[i].half, lanes[i - 1].half)) break;  // the next group
            G.right = lanes[i].x + lanes[i].half;
            G.top = std::min(G.top, lanes[i].y - lanes[i].half);
            G.bottom = std::max(G.bottom, lanes[i].y + lanes[i].half);
            ySum += lanes[i].y;
            ++n;
        }
        G.x = (G.left + G.right) * 0.5f;
        G.mid = ySum / float(n);
    }
    // The side's own colour: the left part of the health bar is the left
    // character's (the player's when playing as the opponent).
    // JS (V2 White Text) (issue #98): white on both sides.
    auto colourOf = [&](int side) { return showcase_ == kShowcaseJsV2White ? WHITE : sideColour(side); };
    // A block's lines: its hits and its notes per second against its most,
    // and "NM:" under them (over them in downscroll) with note multipliers.
    const bool nm[3] = {showcaseNm(0), showcaseNm(1), showcaseNm(0) || showcaseNm(1)};
    const long long mult[2] = {session_.noteMultiplier(0), session_.noteMultiplier(1)};
    std::string lines[3][3] = {
        {fmtThousands(session_.opponentHits), fmtThousands(npsOpp_) + "/" + fmtThousands(maxNpsOpp_), "NM: " + fmtThousands(mult[0])},
        {fmtThousands(session_.judged()), fmtThousands(nps_) + "/" + fmtThousands(maxNps_), "NM: " + fmtThousands(mult[1])},
        {fmtThousands(session_.opponentHits + session_.judged()), fmtThousands(npsOpp_ + nps_) + "/" + fmtThousands(maxNpsBoth_),
         "NM: " + totalMultiplierText(fmtThousands(mult[playerLeft_ ? 1 : 0]), fmtThousands(mult[playerLeft_ ? 0 : 1]), "/")}};
    int n[3], first[3];  // each block's lines, and its hits' line: NM goes first in downscroll
    for (int b = 0; b < 3; ++b) {
        if (!s.npsText) lines[b][1] = lines[b][2];
        n[b] = 1 + int(s.npsText) + int(nm[b]);
        first[b] = nm[b] && s.downscroll ? 1 : 0;
        if (first[b]) std::rotate(lines[b], lines[b] + n[b] - 1, lines[b] + n[b]);
    }
    // A block's first line's top: under the receptors, or over them in downscroll.
    auto blockTop = [&](const Group& G, int b) { return s.downscroll ? G.top - kGap - float(n[b]) * lh : G.bottom + kGap; };
    for (int side = 0; side < 2; ++side) {
        if (!g[side].shown) continue;
        const float y = blockTop(g[side], side);
        for (int i = 0; i < n[side]; ++i) showcaseText(lines[side][i], g[side].x, y + lh * float(i), kSize, colourOf(side), 0, 2.0f);
    }
    // Both sides: in the middle of the screen, the hits on the receptors'
    // line, whatever their size (issue #88) - smaller letters when they
    // would cover receptors there (down to half size), under (over) yours
    // only when receptors sit in the middle themselves (middlescroll).
    const int homeSide = g[1].shown ? 1 : 0;
    const Group& home = g[homeSide];
    const float cx = gfx::W * 0.5f;
    float size = kSize, mx = cx;
    float my = (home.shown ? home.mid : s.downscroll ? gfx::H - 112.0f : 112.0f) - lh * (0.5f + float(first[2]));
    float lo = 0, hi = gfx::W;  // the free span around the middle, on the block's lines
    bool middle = false;        // receptors in the middle of the screen
    for (const Lane& l : all) {
        if (l.y + l.half < my || l.y - l.half > my + float(n[2]) * lh) continue;  // above or under the block
        if (l.x + l.half <= cx) lo = std::max(lo, l.x + l.half);
        else if (l.x - l.half >= cx) hi = std::min(hi, l.x - l.half);
        else middle = true;
    }
    if (middle && home.shown) {
        mx = home.x;
        my = s.downscroll ? blockTop(home, homeSide) - kGap - float(n[2]) * lh : blockTop(home, homeSide) + float(n[homeSide]) * lh + kGap;
    } else {
        // Centred on the middle: room for twice the nearer side's span.
        const float room = 2.0f * std::min(cx - lo, hi - cx) - 2 * kGap;
        float widest = 0;
        for (int i = 0; i < n[2]; ++i) widest = std::max(widest, width(lines[2][i], kSize));
        // Options (#104): or kept at their size, however wide.
        if (s.showcaseShrink && widest > room && widest > 0) {
            size = kSize * clampv(room / widest, 0.5f, 1.0f);
            my += (lh - lineH(size)) * (0.5f + float(first[2]));  // the hits stay on the receptors' line
        }
    }
    const float lh2 = lineH(size);
    for (int i = 0; i < n[2]; ++i) showcaseText(lines[2][i], mx, my + lh2 * float(i), size, WHITE, 0, 2.0f);
}

// HaxePixel's Version's boxes (issues #85, #88, #90 and #104), along the top
// of the screen in downscroll too: the left character's notes per second /
// its most, its hits, all hits, the right character's hits, its notes per
// second / its most; the note multipliers (issue #89) under the hits, each
// as wide as the box over it - a side's only while it is not 1, all hits'
// while either side's is not. As in HaxePixel's videos, each box is as wide
// as its count (growing and shrinking smoothly, or at once: Options), the
// middle one held in the middle of the screen and the others beside it, so
// nothing moves but the edges that grow; the audio visualizer is in the
// bottom-right corner (visualizerArea). Counts too wide for the screen, or
// reaching the FPS counter, make the row smaller around its middle.
void PlayState::drawShowcaseBoxes() {
    auto dots = [](const Count& c) { return fmtCount(c, countFormat().grouped, '.'); };  // HaxePixel groups with dots
    const int L = playerLeft_ ? 1 : 0, R = 1 - L;  // the session's side on the left (the opponent's, unless mirrored)
    const Count hits[2] = {session_.opponentHits, session_.judged()};
    const Count* nps[2] = {&npsOpp_, &nps_};
    const Count* most[2] = {&maxNpsOpp_, &maxNps_};
    const std::string box[5] = {dots(*nps[L]) + " / " + dots(*most[L]), dots(hits[L]), dots(hits[0] + hits[1]), dots(hits[R]),
                                dots(*nps[R]) + " / " + dots(*most[R])};
    std::string nmText[5];  // under the left side's hits, all hits and the right side's
    if (showcaseNm(0) || showcaseNm(1)) {
        const std::string m[2] = {dots(Count(uint64_t(session_.noteMultiplier(0)))), dots(Count(uint64_t(session_.noteMultiplier(1))))};
        if (showcaseNm(L)) nmText[1] = "NM: " + m[L];
        nmText[2] = "NM: " + totalMultiplierText(m[L], m[R], " / ");
        if (showcaseNm(R)) nmText[3] = "NM: " + m[R];
    }
    constexpr float kPadX = 14, kH = 28, kGap = 10, kMargin = 10, kNmH = 22, kNmGap = 4;
    constexpr Color kBox{0, 0, 0, 135}, kInk{235, 235, 240, 255};
    const Settings& s = app().settings;
    // The letters (issue #139): HaxePixel's 8x8 pixel ones, or the font
    // chosen in Options - the game's two, Psych's VCR, or a .ttf or .otf -
    // a little bigger, as tall as the pixel letters look.
    const Font* ff = nullptr;
    gfx::FontId fid = FontId::Pixel;
    if (s.showcaseFont == "ui") fid = FontId::Ui;
    else if (s.showcaseFont == "title") fid = FontId::Title;
    else if (s.showcaseFont == "vcr") ff = psychUi().font();
    else if (!s.showcaseFont.empty())
        ff = gfx::fileFont(std::filesystem::path(std::u8string(s.showcaseFont.begin(), s.showcaseFont.end())).is_absolute()
                               ? s.showcaseFont
                               : app().base + s.showcaseFont);
    const float kText = ff || fid != FontId::Pixel ? 13.0f : 8.0f;
    auto measureText = [&](const std::string& t) {
        return ff ? MeasureTextEx(*ff, t.c_str(), kText, 0).x : gfx::measure(fid, t, kText).x;
    };
    auto drawText = [&](const std::string& t, float x, float y, float size) {
        if (ff) DrawTextEx(*ff, t.c_str(), {x, y}, size, 0, kInk);
        else gfx::text(fid, t, x, y, size, kInk, Align::Left);
    };
    const bool nm = !nmText[2].empty();
    // Smooth: a tenth of the way to its count's width every 8 ms or so (in
    // real time, whatever the frame rate); at once with Instant, or the first time.
    const double now = app().now;
    const float step = boxAt_ < 0 || s.showcaseBoxes == 1 ? 1.0f : 1.0f - float(std::exp(-std::max(0.0, now - boxAt_) * 14.0));
    boxAt_ = now;
    float tw[5], nw[5] = {};
    for (int i = 0; i < 5; ++i) {
        if (!s.npsText && (i == 0 || i == 4)) { boxW_[i] = 0; continue; }
        tw[i] = measureText(box[i]);
        if (!nmText[i].empty()) nw[i] = measureText(nmText[i]);
        const float need = std::max(tw[i], nw[i]) + 2 * kPadX;
        boxW_[i] = boxW_[i] <= 0 ? need : boxW_[i] + (need - boxW_[i]) * step;
        if (std::fabs(boxW_[i] - need) < 0.25f) boxW_[i] = need;
    }
    const float rowH = nm ? kH + kNmGap + kNmH : kH;
    // The middle box in the middle; the room on its wider side, up to the
    // screen's edge or the FPS counter (on the window, in this picture's units).
    const float cx = gfx::W * 0.5f;
    const float leftSpan = boxW_[2] * 0.5f + kGap + boxW_[1] + kGap + boxW_[0];
    const float rightSpan = boxW_[2] * 0.5f + kGap + boxW_[3] + kGap + boxW_[4];
    float lo = kMargin;
    if (const Rectangle fr = app().fpsPanelRect(); fr.width > 0 && fr.height > 0) {
        const Vector2 o = gfx::canvasOrigin();
        const float kk = 1.0f / std::max(0.01f, gfx::canvasScale());
        if ((fr.y - o.y) * kk < kMargin + rowH) lo = std::max(lo, (fr.x + fr.width - o.x) * kk + kGap);
    }
    const float k = std::max(0.25f, std::min({1.0f, (cx - lo) / std::max(1.0f, leftSpan), (gfx::W - kMargin - cx) / std::max(1.0f, rightSpan)}));
    const float text = kText * k, h = kH * k, nmY = kMargin + (kH + kNmGap) * k, nmH = kNmH * k;
    float xs[5];
    xs[2] = cx - boxW_[2] * k * 0.5f;
    xs[1] = xs[2] - (kGap + boxW_[1]) * k;
    xs[0] = xs[1] - (kGap + boxW_[0]) * k;
    xs[3] = xs[2] + (boxW_[2] + kGap) * k;
    xs[4] = xs[3] + (boxW_[3] + kGap) * k;
    for (int i = 0; i < 5; ++i) {
        if (!s.npsText && (i == 0 || i == 4)) continue;
        const float x = xs[i], w = boxW_[i] * k;
        DrawRectangleRounded({x, kMargin, w, h}, 0.2f, 4, kBox);
        drawText(box[i], x + (w - tw[i] * k) * 0.5f, kMargin + (h - text) * 0.5f, text);
        if (!nmText[i].empty()) {
            DrawRectangleRounded({x, nmY, w, nmH}, 0.2f, 4, kBox);
            drawText(nmText[i], x + (w - nw[i] * k) * 0.5f, nmY + (nmH - text) * 0.5f, text);
        }
    }
}

// The box HUDs (Options > Box HUD, and the Showcase presets of the same
// names), drawn by the game as their scripts lay them out: HUD.lua's
// (LostAm's HaxePixel HUD in the health bar's colours) and ADR Engine's
// Andre's HUD. Five boxes 35 high and 8 apart, 10 from the top, each as wide
// as its count and 28 more, the middle one held in the middle of the screen:
// the left side's notes per second / its most, its combo, both together, the
// right side's combo, its notes per second / its most. The opponent's are
// dark in its health bar colour (GF's in her sections) with edges in it,
// yours dark blue with light blue edges, the middle one black with white
// ones; each has a line under its count and marks at its corners. Psych's
// VCR 16 letters (HUD.lua's with a black edge). Andre's HUD while you play:
// the middle box alone, where the score line goes, with your score, misses
// and accuracy. Too wide for the screen, or reaching the FPS counter, the
// row gets smaller around its middle (as HaxePixel's boxes).
void PlayState::drawBoxHud() {
    const bool five = boxRowOnTop();
    const bool npsOn = app().settings.npsText;
    const int L = playerLeft_ ? 1 : 0, R = 1 - L;  // the side on the left (the opponent's, unless mirrored)
    // Each side's combo: the opponent's hits (it never misses) and yours
    // since your last miss; in the middle both together (HUD.lua) or every
    // note hit so far (Andre's HUD).
    const Count combo[2] = {session_.opponentHits, session_.combo};
    const Count* nps[2] = {&npsOpp_, &nps_};
    const Count* most[2] = {&maxNpsOpp_, &maxNps_};
    std::string text[5];
    if (five) {
        if (npsOn) text[0] = fmtThousands(*nps[L]) + " / " + fmtThousands(*most[L]);
        text[1] = fmtThousands(combo[L]);
        text[2] = fmtThousands(boxHud_ == kBoxHudLua ? combo[0] + combo[1] : session_.opponentHits + session_.judged());
        text[3] = fmtThousands(combo[R]);
        if (npsOn) text[4] = fmtThousands(*nps[R]) + " / " + fmtThousands(*most[R]);
    } else {
        text[2] = i18n::trText("[Score: " + fmtThousands(session_.score) + "] [Misses: " + fmtThousands(session_.misses) +
                               "] [Accuracy: " + std::to_string(int(std::floor(session_.accuracy() * 100.0 + 0.5))) + "%]");
    }
    // The opponent's colours: its part of the health bar, or GF's in her
    // sections (as the scripts read gf.healthColorArray).
    Color oppEdge = sideColour(0);
    if (boxGfSection_ && psych_ && scene_ && scene_->gf) {
        const uint32_t c = scene_->gf->barColor;
        oppEdge = Color{(unsigned char)(c >> 16), (unsigned char)(c >> 8), (unsigned char)c, 255};
    }
    struct Look {
        Color fill, edge;
        float alpha;
    };
    const Look oppLook{{(unsigned char)(oppEdge.r * 0.35f), (unsigned char)(oppEdge.g * 0.35f), (unsigned char)(oppEdge.b * 0.35f), 255},
                       oppEdge, 0.75f};
    const Look mineLook{{0x1A, 0x4D, 0x66, 255}, {0x33, 0xCC, 0xFF, 255}, 0.75f};
    const Look midLook{BLACK, WHITE, 0.6f};
    const Look& left = L == 0 ? oppLook : mineLook;
    const Look& right = R == 0 ? oppLook : mineLook;
    const Look* look[5] = {&left, &left, &midLook, &right, &right};
    // Psych's VCR from your copy (the scripts' vcr.ttf), the game's letters without it.
    const PsychUi& ui = psychUi();
    const Font* vcr = ui.font();
    const float px = vcr ? ui.lineHeight(16) : 18.0f;
    auto width = [&](const std::string& t, float k) {
        return vcr ? MeasureTextEx(*vcr, t.c_str(), px * k, 0).x : gfx::measure(FontId::Ui, t, px * k).x;
    };
    constexpr float kH = 35, kGap = 8, kPad = 28, kTop = 10, kMargin = 10;
    float w[5] = {};
    for (int i = 0; i < 5; ++i)
        if (!text[i].empty()) w[i] = width(text[i], 1.0f) + kPad;
    float top = kTop;
    if (!five) top = std::clamp((scoreTopNow_ >= 0 ? scoreTopNow_ : gfx::H * 0.89f + 40.0f) - 6.0f, 4.0f, gfx::H - 4.0f - kH);
    // The middle box in the middle; the room on its wider side, up to the
    // screen's edge or the FPS counter (on the window, in this picture's units).
    const float cx = gfx::W * 0.5f;
    const float leftSpan = w[2] * 0.5f + (five ? kGap + w[1] + kGap + w[0] : 0.0f);
    const float rightSpan = w[2] * 0.5f + (five ? kGap + w[3] + kGap + w[4] : 0.0f);
    float lo = kMargin;
    if (const Rectangle fr = app().fpsPanelRect(); fr.width > 0 && fr.height > 0) {
        const Vector2 o = gfx::canvasOrigin();
        const float kk = 1.0f / std::max(0.01f, gfx::canvasScale());
        if ((fr.y - o.y) * kk < top + kH && (fr.y + fr.height - o.y) * kk > top) lo = std::max(lo, (fr.x + fr.width - o.x) * kk + kGap);
    }
    const float k = std::max(0.25f, std::min({1.0f, (cx - lo) / std::max(1.0f, leftSpan), (gfx::W - kMargin - cx) / std::max(1.0f, rightSpan)}));
    float xs[5];
    xs[2] = cx - w[2] * k * 0.5f;
    xs[1] = xs[2] - (kGap + w[1]) * k;
    xs[0] = xs[1] - (kGap + w[0]) * k;
    xs[3] = xs[2] + (w[2] + kGap) * k;
    xs[4] = xs[3] + (w[3] + kGap) * k;
    const float h = kH * k, t2 = 2.0f * k, b8 = 8.0f * k, size = px * k;
    for (int i = 0; i < 5; ++i) {
        if (text[i].empty()) continue;
        const float x = xs[i], bw = w[i] * k;
        const Look& lk = *look[i];
        DrawRectangleRec({x, top, bw, h}, fade(lk.fill, lk.alpha));
        // The line under the count: 12 in from the sides, 8 over the bottom.
        DrawRectangleRec({x + 12 * k, top + h - 8 * k, std::max(k, bw - 24 * k), t2}, lk.edge);
        // The corner marks, 8 long and 2 thick.
        for (const Rectangle r : {Rectangle{x, top, b8, t2}, Rectangle{x, top, t2, b8}, Rectangle{x + bw - b8, top, b8, t2},
                                  Rectangle{x + bw - t2, top, t2, b8}, Rectangle{x, top + h - t2, b8, t2}, Rectangle{x, top + h - b8, t2, b8},
                                  Rectangle{x + bw - b8, top + h - t2, b8, t2}, Rectangle{x + bw - t2, top + h - b8, t2, b8}})
            DrawRectangleRec(r, lk.edge);
        // The count in the middle, where FlxText puts it (5 down, and its 2-pixel gutter).
        const float tx = x + (bw - width(text[i], k)) * 0.5f, ty = top + 7.0f * k;
        const bool edge = boxHud_ == kBoxHudLua;  // setTextBorder(2, black)
        if (!vcr) {
            gfx::text(FontId::Ui, text[i], tx, ty, size, WHITE, Align::Left, edge ? 2.0f * k : 0.0f, BLACK);
            continue;
        }
        if (edge) {
            const float d = 2.0f * k;
            for (const Vector2 o : {Vector2{-d, -d}, Vector2{0, -d}, Vector2{d, -d}, Vector2{d, 0}, Vector2{d, d}, Vector2{0, d}, Vector2{-d, d},
                                    Vector2{-d, 0}})
                DrawTextEx(*vcr, text[i].c_str(), {tx + o.x, ty + o.y}, size, 0, BLACK);
        }
        DrawTextEx(*vcr, text[i].c_str(), {tx, ty}, size, 0, WHITE);
    }
}

namespace {
// Draws what `draw` draws leaning right as italics do: x moves by k for each
// pixel over the line `pivotY` (the line's middle stays where it is).
template <class F>
void sheared(float pivotY, float k, F&& draw) {
    rlDrawRenderBatchActive();
    rlPushMatrix();
    rlTranslatef(0, pivotY, 0);
    const float m[16] = {1, 0, 0, 0, -k, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};  // x' = x - k y
    rlMultMatrixf(m);
    rlTranslatef(0, -pivotY, 0);
    draw();
    rlDrawRenderBatchActive();
    rlPopMatrix();
}
}  // namespace

// MegaOllz's Version (issue #109), over the whole picture as the watermark
// (a video's HUD), where MegaOllz's videos have them (issue #145): in the
// middle under the time bar all notes hit, both sides' notes per second
// against their most together, "TOTAL NM:" with note multipliers and the
// rendered notes (Options: or in their usual place); under each side's
// receptors its notes hit and notes per second "| its most" - the left
// character's from the left, the right one's to the right - in italics,
// each side in its health bar colour and the middle in yours (White Text:
// all white). Downscroll turns it upside down: over the time bar and the
// receptors at the bottom.
void PlayState::drawShowcaseMega() const {
    const Settings& s = app().settings;
    const bool white = showcase_ == kShowcaseMegaOllzWhite;
    const int L = playerLeft_ ? 1 : 0, R = 1 - L;  // the session's side on the left (the opponent's, unless mirrored)
    const Count hits[2] = {session_.opponentHits, session_.judged()};
    const Count* nps[2] = {&npsOpp_, &nps_};
    const Count* most[2] = {&maxNpsOpp_, &maxNps_};
    const std::string m[2] = {fmtThousands(session_.noteMultiplier(0)), fmtThousands(session_.noteMultiplier(1))};
    std::string mid[4];
    int nMid = 0;
    mid[nMid++] = "TOTAL NOTES: " + fmtThousands(hits[0] + hits[1]);
    if (s.npsText) mid[nMid++] = "TOTAL NPS: " + fmtThousands(npsOpp_ + nps_) + " / " + fmtThousands(maxNpsBoth_);
    if (showcaseNm(0) || showcaseNm(1)) mid[nMid++] = "TOTAL NM: " + totalMultiplierText(m[L], m[R], " / ");
    if (s.showcaseRendered && s.renderedNotes > 0) mid[nMid++] = renderedLineText();
    const PsychUi& ui = psychUi();
    const bool vcr = ui.active() && ui.font();
    // As the 1280x720 picture of issue #145: the middle's first line at 112
    // (under the time bar), each side's at 204 (under the receptors), 64 from
    // the screen's sides.
    constexpr float kMid = 28, kSide = 22, kMidTop = 112, kSideTop = 204, kMargin = 64, kLean = 0.2f;
    auto lineH = [&](float size) { return vcr ? ui.lineHeight(size) : 26.0f * size / 24.0f; };
    // A block of lines from top (upscroll), or as far from the bottom (downscroll).
    auto blockTop = [&](float top, int lines, float lh) { return s.downscroll ? float(gfx::H) - top - lh * float(lines) : top; };
    auto line = [&](const std::string& t, float x, float y, float size, Color c, int align) {
        const float lh = lineH(size);
        sheared(y + lh * 0.5f, kLean, [&] {
            if (!(vcr && ui.text(t, x, y, size, c, align, 1.5f, showcaseEdge(c))))
                gfx::text(FontId::Ui, t, x, y + 2, size, c, align < 0 ? Align::Left : align > 0 ? Align::Right : Align::Center, 2.0f,
                          showcaseEdge(c, kOwnEdge));
        });
    };
    const Color midColour = white ? WHITE : sideColour(1);
    const float lhMid = lineH(kMid), midTop = blockTop(kMidTop, nMid, lhMid);
    for (int i = 0; i < nMid; ++i) line(mid[i], gfx::W * 0.5f, midTop + lhMid * float(i), kMid, midColour, 0);
    const float lhSide = lineH(kSide);
    for (int k = 0; k < 2; ++k) {
        const int sd = k == 0 ? L : R;
        const Color c = white ? WHITE : sideColour(sd);
        const float x = k == 0 ? kMargin : gfx::W - kMargin;
        const int align = k == 0 ? -1 : 1;
        const bool nm = showcaseNm(sd);
        const float top = blockTop(kSideTop, 1 + int(nm) + int(s.npsText), lhSide);
        line("NOTES: " + fmtThousands(hits[sd]), x, top, kSide, c, align);
        if (s.npsText) line("NPS: " + fmtThousands(*nps[sd]) + " | " + fmtThousands(*most[sd]), x, top + lhSide, kSide, c, align);
        if (nm) line("NM: " + m[sd], x, top + (s.npsText ? 2.0f : 1.0f) * lhSide, kSide, c, align);
    }
}

// The note multiplier of all hits together (issue #90): the one both sides
// count each hit with, or the left side's and the right side's when they
// differ - never the two added up.
std::string PlayState::totalMultiplierText(const std::string& left, const std::string& right, const char* sep) {
    return left == right ? left : left + sep + right;
}

namespace {
const char* const kIconObjects[2] = {"iconP2", "iconP1"};

}

// JS Engine's bopIcons: what each beat does to the icons, as its Icon Bounce
// option says (Psych's own is New Psych). 0 is iconP2 (the left icon), 1
// iconP1. What JS Engine's frame update undoes right away is left out (Plank
// Engine's offsets, Strident Crisis's scale tweens, VS Steve's squash).
// Options > Taunt on 'Go' (issue #104, JS Engine's): at "Go!" the opponent,
// the player and the girlfriend cheer - their "hey", else "cheer", else
// their up pose - for 0.6 s, as a Hey! event does.
void PlayState::tauntOnGo() {
    if (!app().settings.tauntOnGo || bgHidden_) return;
    auto taunt = [](scene::Character* ch) {
        if (!ch) return;
        const char* anims[3] = {"hey", "cheer", "singUP"};
        for (const char* an : anims) {
            if (!ch->hasAnim(an)) continue;
            ch->playAnim(an, true);
            ch->specialAnim = true;
            ch->heyTimer = 0.6;
            return;
        }
    };
    if (psych_ && scene_) {
        taunt(scene_->dad.get());
        taunt(scene_->bf.get());
        taunt(scene_->gf.get());
        return;
    }
    const double now = app().now;
    for (int side = 0; side < 2; ++side) {
        if (scene::Character* fc = fileCharOf(side)) taunt(fc);
        else charOf(side).sing(gfx::kUp, now, 0.6);
    }
}

void PlayState::bopIcons(int64_t beat) {
    const int type = app().settings.iconBounce;
    if (type == kBounceNone) return;
    for (int i = 0; i < 2; ++i)
        if (const scene::Sprite* o = hudObject(kIconObjects[i])) {
            iconPose_[i].sx = o->scaleX;
            iconPose_[i].sy = o->scaleY;
            iconPose_[i].angle = o->angle;
        }
    IconPose& p1 = iconPose_[1];
    IconPose& p2 = iconPose_[0];
    const double crochet = 60000.0 / std::max(1.0, chart_.bpmAt(std::max(0.0, songMs_)));  // ms
    const double rate = std::max(0.01, rate_);
    const int gfSpeed = psych_ && scene_ ? std::max(1, int(std::lround(scene_->gfSpeed))) : 1;
    auto tween = [](IconTween& tw, float from, float to, double dur, const char* ease) {
        tw = IconTween{from, to, 0, std::max(1e-6, dur), ease, true};
    };
    auto toOne = [&](IconPose& p, double dur, const char* ease) {  // scale.x and scale.y back to 1
        tween(p.tsx, p.sx, 1, dur, ease);
        tween(p.tsy, p.sy, 1, dur, ease);
    };
    // Flixel's setGraphicSize on a 150-pixel icon: whole pixels.
    auto resize = [](IconPose& p, double dw, double dh) {
        p.sx = std::max(0.01f, float(std::floor(150.0 * p.sx + dw) / 150.0));
        p.sy = std::max(0.01f, float(std::floor(150.0 * p.sy + dh) / 150.0));
    };
    switch (type) {
        case kBounceSwing:
        case kBounceVsSteve: {
            const bool even = beat % (gfSpeed * 2) == 0;
            p1.sx = p2.sx = 1.1f;
            p1.sy = even ? 0.8f : 1.3f;
            p2.sy = even ? 1.3f : 0.8f;
            const double turn = crochet / 1300.0 / rate * gfSpeed;
            if (type == kBounceSwing) {
                tween(p1.tangle, even ? -15.0f : 15.0f, 0, turn, "quadOut");
                tween(p2.tangle, even ? 15.0f : -15.0f, 0, turn, "quadOut");
            } else if (!even) {
                tween(p1.tangle, -15, 0, turn, "quadOut");
                tween(p2.tangle, 15, 0, turn, "quadOut");
            }
            for (IconPose* p : {&p1, &p2}) toOne(*p, crochet / 1250.0 / rate * gfSpeed, "quadOut");
            break;
        }
        case kBounceDaveBambi: {
            const double funny = std::max(std::min(session_.health, session_.maxHealth * 0.95), 0.1);
            const double other = 2 - funny + 0.1;
            if (!playerLeft_) {
                resize(p1, 50 * (funny + 0.1), -25 * funny);
                resize(p2, 50 * other, -25 * other);
            } else {
                resize(p2, 50 * funny, -25 * funny);
                resize(p1, 50 * other, -25 * other);
            }
            for (IconPose* p : {&p1, &p2}) p->tsx.on = p->tsy.on = false;
            iconResetTime_ = 0.8;
            break;
        }
        case kBounceOldPsych:
            for (IconPose* p : {&p1, &p2}) {
                p->sx = p->sy = float(std::floor(150.0 * p->sx + 30) / 150.0);
                p->tsx.on = p->tsy.on = false;
            }
            break;
        case kBounceStrident:
            for (IconPose* p : {&p1, &p2}) {
                p->sx = 1.1f;
                p->sy = 0.8f;
                p->tsx.on = p->tsy.on = false;
            }
            tween(p1.tangle, -15, 0, crochet / 1300.0 * gfSpeed, "quadOut");
            tween(p2.tangle, 15, 0, crochet / 1300.0 * gfSpeed, "quadOut");
            iconResetTime_ = 0.5;
            break;
        case kBouncePlank:
            for (IconPose* p : {&p1, &p2}) {
                p->sx = 1.3f;
                p->sy = 0.75f;
                p->tangle.on = false;  // FlxTween.cancelTweensOf
                toOne(*p, crochet / 1000.0 / rate, "backOut");
            }
            if (beat % 4 == 0) {
                tween(p1.tangle, -15, 0, crochet / 1000.0 / rate, "expoOut");
                tween(p2.tangle, 15, 0, crochet / 1000.0 / rate, "expoOut");
            }
            break;
        case kBounceHSlice:
        case kBounceHorizontal:
        case kBounceVertical:
        case kBounceDrill:
        case kBounceHrk:
            // H-Slice's beatHit (issue #104): how much wider and taller each
            // icon gets (index 0 the left one, iconP2) and how far it turns;
            // its frame update brings them back.
            for (int i = 0; i < 2; ++i) {
                IconPose& p = iconPose_[i];
                float mx = 0.2f, my = 0.2f, ang = 0;
                if (type == kBounceHorizontal) my = -0.4f;
                else if (type == kBounceVertical) mx = -0.4f;
                else if (type == kBounceDrill) {
                    mx = 0.6f;
                    my = 0;
                    ang = i == 0 ? 25.0f : -25.0f;
                } else if (type == kBounceHrk) {
                    const bool big = (beat % 2 == 0) == (i == 0);  // even beats the left icon's, odd ones the right's
                    mx = big ? 0.8f : 0.2f;
                    my = big ? 0.2f : 0.15f;
                    ang = big ? 30.0f : -20.0f;
                }
                p.sx = 1 + mx;
                p.sy = 1 + my;
                p.angle = ang;
                p.tsx.on = p.tsy.on = p.tangle.on = false;
            }
            break;
        case kBounceGoldenApple: {
            // Golden Apple's (Dave and Bambi 2.5's "health icon bounce but
            // epic"): yours wider and flatter the more health you have, the
            // opponent's the less - its height from the other icon's, as there.
            const double funny = std::clamp(double(healthShown_) / std::max(1e-9, session_.maxHealth), 0.0, 1.0) + 0.01;
            IconPose& mine = playerLeft_ ? p2 : p1;
            IconPose& other = playerLeft_ ? p1 : p2;
            const float otherH = other.sy;
            resize(mine, 50 * funny, 0);
            mine.sy = std::max(0.01f, float(std::floor(150.0 * otherH - 25 * funny) / 150.0));
            resize(other, 50 * (2 - funny), -25 * (2 - funny));
            for (IconPose* p : {&p1, &p2}) p->tsx.on = p->tsy.on = false;
            break;
        }
        default:  // New Psych
            for (IconPose* p : {&p1, &p2}) {
                p->sx = p->sy = 1.2f;
                p->tsx.on = p->tsy.on = false;
            }
            break;
    }
    // Icon strength (issue #104, H-Slice's Icon Strength on HP): each icon's
    // bounce raised to the power of its side's health (0 to 2, Psych's): the
    // player's icon the health, the opponent's 2 less it. Over health makes it
    // stronger by as much as the health goes past the bar's ends, as
    // H-Slice+JS's (issues #159 and #168): yours past the top, the opponent's
    // past an empty bar, with no limit but a size floats still hold - so an
    // icon the frame's health takes off the screen grows by it back over the
    // screen (it was held to 10 times its size, and stayed off).
    if (app().settings.iconStrength) {
        const float frac = healthShown_ / float(std::max(1e-9, session_.maxHealth));
        const int playerIcon = playerLeft_ ? 0 : 1;
        static constexpr double kMostScale = 1e7;  // 1.5 billion pixels: past any screen, and finite
        auto strong = [](float v, float r) {
            return float(std::min(kMostScale, std::pow(double(std::max(0.01f, v)), double(r))));
        };
        for (int i = 0; i < 2; ++i) {
            IconPose& p = iconPose_[i];
            const float r = std::clamp(i == playerIcon ? 2 * frac : 2 - 2 * frac, 0.0f, 2 * kOverShown);
            p.sx = strong(p.sx, r);
            p.sy = strong(p.sy, r);
            if (p.tsx.on) p.tsx.from = strong(p.tsx.from, r);
            if (p.tsy.on) p.tsy.from = strong(p.tsy.from, r);
            if (p.tangle.on) p.tangle.from *= r;
            else p.angle *= r;
        }
    }
    for (int i = 0; i < 2; ++i) {
        IconPose& p = iconPose_[i];
        if (p.tangle.on) p.angle = p.tangle.from;
        if (scene::Sprite* o = hudObject(kIconObjects[i])) {
            o->scaleX = p.sx;
            o->scaleY = p.sy;
            o->angle = p.angle;
        }
    }
}

// JS Engine's updateIconsScale: the tweens a beat started, then how each
// bounce type eases the icons back every frame.
void PlayState::updateIconBounce(double dt) {
    const int type = app().settings.iconBounce;
    const double rate = std::max(0.01, rate_);
    double back = -1;  // the part of the way from 1 kept this frame (-1: none)
    double backAngle = -1;  // H-Slice's: the angle's own (-1: tweens alone)
    const bool hslice = type >= kBounceHSlice && type <= kBounceHrk;
    if (hslice) {
        // H-Slice's updateIconsScale: exp(-bpm / 24 t) of the way kept, the angle exp(-bpm / 12 t).
        const double bpm = std::max(1.0, chart_.bpmAt(std::max(0.0, songMs_)));
        back = std::exp(-bpm / 24.0 * dt * rate);
        backAngle = std::exp(-bpm / 12.0 * dt * rate);
    } else if (type == kBounceGoldenApple) {
        back = std::pow(0.8, dt * 60.0 * rate);  // lerp(150, size, 0.8) a frame of 60 fps
    } else if (type == kBounceOldPsych) back = std::clamp(1.0 - dt * 30.0 * rate, 0.0, 1.0);
    else if (type == kBounceNewPsych || type == kBounceVsSteve) back = std::exp(-dt * 9.0 * rate);
    else if (type == kBounceStrident || type == kBounceDaveBambi) {
        const double len = type == kBounceStrident ? 0.5 : 0.8;
        iconResetTime_ = std::max(0.0, iconResetTime_ - (type == kBounceStrident ? dt : dt / rate));
        const double u = iconResetTime_ / len;
        back = u * u * u * u;  // quartIn
    }
    for (int i = 0; i < 2; ++i) {
        IconPose& p = iconPose_[i];
        scene::Sprite* o = hudObject(kIconObjects[i]);
        if (o) {
            p.sx = o->scaleX;
            p.sy = o->scaleY;
            p.angle = o->angle;
        }
        auto step = [&](IconTween& tw, float& v) {
            if (!tw.on) return;
            tw.t += dt;
            const double u = std::min(1.0, tw.t / tw.dur);
            v = tw.from + (tw.to - tw.from) * float(psych::ease(tw.ease, u));
            if (u >= 1) tw.on = false;
        };
        step(p.tsx, p.sx);
        step(p.tsy, p.sy);
        step(p.tangle, p.angle);
        if (backAngle >= 0) p.angle *= float(backAngle);
        if (back >= 0) {
            if (type == kBounceNewPsych || type == kBounceVsSteve) {
                p.sx = p.sy = 1.0f + (p.sx - 1.0f) * float(back);  // JS Engine sets both from scale.x
            } else {
                p.sx = 1.0f + (p.sx - 1.0f) * float(back);
                p.sy = 1.0f + (p.sy - 1.0f) * float(back);
            }
        }
        if (o) {
            o->scaleX = p.sx;
            o->scaleY = p.sy;
            o->angle = p.angle;
        }
    }
}

// What Psych's PlayState.update does to the HUD objects before onUpdatePost.
void PlayState::updateHudObjects(double dt) {
    const Settings& s = app().settings;
    const double now = app().now;
    // updateIconsScale: back to 1 (exp(-9 t)); updateIconsPosition: beside the
    // bar's split (health 50% = the middle).
    scene::Sprite* p1 = hudObject("iconP1");
    scene::Sprite* p2 = hudObject("iconP2");
    updateIconBounce(dt);
    if (const scene::Sprite* bar = hudObject("healthBar")) {
        const float inset = psychUi().healthBarSize().x > 0 ? psychUi().barInset() : 3.0f;
        const float hp = iconHealth(), leftFrac = playerLeft_ ? hp : 1.0f - hp;
        const float center = bar->x + inset + (bar->width - 2 * inset) * leftFrac;
        if (p1) p1->x = iconHomeX_[1] = center + (150 * p1->scaleX - 150) * 0.5f - 26;
        if (p2) p2->x = iconHomeX_[0] = center - 150 * p2->scaleX * 0.5f - 52;
    }
    // doScoreBop: 1.075, back to 1 in 0.2 s.
    if (scene::Sprite* st = hudObject("scoreTxt"); st && s.scoreZoom) {
        const double t = now - scoreBopAt_;
        if (t >= 0 && t < 0.2) {
            st->scaleX = st->scaleY = float(1.075 - 0.075 * t / 0.2);
            scoreBopping_ = true;
        } else if (scoreBopping_) {
            st->scaleX = st->scaleY = 1;
            scoreBopping_ = false;
        }
    }
    // The time bar and text fade in for 0.5 s when the song starts (circOut);
    // the time text is written every frame.
    if (songStartAt_ >= 0 && !timeFadeDone_) {
        const float t = std::min(1.0f, float(now - songStartAt_) / 0.5f);
        const float in = std::sqrt(std::max(0.0f, 1.0f - (t - 1.0f) * (t - 1.0f)));
        for (const char* n : {"timeBar", "timeTxt"})
            if (scene::Sprite* o = hudObject(n)) o->alpha = in;
        timeFadeDone_ = t >= 1.0f;
    }
    if (scene::Sprite* tt = hudObject("timeTxt"); tt && s.timeBar != kTimeSongName && s.timeBar != kTimeOff) {
        const double cur = std::max(0.0, songMs_);
        tt->text.text = timeEngineText_ =
            timeBarText(s.timeBar, songNameShown_.empty() ? chart_.title : songNameShown_, cur / 1000.0, shownLengthMs() / 1000.0, s.timeDecimals);
    }
    // Time text bounce (#104): 1.1 on each beat, back to 1 in a fifth of a
    // second (half a beat when they come faster).
    if (scene::Sprite* tt = hudObject("timeTxt"); tt && (s.timeBounce || timeBopping_)) {
        const float k = timeBounceScale(now);
        tt->scaleX = tt->scaleY = k;
        timeBopping_ = k != 1.0f;
    }
    // BOTPLAY: fading out and back in over a second, then a second fully
    // shown. Showcase JS (V1) (issue #85): its counts in BOTPLAY's place,
    // written every frame as JS Engine did, and never fading.
    if (scene::Sprite* bt = hudObject("botplayTxt"); bt && bt->visible && !showcaseJsV1()) {
        botplaySine_ += 180.0 * dt;
        bt->alpha = std::clamp(1.0f - float(std::sin(kPi * botplaySine_ / 180.0)), 0.0f, 1.0f);
    }
    if (showcaseJsV1())
        if (scene::Sprite* bt = hudObject("botplayTxt")) bt->text.text = botEngineText_ = showcaseBotText();
}

std::string PlayState::ratingName(bool psychLine) const {
    if (!ratingNameOverride_.empty()) return ratingNameOverride_;
    const bool none = (session_.judged() + session_.misses).isZero();
    switch (ratingKind_) {
        case 1: return psychRatingName(session_.accuracy(), none ? 0 : 1);
        case 2: return session_.rank();
        case 3: return none ? std::string(psychLine ? "?" : "-") : ratingList_.at(session_.accuracy());
        default: return psychLine ? psychRatingName(session_.accuracy(), none ? 0 : 1) : session_.rank();
    }
}

std::string PlayState::psychScoreLine() const {
    // Psych 0.7.3's updateScore: "Score: 1200 | Misses: 0 | Rating: Sick! (98.5%) - SFC".
    const Count judged = session_.judged() + session_.misses;
    std::string line = "Score: " + fmtScore(session_.score) + " | Misses: " + fmtCount(session_.misses) + " | Rating: " +
                       ratingName(true);
    if (!judged.isZero()) {
        // CoolUtil.floorDecimal(percent, 2), written as Haxe writes a Float.
        std::string pct = TextFormat("%.2f", std::floor(session_.accuracy() * 10000.0) / 100.0);
        while (!pct.empty() && pct.back() == '0') pct.pop_back();
        if (!pct.empty() && pct.back() == '.') pct.pop_back();
        line += " (" + pct + "%) - " + (ratingFcOverride_.empty() ? psychFcLabel(session_) : ratingFcOverride_);
    }
    return line;
}

void PlayState::updateScoreText(bool miss) {
    scene::Sprite* st = hudObject("scoreTxt");
    if (!st) return;
    // On spam charts the scripts hear it once a frame at most (Options: Lua note callbacks).
    const bool calls = scripts_ && app().settings.luaNoteCallbacks;
    inScoreUpdate_ = true;
    if (calls && scripts_->callStops("preUpdateScore", {scene::Value(miss)})) {
        // The script keeps the text as it is: the values it changed so far
        // must not be written by a silent refresh either.
        inScoreUpdate_ = false;
        scoreStale_ = false;
        scoreVetoed_ = true;
        return;
    }
    st->text.text = scoreEngineText_ = psychScoreLine();
    scoreStale_ = scoreVetoed_ = false;
    if (calls) scripts_->call("onUpdateScore", {scene::Value(miss)});
    inScoreUpdate_ = false;
}

// Scripts set the score, misses or rating (setProperty, setRatingName...):
// the line shows the new values, without Psych's score callbacks, and only
// when no script wrote a text of its own.
void PlayState::refreshScoreLine() {
    scoreStale_ = false;
    scene::Sprite* st = hudObject("scoreTxt");
    if (!st) return;
    const std::string line = psychScoreLine();
    if (st->text.text == scoreEngineText_) st->text.text = line;
    scoreEngineText_ = line;
}

// Psych's RecalculateRating, from addScore, setScore, addMisses...: updateScore
// at the end of the frame's notes, with the score text's zoom (doScoreBop).
// Not from inside preUpdateScore / onUpdateScore, which would call them again.
void PlayState::recalculateRating() {
    if (!psych_ || inScoreUpdate_) return;
    scoreDirty_ = true;
    scoreStale_ = false;  // the pending updateScore decides, preUpdateScore included
    scoreBopAt_ = app().now;  // BOTPLAY's bounces too (#104)
}

// Draws what `draw` draws turned by `angle` degrees and scaled around `c`, as
// Flixel turns and scales a sprite around its middle.
template <class F>
void turned(Vector2 c, float angle, float sx, float sy, F&& draw) {
    const bool t = angle != 0 || sx != 1 || sy != 1;
    if (t) {
        rlDrawRenderBatchActive();
        rlPushMatrix();
        rlTranslatef(c.x, c.y, 0);
        if (angle != 0) rlRotatef(angle, 0, 0, 1);
        rlScalef(sx, sy, 1);
        rlTranslatef(-c.x, -c.y, 0);
    }
    draw();
    if (t) {
        rlDrawRenderBatchActive();
        rlPopMatrix();
    }
}

// The HUD. With the Psych Engine interface it is laid out as Psych 0.7.3's
// PlayState does it (psychHudLayout); in Psych songs each piece is drawn where
// its object is (scripts move, turn, scale and fade them). The game's own look
// otherwise, moved as far as scripts moved the objects.
void PlayState::drawHud(int part) {
    App& a = app();
    const Settings& s = a.settings;
    const double now = a.now;
    const PsychUi& ui = psychUi();
    const bool look = ui.active();             // the Psych Engine interface
    const bool hideOwn = s.hideHud && !psych_;  // in Psych songs the objects carry Hide HUD
    const bool psychText = look && ui.font();
    // health bar
    const Vector2 hbs = ui.healthBarSize();
    const bool psychBar = hbs.x > 0;
    const Rectangle home = psychBar ? Rectangle{(gfx::W - hbs.x) * 0.5f, gfx::H * (s.downscroll ? 0.11f : 0.89f), hbs.x, hbs.y}
                                    : Rectangle{335, s.downscroll ? 77.0f : 635.0f, 610, 28};
    Vector2 barMoved = hudMoved("healthBar");
    if (barMoved.x == 0 && barMoved.y == 0) barMoved = hudMoved("healthBarBG");  // Psych 0.6 scripts move the picture
    const Rectangle frame{home.x + barMoved.x, home.y + barMoved.y, home.width, home.height};
    const float inset = psychBar ? ui.barInset() : 5.0f;
    const float bx = frame.x + inset, by = frame.y + inset, bw = frame.width - 2 * inset, bh = frame.height - 2 * inset;
    const float hp = std::clamp(healthShown_ / float(session_.maxHealth), 0.0f, 1.0f);
    const float leftFrac = playerLeft_ ? hp : 1.0f - hp;
    const float split = bx + bw * leftFrac;  // Psych's barCenter
    const float iconHp = iconHealth();  // past the ends with Over Health (#140)
    const float iconSplit = bx + bw * (playerLeft_ ? iconHp : 1.0f - iconHp);
    // Health bar opacity: Psych songs start healthBar and the icons at that alpha.
    const float barOpacity = psych_ ? 1.0f : s.healthBarAlpha;
    const scene::Sprite* barObj = hudObject("healthBar");
    float barAlpha = 1, bgAlpha = 1;
    if (part != 2 && !hideOwn && hudShown("healthBar", &barAlpha)) {
        if (!hudShown("healthBarBG", &bgAlpha)) bgAlpha = 0;  // Psych 0.6 scripts fade the picture on its own
        barAlpha *= barOpacity;
        if (barAlpha > 0.002f)
            turned({frame.x + frame.width * 0.5f, frame.y + frame.height * 0.5f}, barObj ? barObj->angle : 0.0f, barObj ? barObj->scaleX : 1.0f,
                   barObj ? barObj->scaleY : 1.0f, [&] {
                       // Issue #104: a part where more characters sing, striped in their colours.
                       const bool striped = s.multiColorBar && (!singerColors_[0].empty() || !singerColors_[1].empty());
                       const auto part = [&](Rectangle r, int which, Color c) { barPart(r, bx, which, c, barAlpha); };
                       if (ui.healthBar(frame, leftColor_, rightColor_, leftFrac, barAlpha, barAlpha * bgAlpha,
                                        striped ? std::function<void(Rectangle, int, Color)>(part) : nullptr))
                           return;
                       DrawRectangleRounded(frame, 0.6f, 8, fade(Color{8, 4, 14, 230}, barAlpha * bgAlpha));
                       part({bx, by, split - bx, bh}, 0, leftColor_);
                       part({split, by, bx + bw - split, bh}, 1, rightColor_);
                       DrawRectangleRec({bx, by, bw, bh * 0.35f}, Color{255, 255, 255, (unsigned char)(40 * barAlpha)});
                   });
    }
    if (part == 1) return;  // the icons and the rest at the icon marker
    // Psych's healthBar.percent under 20 / over 80 (of the health's top).
    const bool playerLosing = session_.health < 0.2 * session_.maxHealth, oppLosing = session_.health > 0.8 * session_.maxHealth;
    // Psych: 150-pixel icons centred on the bar's top edge, beside the split,
    // bouncing on each beat as the Icon Bounce option says (bopIcons). In
    // Psych songs the icon objects carry that (updateHudObjects).
    const float isz = 86.0f * (1.0f + 0.12f * beatPulse_);
    // Icon strength in the game's own look too (issue #168; Options: Icon
    // strength > In the game's own look): the icons bounce as Icon bounce
    // says, as strong as the health, and grow away from the split as Psych's
    // - so with Over Health an icon pushed off the screen grows back over it,
    // as H-Slice+JS's. Off: that look's own small pulse.
    const bool strongOwn = !look && s.iconStrength && s.iconStrengthOwn;
    for (int i = 0; i < 2 && !hideOwn; ++i) {  // 0 = left (opponent side), 1 = right
        const char* name = i == 0 ? "iconP2" : "iconP1";
        float ia = 1;
        if (!hudShown(name, &ia)) continue;
        ia *= barOpacity;
        if (ia <= 0.002f) continue;
        const scene::Sprite* io = hudObject(name);
        Vector2 pos;
        float sx = 1, sy = 1;
        if (io && look) {  // where the object is: its middle is 75 pixels in, whatever its scale
            pos = {io->x + 75, io->y + 75};
            sx = io->scaleX;
            sy = io->scaleY;
        } else {
            if ((look || strongOwn) && !io) {
                sx = iconPose_[i].sx;
                sy = iconPose_[i].sy;
            }
            // The own look's half width, and how far the icon reaches over the split (its inner edge stays there).
            const float half = (hasPsychIcon_[i] && iconTex_[i].id ? 86.0f * 1.6f : 86.0f) * 0.5f, over = half - 36.0f;
            pos = look ? Vector2{i == 0 ? iconSplit - 75.0f * sx + 23.0f : iconSplit + 75.0f * sx - 26.0f, frame.y}
                  : strongOwn ? Vector2{i == 0 ? iconSplit + over - half * sx : iconSplit - over + half * sx, by + bh * 0.5f}
                              : Vector2{iconSplit + (i == 0 ? -36.0f : 36.0f), by + bh * 0.5f};
            if (io) {
                pos.x += io->x - iconHomeX_[i] - barMoved.x;
                pos.y += io->y - hudHome_[name].y - barMoved.y;
            }
        }
        const float angle = io ? io->angle : look || strongOwn ? iconPose_[i].angle : 0.0f;
        const bool flip = io ? io->flipX : i == 1;
        const bool losing = i == 0 ? (playerLeft_ ? playerLosing : oppLosing) : (playerLeft_ ? oppLosing : playerLosing);
        if (hasPsychIcon_[i] && iconTex_[i].id) {  // a Psych song's, or a character's from a file
            const int frames = std::max(1, iconFrames_[i]);
            const float fw = float(iconTex_[i].width) / float(frames), fh = float(iconTex_[i].height);
            const int fi = losing && frames > 1 ? 1 : 0;
            const float dw = look ? fw * sx : strongOwn ? 86.0f * 1.6f * sx : isz * 1.6f,
                        dh = look ? fh * sy : strongOwn ? 86.0f * 1.6f * sy * fh / fw : dw * fh / fw;
            Rectangle src{fw * float(fi), 0, flip ? -fw : fw, fh};
            DrawTexturePro(iconTex_[i], src, {pos.x, pos.y, dw, dh}, {dw * 0.5f, dh * 0.5f}, angle, fade(WHITE, ia));
        } else {
            const CharacterState& cs = i == 0 ? left_ : right_;
            turned(pos, angle, look || strongOwn ? sx : 1.0f, look || strongOwn ? sy : 1.0f,
                   [&] { drawIcon(cs.id, cs.tint, pos, look ? 115.0f : strongOwn ? 86.0f : isz, losing, now, flip); });
        }
    }
    // score line (Psych: 40 pixels under the bar's top; 36 in 0.6)
    float scoreAlpha = 1;
    const bool scoreShown = !hideOwn && hudShown("scoreTxt", &scoreAlpha);
    const scene::Sprite* so = hudObject("scoreTxt");
    const Vector2 scoreMoved = hudMoved("scoreTxt");
    const float scoreTop = home.y + (psychBar && !ui.barOnTop() ? 36.0f : 40.0f) + scoreMoved.y;
    scoreTopNow_ = scoreTop;  // Andre's HUD's box while you play goes there
    const float scoreX = gfx::W * 0.5f + scoreMoved.x;
    float scoreExtraY = 0;  // the score line's lines past its first
    float liftY = 0;        // how far the score and the counter go up so their last line stays on screen
    float blockTop = 0, blockBottom = 0;  // where the score line and the note counter are drawn (none: equal)
    auto inBlock = [&](float top, float bottom) {
        if (blockBottom <= blockTop) {
            blockTop = top;
            blockBottom = bottom;
        } else {
            blockTop = std::min(blockTop, top);
            blockBottom = std::max(blockBottom, bottom);
        }
    };
    // The note counter (Options, Note counter): notes hit so far out of the
    // chart's total, for your side, or both sides added up the way H-Slice
    // shows them ("opponent + yours = both"); it follows the score line.
    std::vector<std::string> counterLines;
    const float counterSize = psychText ? 16.0f : 18.0f, counterLh = psychText ? ui.lineHeight(16) : 21.0f;
    if (s.noteCounter > 0 && scoreShown) {
        std::string line;
        // Options > Note counter totals (issue #70): "/ the chart's total" after the count, or not.
        const bool totals = s.noteTotals;
        if (s.noteCounter == 2) {
            const Count opp = session_.opponentHits, mine = session_.judged();
            line = "Notes " + fmtThousands(opp) + " + " + fmtThousands(mine) + " = " + fmtThousands(opp + mine);
            if (totals) line += " / " + fmtThousands(session_.totalPlayerNotes + session_.totalOpponentNotes);
        } else {
            line = "Notes " + fmtThousands(session_.judged());
            if (totals) line += " / " + fmtThousands(session_.totalPlayerNotes);
        }
        if (s.npsText && s.noteCounter == 2)
            line += "   |   NPS " + fmtThousands(npsOpp_) + " / " + fmtThousands(nps_) + " (max " + fmtThousands(maxNpsOpp_) + " / " +
                    fmtThousands(maxNps_) + ")";
        else if (s.npsText)
            line += "   |   NPS " + fmtThousands(nps_) + " (max " + fmtThousands(maxNps_) + ")";
        if (s.renderedNotes == 1) line += "   |   Rendered " + fmtThousands(rendered_) + "/" + fmtThousands(maxRendered_) + renderedTail("   |   ");
        if (cfg_.practice && !replaying_) line += "   |   PRACTICE MODE";
        counterLines = wrapHud(line, gfx::W - 40.0f, [&](const std::string& t) {
            return psychText ? ui.textWidth(t, counterSize) : gfx::measure(FontId::Ui, t, counterSize).x;
        });
    }
    if (scoreShown) {
        std::string line = "Score " + fmtThousands(session_.score) + "   |   Misses " + fmtThousands(session_.misses) +
                           "   |   " + TextFormat("%.2f%%", session_.accuracy() * 100.0) + " (" +
                           ratingName(false) + ")";
        const std::string cl = ratingFcOverride_.empty() ? session_.clearLabel() : ratingFcOverride_;
        if (!cl.empty()) line += "   |   " + cl;
        // Not while an updateScore is pending or a script stopped the last one.
        if (look && so && scoreStale_ && !scoreDirty_ && !scoreVetoed_) refreshScoreLine();
        if (look) line = so ? scoreEngineText_ : psychScoreLine();  // Psych Engine's own score line
        if (so && !so->text.text.empty() && so->text.text != scoreEngineText_) line = so->text.text;  // a script wrote it
        while (!line.empty() && (line.back() == '\n' || line.back() == '\r')) line.pop_back();
        // Long numbers (spam charts) go on to a second line, and more, at the
        // same size: never shrunk to where nobody can read them.
        constexpr float kMaxLineW = gfx::W - 40.0f;
        if (psychText) {
            // vcr.ttf 20 with a black outline, turned and scaled as the object
            // is (scale.x and scale.y apart) around the middle of its box, as
            // Flixel does; the box is two lines high (Psych ends the text with
            // a line break). "Score text zoom on hit" grows it to 1.075 on each
            // note you hit and eases it back in 0.2 s (the object's scale in
            // Psych songs).
            const float size = 20, lh = ui.lineHeight(size);
            const std::vector<std::string> lines = wrapHud(line, kMaxLineW, [&](const std::string& t) { return ui.textWidth(t, size); });
            float sx = so ? so->scaleX : 1.0f, sy = so ? so->scaleY : 1.0f;
            if (!so && s.scoreZoom && now - scoreBopAt_ < 0.2) sx = sy = 1.075f - 0.075f * float((now - scoreBopAt_) / 0.2);
            scoreExtraY = lh * float(lines.size() - 1);
            const float bottom = std::max(scoreTop + lh * float(lines.size()), scoreTop + 22 + scoreExtraY + counterLh * float(counterLines.size()));
            liftY = std::max(0.0f, bottom - (gfx::H - 4.0f));
            const float top = scoreTop - liftY;
            const float mid = top + lh * 0.5f * float(lines.size() + 1) + 2;
            inBlock(top, top + lh * float(lines.size()));
            const bool straight = !so || so->angle == 0.0f;  // lines off the screen are left out then
            turned({scoreX, mid}, so ? so->angle : 0.0f, sx, sy, [&] {
                for (size_t i = 0; i < lines.size(); ++i)
                    if (!straight || offScreenLine(top + lh * float(i), lh * std::max(sy, 1.0f)) == 0)
                        ui.text(lines[i], scoreX, top + lh * float(i), size, fade(WHITE, scoreAlpha), 0, 1.25f);
            });
        } else {
            const float size = 24, lh = size + 4;
            const std::vector<std::string> lines =
                wrapHud(line, kMaxLineW, [&](const std::string& t) { return gfx::measure(FontId::Ui, t, size).x; });
            scoreExtraY = lh * float(lines.size() - 1);
            const float y0 = home.y + 5 + 36 + scoreMoved.y;
            const float bottom = std::max(y0 + lh * float(lines.size()), y0 + 24 + scoreExtraY + counterLh * float(counterLines.size()));
            liftY = std::max(0.0f, bottom - (gfx::H - 4.0f));
            const bool straight = !so || so->angle == 0.0f;
            inBlock(y0 - liftY, y0 - liftY + lh * float(lines.size()));
            turned({scoreX, scoreTop + 12 - liftY}, so ? so->angle : 0.0f, 1, 1, [&] {
                for (size_t i = 0; i < lines.size(); ++i)
                    if (!straight || offScreenLine(y0 - liftY + lh * float(i), lh) == 0)
                        gfx::text(FontId::Ui, lines[i], scoreX, y0 - liftY + lh * float(i), size, fade(WHITE, scoreAlpha), Align::Center, 2.0f);
            });
        }
    }
    for (size_t i = 0; i < counterLines.size(); ++i) {
        const float y = (psychText ? scoreTop + 22 : home.y + 5 + 60 + scoreMoved.y) + scoreExtraY - liftY + counterLh * float(i);
        if (offScreenLine(y, counterLh) != 0) continue;
        inBlock(y, y + counterLh);
        if (psychText)
            ui.text(counterLines[i], scoreX, y, counterSize, fade(WHITE, scoreAlpha), 0, 1.0f);
        else
            gfx::text(FontId::Ui, counterLines[i], scoreX, y, counterSize, fade(kIvory, 0.9f * scoreAlpha), Align::Center, 1.5f);
    }
    // H-Slice+JS Version (issue #109): its line in the score line's place,
    // under the health bar (over it in downscroll's own look) - "Notes: the
    // opponent's + yours = all | HP: x %", "NM:" before HP with note
    // multipliers - each side's count in its colour with Colored.
    const bool hslice = showcaseHSlice() && !hideOwn;
    const bool hsliceColoured = showcase_ == kShowcaseHSliceColored;
    const Color hsOpp = hsliceColoured ? sideColour(0) : WHITE, hsMine = hsliceColoured ? sideColour(1) : WHITE;
    if (hslice) {
        Pieces line{{"Notes: ", WHITE}, {fmtThousands(session_.opponentHits), hsOpp}, {" + ", WHITE},
                    {fmtThousands(session_.judged()), hsMine}, {" = " + fmtThousands(session_.opponentHits + session_.judged()), WHITE}};
        if (showcaseNm(0) || showcaseNm(1)) {
            const long long o = session_.noteMultiplier(0), m = session_.noteMultiplier(1);
            line.push_back({" | NM: ", WHITE});
            if (o == m) line.push_back({fmtThousands(m), WHITE});
            else line.insert(line.end(), {{fmtThousands(o), hsOpp}, {"/", WHITE}, {fmtThousands(m), hsMine}});
        }
        // With Over Health, the frame's health past 100% or 0% (issue #240).
        const double hpNow = cfg_.overBf || cfg_.overOpp ? frameHealth_ : session_.health;
        line.push_back({TextFormat(" | HP: %.3f %%", hpNow / std::max(1e-9, double(session_.maxHealth)) * 100.0), WHITE});
        // As wide as the screen allows: smaller letters for counts too wide.
        float size = psychText ? 20.0f : 22.0f;
        const float w = piecesWidth(line, size, FontId::Ui, size);
        if (w > gfx::W - 40.0f) size = std::max(8.0f, size * (gfx::W - 40.0f) / w);
        const float lh = psychText ? ui.lineHeight(size) : size + 4.0f;
        const float top = std::min(scoreTop, gfx::H - 4.0f - lh);
        drawPieces(line, scoreX, top, size, 0, 1.25f, FontId::Ui, size, 1.0f);
        inBlock(top, top + lh);
    }
    // Rendered notes in a line of their own, as JS Engine's renderedTxt: vcr.ttf
    // 32, 50 pixels over the health bar (under it in downscroll); H-Slice's
    // Rendered/Skipped (now / hit unseen this frame / the most of each). A
    // showcase takes the score line away, the note counter with it, but not
    // this line (issue #116): there the counter's Rendered is a line too.
    // MegaOllz's Version (issue #109) writes it in its own block, unless
    // Options say here.
    const bool showcaseLine = showcase_ != kShowcaseOff && showcaseHides("scoreTxt") && s.renderedNotes > 0 && !hideOwn &&
                              !(showcaseMega() && s.showcaseRendered);
    float renderedTop = 0, renderedBottom = 0;  // where it went (none: equal)
    if ((s.renderedNotes >= 2 && scoreShown) || showcaseLine) {
        const float alpha = showcaseLine ? 1.0f : scoreAlpha;
        const std::string text = renderedLineText();
        float y = s.downscroll ? frame.y + 50.0f : frame.y - 50.0f;
        // Never over the score line or the note counter (issue #119: in
        // downscroll the counter is where this line goes): under them in
        // downscroll, over them otherwise.
        const float th = psychText ? ui.lineHeight(32) : 30.0f;
        if (blockBottom > blockTop && y < blockBottom + 2.0f && y + th > blockTop - 2.0f)
            y = s.downscroll ? blockBottom + 4.0f : blockTop - th - 4.0f;
        // Smaller when it grows wider than the screen (huge counts, NM, WR Mode).
        const float most = psychText ? 32.0f : 26.0f, w = psychText ? ui.textWidth(text, most) : gfx::measure(FontId::Ui, text, most).x;
        const float size = w > gfx::W - 16.0f ? most * (gfx::W - 16.0f) / w : most;
        if (psychText) ui.text(text, gfx::W * 0.5f, y + (most - size) * 0.5f, size, fade(WHITE, alpha), 0, 1.25f);
        else gfx::text(FontId::Ui, text, gfx::W * 0.5f, y + (most - size) * 0.5f, size, fade(kIvory, alpha), Align::Center, 2.0f);
        renderedTop = y;
        renderedBottom = y + th;
    }
    // H-Slice+JS's notes per second (issue #109): the opponent's, yours and
    // both sides' against their most, over the rendered notes (under them in
    // downscroll, past the score line); each side's in its colour with
    // Colored. Aligned as H-Slice's fillNumber pads them (issue #164): every
    // count as wide as the widest, so the slashes stand in one column in the
    // middle of the screen, the counts right-aligned on either side.
    // What is stacked over the health bar (under it in downscroll): Show
    // Info goes past it (issue #220).
    float stackTop = renderedBottom > renderedTop ? renderedTop : frame.y - 4.0f;
    float stackBottom = std::max(renderedBottom > renderedTop ? renderedBottom : frame.y + frame.height + 4.0f, blockBottom + 2.0f);
    if (hslice && s.npsText) {
        const std::string now3[3] = {fmtThousands(npsOpp_), fmtThousands(nps_), fmtThousands(npsOpp_ + nps_)};
        const std::string most3[3] = {fmtThousands(maxNpsOpp_), fmtThousands(maxNps_), fmtThousands(maxNpsBoth_)};
        const Color col3[3] = {hsOpp, hsMine, WHITE};
        float size = psychText ? 32.0f : 26.0f;
        auto width = [&](const std::string& t, float sz) { return piecesWidth(Pieces{{t, WHITE}}, sz, FontId::Ui, sz); };
        float colW = 0;
        for (int i = 0; i < 3; ++i) colW = std::max({colW, width(now3[i], size), width(most3[i], size)});
        float slashW = width("/", size);
        // Smaller letters when the block grows wider than the screen.
        if (2.0f * colW + slashW > gfx::W - 16.0f) {
            const float k = (gfx::W - 16.0f) / (2.0f * colW + slashW);
            size = std::max(8.0f, size * k);
            colW *= k;
            slashW *= k;
        }
        const float lh = psychText ? ui.lineHeight(size) : size + 4.0f;
        float top;
        if (s.downscroll) top = std::max({renderedBottom > renderedTop ? renderedBottom : frame.y + frame.height + 4.0f, blockBottom + 2.0f});
        else top = (renderedBottom > renderedTop ? renderedTop : frame.y - 4.0f) - 3.0f * lh;
        const float cx = gfx::W * 0.5f;
        for (int i = 0; i < 3; ++i) {
            const float y = top + lh * float(i);
            drawPieces(Pieces{{now3[i], col3[i]}}, cx - slashW * 0.5f, y, size, 1, 1.25f, FontId::Ui, size, 1.0f);
            drawPieces(Pieces{{"/", col3[i]}}, cx, y, size, 0, 1.25f, FontId::Ui, size, 1.0f);
            drawPieces(Pieces{{most3[i], col3[i]}}, cx + slashW * 0.5f + colW, y, size, 1, 1.25f, FontId::Ui, size, 1.0f);
        }
        if (s.downscroll) stackBottom = std::max(stackBottom, top + 3.0f * lh);
        else stackTop = std::min(stackTop, top);
    }
    drawShowInfo(stackTop, stackBottom);
    // Psych's time text: vcr.ttf 32 in a 400-pixel box at x 434 (STRUM_X +
    // FlxG.width / 2 - 248), 19 pixels down (FlxG.height - 44 in downscroll);
    // the time bar a quarter of the text's height under its top.
    const PsychHudLayout L = psychHudLayout();
    // Flixel centres each line of a centred text on its own.
    auto centred = [&](const std::string& text, float cx, float y, float size, Color c, float border) {
        if (!psychText) return false;
        const float lh = ui.lineHeight(size);
        bool drawn = true;
        forEachLine(text, [&](const std::string& line, int i) { drawn = ui.text(line, cx, y + lh * float(i), size, c, 0, border) && drawn; });
        return drawn;
    };
    auto centredOwn = [&](const std::string& text, float cx, float y, float size, Color c) {
        forEachLine(text, [&](const std::string& line, int i) {
            gfx::text(FontId::Title, line, cx, y + (size + 4) * float(i), size, c, Align::Center, 2.0f);
        });
    };
    const bool v1Counts = showcaseJsV1();  // Showcase JS (V1): its counts in BOTPLAY's place, whatever BOTPLAY's option says
    // JS (V1) Colored (issue #109): its lines in pieces, each side's in its colour.
    auto v1Coloured = [&](float cx, float y, bool vcr, float alpha) {
        const std::vector<Pieces> lines = showcaseBotLines(true);
        const float lh = vcr ? ui.lineHeight(32) : 30.0f;
        for (size_t i = 0; i < lines.size(); ++i)
            drawPieces(lines[i], cx, y + lh * float(i), 32, 0, 1.25f, FontId::Title, 26.0f, alpha);
    };
    if (const scene::Sprite* bo = hudObject("botplayTxt")) {
        // Psych songs: the object (BOTPLAY, or what a script wrote and showed).
        float botAlpha = 1;
        const bool engineText = bo->text.text == botEngineText_;
        if (hudShown("botplayTxt", &botAlpha) && (s.botplayText || !engineText || v1Counts || cpuShown()) && !bo->text.text.empty()) {
            const Vector2 c{bo->x + bo->width * 0.5f, bo->y};
            turned({c.x, c.y + 16}, bo->angle, bo->scaleX, bo->scaleY, [&] {
                // The game's own look: where its BOTPLAY goes (150, or 560 in
                // downscroll: above the time bar, not on it), moved as the object is.
                if (showcase_ == kShowcaseJsV1Colored && engineText) {
                    if (psychText) v1Coloured(c.x, c.y, true, botAlpha);
                    else v1Coloured(c.x, c.y + (s.downscroll ? 560.0f : 150.0f) - L.botY, false, botAlpha);
                } else if (!centred(bo->text.text, c.x, c.y, 32, fade(WHITE, botAlpha), 1.25f))
                    centredOwn(bo->text.text, c.x, c.y + (s.downscroll ? 560.0f : 150.0f) - L.botY, v1Counts ? 26.0f : 40.0f,
                               fade(kGold, botAlpha));
            });
        }
    } else if ((((cfg_.botplay || replaying_) && (s.botplayText || v1Counts)) || cpuShown()) && !showcaseHides("botplayTxt")) {
        const std::string label = v1Counts                       ? showcaseBotText()
                                  : replaying_                   ? "REPLAY"
                                  : !cfg_.botplay && s.cpuText == 1 ? "CPU"
                                                                 : "BOTPLAY";
        const float lower = v1Counts ? (s.downscroll ? -60.0f : 60.0f) : 0.0f;
        // Psych: under the time bar (above it in downscroll), fading out and
        // back in over a second, then a second fully shown; JS (V1)'s counts
        // stay fully shown.
        const float al = v1Counts ? 1.0f : std::clamp(1.0f - float(std::sin(kPi * (now - loadStart_))), 0.0f, 1.0f);
        if (showcase_ == kShowcaseJsV1Colored) v1Coloured(gfx::W / 2, psychText ? L.botY + lower : (s.downscroll ? 560 : 150) + lower, psychText, al);
        else if (!centred(label, gfx::W / 2, L.botY + lower, 32, fade(WHITE, al), 1.25f))
            centredOwn(label, gfx::W / 2, (s.downscroll ? 560 : 150) + lower, v1Counts ? 26.0f : 40.0f,
                       v1Counts ? kGold : fade(kGold, 0.55f + 0.35f * std::sin(float(now) * 3.0f)));
    }
    drawShowcase();
    // Not where a showcase took the score line and the health bar away (issue #85).
    if (cfg_.practice && !replaying_ && !(s.noteCounter > 0 && scoreShown) && !showcaseHides("scoreTxt"))
        gfx::text(FontId::Ui, "PRACTICE MODE", gfx::W / 2, home.y + 67, 20, fade(kGold, 0.8f), Align::Center, 1.5f);
    if (rate_ != 1.0 && !showcaseHides("healthBar") && !showcaseNotesAlone())
        gfx::text(FontId::Ui, TextFormat("%.2fx", rate_), bx + bw + 60, by - 4, 24, kGold, Align::Left, 1.5f);

    // song progress (Options > Time bar: Psych's types and JS Engine's of
    // #104 - Modern Time, Song Name + Time, the No Bar ones)
    float tbAlpha = 1, ttAlpha = 1, tbgAlpha = 1;
    const bool tbShown = hudShown("timeBar", &tbAlpha) && (psych_ || timeBarHasBar(s.timeBar)), ttShown = hudShown("timeTxt", &ttAlpha);
    if (!hudShown("timeBarBG", &tbgAlpha)) tbgAlpha = 0;
    const scene::Sprite* tbo = hudObject("timeBar");
    const scene::Sprite* tto = hudObject("timeTxt");
    // Psych: hidden until the song starts, then fading in for 0.5 s
    // (circOut); in Psych songs the objects carry that.
    float timeIn = 1;
    if (!psych_) {
        const float t = songStartAt_ < 0 ? 0.0f : std::min(1.0f, float(now - songStartAt_) / 0.5f);
        timeIn = std::sqrt(std::max(0.0f, 1.0f - (t - 1.0f) * (t - 1.0f)));
    }
    const float prog = float(clampv(songMs_ / std::max(1.0, shownLengthMs()), 0.0, 1.0));
    // Psych counts the song's own time (a faster rate does not shorten it);
    // the game's own look counts the real time.
    const double div = look ? 1.0 : rate_;
    const double elapsed = std::max(0.0, songMs_ / 1000.0 / div), lengthS = std::max(0.0, shownLengthMs() / 1000.0 / div);
    const Vector2 tbMoved = hudMoved("timeBar"), ttMoved = hudMoved("timeTxt");
    const bool custom = timeBarBack_.a || timeBarFill_.a;  // setTimeBarColors()
    const bool psychTimeBar = !custom && look;
    // Where the bar is (the song percentage goes beside it, even with no bar).
    const Rectangle barFrame = psychTimeBar ? Rectangle{(gfx::W - L.timeBarSize.x) * 0.5f + tbMoved.x, L.timeBarY + tbMoved.y, L.timeBarSize.x, L.timeBarSize.y}
                                        : Rectangle{440 + tbMoved.x, (s.downscroll ? gfx::H - 26.0f : 12.0f) + tbMoved.y, 400, 14};
    if ((psych_ || s.timeBar != kTimeOff) && (tbShown || ttShown)) {
        const std::string name = songNameShown_.empty() ? chart_.title : songNameShown_;
        const bool songName = timeBarNamed(s.timeBar);
        std::string timeText = timeBarText(s.timeBar, name, elapsed, lengthS, s.timeDecimals);
        if (tto && !tto->text.text.empty() && (look || tto->text.text != timeEngineText_)) timeText = tto->text.text;
        const float bop = tto ? 1.0f : timeBounceScale(now);  // Psych songs: on the object (updateHudObjects)
        if (psychTimeBar) {
            const float in = timeIn;
            const Rectangle tframe = barFrame;
            if (tbShown)
                turned({tframe.x + tframe.width * 0.5f, tframe.y + tframe.height * 0.5f}, tbo ? tbo->angle : 0.0f, tbo ? tbo->scaleX : 1.0f,
                       tbo ? tbo->scaleY : 1.0f, [&] { ui.timeBar(tframe, prog, in * tbAlpha, in * tbAlpha * tbgAlpha); });
            const float tx = 42 + gfx::W / 2 - 248 + 200 + ttMoved.x, ty = (songName ? L.timeTxtY + 3 : L.timeTxtY) + ttMoved.y;
            if (ttShown)
                turned({tx, ty + 16}, tto ? tto->angle : 0.0f, tto ? tto->scaleX : bop, tto ? tto->scaleY : bop, [&] {
                    if (!(psychText && ui.text(timeText, tx, ty, songName ? 24.0f : 32.0f, fade(WHITE, in * ttAlpha), 0, 2.0f)))
                        gfx::text(FontId::Ui, timeText, tx, ty, 28, fade(WHITE, in * ttAlpha), Align::Center, 2.0f);
                });
        } else {
            const float ty = barFrame.y;
            if (tbShown) {
                DrawRectangleRounded({barFrame.x, ty, 400, 14}, 0.8f, 8, fade(timeBarBack_.a ? timeBarBack_ : Color{8, 4, 14, 200}, tbAlpha));
                DrawRectangleRounded({barFrame.x + 2, ty + 2, 396 * prog, 10}, 0.8f, 8,
                                     fade(timeBarFill_.a ? timeBarFill_ : gfx::mix(leftColor_, WHITE, 0.3f), tbAlpha));
            }
            std::string label = name + "  -  " + req_.diff;
            // The time as the type has it (Song Name + Time: the name is there already).
            if (s.timeBar != kTimeSongName)
                label += "  -  " + timeBarText(s.timeBar == kTimeNameAndTime ? kTimeModern : s.timeBar, name, elapsed, lengthS, s.timeDecimals);
            if (tto && !tto->text.text.empty() && tto->text.text != timeEngineText_) label = tto->text.text;
            if (ttShown)
                gfx::text(FontId::Ui, label, gfx::W / 2 + ttMoved.x, (s.downscroll ? gfx::H - 52.0f : 26.0f) + ttMoved.y, 20 * bop,
                          fade(WHITE, 0.85f * ttAlpha), Align::Center, 1.5f);
        }
    }
    // The time bar's: not with it off, nor where a script or a showcase hid
    // it and its time (issue #147).
    if (s.timeBar != kTimeOff && (tbShown || ttShown))
        drawSongPercent(barFrame, prog, timeIn * std::max(tbShown ? tbAlpha : 0.0f, ttShown ? ttAlpha : 0.0f));
}

// Options > Song percentage (#104): how far the song is, left or right of
// the time bar, in the middle under its time (over it in downscroll), or
// where Options put it - beside where the bar would be when only its time
// shows (the No Bar types).
void PlayState::drawSongPercent(Rectangle bar, float frac, float alpha) const {
    const Settings& s = app().settings;
    if (s.songPercent <= kPercentOff || s.songPercent >= kPercentPlaceCount || cutscene_ || showcaseHides("timeBar") || showcaseNotesAlone()) return;
    const PsychUi& ui = psychUi();
    const bool vcr = ui.active() && ui.font();
    const std::string text = songPercentText(frac, s.songPercentDecimals);
    constexpr float kSize = 20;
    const float lh = vcr ? ui.lineHeight(kSize) : 18.0f;
    const float w = vcr ? ui.textWidth(text, kSize) : gfx::measure(FontId::Ui, text, 18).x;
    float x = bar.x + bar.width * 0.5f, y = bar.y + bar.height * 0.5f - lh * 0.5f;
    int align = 0;
    switch (s.songPercent) {
        case kPercentLeft: x = bar.x - 12; align = 1; break;
        case kPercentRight: x = bar.x + bar.width + 12; align = -1; break;
        case kPercentMiddle: {
            const float textLh = vcr ? ui.lineHeight(32) : 22.0f;
            const float textTop = psychHudLayout().timeTxtY;
            y = s.downscroll ? textTop - lh - 2 : textTop + textLh + 2;
            break;
        }
        case kPercentCustom: x = s.songPercentX; y = s.songPercentY - lh * 0.5f; break;
        default: break;
    }
    const Color c = fade(WHITE, std::clamp(alpha, 0.0f, 1.0f));
    if (vcr && ui.text(text, x, y, kSize, c, align, 2.0f)) return;
    const float left = align < 0 ? x : align > 0 ? x - w : x - w * 0.5f;
    gfx::text(FontId::Ui, text, left, y, 18, c, Align::Left, 1.5f);
}

// The time text's bounce (Options > Time text bounce, #104): 1.1 on each
// beat, back to 1 in a fifth of a second - in half a beat when they come
// faster.
float PlayState::timeBounceScale(double now) const {
    if (!app().settings.timeBounce || timeBopAt_ < 0) return 1.0f;
    const double bpm = std::max(1.0, chart_.bpmAt(std::max(0.0, songMs_)));
    const double len = std::min(0.2, 30.0 / bpm / std::max(0.05, rate_));
    const double t = now - timeBopAt_;
    if (t < 0 || t >= len) return 1.0f;
    return 1.1f - 0.1f * float(t / len);
}

// Rating popups and the countdown: under the notes, as Psych adds its
// comboGroup and countdown sprites before the notes (and JS Engine its
// popUpGroup). Options > Pop-ups over notes: the pop-ups after the notes
// instead, as H-Slice adds them (issue #230, both ways).
void PlayState::drawUnderNotes() {
    App& a = app();
    const PsychUi& ui = psychUi();
    if (!a.settings.popupsOverNotes) drawPopups();
    // countdown (to the music's start, or the chart's: countdownToMs())
    if (songMs_ - countdownToMs() < 0 && phase_ == Phase::Playing) {
        const double bf = chart_.beatAt(songMs_ - countdownToMs());
        const int b = int(std::clamp(std::floor(bf), -1e9, 1e9));
        const float frac = float(bf - b);
        static const char* words[4] = {"3", "2", "1", "GO!"};
        if (b >= -4 && b <= -1) {
            const float sc = 1.0f + 0.35f * std::pow(1.0f - frac, 3.0f);
            if (ui.active()) {
                // Psych: nothing on "three", then ready, set, go in the middle of
                // the screen, each fading out over a beat (cubeInOut).
                const float e = frac <= 0.5f ? 4.0f * frac * frac * frac : 1.0f - 4.0f * std::pow(1.0f - frac, 3.0f);
                if (b > -4) ui.countdown(b + 3, {gfx::W / 2, gfx::H / 2}, 1.0f - e);
            } else {
                gfx::glowText(FontId::Title, words[b + 4], gfx::W / 2, 300 - 40 * sc, 96 * sc,
                              fade(kGold, 1.0f - frac), Color{255, 170, 60, 255});
            }
        }
    }
}

// Over the notes and their splashes, under the health bar and the score:
// H-Slice's order (Options > Pop-ups over notes, issue #230).
void PlayState::drawOverNotes() {
    if (app().settings.popupsOverNotes) drawPopups();
}

void PlayState::drawPopups() {
    App& a = app();
    const Settings& s = a.settings;
    const double now = a.now;
    const PsychUi& ui = psychUi();
    float comboAlpha = 1;
    // Options: Show rating pop-up and Show combo number pop-up (#104: apart, as H-Slice+JS's).
    if (!popups_.empty() && (s.hitPopups || s.comboPopups) && !s.hideHud && hudShown("comboGroup", &comboAlpha)) {
        if (s.simplePopups) {
            // Simple rating popups (#104, JS Engine's): the newest of yours, as text (the opponent's
            // hits, with Combo <-> Notes, count on in it).
            while (popups_.size() > 1) popups_.pop_front();
            drawSimplePopup(popups_.back(), comboAlpha);
        } else if (ui.active() && ui.ratingSize(0).x > 0) {
            // Psych's popUpScore: the rating at FlxG.width * 0.35 - 40, 60 pixels
            // over the middle, at 70%; the combo digits (three at least) at 50%,
            // 43 pixels apart, 80 pixels under the middle. Each falls with its own
            // random speed and fades out in 0.2 s: the rating a beat later, the
            // digits two beats later (Options > Pop-up speed: other times). Misses
            // show nothing.
            // Gone ones first (they go in about the order they came).
            while (!popups_.empty() && float((now - popups_.front().t0) * rate_) > 2.0f * popups_.front().beat + 0.25f) popups_.pop_front();
            const size_t timingsFrom = popups_.size() > 16 ? popups_.size() - 16 : 0;  // timings: the newest 16 (the rest are under them)
            size_t index = 0;
            for (const Popup& p : popups_) {
                const size_t at = index++;
                if (p.rating < 0) continue;
                const float tau = float((now - p.t0) * rate_);
                if (tau > 2.0f * p.beat + 0.2f) continue;
                uint32_t r = p.seed;
                auto rnd = [&r] {
                    r ^= r << 13;
                    r ^= r >> 17;
                    r ^= r << 5;
                    return float(r & 0xFFFFFF) / float(0x1000000);
                };
                auto irange = [&](int lo, int hi) { return float(lo + int(rnd() * float(hi - lo + 1))); };
                // Perfect (#104): the copy's or the mod's perfect.png, else the words in sick.png's place.
                const int pic = p.perfect && ui.ratingSize(4).x > 0 ? 4 : std::min(p.rating, 3);
                const Vector2 rs = ui.ratingSize(pic);
                if (rs.x <= 0) continue;
                const float rk = std::floor(rs.x * 0.7f) / rs.x;
                const float rvx = -irange(0, 10), rvy = -irange(140, 175);
                // Psych's comboOffset (Options: rating / combo position): x right, y up.
                const float* off = s.comboOffset;
                const float rx = gfx::W * 0.35f - 40.0f + off[0] + rvx * tau;
                const float ry = (gfx::H - rs.y) * 0.5f - 60.0f - off[1] + rvy * tau + 0.5f * 550.0f * tau * tau;
                const float ra = tau < p.beat ? 1.0f : std::max(0.0f, 1.0f - (tau - p.beat) / 0.2f);
                if (ra > 0.002f && s.hitPopups && !p.opponent) {
                    if (p.perfect && pic != 4) {
                        const float cx = rx + rs.x * rk * 0.5f, cy = ry + rs.y * rk * 0.5f - 24.0f;
                        if (!ui.text("Perfect!!!", cx, cy, 48, fade(kPerfectColor, ra * comboAlpha), 0, 3.0f))
                            gfx::text(FontId::Title, "PERFECT!!!", cx, cy, 44, fade(kPerfectColor, ra * comboAlpha), Align::Center, 2.5f);
                    } else {
                        ui.ratingAt(pic, rx, ry, rk, ra * comboAlpha);
                    }
                }
                const float da = tau < 2.0f * p.beat ? 1.0f : std::max(0.0f, 1.0f - (tau - 2.0f * p.beat) / 0.2f);
                // A combo too long for the screen (count charts reach thousands
                // of digits) goes on to more lines at the same size, from where
                // Psych starts it to the right edge. With the delimiter, a comma
                // every three digits (drawn like them, as H-Slice+JS, or plain);
                // shortened counts ("1.56 quadrillion") in the HUD's font.
                const float room = std::max(129.0f, gfx::W - 20.0f - (gfx::W * 0.35f - 90.0f + off[2]));
                const std::string& shown = p.shown;
                if (!s.comboPopups) {
                    // Options: no combo number popup.
                } else if (shown.find_first_not_of("0123456789,") != std::string::npos) {
                    if (da > 0.002f)
                        ui.text(shown, gfx::W * 0.35f - 90.0f + off[2], (gfx::H - 60.0f) * 0.5f + 80.0f - off[3] - 40.0f * tau + 60.0f * tau * tau,
                                40, fade(WHITE, da * comboAlpha), -1, 2.0f);
                } else {
                    // A comma has a slot of its own, centred in the gap between
                    // the digits round it (issue #158), not against the one before.
                    constexpr float kDigitW = 43.0f, kCommaW = 30.0f;
                    float cx = 0, vx = 0, vy = 0, ay = 0;
                    int line = 0;
                    for (size_t i = 0; i < shown.size(); ++i) {
                        const bool comma = shown[i] == ',';
                        const float w = comma ? kCommaW : kDigitW;
                        if (!comma && cx > 0 && cx + w > room) {  // the next line, at the same size (a comma stays on its line)
                            cx = 0;
                            ++line;
                        }
                        if (!comma) {  // each digit falls its own way; a comma with the digit before it
                            ay = irange(200, 300);
                            vy = -irange(140, 160);
                            vx = rnd() * 10.0f - 5.0f;
                        }
                        const Vector2 ns = ui.numSize(comma ? 0 : shown[i] - '0');
                        // Lines under the screen are left out (Full counts of thousands of
                        // digits): a digit rises 64 pixels at most before it falls.
                        if (line > 0 && (gfx::H - ns.y) * 0.5f + 80.0f + ns.y * 0.5f * float(line) - off[3] - 64.0f > gfx::H) break;
                        if (ns.x > 0 && da > 0.002f) {
                            const float nk = std::floor(ns.x * 0.5f) / ns.x;
                            const float x = gfx::W * 0.35f + cx - 90.0f + off[2] + vx * tau;
                            const float y = (gfx::H - ns.y) * 0.5f + 80.0f + ns.y * 0.5f * float(line) - off[3] + vy * tau + 0.5f * ay * tau * tau;
                            // The gap: from the digit before's right edge to the next one's left.
                            const float mid = x + (ns.x * nk - kDigitW + kCommaW) * 0.5f;
                            if (!comma) ui.numAt(shown[i] - '0', x, y, nk, da * comboAlpha);
                            else if (s.comboComma == 0) ui.commaAt(mid - ns.y * nk * 0.11f - 3.0f, y, ns.y * nk, da * comboAlpha);
                            else ui.text(",", mid, y + ns.y * nk * 0.42f, ns.y * nk * 0.62f, fade(WHITE, da * comboAlpha), 0, 2.0f);
                        }
                        cx += w;
                    }
                }
                if (!p.timing.empty() && ra > 0.002f && at >= timingsFrom)
                    ui.text(p.timing, rx + rs.x * rk * 0.5f, ry - 22.0f, 20, fade(WHITE, ra * comboAlpha), 0, 1.25f);
            }
        } else {
            const float px = (middle() ? 1030.0f : gfx::W / 2) + s.comboOffset[0];
            const float py = (s.downscroll ? 400.0f : 300.0f) - s.comboOffset[1];
            const Popup& p = popups_.back();
            const float age = float(now - p.t0);
            // 0.7 s, fading after 0.4; Options > Pop-up speed (#104): as long as its beats say.
            const float life = s.popupSpeed == kPopupBpm ? 0.7f : std::max(0.3f, 1.4f * p.beat);
            if (age <= life) {
                const float pop = 1.0f + 0.25f * std::exp(-age * 20.0f);
                const float solid = life * (4.0f / 7.0f);
                const float al = (age < solid ? 1.0f : 1.0f - (age - solid) / (life - solid)) * comboAlpha;
                const float y = py - age * 26.0f;
                if ((s.hitPopups || p.text == "MISS" || p.text == "CURSED") && !p.opponent)
                    gfx::text(FontId::Title, p.perfect ? std::string("PERFECT!!!") : p.text, px, y, 46 * pop, fade(p.perfect ? kPerfectColor : p.c, al),
                              Align::Center, 2.5f);
                if (s.comboPopups && p.combo >= Count(3) && p.text != "MISS") {
                    // The same size however long: more lines when it does not fit.
                    const float size = 34 * pop;
                    const float cx = px - s.comboOffset[0] + s.comboOffset[2], cy = y + 52 + s.comboOffset[1] - s.comboOffset[3];
                    const std::vector<std::string> lines = wrapHud("x" + fmtCount(p.combo), gfx::W - 40.0f,
                                                                   [&](const std::string& t) { return gfx::measure(FontId::Ui, t, size).x; });
                    for (size_t i = 0; i < lines.size() && cy + (size + 2) * float(i) < gfx::H; ++i)  // none under the screen
                        gfx::text(FontId::Ui, lines[i], cx, cy + (size + 2) * float(i), size, fade(WHITE, al), Align::Center, 2.0f);
                }
                if (!p.timing.empty()) gfx::text(FontId::Ui, p.timing, px, y - 26, 22, fade(kIvory, al * 0.9f), Align::Center, 1.5f);
            }
        }
    }
}

void PlayState::drawPause() {
    // Psych's pause menu whenever its look is on (issue #36: never this one
    // instead): with the copy's letters and font, or the game's in their place.
    if (pm::on() || (psychUi().active() && psychUi().font())) {
        drawPsychPause();
        return;
    }
    drawForgePause();  // the engine's own look (issue #114)
}

// PulseForge's pause: the song dimmed under its indigo, a panel with the
// song and what to do, the chosen row lit.
void PlayState::drawForgePause() {
    App& a = app();
    const double now = a.now;
    const pf::Palette p = pf::palette();
    DrawRectangleRec(gfx::visibleRect(), gfx::fade(p.top, 0.8f));
    const Rectangle box{340, 150, 600, 420};
    DrawRectangleRec(box, p.panel);
    DrawRectangleLinesEx(box, 1, p.accent);
    DrawRectangleRec({box.x, box.y, box.width, 4}, p.accent);
    pf::text("PAUSED", box.x + 40, box.y + 30, 2.6f, p.title);
    {
        const std::string what = (songNameShown_.empty() ? chart_.title : songNameShown_) + "  //  " + std::string(i18n::trText(req_.diff));
        i18n::Untranslated asIs;
        pf::text(pf::fit(what, 1.15f, box.width - 80), box.x + 40, box.y + 80, 1.15f, p.muted);
    }
    std::vector<std::string> rows;
    for (const std::string& it : pauseItems(false))
        rows.push_back(std::string(i18n::trText(it)) + (it == "Skip Time" ? "   " + skipTimeText() : ""));
    const float rowH = rows.size() > 4 ? 36.0f : 44.0f;
    pf::list(rows, pauseSel_, {box.x, box.y + 112, box.width, float(rows.size()) * rowH + 8}, rowH, rows.size() > 4 ? 1.35f : 1.6f, now);
    std::string flags;
    if (cfg_.practice) flags += std::string(i18n::tr("PRACTICE MODE")) + "  ";
    if (cfg_.botplay) flags += std::string(i18n::tr("BOTPLAY")) + "  ";
    flags += std::string(i18n::tr("Blueballed")) + ": " + std::to_string(a.blueballed);
    {
        i18n::Untranslated asIs;
        pf::text(flags, box.x + 40, box.y + box.height - 66, 1.15f, p.accent);
    }
    if (!a.touchMode) {
        const std::vector<std::string> items = pauseItems(false);
        const bool skip = pauseSel_ >= 0 && pauseSel_ < int(items.size()) && items[size_t(pauseSel_)] == "Skip Time";
        pf::text(skip ? "LEFT/RIGHT time   ENTER play from there   ESC resume" : "UP/DOWN select   ENTER accept   ESC resume", box.x + 40,
                 box.y + box.height - 36, 1.0f, p.muted);
    }
}

// Psych's PauseSubState: the screen darkens to 60%, the song, difficulty and
// deaths slide in at the top right, and the items are Alphabet's bold letters
// in a slanted list that glides to the selection.
void PlayState::drawPsychPause() {
    App& a = app();
    const float t = float(a.now - pausedAt_);
    auto quartInOut = [](float x) { return x <= 0.5f ? 8.0f * x * x * x * x : 1.0f - 8.0f * std::pow(1.0f - x, 4.0f); };
    DrawRectangleRec(gfx::visibleRect(), fade(BLACK, 0.6f * quartInOut(saturate(t / 0.4f))));
    std::string diff = req_.diff;
    for (char& c : diff) c = char(std::toupper((unsigned char)c));
    // Psych: the song, the difficulty and the deaths at the top right, each
    // sliding 5 pixels down while it fades in (0.4 s, quartInOut, 0.3, 0.5 and
    // 0.7 s after pausing); PRACTICE MODE shown at once under them.
    const std::string info[3] = {songNameShown_.empty() ? chart_.title : songNameShown_, diff, "Blueballed: " + std::to_string(a.blueballed)};
    for (int i = 0; i < 3; ++i) {
        const float k = quartInOut(saturate((t - 0.3f - 0.2f * float(i)) / 0.4f));
        pm::vcr(info[i], gfx::W - 20, 15.0f + 32.0f * float(i) + 5.0f * k, 32, fade(WHITE, k), 1, 0);
    }
    if (cfg_.practice) pm::vcr("PRACTICE MODE", gfx::W - 20, 15.0f + 101.0f, 32, WHITE, 1, 0);
    if (cfg_.botplay) pm::vcr("BOTPLAY", gfx::W - 20, 15.0f + (cfg_.practice ? 133.0f : 101.0f), 32, WHITE, 1, 0);
    const std::vector<std::string> items = pauseItems(true);
    for (int i = 0; i < int(items.size()); ++i) {
        const float target = float(i) - pauseScroll_;
        const float x = 90 + target * 20, y = 320 + target * 156;
        if (y < -100 || y > gfx::H + 40) continue;
        const float al = i == pauseSel_ ? 1.0f : 0.6f;
        const float w = pm::bold(items[size_t(i)], x, y, 70, al);
        // H-Slice: the time 60 pixels right of Skip Time, while it is chosen.
        if (items[size_t(i)] == "Skip Time" && i == pauseSel_) {
            i18n::Untranslated asIs;
            pm::vcr(skipTimeText(), x + w + 60, y, 64, WHITE, -1, 2.0f);
        }
    }
}

// The engine's watermark in the bottom-left corner, as JS Engine shows its
// own: the engine and its version (Options: Watermark; hidden with the HUD).
// ------------------------------------------------------- audio visualizer --

// The top-right corner, 280 pixels wide: as high as the room over the arrows
// there allows (more in downscroll), 30 to 56 pixels (76 with the scope). With HaxePixel's boxes
// along the top (#104), the bottom-right corner: as high as the room under
// the arrows allows.
Rectangle PlayState::visualizerArea() const {
    const float w = 280, x = gfx::W - 14 - w;
    const float want = app().settings.visualizerScope ? 76.0f : 56.0f;  // VLC's Scope under the bars (issue #108): taller
    if (showcase_ == kShowcaseHaxePixel || boxRowOnTop()) {  // the box HUDs' row along the top too
        const float bottom = gfx::H - 8;
        float top = bottom - want;
        if (scene_)
            for (int side = 0; side < 2; ++side) {
                const int K = chart_.keysOf(side);
                const float lw = laneWidth(K);
                for (int l = 0; l < K; ++l) {
                    const scene::Strum& st = strum(side, l);
                    if (!st.visible || st.alpha < 0.05f) continue;
                    const bool home = st.defX != 0 || st.defY != 0;
                    const float sx = (home ? st.defX : st.x) + 56 - lw * 0.5f, sy = home ? st.defY : st.y;
                    if (sx < x + w && sx + lw > x && sy < bottom && sy + 112 > top) top = std::max(top, sy + 112 - 6);
                }
            }
        top = std::min(top, bottom - 30);
        return {x, top, w, bottom - top};
    }
    const float top = 8;
    float bottom = top + want;
    if (scene_) {
        for (int side = 0; side < 2; ++side) {
            const int K = chart_.keysOf(side);
            const float lw = laneWidth(K);
            for (int l = 0; l < K; ++l) {
                const scene::Strum& st = strum(side, l);
                if (!st.visible || st.alpha < 0.05f) continue;
                const bool home = st.defX != 0 || st.defY != 0;
                const float sx = (home ? st.defX : st.x) + 56 - lw * 0.5f, sy = home ? st.defY : st.y;
                if (sx < x + w && sx + lw > x && sy < bottom && sy + 112 > top) bottom = std::min(bottom, sy + 6);
            }
        }
    }
    return {x, top, w, std::max(30.0f, bottom - top)};
}

void PlayState::updateVisualizer(double dt) {
    App& a = app();
    if (!a.settings.visualizer) return;
    vis_.setLook(a.settings.visualizerStyle, a.settings.visualizerScope);  // Options (issue #108), changed in the pause menu too
    vis_.setMeter(a.settings.visualizerDb);                                // its decibels (issue #201)
    AudioVisualizer::State st;
    st.side[0] = playerLeft_ ? rightColor_ : leftColor_;
    st.side[1] = playerLeft_ ? leftColor_ : rightColor_;
    st.focus = chart_.focusAt(songMs_) == 1 ? 1 : 0;
    // Notes a second: those within half a second either side of now.
    const auto at = [&](double ms) {
        return std::lower_bound(chart_.notes.begin(), chart_.notes.end(), ms, [](const Note& n, double t) { return n.time < t; });
    };
    if(pagedMode()) {
        size_t count=0;
        for(int side=0;side<2;++side)for(int lane=0;lane<session_.keys();++lane) {
            const auto& v=session_.lane(side,lane);
            auto first=std::lower_bound(v.begin(),v.end(),songMs_-500,[](const LaneNote& n,double t){return n.t<t;});
            auto last=std::lower_bound(first,v.end(),songMs_+500,[](const LaneNote& n,double t){return n.t<t;});
            count+=size_t(last-first);
        }
        st.nps=float(count);
    } else st.nps = float(std::distance(at(songMs_ - 500), at(songMs_ + 500)));
    st.health = float(session_.health);
    st.playing = phase_ == Phase::Playing && a.mixer.playing() && !a.mixer.paused();
    // The bars show what is heard: the newest mixed sound is still ahead, in the device's buffer.
    const double ahead = std::clamp(a.mixer.rawTime() - songMs_ / 1000.0, 0.0, 0.25);
    vis_.update(dt, a.mixer, size_t(ahead * Mixer::kRate / std::max(0.05, rate_)), st);
}

// A video's HUD, as the watermark (issue #148): over the whole picture, the
// HUD camera's fades and hiding leave it be, and the green screen keeps it
// with every showcase preset - AMZ, Notes Only and Notes and Time Only show
// it there with their counts (and not without it: issues #85 and #109).
void PlayState::drawVisualizer() const {
    const App& a = app();
    const Settings& s = a.settings;
    if (!s.visualizer || s.hideHud || (showcaseNotesAlone() && !greenScreen_) || phase_ == Phase::Paused || phase_ == Phase::Dead ||
        cutscene_)
        return;
    constexpr float alpha = 1;
    // The time into the song and its length (#104), as the time bar counts
    // them (the song's own time) - or not (Options: Visualizer time).
    std::string time;
    if (s.visualizerTime) time = visualizerTimeText(songMs_ / 1000.0, shownLengthMs() / 1000.0, s.visualizerTimeDecimals);
    vis_.draw(visualizerArea(), alpha, time);
}

// Discord status (Options): the song, its difficulty, the score so far and
// the time left, as Psych Engine shows its own.
void PlayState::presence(discord::Activity& a) const {
    if (!entry_ || phase_ == Phase::Loading || phase_ == Phase::Error) {
        a.details = "Loading a song";
        return;
    }
    const std::string title = chart_.title.empty() ? entry_->title : chart_.title;
    a.details = (req_.preview ? "Testing a chart: " : rendering_ ? "Recording: " : "") + title + (req_.diff.empty() ? "" : " [" + req_.diff + "]");
    // Discord shows 128 characters at most: counts past that keep their short form.
    const auto fit = [](std::string t, const std::string& shorter) { return t.size() > 32 ? shorter : t; };
    a.state = std::string(phase_ == Phase::Paused ? "Paused | " : "") + "Score " + fit(fmtScore(session_.score), session_.score.shown(24)) +
              " | Misses " + fit(fmtCount(session_.misses), session_.misses.shown(24)) + TextFormat(" | %.2f%%", session_.accuracy() * 100.0);
    if (phase_ == Phase::Playing && songStarted_ && rate_ > 0) {
        const int64_t end = int64_t(std::time(nullptr)) + int64_t(std::max(0.0, (songEndMs() - songMs_) / 1000.0 / rate_));
        if (std::llabs(end - presenceEnd_) > 2) presenceEnd_ = end;
        a.endEpoch = presenceEnd_;
    }
    if (!scriptDetails_.empty()) a.details = scriptDetails_;  // the mod's own (changeDiscordPresence)
    if (!scriptState_.empty()) a.state = scriptState_;
}

void PlayState::drawWatermark() {
    const Settings& s = app().settings;
    if (!s.watermark || s.hideHud || showcaseNotesAlone()) return;  // Showcase AMZ and the Notes presets (issues #85 and #109)
    // As the issue asked: "Gods Hand engine v.(version) (platform) edition", under
    // the engine's new name (issue #114).
    static const std::string plain = std::string("Pulseforge Rewrite Engine v." GH_DISPLAY_VERSION " ") + platform::kName + " Edition";
    const std::string text = s.wrMode ? plain + (wrCountsTag_ ? "  |  WR mode (counts)" : "  |  WR mode") : plain;
    const PsychUi& ui = psychUi();
    if (psych_ && ui.active() && ui.font()) ui.text(text, 2, gfx::H - 22, 16, fade(WHITE, 0.85f), -1, 1.0f);
    else gfx::text(FontId::Ui, text, 8, gfx::H - 26, 18, fade(kIvory, 0.75f), Align::Left, 1.2f);
}

// Options > YT watermark (issue #104): the player's own text - their
// channel - where they put it, as big and as opaque as they chose, over the
// whole picture (and the videos Render Mode records), whatever the HUD does.
void PlayState::drawYtWatermark() {
    const Settings& s = app().settings;
    if (!s.ytWatermark || s.ytWatermarkText.empty()) return;
    const float size = clampv(s.ytWatermarkSize, 12.0f, 96.0f), m = 12.0f;
    const int place = clampv(s.ytWatermarkPlace, 0, int(kYtPlaceCount) - 1);
    const bool top = place == kYtTopRight || place == kYtTopLeft || place == kYtTopMiddle;
    const bool bottom = place == kYtBottomRight || place == kYtBottomLeft || place == kYtBottomMiddle;
    const int align = place == kYtTopLeft || place == kYtBottomLeft ? -1 : place == kYtTopRight || place == kYtBottomRight ? 1 : 0;
    const float x = align < 0 ? m : align > 0 ? gfx::W - m : gfx::W * 0.5f;
    float y = top ? m : bottom ? gfx::H - m - size * 1.15f : (gfx::H - size * 1.15f) * 0.5f;
    // Over the engine's own watermark, which keeps the bottom-left corner.
    if (place == kYtBottomLeft && s.watermark && !s.hideHud && !showcaseNotesAlone()) y -= 26;
    const Color c = fade(WHITE, clampv(s.ytWatermarkAlpha, 0.1f, 1.0f));
    i18n::Untranslated asIs;  // the player's words as they typed them
    const PsychUi& ui = psychUi();
    if (place == kYtBouncing) {
        // Across the screen and off its edges, a new colour at each bounce
        // (the mm2oe3s showcase's floating text, as a DVD player's logo),
        // worked out from the song's time: a video made in Render mode moves
        // as the song plays, and a pause stops it.
        const bool own = psych_ && ui.active() && ui.font();
        const float w = own ? ui.textWidth(s.ytWatermarkText, size) : gfx::measure(FontId::Ui, s.ytWatermarkText, size).x;
        const double rx = std::max(1.0, double(gfx::W - w - 2 * m)), ry = std::max(1.0, double(gfx::H - size * 1.15f - 2 * m));
        const double t = std::max(0.0, songMs_ + 60000.0) / 1000.0;  // from before the countdown
        const double px = t * 150.0 + rx * 0.37, py = t * 110.0 + ry * 0.61;  // starting away from the corners
        auto tri = [](double p, double r) {
            const double q = std::fmod(p, 2 * r);
            return q <= r ? q : 2 * r - q;
        };
        static const Color kBounce[] = {{255, 255, 255, 255}, {90, 220, 255, 255}, {255, 100, 205, 255}, {255, 222, 70, 255},
                                        {120, 255, 130, 255}, {255, 150, 70, 255},  {175, 130, 255, 255}, {255, 95, 95, 255}};
        const long long bounces = (long long)(px / rx) + (long long)(py / ry);
        const Color bc = fade(kBounce[size_t(bounces % 8)], c.a / 255.0f);
        const float bx = float(m + tri(px, rx)), by = float(m + tri(py, ry));
        if (own) ui.text(s.ytWatermarkText, bx, by, size, bc, -1, std::max(1.0f, size / 16.0f));
        else gfx::text(FontId::Ui, s.ytWatermarkText, bx, by, size, bc, Align::Left, std::max(1.2f, size / 14.0f));
        return;
    }
    if (psych_ && ui.active() && ui.font()) {
        ui.text(s.ytWatermarkText, x, y, size, c, align, std::max(1.0f, size / 16.0f));
    } else {
        gfx::text(FontId::Ui, s.ytWatermarkText, x, y, size, c, align < 0 ? Align::Left : align > 0 ? Align::Right : Align::Center,
                  std::max(1.2f, size / 14.0f));
    }
}

// Issue #36: an AutoChart chart says so in the middle of the screen, the
// whole song, whatever the options: nobody charted it, and the people who
// chart songs by hand get no credit from it.
void PlayState::drawShameWatermark() {
    if (!chart_.autoCharted) return;
    const float cx = gfx::W * 0.5f, cy = gfx::H * 0.5f;
    const Color red{255, 70, 70, 255};
    gfx::text(FontId::Title, "AUTOCHARTED", cx, cy - 58, 84, fade(red, 0.34f), Align::Center, 3.0f);
    gfx::text(FontId::Ui, "Nobody charted this song: a machine guessed it from the audio.", cx, cy + 34, 26, fade(WHITE, 0.4f),
              Align::Center, 1.5f);
    gfx::text(FontId::Ui, "Charters spend hours on every note. Play their charts.", cx, cy + 66, 22, fade(WHITE, 0.34f), Align::Center,
              1.5f);
}

void PlayState::drawDead() {
    App& a = app();
    const float t = float(a.now - deadAt_);
    DrawRectangleRec(gfx::visibleRect(), fade(Color{20, 0, 6, 255}, std::min(0.85f, t * 1.2f)));
    const float al = saturate(t * 1.5f - 0.3f);
    gfx::glowText(FontId::Title, "GAME OVER", gfx::W / 2, 220, 72, fade(Color{255, 80, 90, 255}, al),
                  Color{255, 40, 60, 255});
    const char* keys = req_.mp ? (a.touchMode ? "OK or BACK: back to the room" : "ENTER or ESC: back to the room")  // issue #206
                       : a.touchMode ? "OK retry      BACK leave"
                                     : "ENTER retry      ESC leave";
    gfx::text(FontId::Ui, keys, gfx::W / 2, 360, 34, fade(kIvory, al), Align::Center, 2.0f);
}

// ------------------------------------------------------------ Show Info --

// Options > Show Info (issue #220): H-Slice's line of what the game is doing,
// in the game's own terms. Side 0 is the opponent's, 1 yours.
std::vector<std::string> PlayState::showInfoLines(int mode) const {
    App& a = app();
    std::vector<std::string> out;
    auto num = [](double v, int decimals) {
        if (std::fabs(v) >= 1e15) return std::string(TextFormat("%.6g", v));  // 10^24 BPM: 1e+24, not 25 digits
        std::string t = TextFormat("%.*f", decimals, v);
        const size_t dot = t.find('.'), end = dot == std::string::npos ? t.size() : dot;
        for (int i = int(end) - 3; i > (t[0] == '-' ? 1 : 0); i -= 3) t.insert(size_t(i), ",");
        return t;
    };
    // "[a,b,c,d] [e,f,g,h]": each receptor's value, the opponent's then yours.
    auto lanes = [&](const std::function<long long(int side, int lane)>& value) {
        std::string t;
        for (int side = 0; side < 2; ++side) {
            t += side ? " [" : "[";
            for (int l = 0, n = std::min(chart_.keysOf(side), kMaxKeys); l < n; ++l) t += (l ? "," : "") + std::to_string(value(side, l));
            t += "]";
        }
        return t;
    };
    const double ms = std::max(0.0, songMs_);
    switch (mode) {
        case kShowInfoSplashes: {
            out.push_back("Splashes: " + lanes([&](int side, int lane) {
                              long long n = 0;
                              for (const LiveSplash& sp : splashes_) n += sp.side == side && sp.lane == lane;
                              return n;
                          }));
            out.push_back("Hold splashes: " + lanes([&](int side, int lane) { return holdCovers_[side][lane].on ? 1LL : 0LL; }) +
                          " - Sparks: " + num(double(fx_.size()), 0));
            break;
        }
        case kShowInfoSpawn: {
            // Each note comes on screen this long before its hit (the
            // notes' reach, as drawLanes looks ahead).
            const double pxPerMs = 0.45 * scrollSpeed() / rate_;
            const double reach = (gfx::H * 1.5 + noteSize()) / std::max(1e-9, pxPerMs);
            out.push_back("Speed: " + std::string(TextFormat("%.3f", scrollSpeed())) + " / Time: " + num(reach, 1) +
                          " ms / Rendered: " + fmtThousands(rendered_) + " / Skipped: " + fmtThousands(skippedNow_));
            break;
        }
        case kShowInfoVideo: {
            std::string t = "This frame: " + num((nowSec() - infoFrameStart_) * 1000.0, 1) + " ms / Last frame: " +
                            num(infoFrameGap_ * 1000.0, 1) + " ms / Frames: " + num(double(infoFrames_), 0);
            if (rendering_) t += " - Video frame: " + num(double(a.renderer.frames()), 0);
            out.push_back(t);
            break;
        }
        case kShowInfoNotes: {
            out.push_back("Notes drawn: " + num(drawnNotes_, 0) + " of " + num(candidateNotes_, 0) + " / Size: " + num(noteSize(), 1) +
                          " px / Gap: " + num(noteGap_, 0) + " px");
            out.push_back("Receptors X: " + lanes([&](int side, int lane) { return std::lround(strumCenter(side, lane).x); }));
            break;
        }
        case kShowInfoStrums:
            // 0 still, 1 pressed (your keys), 2 lit by a hit.
            out.push_back("Strums: " + lanes([&](int side, int lane) {
                              if (confirmGlow(side, lane) > 0) return 2LL;
                              return side == 1 && heldCount_[lane] > 0 ? 1LL : 0LL;
                          }));
            break;
        case kShowInfoSong: {
            const double beat = chart_.beatAt(songMs_);
            // A chart without sections past 2^63 beats (10^24 BPM): the cast held in range.
            const long long section = chart_.hasSections() ? (long long)std::max<int64_t>(-1, lastSection_)
                                                           : (long long)std::clamp(std::floor(beat / 4.0), -1.0, 9.0e18);
            // Past 2^53 (the far clock) the beat as near as a double holds it.
            const auto tick = [](int64_t c, double at) {
                return c < kFarClock ? std::to_string((long long)c + 1) : std::string(TextFormat("%.15g", std::floor(at) + 1));
            };
            out.push_back("BPM: " + num(chart_.bpmAt(ms), 2) + " / Section: " + std::to_string(section + 1) + " / Beat: " +
                          tick(lastBeat_, beat) + " / Step: " + tick(lastStep_, beat * 4.0));
            out.push_back("Beat: " + std::string(TextFormat(std::fabs(beat) >= 1e15 ? "%.6g" : "%.6f", beat)) + " / In the beat: " +
                          std::string(TextFormat("%.6f", beat - std::floor(beat))));
            break;
        }
        case kShowInfoSync: {
            const Mixer& m = a.mixer;
            if (m.offline())  // Render Mode: the clock is the sound mixed so far
                out.push_back("Desync: 0.0 ms - Sync Count: 0 (the video's sound is mixed with its frames)");
            else
                out.push_back("Desync: " + std::string(TextFormat("%+.1f", m.clockDrift() * 1000.0)) + " ms - Sync Count: " +
                              num(double(m.clockResyncs()), 0) + (m.waitingForAudio() ? " - waiting for the sound" : ""));
            out.push_back("Sound: " + num(m.rawTime() * 1000.0, 1) + " ms / Song: " + num(songMs_, 1) + " ms / Rate: " +
                          TextFormat("%.2f", rate_) + "x");
            break;
        }
        case kShowInfoDebug:
        case kShowInfoEvery: {
            // Debug Info: one page at a time; Every Info: all of them.
            for (int page = 0; page < kInfoPages; ++page) {
                if (mode == kShowInfoDebug && page != infoPage_) continue;
                std::string t = "(" + std::to_string(page + 1) + "/" + std::to_string(kInfoPages) + ") ";
                switch (page) {
                    case 0:
                        t += "Pop-ups: " + num(double(popups_.size()), 0) + " of " + num(double(kMaxPopups), 0) + " / Budget: " +
                             TextFormat("%.1f", popupBudget_);
                        break;
                    case 1:
                        t += "Update: " + std::string(TextFormat("%.2f", a.updateMs)) + " ms / Draw: " + TextFormat("%.2f", a.drawMs) +
                             " ms / Worst: " + TextFormat("%.1f", a.worstFrameMs) + " ms / " + std::to_string(int(a.fps + 0.5f)) + " FPS";
                        break;
                    case 2:
                        t += std::string("Notes: ") + noteRaster_.name();
                        if (noteRaster_.cpu())
                            t += " / " + num(noteRaster_.lastNotes(), 0) + " drawn / " + TextFormat("%.2f", double(noteRaster_.lastPixels()) / 1e6) +
                                 " Mpx / " + TextFormat("%.2f", noteRaster_.lastMs()) + " ms";
                        break;
                    case 3:
                        t += "Judged: " + session_.judged().shown() + " / Combo: " + session_.combo.shown() + " / Misses: " +
                             session_.misses.shown() + " / Opponent: " + session_.opponentHits.shown();
                        break;
                    default:
                        t += "Scripts: " + std::to_string(scripts_ ? scripts_->count() : 0) + " / Events: " + num(double(eventIdx_), 0) + " of " +
                             num(double(chart_.events.size()), 0) + " / Splash sheets: " + num(double(splashSheets_.size()), 0);
                        break;
                }
                out.push_back(t);
            }
            if (mode == kShowInfoEvery)  // and every other info before them
                for (int m = kShowInfoSplashes; m <= kShowInfoSync; ++m) {
                    std::vector<std::string> more = showInfoLines(m);
                    out.insert(out.end() - kInfoPages, more.begin(), more.end());
                }
            break;
        }
        default:
            break;
    }
    return out;
}

// H-Slice's infoTxt: vcr.ttf 32, centred, over the health bar (under it in
// downscroll), growing away from it a line at a time; past the rendered
// notes' line and H-Slice's notes per second when they are there.
void PlayState::drawShowInfo(float top, float bottom) {
    const Settings& s = app().settings;
    if (s.showInfo <= kShowInfoNone || s.showInfo >= kShowInfoCount) return;
    const std::vector<std::string> lines = showInfoLines(s.showInfo);
    if (lines.empty()) return;
    const PsychUi& ui = psychUi();
    const bool psychText = ui.active() && ui.font();
    const bool every = s.showInfo == kShowInfoEvery;
    const float most = psychText ? (every ? 20.0f : 32.0f) : (every ? 18.0f : 26.0f);
    const float lh = psychText ? ui.lineHeight(most) : most + 4.0f;
    const float h = lh * float(lines.size());
    float y = s.downscroll ? bottom + 4.0f : top - 4.0f - h;
    y = std::clamp(y, 4.0f, std::max(4.0f, gfx::H - 4.0f - h));
    for (const std::string& line : lines) {
        // Smaller when it grows wider than the screen.
        const float w = psychText ? ui.textWidth(line, most) : gfx::measure(FontId::Ui, line, most).x;
        const float size = w > gfx::W - 16.0f ? most * (gfx::W - 16.0f) / w : most;
        if (!psychText || !ui.text(line, gfx::W * 0.5f, y + (most - size) * 0.5f, size, WHITE, 0, 1.25f))
            gfx::text(FontId::Ui, line, gfx::W * 0.5f, y + (most - size) * 0.5f, size, kIvory, Align::Center, 2.0f);
        y += lh;
    }
}

void PlayState::drawDebugOverlay() {
    App& a = app();
    std::vector<std::pair<std::string, std::string>> rows;
    auto num = [](double v) {
        std::string s = TextFormat("%.0f", v);
        for (int i = int(s.size()) - 3; i > (s[0] == '-' ? 1 : 0); i -= 3) s.insert(size_t(i), ",");
        return s;
    };
    const double bpmNow = chart_.bpmAt(std::max(0.0, songMs_)), beatNow = chart_.beatAt(songMs_);
    const auto big = [](double v, const char* small) { return std::string(TextFormat(std::fabs(v) >= 1e15 ? "%.6g" : small, v)); };
    rows.push_back({"CHART", chart_.title + " - " + chart_.difficulty + TextFormat("  |  %dK  |  speed %.2f  |  BPM ", chart_.keys, scrollSpeed()) +
                                 big(bpmNow, "%.1f")});
    rows.push_back({"", "notes P " + chart_.playerNotes.shown() + "  O " + chart_.opponentNotes.shown() + "  (in the file " +
                            chart_.rawNoteCount.shown() + ")  sections " + num(double(chart_.sectionCount()))});
    rows.push_back({"CLOCK", TextFormat("%.3f s / %.1f s  |  beat ", songMs_ / 1000.0, chart_.lengthMs / 1000.0) + big(beatNow, "%.2f") + "  |  step " +
                                 big(clockShown(lastStep_, beatNow * 4.0), "%.0f") +
                                 TextFormat("  |  section %lld  |  rate %.2fx", static_cast<long long>(lastSection_), rate_)});
    auto track = [](const char* name, const PcmPtr& p) -> std::string {
        if (!p) return "";
        if (!p->stream) return std::string(name) + TextFormat(" whole %.0f MB", double(p->data.size()) * 2 / 1048576.0);
        const PcmStream& s = *p->stream;
        const double mb = double(s.inMemory.load()) * PcmStream::kBlockFrames * s.channels * 2 / 1048576.0;
        return std::string(name) + TextFormat(" %s %zu/%zu blocks (%.0f MB)", s.windowed ? "window" : "streamed", s.inMemory.load(), s.blocks, mb);
    };
    std::string audio = track("inst", prep_.inst);
    for (const auto& [n, p] : {std::pair<const char*, const PcmPtr*>{"voices", &prep_.voiceP}, {"opponent", &prep_.voiceO}}) {
        const std::string t = track(n, *p);
        if (!t.empty()) audio += (audio.empty() ? "" : "  |  ") + t;
    }
    rows.push_back({"AUDIO", (audio.empty() ? std::string("none") : audio) + (a.mixer.waitingForAudio() ? "  |  WAITING" : "")});
    rows.push_back({"NOTES", "drawn " + num(drawnNotes_) + " of " + num(candidateNotes_) +
                                 TextFormat("  |  gap %.0f px (%s)", noteGap_, a.settings.noteDetail ? "Full" : "Adaptive")});
    rows.push_back({"", std::string("renderer ") + noteRaster_.name() +
                            (noteRaster_.cpu() ? TextFormat("  |  %d notes, %.2f Mpx, %.2f ms", noteRaster_.lastNotes(),
                                                            double(noteRaster_.lastPixels()) / 1e6, noteRaster_.lastMs())
                                               : "")});
    rows.push_back({"", "judged " + session_.judged().shown() + "  combo " + session_.combo.shown() + "  misses " +
                            session_.misses.shown() + "  opponent " + session_.opponentHits.shown() + "  NPS " +
                            nps_.shown()});
    rows.push_back({"FRAME", TextFormat("%d fps  |  update %.2f ms  |  draw %.2f ms  |  worst %.1f ms", int(a.fps + 0.5f), a.updateMs,
                                        a.drawMs, a.worstFrameMs)});
    if (scripts_) rows.push_back({"SCRIPTS", TextFormat("%zu loaded  |  note callbacks %s", scripts_->count(),
                                                         a.settings.luaNoteCallbacks ? "on" : "off")});
    const float x = 14, w = 900, lh = 19;
    const float y0 = gfx::H - 16 - lh * float(rows.size());
    DrawRectangleRec({x - 8, y0 - 8, w, lh * float(rows.size()) + 12}, fade(BLACK, 0.72f));
    for (size_t i = 0; i < rows.size(); ++i) {
        const float y = y0 + lh * float(i);
        if (!rows[i].first.empty()) gfx::text(FontId::Ui, rows[i].first, x, y, 16, Color{255, 210, 90, 255}, Align::Left, 1.0f);
        gfx::text(FontId::Ui, rows[i].second, x + 74, y, 16, WHITE, Align::Left, 1.0f);
    }
}

void PlayState::drawDebugLog() {
    const double now = app().now;
    float y = 8;
    for (const DebugLine& d : debug_) {
        const float al = float(clampv(8.0 - (now - d.t), 0.0, 1.0));
        gfx::text(FontId::Ui, d.text, 10, y, 18, fade(d.c, al), Align::Left, 1.5f);
        y += 20;
    }
}

void PlayState::drawLoading() {
    App& a = app();
    const double now = a.now;
    gfx::beginCanvas();
    drawMenuBackground(now, entry_ ? entry_->color : 0x8C6CFF, 0);
    if (phase_ == Phase::Error) {
        gfx::text(FontId::Title, "THIS SONG WON'T PLAY", gfx::W / 2, 230, 50, kMissColor, Align::Center, 2.0f);
        gfx::text(FontId::Ui, error_, gfx::W / 2, 330, 28, kIvory, Align::Center, 1.5f);
        gfx::text(FontId::Ui, a.touchMode ? "OK return" : "ENTER return", gfx::W / 2, 420, 26, fade(kIvory, 0.7f), Align::Center);
    } else {
        for (int i = 0; i < 4; ++i) {
            const float ang = float(now) * 2.5f + i * 1.5707963f;
            gfx::drawNote(i, {640 + std::cos(ang) * 70, 300 + std::sin(ang) * 70}, 56);
        }
        const std::string title = entry_ ? entry_->title : "";
        gfx::text(FontId::Title, "Loading " + title + "...", gfx::W / 2, 420, 40, kGold, Align::Center, 2.0f);
        // A chart listing trillions of notes, read run by run (issue #228):
        // how far, and whether its notes are being checked (the first time).
        double part = 0;
        bool checking = false;
        if (ghxListedProgress(part, checking)) {
            const char* what = checking ? i18n::trf("Checking the chart's notes (the first time only): %d%%")
                                        : i18n::trf("Reading the chart: %d%%");
            gfx::text(FontId::Ui, TextFormat(what, int(part * 100.0)), gfx::W / 2, 372, 26, fade(kIvory, 0.85f), Align::Center);
        }
        // Options > Loading tips: the game's, and the song's mod's own (its
        // data/funnyTips.txt, as Threadripper Lite's), a new one every 3 s
        // from a different one each time.
        static const char* tips[] = {"Hold the note until its trail ends.", "Calibrate your audio offset in Options.",
                                     "Botplay and playback rate live under TAB in Freeplay.",
                                     "Psych Engine mods go in the mods folder, scripts and all.",
                                     "CTRL+M opens the media player, in a menu or in a song.",
                                     "Press F in Options to search for any setting.",
                                     "Game Modifiers can be changed from the pause menu.",
                                     "A chart split into parts? Options: Play split charts together.",
                                     "Rating names: Psych's, ranks, letters or your own lists, in Options.",
                                     "Too loud? Options: Limit the song's sound.",
                                     "Play with friends: Multiplayer is on the main menu, voice chat too.",
                                     "Render Mode turns a song into a video, frame by frame.",
                                     "Every chart can be saved as .ghx, every note listed.",
                                     "Mods can stay zipped: the game reads inside them."};
        const size_t own = std::size(tips), count = a.settings.loadingTips ? own + modTips_.size() : 0;
        if (count) {
            const size_t ti = (size_t(tipSeed_) + size_t((now - loadStart_) / 3.0)) % count;
            const bool fromMod = ti >= own;
            const std::string tip = fromMod ? modTips_[ti - own] : std::string(i18n::tr(tips[ti]));
            i18n::Untranslated asIs;  // translated already (a mod's as it wrote it)
            const auto lines =
                wrapHud(tip, gfx::W - 120.0f, [](const std::string& t) { return gfx::measure(FontId::Ui, t, 26).x; });
            for (size_t i = 0; i < lines.size() && i < 3; ++i)
                gfx::text(FontId::Ui, lines[i], gfx::W / 2, 480 + float(i) * 32, 26, fade(kIvory, 0.8f), Align::Center);
        }
    }
    gfx::endCanvas();
}

std::unique_ptr<State> makePlay(const PlayRequest& req) { return std::make_unique<PlayState>(req); }

}  // namespace gh
