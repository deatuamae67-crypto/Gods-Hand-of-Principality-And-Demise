// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

// Chart editor (Freeplay: 7). A Psych / JS Engine style grid: an event lane,
// the opponent's lanes, then the player's, time flowing down past a fixed
// line; tabs on the right edit the song, the section under the line, the
// selected notes, the events and playback. Saves legacy/Psych 0.x JSON that
// this game, Psych Engine and JS Engine all read.
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <future>
#include <map>
#include <memory>
#include <numeric>
#include <random>

#include "app.hpp"
#include "audio_decode.hpp"
#include "chart_binary.hpp"
#include "chart_stream.hpp"
#include "count_charts.hpp"
#include "flp_import.hpp"
#include "common.hpp"
#include "editor_ui.hpp"
#include "keys.hpp"
#include "gfx.hpp"
#include "i18n.hpp"
#include "raylib.h"
#include "scene.hpp"
#include "state_play.hpp"

namespace gh {

namespace {
namespace fs = std::filesystem;
using gfx::Align;
using gfx::FontId;
using namespace edui;

fs::path toPath(const std::string& s) { return fs::path(std::u8string(s.begin(), s.end())); }
std::string pathStr(const fs::path& p) {
    auto s = p.u8string();
    return std::string(s.begin(), s.end());
}

const char* kBaseNoteTypes[] = {"", "Alt Animation", "Hurt Note", "GF Sing", "No Animation", "Hey!"};
const int kSnaps[] = {4, 8, 12, 16, 24, 32, 48, 64, 96, 192};
const std::string kNoType;

// Song tab, "Save as": what a save writes (issue #22); a count chart (.ghn,
// issue #36) holds each stack as one note with its count.
// "Compressed JSON" is JS Engine's "Save Compressed": the same JSON with no
// spaces or line breaks (Json.stringify without indent), any engine reads it.
enum SaveFormat { kSaveJson = 0, kSaveGhc = 1, kSaveBoth = 2, kSaveGhn = 3, kSaveJsonCompressed = 4 };
// A JSON writes every note out as text (about 30 bytes each) and is built in
// memory: more than this many notes are saved as .ghc, .ghb or .ghn, which
// hold any number of them.
constexpr uint64_t kMaxJsonNotes = uint64_t(1) << 31;

// JSON with the spaces and line breaks between its tokens taken out (strings kept as they are).
std::string minifyJson(const std::string& in) {
    std::string out;
    out.reserve(in.size());
    bool str = false, esc = false;
    for (char c : in) {
        if (str) {
            out += c;
            if (esc) esc = false;
            else if (c == '\\') esc = true;
            else if (c == '"') str = false;
        } else if (c == '"') {
            str = true;
            out += c;
        } else if (c != ' ' && c != '\n' && c != '\r' && c != '\t') {
            out += c;
        }
    }
    return out;
}
// Built-in events (Psych Engine and JS Engine), with what their values do.
struct EventInfo {
    const char* name;
    const char* help;
};
const EventInfo kEvents[] = {
    {"Hey!", "Value 1: BF, GF or empty for both. Value 2: seconds (default 0.6)."},
    {"Set GF Speed", "Value 1: beats per head bop (1 normal, 2 half speed...)."},
    {"Add Camera Zoom", "Value 1: game zoom to add (0.015). Value 2: HUD zoom to add (0.03)."},
    {"Set Camera Zoom", "Value 1: new default zoom ('default' or empty: the stage's)."},
    {"Tween Camera Zoom", "Value 1: zoom ('default' or empty: the stage's). Value 2: 'seconds, ease'."},
    {"Camera Bopping", "Value 1: beats between bops (4). Value 2: strength (1)."},
    {"Enable Camera Bop", "The camera bops on beats from here on."},
    {"Disable Camera Bop", "The camera stops bopping and returns to its zoom."},
    {"Camera Twist", "Value 1: strength. Value 2: 0 stops the twist, anything else starts it."},
    {"Camera Follow Pos", "Value 1: X, Value 2: Y. Both empty: back to following the singer."},
    {"Screen Shake", "Values 1 (camera) and 2 (HUD): 'seconds, strength', e.g. '1, 0.05'."},
    {"Play Animation", "Value 1: animation. Value 2: BF, GF or Dad (default Dad)."},
    {"Alt Idle Animation", "Value 1: BF, GF or Dad. Value 2: idle suffix, e.g. -alt."},
    {"Change Character", "Value 1: BF, GF or Dad. Value 2: the new character's name."},
    {"Change Scroll Speed", "Value 1: speed multiplier (1). Value 2: seconds to get there."},
    {"Change Note Multiplier", "Value 1: notes counted per hit. Value 2: 1 opponent, 2 player, empty both."},
    {"Fake Song Length", "Value 1: seconds shown on the time bar (empty: the real length). Value 2: 'true' to tween."},
    {"Change Song Name", "Value 1: name on the time bar (empty: the real one)."},
    {"Credits Popup", "Value 1: title (empty: the song). Value 2: composer(s)."},
    {"Popup", "Value 1: title. Value 2: message. The song waits until it is closed."},
    {"Popup (No Pause)", "Value 1: title. Value 2: message. The song keeps going."},
    {"Windows Notification", "Value 1: title. Value 2: message (shown in the game)."},
    {"Rainbow Eyesore", "Flashing colours until a step. Value 1: last step. Value 2: speed."},
    {"Enable Bot Energy", "The player can hold CTRL (BOT on touch) to let the bot play while energy lasts."},
    {"Disable Bot Energy", "Turns bot energy off."},
    {"Set Bot Energy Speeds", "Value 1: drain speed (1). Value 2: refill speed (1)."},
    {"Set Property", "Value 1: property (e.g. camGame.alpha). Value 2: new value."},
    {"Play Sound", "Value 1: sound file. Value 2: volume (1)."},
    {"Philly Glow", "Week 3 only. Value 1: 0 off, 1 on, 2 new colour."},
    {"Kill Henchmen", "Week 4 only."},
    {"BG Freaks Expression", "Week 6 (school stage) only."},
    {"Trigger BG Ghouls", "Week 6 (evil school stage) only."},
    {"Dadbattle Spotlight", "Week 1 only. Value 1: 0/1 off/on, 2 Dad, 3 BF."},
};

// 24 bytes, copied as plain memory: charts of many millions of notes stay
// light to keep, draw and undo.
struct EdNote {
    double t = 0;
    double len = 0;
    // The notes stacked here, each one a note (written back that many times):
    // up to 4,294,967,295 in the note itself; 0 for more, the editor's
    // bigStacks_[big] then holding how many (any number: issue #36).
    uint32_t stack = 1;
    uint32_t big = 0;
    uint16_t type = 0;   // the editor's note type list (0: a normal note)
    uint16_t col = 0;    // 0..K-1 opponent, K..2K-1 player
    bool sel = false;
};

struct EdSection {
    bool mustHit = true, altAnim = false, gf = false;
    double bpm = 120, beats = 4;
};

// The editor's values have no top (issue #36: spam, scroll speed, BPM...): only
// what keeps them a number the chart can hold.
constexpr double kNoTop = 1e15;

bool writeWav(const std::string& path, const Pcm& p) { return writeWavFile(path, p); }



// Immediate-mode widgets for the side panel (canvas coordinates).

}  // namespace

class ChartEditorState : public State {
public:
    void presence(discord::Activity& a) const override {
        a.details = "Charting";
        a.state = title_.empty() ? std::string() : title_ + (diff_.empty() ? "" : " [" + diff_ + "]");
    }
    ChartEditorState(std::string songId, std::string diff) : songId_(std::move(songId)), diff_(std::move(diff)) {
        const Settings& s = app().settings;
        previewMode_ = s.editorPreview;
        previewDown_ = s.editorPreviewDown;
        previewRect_ = {s.editorPreviewBox[0], s.editorPreviewBox[1], s.editorPreviewBox[2], s.editorPreviewBox[3]};
        clampPreview();
    }
    ~ChartEditorState() override {
        full_.reset();
        if (fullRt_.id && IsWindowReady()) UnloadRenderTexture(fullRt_);
    }

    void enter() override {
        App& a = app();
        a.stopMenuMusic();
        a.mixer.stop();
        entry_ = a.library.find(songId_);
        if (!entry_) {
            error_ = "song not found";
            return;
        }
        const SongEntry copy = *entry_;
        const std::string d = diff_;
        job_ = std::async(std::launch::async, [copy, d] { return app().library.prepare(copy, d, false); });
    }

    bool wantsMenuMusic() const override { return false; }
    // - and = change the playback speed here; every key while typing.
    bool keyReserved(int key) const override { return typing_ || key == KEY_MINUS || key == KEY_EQUAL; }
    TouchLayout touchLayout() const override {
        TouchLayout t;
        t.pad = false;
        if (loaded_ && error_.empty())
            t.keys = {{"PLAY", KEY_SPACE}, {"SAVE", KEY_F2}, {"UNDO", KEY_F3}, {"BACK", KEY_ESCAPE}};
        return t;
    }

    void update(double dt) override {
        App& a = app();
        Input& in = a.input;
        if (job_.valid() && audioOnly_) {  // Reload audio: the editor goes on meanwhile
            if (job_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
                Prepared p = job_.get();
                audioOnly_ = false;
                if (p.ok) {
                    inst_ = p.inst;
                    voiceP_ = p.voiceP;
                    voiceO_ = p.voiceO;
                    a.mixer.setTracks(inst_, voiceP_, voiceO_);
                    applyVolumes();
                    flash("Audio reloaded");
                } else {
                    flash("Audio: " + p.error);
                }
            }
        } else if (job_.valid()) {
            if (job_.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
            Prepared p = job_.get();
            if (!p.ok) error_ = p.error.empty() ? "cannot load the chart" : p.error;
            else load(p);
        }
        if (!error_.empty() || !loaded_) {
            if (in.back() || in.accept()) a.change(makeFreeplay());
            if (!error_.empty() && !a.autoRun.editorExport.empty()) a.quit = true;
            return;
        }
        if (!a.autoRun.editorExport.empty()) {  // testing: write the chart and quit
            Count listed;
            for (const EdNote& n : notes_) addStackTo(n, listed);
            if (listed > Count(kMaxJsonNotes)) std::fprintf(stderr, "%s notes: more than a JSON is written with\n", listed.shown().c_str());
            else std::ofstream(toPath(a.autoRun.editorExport), std::ios::binary) << buildJson(eventsInChart());
            a.quit = true;
            return;
        }
        // SNIFF in the editor: FL Studio projects or scores dropped on the
        // window - several at once (a chart split over 1.flp, 2.flp, ...) make one chart.
        if (IsFileDropped()) {
            FilePathList dropped = LoadDroppedFiles();
            std::vector<std::string> fl;
            for (unsigned i = 0; i < dropped.count; ++i) {
                const std::string f = dropped.paths[i];
                if (isSniffFile(f)) fl.push_back(f);
            }
            UnloadDroppedFiles(dropped);
            if (!fl.empty()) importFlpFiles(fl);
        }
        if (flpPicking_) {  // a phone's file manager, answering
            int count = 0;
            const platform::Import st = platform::importStatus(&count);
            if (st == platform::Import::Done || st == platform::Import::Nothing) {
                flpPicking_ = false;
                platform::resetImport();
                if (st == platform::Import::Done) pendingFlp_ = platform::pickedFiles();
            }
        }
        if (!pendingFlp_.empty()) {  // chosen in the FL Studio panel
            std::vector<std::string> fl;
            for (const std::string& f : pendingFlp_)
                if (isSniffFile(f)) fl.push_back(f);
            pendingFlp_.clear();
            if (!fl.empty()) importFlpFiles(fl);
        }
        ui_.in = &in;
        ui_.mouse = gfx::toCanvas(GetMousePosition());
        ui_.click = in.mousePressed(MOUSE_BUTTON_LEFT) && !(a.touchMode && a.touch.covers(GetMousePosition()));
        ui_.rclick = in.mousePressed(MOUSE_BUTTON_RIGHT);
        ui_.wheel = in.wheel();
        ui_.used = false;
        typing_ = !ui_.focus.empty();
        const bool ctrl = in.isDown(KEY_LEFT_CONTROL) || in.isDown(KEY_RIGHT_CONTROL);
        const bool shift = in.isDown(KEY_LEFT_SHIFT) || in.isDown(KEY_RIGHT_SHIFT);

        // Playback
        if (playing_) {
            const double t = a.mixer.time(a.now) * 1000.0;
            tickSounds(lastT_, t);
            lastT_ = t;
            cur_ = t;
            if (a.mixer.ended() || cur_ > songLength() + 2000) stopPlay();
        }
        updateFullPreview(dt);
        if (typing_) {
            if (in.pressed(KEY_ESCAPE)) ui_.focus.clear();
            return;  // keys go to the text field (the panel still runs in draw)
        }
        if (in.pressed(KEY_SPACE)) togglePlay();

        // Navigation (the wheel scrolls the grid unless it is over the panel;
        // with CTRL, a chart too wide for the screen sideways)
        const bool overPanel = ui_.mouse.x >= kPanelX - 10;
        float wheel = overPanel ? 0.0f : in.wheel();
        if (wheel != 0 && ctrl && wideGrid()) {
            scrollColumns(-wheel * 4.0f);
            wheel = 0;
        }
        {
            const Rectangle bar = laneBar();
            const bool onBar = wideGrid() && ui_.mouse.y >= bar.y - 6 && ui_.mouse.y <= bar.y + bar.height + 4 &&
                               ui_.mouse.x >= bar.x && ui_.mouse.x <= bar.x + bar.width;
            if (onBar && ui_.click) {
                laneDrag_ = true;
                ui_.click = false;
            }
            if (laneDrag_ && !IsMouseButtonDown(MOUSE_BUTTON_LEFT)) laneDrag_ = false;
            if (laneDrag_) {
                const float total = float(2 * keys_), shown = (viewR() - viewL()) / laneW();
                colScroll_ = (ui_.mouse.x - bar.x) / bar.width * total - shown * 0.5f;
            }
            scrollColumns(0);  // keeps it in range (the key count may have changed)
        }
        if (wheel != 0 || in.pressed(KEY_UP) || in.pressed(KEY_DOWN) || in.pressed(KEY_W) || in.pressed(KEY_S)) {
            if (!(ctrl && in.pressed(KEY_S))) {
                int steps = wheel != 0 ? -int(std::round(wheel)) : (in.pressed(KEY_UP) || in.pressed(KEY_W) ? -1 : 1);
                if (shift) steps *= 4;
                stepBy(steps);
            }
        }
        // A touchscreen's UP / DOWN held: on, a step at a time (issue #61).
        if (holdDir_ != 0) {
            if (!IsMouseButtonDown(MOUSE_BUTTON_LEFT)) holdDir_ = 0;
            else if (a.now >= holdNext_) {
                stepBy(holdDir_);
                holdNext_ = a.now + 0.07;
            }
        }
        const int jump = shift ? 4 : 1;  // SHIFT: four sections at a time
        if (in.pressed(KEY_A) && !ctrl) gotoSection(std::max(0, sectionAt(cur_) - jump));
        if (in.pressed(KEY_D) || in.pressed(KEY_PAGE_DOWN)) gotoSection(sectionAt(cur_) + jump);
        if (in.pressed(KEY_PAGE_UP)) gotoSection(sectionAt(cur_) - 1);
        if (in.pressed(KEY_HOME)) cur_ = 0;
        if (in.pressed(KEY_END)) cur_ = songLength();
        if (in.pressed(KEY_LEFT)) snapIdx_ = std::max(0, snapIdx_ - 1);
        if (in.pressed(KEY_RIGHT)) snapIdx_ = std::min(int(std::size(kSnaps)) - 1, snapIdx_ + 1);
        if (in.pressed(KEY_Z) && !ctrl) zoom_ = std::max(0.25f, zoom_ / 1.25f);
        if (in.pressed(KEY_X)) zoom_ = std::min(8.0f, zoom_ * 1.25f);

        // Editing
        if ((ctrl && in.pressed(KEY_Z)) || in.pressed(KEY_F3)) undo();
        if (ctrl && in.pressed(KEY_Y)) redo();
        if ((ctrl && in.pressed(KEY_S)) || in.pressed(KEY_F2)) save(false);
        if (ctrl && in.pressed(KEY_A)) selectSection();
        if (in.pressed(KEY_TAB)) {
            snapshot();
            EdSection& s = section(sectionAt(cur_));
            s.mustHit = !s.mustHit;
            dirty_ = statsDirty_ = true;
        }
        if (in.pressed(KEY_T)) {
            typeIdx_ = (typeIdx_ + 1) % int(noteTypes_.size());
            applyToSelection([&](EdNote& n) { n.type = typeId(noteTypes_[size_t(typeIdx_)]); });
        }
        if (in.pressed(KEY_Q) || in.pressed(KEY_E)) {
            const bool longer = in.pressed(KEY_E);
            applyToSelection([&](EdNote& n) {
                const double stepMs = 60000.0 / bpmAt(n.t) * snapBeats();
                n.len = std::max(0.0, n.len + (longer ? stepMs : -stepMs));
            });
        }
        if (in.pressed(KEY_LEFT_BRACKET) || in.pressed(KEY_RIGHT_BRACKET)) {
            double nb = section(sectionAt(cur_)).bpm + (in.pressed(KEY_RIGHT_BRACKET) ? 1 : -1) * (shift ? 0.1 : 1.0);
            setSectionBpm(sectionAt(cur_), nb);
        }
        if (in.pressed(KEY_MINUS)) { speed_ = std::max(0.1, std::round((speed_ - 0.1) * 10) / 10); dirty_ = statsDirty_ = true; edited(); }
        if (in.pressed(KEY_EQUAL)) { speed_ = std::min(10.0, std::round((speed_ + 0.1) * 10) / 10); dirty_ = statsDirty_ = true; edited(); }
        if (ctrl && in.pressed(KEY_C)) copySelectionOrSection();
        if (ctrl && in.pressed(KEY_X)) cutSelectionOrSection();
        if (ctrl && in.pressed(KEY_V)) paste();
        if (in.pressed(KEY_M)) mirror();
        if (in.pressed(KEY_DELETE)) {
            if (anySelected()) deleteSelection();
            else clearSection(true, false);
        }
        if (in.pressed(KEY_ENTER) || in.pressed(KEY_KP_ENTER)) {
            if (save(true)) return;
        }
        if (in.back() && !in.pressed(KEY_BACKSPACE)) {
            if (dirty_ && a.now - escAt_ > 2.0) {
                escAt_ = a.now;
                flash("Unsaved changes: ESC again to leave, Ctrl+S to save");
            } else {
                stopPlay();
                a.change(makeFreeplay());
                return;
            }
        }
    }

    void draw() override {
        App& a = app();
        gfx::beginCanvas();
        ClearBackground(Color{14, 10, 22, 255});
        DrawRectangleRec({0, 0, gfx::W, gfx::H}, Color{14, 10, 22, 255});
        if (!error_.empty()) {
            gfx::text(FontId::Ui, "Chart editor: " + error_, gfx::W / 2, gfx::H / 2 - 20, 28, gfx::rgb(0xFF8080), Align::Center);
            gfx::text(FontId::Ui, app().touchMode ? "BACK to leave" : "ESC back", gfx::W / 2, gfx::H / 2 + 24, 22,
                      gfx::fade(WHITE, 0.6f), Align::Center);
            gfx::endCanvas();
            return;
        }
        if (!loaded_) {
            gfx::text(FontId::Ui, "Loading chart...", gfx::W / 2, gfx::H / 2 - 14, 28, WHITE, Align::Center);
            gfx::endCanvas();
            return;
        }
        drawGrid();
        drawInfo();
        // The preview window takes the clicks on it (moving, resizing) from
        // the panel and the grid under it, and is drawn over them.
        const bool onPreview = previewMode_ != kPreviewOff && previewMouse();
        const bool click = ui_.click, rclick = ui_.rclick;
        const float wheel = ui_.wheel;
        if (onPreview) {
            ui_.click = ui_.rclick = false;
            ui_.wheel = 0;
        }
        drawPanel();  // also handles the panel's clicks (immediate mode)
        if (previewMode_ != kPreviewOff) drawPreviewWindow();
        ui_.overlays();  // the panel's open lists, over everything
        if (!ui_.used && !typing_ && !onPreview) handleGridMouse();
        ui_.click = click;
        ui_.rclick = rclick;
        ui_.wheel = wheel;
        if (a.now - flashAt_ < 3.0)
            gfx::text(FontId::Ui, flash_, kGridCenter, gfx::H - 40, 24,
                      gfx::fade(gfx::rgb(0xFFE08A), float(std::min(1.0, 3.0 - (a.now - flashAt_)))), Align::Center, 1.5f);
        gfx::endCanvas();
    }

private:
    static constexpr float kPanelX = 880, kGridCenter = 555;
    struct UndoStep {
        std::vector<EdNote> notes;  // all of them, or those from a to b
        std::vector<EdSection> sections;
        std::vector<psych::ChartEvent> events;
        double speed = 1;
        bool full = true;
        double a = 0, b = 0;
    };


    // --------------------------------------------------------- loading --
    void load(const Prepared& p) {
        const Chart& c = p.chart;
        keys_ = c.keys;
        speed_ = c.speed;
        title_ = c.title.empty() ? entry_->title : c.title;
        player_ = c.player.empty() ? "bf" : c.player;
        opponent_ = c.opponent.empty() ? "dad" : c.opponent;
        gf_ = c.gf;
        stage_ = c.stage;
        inst_ = p.inst;
        voiceP_ = p.voiceP;
        voiceO_ = p.voiceO;
        needsVoices_ = voiceP_ || voiceO_;
        const double audioMs = inst_ ? double(inst_->frames()) * 1000.0 / Mixer::kRate : 0.0;
        const double endMs = std::max({c.lengthMs + 4000.0, audioMs, 8000.0});
        if (!c.sections.empty()) {
            // The chart's own sections, lengths and tempos included.
            for (const SectionInfo& si : c.sections) {
                EdSection s;
                s.mustHit = si.mustHit;
                s.gf = si.gf;
                s.altAnim = si.alt;
                s.beats = si.beats > 0 ? si.beats : 4;
                s.bpm = si.bpm > 0 ? si.bpm : c.bpmAt(si.timeMs + 0.01);
                sections_.push_back(s);
            }
        } else {
            // Sections of 4 beats with the BPM in force at their start.
            double t = 0;
            while (t < endMs && sections_.size() < 200000) {
                EdSection s;
                s.bpm = c.bpmAt(t + 0.01);
                s.mustHit = c.focusAt(t + 1) == 1;
                sections_.push_back(s);
                t += 4 * 60000.0 / s.bpm;
            }
        }
        notes_.reserve(c.notes.size());
        std::vector<uint16_t> ids(c.noteTypes.size());
        for (size_t i = 0; i < ids.size(); ++i) ids[i] = typeId(c.noteTypes[i]);
        const uint16_t hurt = typeId("Hurt Note");
        bigStacks_.clear();
        bigLabels_.clear();
        compressedSpam_ = c.compressedSpam;
        for (const Note& n : c.notes) {
            EdNote e;
            e.t = n.time;
            e.col = uint16_t(n.side ? keys_ + n.lane : n.lane);
            e.len = n.length;
            e.type = n.type < ids.size() ? ids[n.type] : 0;
            if (e.type == 0 && n.kind == kMine) e.type = hurt;
            setStack(e, c.countOf(n));  // any number of notes (issue #36)
            notes_.push_back(e);
        }
        sortNotes();
        events_ = c.events;
        sortEvents();
        rebuildStarts();
        // Psych keeps events in events.json when the song has one: keep doing so.
        if (!entry_->dataDir.empty()) {
            std::error_code ec;
            for (const auto& f : fs::directory_iterator(toPath(entry_->dataDir), ec))
                if (equalsI(pathStr(f.path().filename()), "events.json")) eventsFile_ = pathStr(f.path());
        }
        scanNames(c);
        // Saved as it was found: a .ghc alone stays a .ghc (a chart of a
        // billion notes is not written out as JSON), a .ghc with its JSON
        // keeps both.
        saveFormat_ = kSaveJson;
        for (size_t i = 0; i < entry_->diffs.size() && i < entry_->chartPaths.size(); ++i)
            if (entry_->diffs[i] == diff_ && endsWithI(entry_->chartPaths[i], ".json")) {
                // A compressed JSON (JS Engine's "Save Compressed") stays compressed:
                // no line break in its first 64 KB.
                if (FILE* f = std::fopen(entry_->chartPaths[i].c_str(), "rb")) {
                    char buf[65536];
                    const size_t got = std::fread(buf, 1, sizeof buf, f);
                    std::fclose(f);
                    if (got > 64 && std::memchr(buf, '\n', got) == nullptr) saveFormat_ = kSaveJsonCompressed;
                }
            }
        for (size_t i = 0; i < entry_->diffs.size() && i < entry_->chartPaths.size(); ++i)
            if (entry_->diffs[i] == diff_ && endsWithI(entry_->chartPaths[i], kCountChartExt)) saveFormat_ = kSaveGhn;
        for (size_t i = 0; i < entry_->diffs.size() && i < entry_->chartPaths.size(); ++i)
            if (entry_->diffs[i] == diff_ && endsWithI(entry_->chartPaths[i], kBinaryChartExt)) {
                std::error_code ec;
                const std::string& g = entry_->chartPaths[i];
                saveFormat_ = fs::exists(toPath(g.substr(0, g.size() - std::strlen(kBinaryChartExt)) + ".json"), ec) ? kSaveBoth
                                                                                                                       : kSaveGhc;
            }
        // AutoChart's charts stay AutoChart's: saved as .ghac only (issue #36).
        autoCharted_ = c.autoCharted;
        if (autoCharted_) saveFormat_ = kSaveGhn;
        loaded_ = true;
        App& a = app();
        a.mixer.setTracks(inst_, voiceP_, voiceO_);
        a.mixer.setRate(1.0);
        if (entry_->builtin) flash("Built-in song: saving makes an editable copy in songs/");
        if (autoCharted_) flash("Made by AutoChart: it saves as .ghac only, which no other engine reads");
        else if (compressedSpam_) flash("Compressed spam (notes worth more than one): it saves as iutk .bin, its own format");
    }

    // Note types and events offered in the lists: the built-in ones, the
    // mod's custom_notetypes / custom_events, and whatever the chart uses.
    void scanNames(const Chart& c) {
        scene::Files files;
        std::vector<std::string> roots = entry_->assetRoots;
        if (roots.empty() && !entry_->modRoot.empty()) roots.push_back(entry_->modRoot);
        roots.push_back(app().base + "mods/");
        files.setRoots(roots);
        auto addUnique = [](std::vector<std::string>& v, const std::string& s) {
            if (std::find(v.begin(), v.end(), s) == v.end()) v.push_back(s);
        };
        auto stem = [](const std::string& path) {
            std::string n = pathStr(toPath(path).filename());
            const size_t dot = n.rfind('.');
            return dot == std::string::npos ? n : n.substr(0, dot);
        };
        for (const char* t : kBaseNoteTypes) addUnique(noteTypes_, t);
        for (const char* ext : {".lua", ".hx", ".txt"})
            for (const std::string& f : files.list("custom_notetypes", ext)) addUnique(noteTypes_, stem(f));
        for (const std::string& t : c.noteTypes) addUnique(noteTypes_, t);
        for (const EventInfo& e : kEvents) addUnique(eventNames_, e.name);
        for (const char* ext : {".lua", ".hx", ".txt"})
            for (const std::string& f : files.list("custom_events", ext)) {
                const std::string n = stem(f);
                addUnique(eventNames_, n);
                if (endsWithI(f, ".txt")) {
                    std::string text;
                    if (scene::readFile(f, text)) eventHelp_[n] = trim(text);
                }
            }
        for (const psych::ChartEvent& e : events_) addUnique(eventNames_, e.name);
    }

    // ------------------------------------------------------------ timing --
    void rebuildStarts() {
        starts_.assign(sections_.size() + 1, 0.0);
        beatStarts_.assign(sections_.size() + 1, 0.0);
        for (size_t i = 0; i < sections_.size(); ++i) {
            starts_[i + 1] = starts_[i] + sections_[i].beats * 60000.0 / sections_[i].bpm;
            beatStarts_[i + 1] = beatStarts_[i] + sections_[i].beats;
        }
    }
    EdSection& section(int i) {
        i = std::max(0, i);
        if (int(sections_.size()) <= i) {
            while (int(sections_.size()) <= i) {
                EdSection s = sections_.empty() ? EdSection{} : sections_.back();
                s.altAnim = s.gf = false;
                sections_.push_back(s);
            }
            rebuildStarts();
        }
        return sections_[size_t(i)];
    }
    double lastBpm() const { return sections_.empty() ? 120 : sections_.back().bpm; }
    double lastBeats() const { return sections_.empty() ? 4 : sections_.back().beats; }
    int sectionAt(double ms) {
        if (starts_.size() != sections_.size() + 1) rebuildStarts();
        if (ms < 0) return 0;
        const auto it = std::upper_bound(starts_.begin(), starts_.end(), ms);
        int i = int(it - starts_.begin()) - 1;
        if (i >= int(sections_.size())) i = int(sections_.size()) + int((ms - starts_.back()) / (lastBeats() * 60000.0 / lastBpm()));
        return std::max(0, i);
    }
    double sectionStart(int i) {
        if (starts_.size() != sections_.size() + 1) rebuildStarts();
        if (i < int(starts_.size())) return starts_[size_t(std::max(0, i))];
        return starts_.back() + (i - int(sections_.size())) * lastBeats() * 60000.0 / lastBpm();
    }
    double sectionBeatStart(int i) {
        if (i < int(beatStarts_.size())) return beatStarts_[size_t(std::max(0, i))];
        return beatStarts_.back() + (i - int(sections_.size())) * lastBeats();
    }
    double bpmAt(double ms) {
        const int s = sectionAt(ms);
        return s < int(sections_.size()) ? sections_[size_t(s)].bpm : lastBpm();
    }
    double beatAt(double ms) {
        const int s = sectionAt(ms);
        return sectionBeatStart(s) + (ms - sectionStart(s)) * bpmAt(ms) / 60000.0;
    }
    double msAtBeat(double beat) {
        if (beat <= 0) return beat * 60000.0 / bpmAt(0);
        int s;
        if (beat < beatStarts_.back()) s = int(std::upper_bound(beatStarts_.begin(), beatStarts_.end(), beat) - beatStarts_.begin()) - 1;
        else s = int(sections_.size()) + int((beat - beatStarts_.back()) / lastBeats());
        const double bpm = s < int(sections_.size()) ? sections_[size_t(s)].bpm : lastBpm();
        return sectionStart(s) + (beat - sectionBeatStart(s)) * 60000.0 / bpm;
    }
    double snapBeats() const { return 4.0 / kSnaps[snapIdx_]; }
    double snapBeat(double b) const { return std::round(b / snapBeats()) * snapBeats(); }
    double songLength() {
        double l = inst_ ? double(inst_->frames()) * 1000.0 / Mixer::kRate : 0.0;
        if (!notes_.empty()) l = std::max(l, notes_.back().t + notes_.back().len);
        return l;
    }
    void gotoSection(int s) {
        if (playing_) stopPlay();
        cur_ = sectionStart(std::max(0, s));
    }
    // A section's tempo; the following sections that shared the old one follow.
    void setSectionBpm(int s, double bpm) {
        bpm = clampv(bpm, 0.01, kNoTop);
        snapshot();
        const double old = section(s).bpm;
        for (size_t i = size_t(s); i < sections_.size() && std::fabs(sections_[i].bpm - old) < 1e-9; ++i) sections_[i].bpm = bpm;
        rebuildStarts();
        dirty_ = statsDirty_ = true;
    }

    // ------------------------------------------------------------ editing --
    // Note types by number (EdNote::type); 0 is a normal note.
    uint16_t typeId(const std::string& name) {
        if (name.empty()) return 0;
        for (size_t i = 1; i < typeNames_.size(); ++i)
            if (typeNames_[i] == name) return uint16_t(i);
        if (typeNames_.size() >= 65535) return 0;
        typeNames_.push_back(name);
        typeHurt_.push_back(name.find("Hurt") != std::string::npos);
        return uint16_t(typeNames_.size() - 1);
    }

    // Notes from time a to b (both included), as iterators.
    std::pair<std::vector<EdNote>::iterator, std::vector<EdNote>::iterator> notesIn(double a, double b) {
        auto lo = std::lower_bound(notes_.begin(), notes_.end(), a, [](const EdNote& n, double v) { return n.t < v; });
        auto hi = std::upper_bound(lo, notes_.end(), b, [](double v, const EdNote& n) { return v < n.t; });
        return {lo, hi};
    }
    // One note into its place (time, then column): no sort of the whole chart.
    void insertNote(const EdNote& n) {
        auto at = std::upper_bound(notes_.begin(), notes_.end(), n,
                                   [](const EdNote& a, const EdNote& b) { return a.t != b.t ? a.t < b.t : a.col < b.col; });
        notes_.insert(at, n);
    }

    // What the info panel shows, counted again only after a change (a chart
    // of millions of notes is not walked every frame).
    struct Stats {
        Count total;
        int selected = 0;
        size_t firstSel = size_t(-1);  // index of the first selected note
        double maxLen = 0;
    };
    const Stats& stats() {
        if (notes_.size() != statsSize_ || statsDirty_) {
            Stats st;
            for (size_t i = 0; i < notes_.size(); ++i) {
                const EdNote& n = notes_[i];
                addStackTo(n, st.total);
                if (n.sel && st.selected++ == 0) st.firstSel = i;
                st.maxLen = std::max(st.maxLen, n.len);
            }
            stats_ = st;
            statsSize_ = notes_.size();
            statsDirty_ = false;
        }
        return stats_;
    }

    void sortNotes() {
        std::stable_sort(notes_.begin(), notes_.end(), [](const EdNote& a, const EdNote& b) {
            return a.t != b.t ? a.t < b.t : a.col < b.col;
        });
    }
    void sortEvents() {
        std::stable_sort(events_.begin(), events_.end(),
                         [](const psych::ChartEvent& a, const psych::ChartEvent& b) { return a.timeMs < b.timeMs; });
    }
    // Undo: a step keeps the whole chart, or only the notes from time a to
    // b for edits that touch nothing else (placing, removing, pasting...):
    // on a chart of millions of notes those are what keeps editing quick.
    void snapshot() { snapshotRange(-1e300, 1e300); }
    void snapshotRange(double a, double b) {
        edited();
        UndoStep st;
        st.sections = sections_;
        st.events = events_;
        st.speed = speed_;
        st.full = a <= -1e299 && b >= 1e299;
        st.a = a;
        st.b = b;
        if (st.full) {
            st.notes = notes_;
        } else {
            auto r = notesIn(a, b);
            st.notes.assign(r.first, r.second);
        }
        undo_.push_back(std::move(st));
        // At most 100 steps, and not more notes kept than a few charts' worth.
        auto kept = [&] {
            size_t k = 0;
            for (const UndoStep& u : undo_) k += u.notes.size();
            return k;
        };
        const size_t budget = std::max<size_t>(size_t(1) << 22, notes_.size() * 3);
        while (undo_.size() > 1 && (undo_.size() > 100 || kept() > budget)) undo_.erase(undo_.begin());
        redo_.clear();
        statsDirty_ = true;
    }
    void restore(std::vector<UndoStep>& from, std::vector<UndoStep>& to, const char* what) {
        if (from.empty()) return;
        edited();
        UndoStep& st = from.back();
        UndoStep back;
        back.sections = sections_;
        back.events = events_;
        back.speed = speed_;
        back.full = st.full;
        back.a = st.a;
        back.b = st.b;
        if (st.full) {
            back.notes = std::move(notes_);
            notes_ = std::move(st.notes);
        } else {
            auto r = notesIn(st.a, st.b);
            back.notes.assign(r.first, r.second);
            const size_t at = size_t(r.first - notes_.begin());
            notes_.erase(r.first, r.second);
            notes_.insert(notes_.begin() + std::ptrdiff_t(at), st.notes.begin(), st.notes.end());
        }
        sections_ = std::move(st.sections);
        events_ = std::move(st.events);
        speed_ = st.speed;
        from.pop_back();
        to.push_back(std::move(back));
        rebuildStarts();
        selEvent_ = -1;
        dirty_ = statsDirty_ = true;
        statsDirty_ = true;
        flash(what);
    }
    void undo() { restore(undo_, redo_, "Undo"); }
    void redo() { restore(redo_, undo_, "Redo"); }

    // The selection, from the counts stats() keeps (every change of the
    // selection marks them stale), so the panel does not walk the chart.
    bool anySelected() { return stats().selected > 0; }
    EdNote* firstSelected() {
        const Stats& st = stats();
        if (st.selected == 0) return nullptr;
        if (st.firstSel < notes_.size() && notes_[st.firstSel].sel) return &notes_[st.firstSel];
        for (EdNote& n : notes_)
            if (n.sel) return &n;
        return nullptr;
    }
    int selectedCount() { return stats().selected; }
    void clearSelection() {
        if (!statsDirty_ && stats().selected == 0) return;
        for (EdNote& n : notes_) n.sel = false;
        statsDirty_ = true;
    }
    template <class F>
    void applyToSelection(F f) {
        if (!anySelected()) return;
        snapshot();
        for (EdNote& n : notes_)
            if (n.sel) f(n);
        sortNotes();
        dirty_ = statsDirty_ = true;
        statsDirty_ = true;
    }
    void selectSection() {
        const int s = sectionAt(cur_);
        const double a = sectionStart(s), b = sectionStart(s + 1);
        clearSelection();
        int count = 0;
        for (auto r = notesIn(a - 0.5, b - 0.5); r.first != r.second; ++r.first)
            if (r.first->t < b - 0.5) {
                r.first->sel = true;
                ++count;
            }
        statsDirty_ = true;
        flash(TextFormat("%d notes selected", count));
    }
    void deleteSelection() {
        double a = 1e300, b = -1e300;
        for (const EdNote& n : notes_)
            if (n.sel) {
                a = std::min(a, n.t);
                b = std::max(b, n.t);
            }
        if (a > b) return;
        snapshotRange(a, b);
        auto r = notesIn(a, b);
        notes_.erase(std::remove_if(r.first, r.second, [](const EdNote& n) { return n.sel; }), r.second);
        dirty_ = statsDirty_ = true;
    }

    // The note of column `col` nearest to t within tolMs (-1: none).
    long findNote(double t, int col, double tolMs) {
        auto lo = std::lower_bound(notes_.begin(), notes_.end(), t - tolMs, [](const EdNote& n, double v) { return n.t < v; });
        long best = -1;
        double bestD = 1e300;
        for (auto it = lo; it != notes_.end() && it->t <= t + tolMs; ++it)
            if (it->col == col && std::fabs(it->t - t) < bestD) {
                bestD = std::fabs(it->t - t);
                best = long(it - notes_.begin());
            }
        return best;
    }
    long findEvent(double t, double tolMs) {
        for (size_t i = 0; i < events_.size(); ++i)
            if (std::fabs(events_[i].timeMs - t) <= tolMs) return long(i);
        return -1;
    }

    // Copy: the selected notes (or the section under the line), relative to
    // the first one's snapped time; paste puts them at the line.
    void copySelectionOrSection() {
        clipboard_.clear();
        clipEvents_.clear();
        double base;
        if (anySelected()) {
            base = msAtBeat(snapBeat(beatAt(firstSelected()->t)));
            for (const EdNote& n : notes_)
                if (n.sel) clipboard_.push_back(n);
        } else {
            const int s = sectionAt(cur_);
            base = sectionStart(s);
            const double b = sectionStart(s + 1);
            for (const EdNote& n : notes_)
                if (n.t >= base - 0.5 && n.t < b - 0.5) clipboard_.push_back(n);
            for (const psych::ChartEvent& e : events_)
                if (e.timeMs >= base - 0.5 && e.timeMs < b - 0.5) clipEvents_.push_back(e);
        }
        for (EdNote& n : clipboard_) {
            n.t -= base;
            n.sel = false;
        }
        for (psych::ChartEvent& e : clipEvents_) e.timeMs -= base;
        flash(TextFormat("Copied %d notes", int(clipboard_.size())));
    }
    // JS Engine's copy of a range of sections: their notes and events go to
    // the clipboard, from the start of the first one; paste puts them at the line.
    void copySectionRange(int from, int to) {
        if (from > to) std::swap(from, to);
        from = std::max(0, from);
        to = std::min(to, int(sections_.size()) - 1);
        if (to < from) return;
        clipboard_.clear();
        clipEvents_.clear();
        const double base = sectionStart(from), end = sectionStart(to + 1);
        for (auto r = notesIn(base - 0.5, end - 0.5); r.first != r.second; ++r.first)
            if (r.first->t < end - 0.5) {
                EdNote n = *r.first;
                n.t -= base;
                n.sel = false;
                clipboard_.push_back(n);
            }
        for (const psych::ChartEvent& e : events_)
            if (e.timeMs >= base - 0.5 && e.timeMs < end - 0.5) {
                psych::ChartEvent c = e;
                c.timeMs -= base;
                clipEvents_.push_back(c);
            }
        flash(TextFormat("Copied sections %d to %d: %d notes", from, to, int(clipboard_.size())));
    }

    void reloadAudio() {
        if (job_.valid() || !entry_) return;
        stopPlay();
        const SongEntry copy = *entry_;
        audioOnly_ = true;
        job_ = std::async(std::launch::async, [copy] { return app().library.reloadAudio(copy); });
        flash("Reloading the audio...");
    }
    // The chart as saved on disk (the editor starts again on it); with
    // unsaved changes, the second click.
    void reloadChart() {
        if (dirty_ && !reloadArmed_) {
            reloadArmed_ = true;
            flash("Unsaved changes: click again to reload the chart without them");
            return;
        }
        stopPlay();
        app().change(makeChartEditor(songId_, diff_));
    }

    // Cut: copy, then remove what was copied (the selection, or the section's notes and events).
    void cutSelectionOrSection() {
        const bool sel = anySelected();
        copySelectionOrSection();
        if (sel) deleteSelection();
        else clearSection(true, true);
        flash(TextFormat("Cut %d notes", int(clipboard_.size())));
    }
    void paste() {
        if (clipboard_.empty() && clipEvents_.empty()) return;
        snapshot();
        clearSelection();
        const double at = anySelected() ? cur_ : msAtBeat(snapBeat(beatAt(cur_)));
        statsDirty_ = true;
        for (EdNote c : clipboard_) {
            c.t += at;
            c.sel = true;
            if (findNote(c.t, c.col, 0.5) < 0) notes_.push_back(c);
        }
        for (psych::ChartEvent e : clipEvents_) {
            e.timeMs += at;
            events_.push_back(e);
        }
        sortNotes();
        sortEvents();
        dirty_ = statsDirty_ = true;
        flash(TextFormat("Pasted %d notes", int(clipboard_.size())));
    }
    void clearSection(bool notes, bool events) {
        snapshot();
        const int s = sectionAt(cur_);
        const double a = sectionStart(s), b = sectionStart(s + 1);
        if (notes)
            notes_.erase(std::remove_if(notes_.begin(), notes_.end(), [&](const EdNote& n) { return n.t >= a - 0.5 && n.t < b - 0.5; }),
                         notes_.end());
        if (events)
            events_.erase(std::remove_if(events_.begin(), events_.end(),
                                         [&](const psych::ChartEvent& e) { return e.timeMs >= a - 0.5 && e.timeMs < b - 0.5; }),
                          events_.end());
        selEvent_ = -1;
        dirty_ = statsDirty_ = true;
    }
    // Notes of the selection (or the section) change sides.
    void swapSides() {
        const bool sel = anySelected();
        snapshot();
        const int s = sectionAt(cur_);
        const double a = sectionStart(s), b = sectionStart(s + 1);
        for (EdNote& n : notes_)
            if (sel ? n.sel : (n.t >= a - 0.5 && n.t < b - 0.5)) n.col = n.col >= keys_ ? n.col - keys_ : n.col + keys_;
        sortNotes();
        dirty_ = statsDirty_ = true;
    }
    // Left becomes right within each side.
    void mirror() {
        const bool sel = anySelected();
        snapshot();
        const int s = sectionAt(cur_);
        const double a = sectionStart(s), b = sectionStart(s + 1);
        for (EdNote& n : notes_)
            if (sel ? n.sel : (n.t >= a - 0.5 && n.t < b - 0.5)) {
                const int side = n.col >= keys_ ? 1 : 0, lane = n.col % keys_;
                n.col = side * keys_ + (keys_ - 1 - lane);
            }
        sortNotes();
        dirty_ = statsDirty_ = true;
        flash("Mirrored");
    }
    // Copies the notes of the section `back` sections earlier into this one.
    void copyLastSection(int back) {
        const int s = sectionAt(cur_), from = s - back;
        if (from < 0) return;
        snapshot();
        const double fa = sectionStart(from), fb = sectionStart(from + 1), to = sectionStart(s);
        std::vector<EdNote> add;
        for (const EdNote& n : notes_)
            if (n.t >= fa - 0.5 && n.t < fb - 0.5) {
                EdNote c = n;
                c.t = to + (n.t - fa);
                c.sel = false;
                add.push_back(c);
            }
        for (const EdNote& c : add)
            if (findNote(c.t, c.col, 0.5) < 0) notes_.push_back(c);
        sortNotes();
        dirty_ = statsDirty_ = true;
        flash(TextFormat("Copied %d notes from section %d", int(add.size()), from));
    }
    // JS Engine style spam tools: a note on every snap of the section.
    void fillSection(int pattern, int side) {
        snapshot();
        const int s = sectionAt(cur_);
        const double b0 = sectionBeatStart(s), b1 = sectionBeatStart(s + 1);
        std::mt19937 r(unsigned(s * 7919 + snapIdx_));
        int k = 0;
        for (double b = b0; b < b1 - 1e-6; b += snapBeats(), ++k) {
            const double t = msAtBeat(b);
            int lane = 0;
            if (pattern == 0) lane = fillLane_ % keys_;                       // one lane
            else if (pattern == 1) lane = k % keys_;                          // stairs
            else if (pattern == 2) lane = (keys_ - 1) - (k % keys_);          // stairs down
            else if (pattern == 3) lane = int(r() % unsigned(keys_));         // random
            else lane = (k % 2) ? keys_ - 1 - (k / 2) % keys_ : (k / 2) % keys_;  // zigzag
            for (int sd = 0; sd < 2; ++sd) {
                if (side != 2 && side != sd) continue;
                const int col = sd * keys_ + lane;
                if (findNote(t, col, 0.5) >= 0) continue;
                EdNote n;
                n.t = t;
                n.col = col;
                n.type = typeId(noteTypes_[size_t(typeIdx_)]);
                notes_.push_back(n);
            }
        }
        sortNotes();
        dirty_ = statsDirty_ = true;
        flash(TextFormat("Filled section %d", s));
    }
    void setKeys(int k) {
        k = clampv(k, 1, kMaxKeys);
        if (k == keys_) return;
        snapshot();
        std::vector<EdNote> kept;
        int dropped = 0;
        for (EdNote n : notes_) {
            const int side = n.col >= keys_ ? 1 : 0, lane = n.col % keys_;
            if (lane >= k) { ++dropped; continue; }
            n.col = side * k + lane;
            kept.push_back(n);
        }
        notes_.swap(kept);
        keys_ = k;
        dirty_ = statsDirty_ = true;
        flash(dropped ? TextFormat("%d keys (%d notes past the last lane removed)", k, dropped) : TextFormat("%d keys", k));
    }

    // ------------------------------------------------------------- layout --
    // The event lane and both sides share the space between the panels
    // (x 250 to 860). Lanes are never narrower than 12 pixels: a chart with
    // more of them than fit (from 25 keys a side, up to 1024) scrolls sideways
    // under a fixed event lane (Ctrl + wheel, or the bar at the top).
    static constexpr float kGridL = 250, kGridW = 610, kMinLaneW = 12;
    float laneW() const { return std::max(kMinLaneW, std::min(48.0f, (kGridW - 20) / float(2 * keys_ + 1))); }
    bool wideGrid() const { return float(2 * keys_ + 1) * laneW() + 10 > kGridW + 0.5f; }
    float gridX() const {
        const float lw = laneW();
        if (wideGrid()) return kGridL + lw + 10 - colScroll_ * lw;
        const float total = float(2 * keys_ + 1) * lw + 10;
        return kGridL + (kGridW - total) * 0.5f + lw + 10;
    }
    float eventX() const { return wideGrid() ? kGridL : gridX() - laneW() - 10; }
    // The part of the screen the lanes are shown in.
    float viewL() const { return wideGrid() ? kGridL + laneW() + 10 : gridX(); }
    float viewR() const { return wideGrid() ? kGridL + kGridW : gridX() + laneW() * float(2 * keys_); }
    float maxColScroll() const { return wideGrid() ? std::max(0.0f, float(2 * keys_) - (viewR() - viewL()) / laneW()) : 0.0f; }
    void scrollColumns(float by) { colScroll_ = std::clamp(colScroll_ + by, 0.0f, maxColScroll()); }
    // The lane bar: where the view is among all the lanes (wide charts only).
    Rectangle laneBar() const { return {viewL(), 31, viewR() - viewL(), 7}; }
    float lineY() const { return 220.0f; }
    float pxPerMs() const { return 0.45f * zoom_; }
    double snappedTimeAtY(float y) {
        const double raw = cur_ + (y - lineY()) / pxPerMs();
        return msAtBeat(snapBeat(beatAt(std::max(0.0, raw))));
    }
    bool mouseCell(int& col, double& t) {
        const Vector2 m = ui_.mouse;
        const float x0 = gridX();
        if (m.x < std::max(x0, viewL()) || m.x >= std::min(x0 + laneW() * 2 * keys_, viewR()) || m.y < 40 || m.y > gfx::H)
            return false;
        col = std::clamp(int((m.x - x0) / laneW()), 0, 2 * keys_ - 1);
        t = snappedTimeAtY(m.y);
        return t >= 0;
    }
    bool mouseEventCell(double& t) {
        const Vector2 m = ui_.mouse;
        if (m.x < eventX() || m.x >= eventX() + laneW() || m.y < 40 || m.y > gfx::H) return false;
        t = snappedTimeAtY(m.y);
        return t >= 0;
    }

    void handleGridMouse() {
        const Input& in = app().input;
        const bool shift = in.isDown(KEY_LEFT_SHIFT) || in.isDown(KEY_RIGHT_SHIFT);
        const bool ctrl = in.isDown(KEY_LEFT_CONTROL) || in.isDown(KEY_RIGHT_CONTROL);
        int col = 0;
        double t = 0;
        const bool inGrid = mouseCell(col, t);
        double et = 0;
        const bool inEvents = mouseEventCell(et);
        const double tol = std::max(4.0, 60000.0 / bpmAt(t) * snapBeats() * 0.45);
        // Event lane: click selects or adds, right click removes.
        if (inEvents && ui_.click) {
            const long hit = findEvent(et, tol);
            if (hit >= 0) {
                selEvent_ = hit;
            } else {
                snapshot();
                psych::ChartEvent e;
                e.timeMs = et;
                e.name = eventNames_.empty() ? std::string("Hey!") : eventNames_[size_t(eventIdx_)];
                e.v1 = eventV1_;
                e.v2 = eventV2_;
                events_.push_back(e);
                sortEvents();
                selEvent_ = findEvent(et, 0.01);
                dirty_ = statsDirty_ = true;
            }
            tab_ = 3;
            return;
        }
        if (inEvents && ui_.rclick) {
            const long hit = findEvent(et, tol);
            if (hit >= 0) {
                snapshot();
                events_.erase(events_.begin() + hit);
                selEvent_ = -1;
                dirty_ = statsDirty_ = true;
            }
            return;
        }
        // Box selection: SHIFT + drag on the grid.
        if (ui_.click && inGrid && shift) {
            boxing_ = true;
            boxA_ = ui_.mouse;
            return;
        }
        if (boxing_) {
            if (!IsMouseButtonDown(MOUSE_BUTTON_LEFT)) {
                boxing_ = false;
                const float ya = std::min(boxA_.y, ui_.mouse.y), yb = std::max(boxA_.y, ui_.mouse.y);
                const float xa = std::min(boxA_.x, ui_.mouse.x), xb = std::max(boxA_.x, ui_.mouse.x);
                const double ta = cur_ + (ya - lineY()) / pxPerMs(), tb = cur_ + (yb - lineY()) / pxPerMs();
                const int ca = int((xa - gridX()) / laneW()), cb = int((xb - gridX()) / laneW());
                if (!ctrl) clearSelection();
                int count = 0;
                for (auto r = notesIn(ta, tb); r.first != r.second; ++r.first)
                    if (r.first->col >= ca && r.first->col <= cb) {
                        r.first->sel = true;
                        ++count;
                    }
                statsDirty_ = true;
                flash(TextFormat("%d notes selected", ctrl ? selectedCount() : count));
            }
            return;
        }
        if (ui_.click && inGrid) {
            // Exact placement (Charting tab): a note only counts as clicked
            // when it sits in this very cell, so a note can go at a section's
            // start right after one at the end of the section before.
            const long hit = findNote(t, col, exactPlace_ ? 0.5 : tol);
            if (hit >= 0) {
                EdNote& n = notes_[size_t(hit)];
                if (ctrl) {
                    n.sel = !n.sel;
                    statsDirty_ = true;
                } else if (n.sel && selectedCount() == 1) {  // second click on a selected note removes it
                    snapshotRange(n.t, n.t);
                    notes_.erase(notes_.begin() + hit);
                    dirty_ = statsDirty_ = true;
                } else {
                    clearSelection();
                    notes_[size_t(hit)].sel = true;
                }
                statsDirty_ = true;
            } else {
                if (ezMode_) snapshot();
                else snapshotRange(t, t);
                clearSelection();
                EdNote n;
                n.t = t;
                n.col = uint16_t(col);
                n.type = typeId(noteTypes_[size_t(typeIdx_)]);
                n.sel = true;
                insertNote(n);
                if (ezMode_) {  // JS Engine's EZ Spam Mode
                    ezPlaceSpam(n);
                    sortNotes();
                }
                dragging_ = true;
                dirty_ = statsDirty_ = true;
            }
            tab_ = tab_ == 3 ? 2 : tab_;
        }
        if (dragging_ && IsMouseButtonDown(MOUSE_BUTTON_LEFT)) {
            // Drag down to stretch the new note into a hold.
            if (EdNote* n = firstSelected()) {
                const double end = snappedTimeAtY(ui_.mouse.y);
                n->len = std::max(0.0, end - n->t);
                stats_.maxLen = std::max(stats_.maxLen, n->len);
            }
        }
        if (in.mouseReleased(MOUSE_BUTTON_LEFT)) dragging_ = false;
        if (ui_.rclick && inGrid) {
            const long hit = findNote(t, col, exactPlace_ ? 0.5 : tol);
            if (hit >= 0) {
                snapshotRange(notes_[size_t(hit)].t, notes_[size_t(hit)].t);
                notes_.erase(notes_.begin() + hit);
                dirty_ = statsDirty_ = true;
            }
        }
    }

    // ----------------------------------------------------------- playback --
    void togglePlay() {
        if (playing_) { stopPlay(); return; }
        App& a = app();
        a.mixer.setTracks(inst_, voiceP_, voiceO_);
        a.mixer.setRate(playRate_);
        applyVolumes();
        a.mixer.play(cur_ / 1000.0);
        playing_ = true;
        lastT_ = cur_;
        schedUpTo_ = cur_ - 1e-6;  // notes from here on sound
    }
    void stopPlay() {
        if (!playing_) return;
        app().mixer.pause();
        playing_ = false;
    }
    void applyVolumes() {
        Mixer& m = app().mixer;
        m.setTrackVolume(Mixer::kInst, float(instVol_));
        m.setTrackVolume(Mixer::kVoicePlayer, muteVoices_ ? 0.0f : float(voiceVol_));
        m.setTrackVolume(Mixer::kVoiceOpponent, muteVoices_ ? 0.0f : float(voiceVol_));
    }
    // Hitsounds go to the mixer a little ahead of the song, each on its
    // note's own sample (see Mixer::hitAt): what is heard is the chart.
    void tickSounds(double from, double to) {
        Mixer& m = app().mixer;
        if (to < schedUpTo_ - 300.0 || to - from > 500) {  // a jump (seek, loop): from here again
            m.clearHits();
            schedUpTo_ = to;
        }
        const double ahead = to + 150.0;
        if (ahead > schedUpTo_ && (hitPlayer_ || hitOpponent_)) {
            auto it = std::upper_bound(notes_.begin(), notes_.end(), schedUpTo_, [](double v, const EdNote& n) { return v < n.t; });
            for (; it != notes_.end() && it->t <= ahead; ++it) {
                const bool player = it->col >= keys_;
                if (player ? !hitPlayer_ : !hitOpponent_) continue;
                m.hitAt(it->t / 1000.0, player ? 0 : 1, float(player ? hitVolPlayer_ : hitVolOpponent_),
                        double(std::max<uint32_t>(1, it->stack)));
            }
        }
        schedUpTo_ = std::max(schedUpTo_, ahead);
        if (metronome_ && std::floor(beatAt(to)) != std::floor(beatAt(from)))
            sfxPlay(Sfx::Scroll, 0.5f, int(std::floor(beatAt(to))) % 4 == 0 ? 1.4f : 1.0f);
    }

    // ------------------------------------------------------------- saving --
    bool eventsInChart() const { return eventsFile_.empty() || !eventsSeparate_; }

    std::string eventsJson() const {
        std::string o = "[";
        bool firstEv = true;
        for (size_t i = 0; i < events_.size();) {
            const double t = events_[i].timeMs;
            o += std::string(firstEv ? "" : ",") + "\n    [" + num(t) + ", [";
            bool firstSub = true;
            for (; i < events_.size() && events_[i].timeMs == t; ++i) {
                o += std::string(firstSub ? "" : ", ") + "[" + jsonStr(events_[i].name) + ", " + jsonStr(events_[i].v1) + ", " +
                     jsonStr(events_[i].v2) + "]";
                firstSub = false;
            }
            o += "]]";
            firstEv = false;
        }
        return o + (events_.empty() ? "]" : "\n  ]");
    }

    // The chart as Psych JSON. With `bin`, the skeleton of a binary chart
    // instead: the same JSON with each section's notes sent to `bin`, as
    // reading that JSON would give them (a .ghc saved without the JSON).
    std::string buildJson(bool withEvents, StreamedNotesBuilder* bin = nullptr) {
        // Sections up to the last note or event (at least one).
        int last = 0;
        if (!notes_.empty()) last = sectionAt(notes_.back().t);
        if (!events_.empty()) last = std::max(last, sectionAt(events_.back().timeMs));
        std::string o;
        Count total;
        for (const EdNote& n : notes_) addStackTo(n, total);
        o.reserve(bin ? size_t(last + 1) * 200 + 4096 : size_t(std::min<uint64_t>(total.sat64(), kMaxJsonNotes)) * 28 + 4096);
        o += "{\"song\": {\n  \"song\": " + jsonStr(title_) + ",\n  \"bpm\": " + num(sections_.empty() ? 120 : sections_[0].bpm) +
             ",\n  \"speed\": " + num(speed_) + ",\n  \"needsVoices\": " + (needsVoices_ ? "true" : "false") +
             ",\n  \"player1\": " + jsonStr(player_) + ",\n  \"player2\": " + jsonStr(opponent_);
        if (!gf_.empty()) o += ",\n  \"gfVersion\": " + jsonStr(gf_);
        if (!stage_.empty()) o += ",\n  \"stage\": " + jsonStr(stage_);
        if (keys_ != 4) o += ",\n  \"keyCount\": " + std::to_string(keys_) + ",\n  \"mania\": " + std::to_string(keys_ - 1);
        o += ",\n  \"events\": " + (withEvents ? eventsJson() : std::string("[]"));
        o += ",\n  \"notes\": [";
        size_t ni = 0;
        double prevBpm = sections_.empty() ? 120 : sections_[0].bpm;
        for (int s = 0; s <= last; ++s) {
            const EdSection sec = section(s);
            const double a = sectionStart(s), b = sectionStart(s + 1);
            o += std::string(s ? "," : "") + "\n    {\"sectionBeats\": " + num(sec.beats) + ", \"lengthInSteps\": " +
                 std::to_string(int(std::lround(sec.beats * 4))) + ", \"mustHitSection\": " + (sec.mustHit ? "true" : "false");
            if (std::fabs(sec.bpm - prevBpm) > 1e-9) o += ", \"changeBPM\": true, \"bpm\": " + num(sec.bpm);
            else o += ", \"changeBPM\": false, \"bpm\": " + num(sec.bpm);
            prevBpm = sec.bpm;
            o += std::string(", \"altAnim\": ") + (sec.altAnim ? "true" : "false");
            o += std::string(", \"gfSection\": ") + (sec.gf ? "true" : "false");
            o += ", \"sectionNotes\": " + (bin ? bin->beginArray() : std::string("["));
            bool first = true;
            while (ni < notes_.size() && (notes_[ni].t < b - 0.5 || s == last)) {
                const EdNote& n = notes_[ni++];
                if (n.t < a - 0.5 && s != 0) continue;
                // noteData is relative to the section's side: 0..K-1 is the side it focuses.
                const bool player = n.col >= keys_;
                const int lane = player ? n.col - keys_ : n.col;
                const int data = (player == sec.mustHit) ? lane : lane + keys_;
                if (bin) {
                    // As num() writes them (6 decimals), so both files hold the same chart.
                    const double t6 = std::round(n.t * 1e6) / 1e6, l6 = std::round(n.len * 1e6) / 1e6;
                    const std::string& type = n.type ? typeNames_[n.type] : kNoType;
                    // A stack: its notes listed one by one, kept as one note
                    // counting them all (any number: .ghc 6 / .ghb 4).
                    if (onceStacks_ || n.stack == 1) bin->add(t6, data, l6, type);
                    else {
                        Count small;
                        bin->addCount(t6, data, l6, type, stackRef(n, small));
                    }
                    continue;
                }
                std::string one = "[" + num(n.t) + ", " + std::to_string(data) + ", " + num(n.len);
                if (n.type) one += ", " + jsonStr(typeNames_[n.type]);
                one += "]";
                Count small;
                const uint64_t times = onceStacks_ ? 1 : std::max<uint64_t>(1, stackRef(n, small).sat64());  // (a JSON: kMaxJsonNotes at most)
                for (uint64_t k = 0; k < times; ++k) {  // stacked notes stay stacked
                    o += std::string(first ? "" : ", ") + one;
                    first = false;
                }
            }
            o += bin ? "}" : "]}";
        }
        o += "\n  ]\n}}\n";
        if (bin) bin->finish();
        return o;
    }

    // Where this chart is written. Mod and custom charts are saved in place
    // (the original is kept once as .bak); generated charts get a new file.
    // A chart file written in Psych's format (an FL Studio project, a
    // PulseForge chart or a V-Slice chart is not overwritten).
    static bool psychJsonFile(const std::string& path) {
        std::string file;
        int pattern = 0;
        if (!endsWithI(path, ".json") || flpChartPath(path, file, pattern)) return false;
        std::string head;
        if (FILE* f = std::fopen(path.c_str(), "rb")) {
            head.resize(4096);
            head.resize(std::fread(head.data(), 1, head.size(), f));
            std::fclose(f);
        }
        return head.find("\"pulseforge-") == std::string::npos;
    }

    std::string savePath() {
        const SongEntry& e = *entry_;
        const std::string key0 = songPathName(e.builtin ? title_ + " (edit)" : e.songKey);
        for (size_t i = 0; i < e.diffs.size(); ++i)
            if (e.diffs[i] == diff_ && i < e.chartPaths.size() && !e.chartPaths[i].empty() && e.metaPath.empty()) {
                if (psychJsonFile(e.chartPaths[i])) return e.chartPaths[i];
                // A binary chart: the Psych JSON beside it is what is saved (the .ghc follows).
                if (endsWithI(e.chartPaths[i], kBinaryChartExt))
                    return e.chartPaths[i].substr(0, e.chartPaths[i].size() - std::strlen(kBinaryChartExt)) + ".json";
                // FL Studio / PulseForge: a Psych chart next to the original.
                std::string file = e.chartPaths[i];
                int pattern = 0;
                flpChartPath(e.chartPaths[i], file, pattern);
                std::string name = key0;
                const std::string d = toLower(diff_);
                if (d.rfind("normal", 0) != 0) name += "-" + songPathName(diff_);
                return pathStr(toPath(file).parent_path() / toPath(name + ".json"));
            }
        const std::string key = songPathName(e.builtin ? title_ + " (edit)" : e.songKey);
        const std::string file = key + (equalsI(diff_, "Normal") ? "" : "-" + toLower(diff_)) + ".json";
        if (e.builtin) return app().base + "songs/" + key + "/" + file;
        if (e.autoChart && !e.inst.empty()) {
            const fs::path audio = toPath(e.inst);
            const fs::path dir = audio.parent_path();
            // A loose audio file in songs/ gets its own folder.
            if (pathStr(dir) + "/" == app().base + "songs/" || toLower(pathStr(dir.filename())) == "songs")
                return pathStr(dir / toPath(key) / toPath(file));
            return pathStr(dir / toPath(file));
        }
        return pathStr(toPath(e.dataDir) / toPath(file));
    }

    static bool writeText(const fs::path& p, const std::string& text) {
        std::ofstream out(p, std::ios::binary | std::ios::trunc);
        out.write(text.data(), std::streamsize(text.size()));
        return bool(out);
    }

    // The chart as the game reads it with each stack as one note counting for
    // all of its notes (notes of a lane within 1 ms are one, as the game
    // merges them): what a count chart (.ghn) holds.
    bool chartForCount(Chart& out, std::string& err, bool withEvents) {
        StreamedNotes sn;
        StreamedNotesBuilder bin(sn);
        onceStacks_ = true;
        const std::string skeleton = buildJson(withEvents, &bin);
        onceStacks_ = false;
        if (!parseChartStreamed(skeleton, sn, diff_, out, err, true)) return false;
        std::vector<std::vector<const EdNote*>> byCol(size_t(2 * keys_));
        for (const EdNote& n : notes_)
            if (n.col < byCol.size()) byCol[n.col].push_back(&n);
        std::vector<size_t> at(byCol.size(), 0);
        for (Note& n : out.notes) {
            const size_t col = size_t(n.side ? keys_ + n.lane : n.lane);
            if (col >= byCol.size()) continue;
            const std::vector<const EdNote*>& v = byCol[col];
            size_t& i = at[col];
            while (i < v.size() && v[i]->t < n.time - 1.0) ++i;
            Count k;
            for (; i < v.size() && std::fabs(v[i]->t - n.time) < 1.0; ++i) addStackTo(*v[i], k);
            if (!k.isZero()) out.setCount(n, k);
        }
        out.finalize(out.tempo.empty() ? 120 : out.tempo.front().bpm);  // the totals again
        out.compressedSpam = compressedSpam_;  // what the chart came as (issue #51)
        return true;
    }

    // A chart with compressed spam (issue #51) is saved as iutk's .bin - God's
    // Hand's formats and JSON list notes, never one worth more: over the .bin
    // it came from, or beside the chart it came from (a count file of before
    // 2.5.0, a .raid), which then steps aside as .bak, as save() moves an old
    // .ghc, so that the .bin is the song's chart. True when a playtest began.
    bool saveCompressedSpam(const std::string& jsonPath, bool playtest) {
        App& a = app();
        std::string src;
        for (size_t i = 0; i < entry_->diffs.size() && i < entry_->chartPaths.size(); ++i)
            if (entry_->diffs[i] == diff_) src = entry_->chartPaths[i];
        std::string bin;
        if (endsWithI(src, ".bin")) bin = src;
        else if (!src.empty() && src.find('#') == std::string::npos)
            bin = src.substr(0, src.size() - pathStr(toPath(src).extension()).size()) + ".bin";
        else bin = jsonPath.substr(0, jsonPath.size() - pathStr(toPath(jsonPath).extension()).size()) + ".bin";
        Chart c;
        std::string err;
        std::error_code ec;
        const fs::path bp = toPath(bin);
        if (fs::exists(bp, ec) && !fs::exists(toPath(bin + ".bak"), ec)) fs::copy_file(bp, toPath(bin + ".bak"), ec);
        if (!chartForCount(c, err, eventsInChart()) || !writeFnc1(bin, c, err)) {
            flash(std::string(i18n::tr("This chart has compressed spam (notes worth more than one), kept only as iutk .bin, which failed: ")) + err);
            return false;
        }
        // iutk's .bin holds no events: the song's events.json keeps them (made
        // beside the .bin when the song had none and the chart has events).
        std::string also;
        if (!eventsInChart() || !events_.empty()) {
            if (eventsFile_.empty()) eventsFile_ = pathStr(bp.parent_path() / "events.json");
            eventsSeparate_ = true;
            if (!writeEventsFile(eventsFile_)) {
                flash(std::string(i18n::tr("The notes were saved, but not the events: events.json could not be written: ")) + eventsFile_);
                return false;
            }
            also = " + events.json";
        }
        // The chart it came from steps aside (its first version kept as .bak).
        if (!src.empty() && src != bin && src.find('#') == std::string::npos && fs::exists(toPath(src), ec)) {
            const fs::path sp = toPath(src), bak = toPath(src + ".bak");
            if (!fs::exists(bak, ec)) fs::rename(sp, bak, ec);
            else fs::remove(sp, ec);
        }
        dirty_ = false;
        flash(std::string(i18n::tr("Saved as iutk .bin (this chart has compressed spam, which God's Hand's formats and JSON do not hold): ")) +
              pathStr(bp.filename()) + also);
        // The song list again, so that Freeplay and the playtest play the .bin.
        if (!rescanTo(bp)) return false;
        if (playtest) {
            stopPlay();
            PlayRequest r;
            r.songId = songId_;
            r.diff = diff_;
            a.change(makePlay(r));
            return true;
        }
        return false;
    }
    // The songs scanned again (files came or went), and the editor on the song
    // and difficulty whose chart is `chart`.
    bool rescanTo(const fs::path& chart) {
        App& a = app();
        std::error_code ec;
        auto ours = [&](const std::string& cp) { return !cp.empty() && fs::equivalent(toPath(cp), chart, ec); };
        // The full preview's play screen points into the song list the scan
        // replaces: it goes first, and is made again for the song as it is now.
        if (full_) {
            full_.reset();
            reloadFull_ = true;
        }
        a.library.scan(a.base);
        std::string id = songId_;
        for (const SongEntry& s : a.library.songs())
            for (const std::string& cp : s.chartPaths)
                if (ours(cp)) id = s.id;
        entry_ = a.library.find(id);
        if (!entry_) return false;
        songId_ = id;
        for (size_t i = 0; i < entry_->chartPaths.size(); ++i)
            if (ours(entry_->chartPaths[i])) diff_ = entry_->diffs[i];
        return true;
    }
    // The song's events.json: what it held kept once (.bak), then the editor's events.
    bool writeEventsFile(const std::string& file) {
        std::error_code ec;
        const fs::path ep = toPath(file);
        if (fs::exists(ep, ec) && !fs::exists(toPath(file + ".bak"), ec)) fs::copy_file(ep, toPath(file + ".bak"), ec);
        return writeText(ep, "{\"song\": {\n  \"events\": " + eventsJson() + ",\n  \"notes\": []\n}}\n");
    }

    bool save(bool playtest) {
        App& a = app();
        const std::string path = savePath();  // the JSON's place (the .ghc goes beside it)
        std::error_code ec;
        const fs::path p = toPath(path);
        fs::create_directories(p.parent_path(), ec);
        const std::string ghcPath = path.substr(0, path.size() - pathStr(p.extension()).size()) + kBinaryChartExt;
        const fs::path gp = toPath(ghcPath);
        // The count chart: the one it was read from, or beside the JSON.
        std::string ghnPath = path.substr(0, path.size() - pathStr(p.extension()).size()) + kCountChartExt;
        for (size_t i = 0; i < entry_->diffs.size() && i < entry_->chartPaths.size(); ++i)
            if (entry_->diffs[i] == diff_ && endsWithI(entry_->chartPaths[i], kCountChartExt)) ghnPath = entry_->chartPaths[i];
        if (autoCharted_ && !endsWithI(ghnPath, kAutoChartExt))
            ghnPath = ghnPath.substr(0, ghnPath.size() - std::strlen(kCountChartExt)) + kAutoChartExt;
        const fs::path np = toPath(ghnPath);
        if (autoCharted_) saveFormat_ = kSaveGhn;
        const bool wantGhn = saveFormat_ == kSaveGhn;
        const bool wantJson = !wantGhn && saveFormat_ != kSaveGhc;
        const bool wantGhc = !wantGhn && (saveFormat_ == kSaveGhc || saveFormat_ == kSaveBoth);
        const bool hadJson = fs::exists(p, ec), hadGhc = fs::exists(gp, ec), hadGhn = fs::exists(np, ec);
        Count listed;
        for (const EdNote& n : notes_) addStackTo(n, listed);
        if (compressedSpam_) return saveCompressedSpam(path, playtest);  // iutk .bin, the only place it goes (issue #51)
        if (wantJson && listed > Count(kMaxJsonNotes)) {
            flash("A JSON writes each of its " + listed.shown() + " notes out as text: Save as .ghc or .ghn (Song tab), which hold any number");
            return false;
        }
        // Each file as it was is kept once, as .bak.
        auto backUp = [&](const fs::path& f, bool& done) {
            if (done || !fs::exists(f, ec)) return;
            const fs::path bak = toPath(pathStr(f) + ".bak");
            if (!fs::exists(bak, ec)) fs::copy_file(f, bak, ec);
            done = true;
        };
        // Audio for charts that had none on disk.
        if (entry_->builtin) {
            if (inst_) writeWav(pathStr(p.parent_path() / "Inst.wav"), *inst_);
            if (voiceP_) writeWav(pathStr(p.parent_path() / "Voices-Player.wav"), *voiceP_);
            if (voiceO_) writeWav(pathStr(p.parent_path() / "Voices-Opponent.wav"), *voiceO_);
        } else if (entry_->autoChart && !entry_->inst.empty()) {
            keepSongAudio(entry_->inst, pathStr(p.parent_path()));  // where the song list finds a charted song's audio
        }
        if (wantJson) {
            backUp(p, backedUp_);
            const std::string json = buildJson(eventsInChart());
            if (!writeText(p, saveFormat_ == kSaveJsonCompressed ? minifyJson(json) : json)) {
                flash("Could not save " + path);
                return false;
            }
        }
        // The binary chart, straight from the notes: what reading the JSON
        // would give, without writing the JSON first.
        std::string note;
        bool wroteGhc = false, wroteGhn = false;
        GhnStats ghn;
        if (wantGhn) {
            backUp(np, backedUpGhn_);
            Chart c;
            std::string err;
            wroteGhn = chartForCount(c, err, eventsInChart());
            c.autoCharted = autoCharted_;
            wroteGhn = wroteGhn && writeGhn(ghnPath, c, err, &ghn);
            if (!wroteGhn) {
                flash("Could not save the .ghn: " + err);
                return false;
            }
        }
        if (wantGhc) {
            backUp(gp, backedUpGhc_);
            StreamedNotes sn;
            StreamedNotesBuilder bin(sn);
            const std::string skeleton = buildJson(eventsInChart(), &bin);
            std::string err;
            wroteGhc = writeBinaryChart(ghcPath, skeleton, sn, 3, err);
            if (!wroteGhc && !wantJson) {
                flash("Could not save the .ghc: " + err);
                return false;
            }
            if (!wroteGhc) note = "; the .ghc failed: " + err;
            else if (!wantJson && hadJson) note = "; the .json beside it was left as it was";
        } else if (hadGhc && !wantGhn) {
            // Saved as Psych JSON only: the old .ghc would still be what the
            // game plays, so it steps aside (as .ghc.bak, unless the original
            // is already kept there; the JSON just written holds the chart).
            const fs::path bak = toPath(ghcPath + ".bak");
            const bool keptBefore = fs::exists(bak, ec);
            if (!keptBefore) fs::rename(gp, bak, ec);
            else fs::remove(gp, ec);
            note = fs::exists(gp, ec) ? "; the old .ghc beside it could not be moved, and the game still plays it"
                   : keptBefore       ? "; the old .ghc was removed (its original is in .ghc.bak)"
                                      : "; the old .ghc is now .ghc.bak";
        }
        if (hadGhn && !wantGhn) {
            // Saved as JSON or .ghc: the old .ghn comes first for the game,
            // so it steps aside the same way (as .ghn.bak).
            const fs::path bak = toPath(ghnPath + ".bak");
            const bool keptBefore = fs::exists(bak, ec);
            if (!keptBefore) fs::rename(np, bak, ec);
            else fs::remove(np, ec);
            note += fs::exists(np, ec) ? "; the old .ghn beside it could not be moved, and the game still plays it"
                    : keptBefore       ? "; the old .ghn was removed (its original is in .ghn.bak)"
                                       : "; the old .ghn is now .ghn.bak";
        }
        if (!eventsInChart() && !writeEventsFile(eventsFile_)) note += "; events.json could not be written";
        dirty_ = false;
        const Count total = listed;
        const bool hasGhc = fs::exists(gp, ec), hasJson = fs::exists(p, ec), hasGhn = fs::exists(np, ec);
        const std::string stem = pathStr(p.stem());
        const std::string wrote = wroteGhn                ? pathStr(np.filename())
                                  : wantJson && wroteGhc ? stem + ".json and .ghc"
                                  : wroteGhc             ? stem + kBinaryChartExt
                                                         : pathStr(p.filename());
        flash("Saved " + wrote + " (" + (wroteGhn ? ghn.total.shown() : total.shown()) + " notes, " +
              std::to_string(events_.size()) + " events)" + note);
        // New files, or a .ghc gone: rescan so Freeplay (and the playtest)
        // see the chart the game will now play.
        std::string id = songId_;
        if (entry_->builtin || entry_->autoChart || hasGhc != hadGhc || hasJson != hadJson || hasGhn != hadGhn) {
            auto ours = [&](const std::string& cp) {
                return !cp.empty() &&
                       (fs::equivalent(toPath(cp), p, ec) || fs::equivalent(toPath(cp), gp, ec) || fs::equivalent(toPath(cp), np, ec));
            };
            // The full preview's play screen points into the song list the scan
            // replaces: it goes first, and is made again for the song as it is now.
            if (full_) {
                full_.reset();
                reloadFull_ = true;
            }
            a.library.scan(a.base);
            for (const SongEntry& s : a.library.songs())
                for (const std::string& cp : s.chartPaths)
                    if (ours(cp)) id = s.id;
            entry_ = a.library.find(id);
            if (!entry_) return false;
            songId_ = id;
            for (size_t i = 0; i < entry_->chartPaths.size(); ++i)
                if (ours(entry_->chartPaths[i])) diff_ = entry_->diffs[i];
        }
        if (playtest) {
            stopPlay();
            PlayRequest r;
            r.songId = songId_;
            r.diff = diff_;
            a.change(makePlay(r));
            return true;
        }
        return false;
    }

    void flash(const std::string& s) {
        flash_ = s;
        flashAt_ = app().now;
    }

    // ------------------------------------------------------------ drawing --
    void drawGrid() {
        const float lw = laneW(), x0 = gridX(), ly = lineY(), pp = pxPerMs(), ex = eventX();
        const int cols = 2 * keys_;
        const float gw = lw * cols;
        const double tTop = cur_ - (ly - 40) / pp, tBot = cur_ + (gfx::H - ly) / pp;
        // The lanes on screen [c0, c1): all of them, or a chart too wide for
        // the screen's part shown under its scroll (clipped to it).
        const bool wide = wideGrid();
        const float vl = viewL(), vr = viewR();
        const int c0 = wide ? std::clamp(int(std::floor((vl - x0) / lw)), 0, cols) : 0;
        const int c1 = wide ? std::clamp(int(std::ceil((vr - x0) / lw)), 0, cols) : cols;
        const Vector2 co = gfx::canvasOrigin();
        const float cs = gfx::canvasScale();
        auto clipLanes = [&](bool on) {
            if (!wide) return;
            if (on) BeginScissorMode(int(co.x + vl * cs), int(co.y + 40 * cs), int((vr - vl) * cs + 1), int((gfx::H - 40) * cs));
            else EndScissorMode();
        };
        const float gridR = std::min(x0 + gw, vr);  // where the lanes end on screen
        // Section backgrounds: the camera's side is lighter, gf sections tinted.
        const int s0 = sectionAt(std::max(0.0, tTop)), s1 = sectionAt(std::max(0.0, tBot));
        for (int s = s0; s <= s1; ++s) {
            const float ya = std::max(40.0f, ly + float((sectionStart(s) - cur_) * pp));
            const float yb = std::min(float(gfx::H), ly + float((sectionStart(s + 1) - cur_) * pp));
            if (yb <= ya) continue;
            const EdSection& sec = section(s);
            const Color on = sec.gf ? Color{54, 40, 52, 255} : Color{44, 34, 66, 255}, off{28, 22, 40, 255};
            clipLanes(true);
            DrawRectangleRec({x0, ya, lw * keys_, yb - ya}, sec.mustHit ? off : on);
            DrawRectangleRec({x0 + lw * keys_, ya, lw * keys_, yb - ya}, sec.mustHit ? on : off);
            clipLanes(false);
            DrawRectangleRec({ex, ya, lw, yb - ya}, Color{24, 18, 34, 255});
        }
        // Beat / snap lines
        const double b0 = std::floor(beatAt(std::max(0.0, tTop))), b1 = std::ceil(beatAt(std::max(0.0, tBot)));
        for (double b = b0; b <= b1; b += snapBeats()) {
            const float y = ly + float((msAtBeat(b) - cur_) * pp);
            if (y < 40 || y > gfx::H) continue;
            const bool beat = std::fabs(b - std::round(b)) < 1e-6;
            DrawRectangleRec({ex, y - 0.5f, gridR - ex, 1.0f},
                             beat ? Color{110, 90, 150, 140} : Color{80, 66, 110, 70});
        }
        for (int s = s0; s <= s1 + 1; ++s) {  // section starts, numbered
            const float y = ly + float((sectionStart(s) - cur_) * pp);
            if (y < 40 || y > gfx::H) continue;
            DrawRectangleRec({ex, y - 1.5f, gridR - ex, 3.0f}, Color{170, 140, 220, 200});
            gfx::text(FontId::Ui, std::to_string(s), ex - 8, y - 10, 18, gfx::fade(WHITE, 0.6f), Align::Right);
        }
        clipLanes(true);
        for (int c = c0; c <= c1; ++c)
            DrawRectangleRec({x0 + c * lw - (c == keys_ ? 1.5f : 0.5f), 40, c == keys_ ? 3.0f : 1.0f, gfx::H - 40.0f},
                             c == keys_ ? Color{200, 170, 255, 200} : Color{70, 58, 96, 160});
        clipLanes(false);
        DrawRectangleRec({ex + lw, 40, 1, gfx::H - 40.0f}, Color{70, 58, 96, 160});
        // Events
        for (size_t i = 0; i < events_.size(); ++i) {
            const psych::ChartEvent& e = events_[i];
            const float y = ly + float((e.timeMs - cur_) * pp);
            if (y < 30 || y > gfx::H + 20) continue;
            const bool sel = long(i) == selEvent_;
            DrawRectangleRounded({ex + 4, y - lw * 0.32f, lw - 8, lw * 0.64f}, 0.3f, 6, sel ? kAccent : Color{150, 120, 220, 255});
            gfx::text(FontId::Ui, "E", ex + lw * 0.5f, y - 10, 18, Color{20, 12, 36, 255}, Align::Center);
            if (sel || (i + 1 < events_.size() && events_[i + 1].timeMs == e.timeMs && i + 1 == size_t(selEvent_))) {
                gfx::text(FontId::Ui, e.name, ex - 8, y + 6, 16, gfx::fade(kAccent, 0.9f), Align::Right);
            }
        }
        // Notes in view (sustains first). Only what is on screen is walked:
        // holds from as far back as the longest one, and where a pixel row is
        // already full of notes the rest of that row is jumped over, so a
        // chart of millions of notes draws as fast as a small one.
        auto byTime = [](const EdNote& n, double v) { return n.t < v; };
        const Stats& st = stats();
        const double msPerPx = 1.0 / std::max(1e-9, double(pp));
        float lastY[2 * kMaxKeys];
        std::fill(std::begin(lastY), std::end(lastY), -1e9f);
        clipLanes(true);
        if (st.maxLen > 0) {
            auto it = std::lower_bound(notes_.begin(), notes_.end(), tTop - st.maxLen, byTime);
            for (; it != notes_.end() && it->t <= tBot; ++it) {
                const EdNote& n = *it;
                if (n.len <= 0 || n.t + n.len < tTop || n.col < c0 || n.col >= c1) continue;
                const int lane = n.col % keys_;
                const int dir = gfx::laneDir(keys_, lane);
                const float cx = x0 + (n.col + 0.5f) * lw;
                const float y = ly + float((n.t - cur_) * pp), yEnd = ly + float((n.t + n.len - cur_) * pp);
                gfx::drawSustain(dir == gfx::kCenter ? gfx::kUp : dir, cx, y, yEnd, lw * 0.32f, 0.85f, true);
            }
        }
        // A note is ~lw tall: one every few pixels per column looks the same
        // as one per pixel, at a fraction of the drawing.
        const float rowPx = std::max(1.0f, lw * 0.08f);
        auto it = std::lower_bound(notes_.begin(), notes_.end(), tTop - 2 * msPerPx * lw, byTime);
        double rowEnd = -1e300;
        int inRow = 0;
        while (it != notes_.end() && it->t <= tBot) {
            const EdNote& n = *it;
            if (n.t >= rowEnd) {
                rowEnd = n.t + msPerPx * rowPx;
                inRow = 0;
            } else if (++inRow > 2 * cols && !n.sel) {
                it = std::lower_bound(it, notes_.end(), rowEnd, byTime);
                continue;
            }
            ++it;
            const float y = ly + float((n.t - cur_) * pp);
            if (y < 30 || y > gfx::H + 30 || n.col >= 2 * kMaxKeys || n.col < c0 || n.col >= c1) continue;
            // Spam charts: one note per pixel row is enough to see them.
            if (std::fabs(y - lastY[n.col]) < rowPx && !n.sel) continue;
            lastY[n.col] = y;
            VisNote v;
            v.cx = x0 + (n.col + 0.5f) * lw;
            v.y = y;
            v.dir = gfx::laneDir(keys_, n.col % keys_);
            v.mine = n.type < typeHurt_.size() && typeHurt_[n.type];
            v.typed = n.type != 0;
            v.sel = n.sel;
            v.stack = n.stack;
            if (n.stack != 1) v.count = stackLabel(n);
            vis_.push_back(v);
        }
        // Drawn texture by texture (each arrow direction has its own): a
        // change of texture is a new draw call, thousands of them per frame
        // on a spam chart otherwise.
        for (int d = 0; d <= gfx::kCenter; ++d)
            for (const VisNote& v : vis_)
                if (!v.mine && v.dir == d) gfx::drawNote(d, {v.cx, v.y}, lw * 0.82f, 1.0f);
        for (const VisNote& v : vis_) {
            if (v.mine) DrawCircleV({v.cx, v.y}, lw * 0.32f, Color{220, 40, 60, 255});
            else if (v.typed) DrawCircleV({v.cx + lw * 0.3f, v.y - lw * 0.3f}, 5, gfx::rgb(0xFFD54A));
            if (v.sel) DrawRectangleLinesEx({v.cx - lw * 0.48f, v.y - lw * 0.48f, lw * 0.96f, lw * 0.96f}, 2, gfx::rgb(0xFFFFFF));
        }
        float lastLabel[2 * kMaxKeys];  // "xN" (stacked notes) only where it has room
        std::fill(std::begin(lastLabel), std::end(lastLabel), -1e9f);
        for (const VisNote& v : vis_) {
            if (v.stack == 1) continue;
            const int c = std::clamp(int((v.cx - x0) / lw), 0, 2 * kMaxKeys - 1);
            if (std::fabs(v.y - lastLabel[c]) < 16.0f) continue;
            lastLabel[c] = v.y;
            // As small as it must be to stay in its lane (a count of 19,729 digits too).
            const std::string label = "x" + v.count;
            float size = 14;
            if (const float w = gfx::measure(FontId::Ui, label, size).x; w > lw * 0.9f) size = std::max(7.0f, size * lw * 0.9f / w);
            gfx::text(FontId::Ui, label, v.cx + lw * 0.42f, v.y + 2, size, kAccent, Align::Right, 1.0f);
        }
        vis_.clear();
        clipLanes(false);
        // Mouse cursor cell / selection box
        int col = 0;
        double t = 0;
        if (boxing_) {
            const Rectangle r{std::min(boxA_.x, ui_.mouse.x), std::min(boxA_.y, ui_.mouse.y), std::fabs(ui_.mouse.x - boxA_.x),
                              std::fabs(ui_.mouse.y - boxA_.y)};
            DrawRectangleRec(r, Color{255, 255, 255, 30});
            DrawRectangleLinesEx(r, 1.5f, Color{255, 255, 255, 160});
        } else if (mouseCell(col, t)) {
            const float y = ly + float((t - cur_) * pp);
            clipLanes(true);
            DrawRectangleRec({x0 + col * lw + 2, y - lw * 0.45f, lw - 4, lw * 0.9f}, Color{255, 255, 255, 40});
            clipLanes(false);
        } else if (mouseEventCell(t)) {
            const float y = ly + float((t - cur_) * pp);
            DrawRectangleRec({ex + 2, y - lw * 0.45f, lw - 4, lw * 0.9f}, Color{255, 255, 255, 40});
        }
        // Strum line and receptors
        DrawRectangleRec({ex - 6, ly - 2, gridR - ex + 12, 4}, Color{255, 220, 120, 220});
        clipLanes(true);
        for (int c = c0; c < c1; ++c) {
            const int dir = gfx::laneDir(keys_, c % keys_);
            gfx::drawReceptor(dir, {x0 + (c + 0.5f) * lw, ly}, lw * 0.82f, Color{200, 190, 230, 120});
        }
        clipLanes(false);
        // Top bar
        DrawRectangleRec({0, 0, gfx::W, 40}, Color{8, 5, 14, 235});
        gfx::text(FontId::Ui, "EVENTS", ex + lw * 0.5f, 10, 16, gfx::fade(WHITE, 0.6f), Align::Center);
        if (!wide) {
            gfx::text(FontId::Ui, "OPPONENT", x0 + lw * keys_ * 0.5f, 8, 22, gfx::fade(WHITE, 0.75f), Align::Center);
            gfx::text(FontId::Ui, "PLAYER", x0 + lw * keys_ * 1.5f, 8, 22, gfx::fade(WHITE, 0.75f), Align::Center);
            return;
        }
        // A wide chart: each side's name over its part on screen, the lane
        // numbers (1 to the key count, each side) and the lane bar.
        for (int side = 0; side < 2; ++side) {
            const float a = std::max(vl, x0 + lw * keys_ * side), b = std::min(vr, x0 + lw * keys_ * (side + 1));
            if (b - a > 70) gfx::text(FontId::Ui, side ? "PLAYER" : "OPPONENT", (a + b) * 0.5f, 1, 17, gfx::fade(WHITE, 0.75f), Align::Center);
        }
        const int every = lw >= 24 ? 2 : 4;
        for (int c = c0; c < c1; ++c) {
            const int lane = c % keys_;
            if (lane % every != 0 && lane != keys_ - 1) continue;
            const float cx = x0 + (c + 0.5f) * lw;
            if (cx < vl + 4 || cx > vr - 4) continue;
            gfx::text(FontId::Ui, std::to_string(lane + 1), cx, 18, 12, gfx::fade(WHITE, 0.55f), Align::Center);
        }
        const Rectangle bar = laneBar();
        const float total = float(cols), shown = (vr - vl) / lw;
        DrawRectangleRounded(bar, 1.0f, 4, Color{40, 32, 60, 255});
        const float split = bar.x + bar.width * float(keys_) / total;  // where the player's lanes start
        DrawRectangleRec({split - 1, bar.y - 1, 2, bar.height + 2}, Color{200, 170, 255, 200});
        DrawRectangleRounded({bar.x + bar.width * colScroll_ / total, bar.y, std::max(8.0f, bar.width * shown / total), bar.height},
                             1.0f, 4, laneDrag_ ? kAccent : Color{170, 140, 220, 255});
    }

    // ---------------------------------------------------------- preview --
    // The preview window (Charting tab, issue #36), moved by its title bar
    // and resized by its corner: either the notes coming to the strums at the
    // song's scroll speed (quick), or the song as the game plays it - stage,
    // characters, Lua scripts and events of the chart as it is here, at the
    // editor's time (Psych's playtest from here, in a window).
    enum PreviewMode { kPreviewOff = 0, kPreviewNotes = 1, kPreviewFull = 2 };
    static constexpr float kTitleH = 20, kGrip = 16;

    Rectangle previewView() const {
        return {previewRect_.x, previewRect_.y + kTitleH, previewRect_.width, previewRect_.height - kTitleH};
    }
    void clampPreview() {
        previewRect_.width = clampv(previewRect_.width, 160.0f, gfx::W);
        previewRect_.height = clampv(previewRect_.height, 110.0f, gfx::H);
        previewRect_.x = clampv(previewRect_.x, 0.0f, gfx::W - previewRect_.width);
        previewRect_.y = clampv(previewRect_.y, 0.0f, gfx::H - previewRect_.height);
    }
    void savePreview() {
        Settings& s = app().settings;
        s.editorPreview = previewMode_;
        s.editorPreviewDown = previewDown_;
        s.editorPreviewBox[0] = previewRect_.x;
        s.editorPreviewBox[1] = previewRect_.y;
        s.editorPreviewBox[2] = previewRect_.width;
        s.editorPreviewBox[3] = previewRect_.height;
        app().saveSettings();
    }

    // Moving and resizing. True while the mouse is on the window (or holds it).
    bool previewMouse() {
        const Rectangle box = previewRect_;
        const Vector2 m = ui_.mouse;
        if (ui_.click && CheckCollisionPointRec(m, {box.x + box.width - kGrip, box.y + box.height - kGrip, kGrip, kGrip})) {
            previewDrag_ = 2;
            previewGrab_ = {box.x + box.width - m.x, box.y + box.height - m.y};
        } else if (ui_.click && CheckCollisionPointRec(m, {box.x, box.y, box.width, kTitleH})) {
            previewDrag_ = 1;
            previewGrab_ = {m.x - box.x, m.y - box.y};
        }
        if (previewDrag_ == 1) {
            previewRect_.x = m.x - previewGrab_.x;
            previewRect_.y = m.y - previewGrab_.y;
        } else if (previewDrag_ == 2) {
            previewRect_.width = m.x + previewGrab_.x - box.x;
            previewRect_.height = m.y + previewGrab_.y - box.y;
        }
        clampPreview();
        const bool held = previewDrag_ != 0;
        if (held && !IsMouseButtonDown(MOUSE_BUTTON_LEFT)) {
            previewDrag_ = 0;
            savePreview();
        }
        return held || CheckCollisionPointRec(m, box);
    }

    void drawPreviewWindow() {
        const Rectangle box = previewRect_, view = previewView();
        DrawRectangleRounded(box, 0.03f, 6, Color{8, 5, 14, 255});
        if (previewMode_ == kPreviewFull) drawFullPreview(view);
        else drawPreview(view);
        // Title bar (drag to move) and the corner (drag to resize).
        const bool hot = previewDrag_ == 1 || CheckCollisionPointRec(ui_.mouse, {box.x, box.y, box.width, kTitleH});
        DrawRectangleRec({box.x, box.y, box.width, kTitleH}, hot ? Color{70, 54, 108, 255} : Color{44, 34, 70, 255});
        std::string title = previewMode_ == kPreviewFull ? "PREVIEW  full visuals" : "PREVIEW  notes";
        if (previewDown_) title += "  (downscroll)";
        if (previewMode_ == kPreviewFull && editGen_ != fullGen_ && !autoRebuild()) title += "  - chart changed: Reload preview";
        BeginScissorMode(int(gfx::canvasOrigin().x + box.x * gfx::canvasScale()), int(gfx::canvasOrigin().y + box.y * gfx::canvasScale()),
                         int(box.width * gfx::canvasScale()), int(kTitleH * gfx::canvasScale()));
        gfx::text(FontId::Ui, title, box.x + 8, box.y + 2, 15, gfx::fade(WHITE, 0.8f));
        EndScissorMode();
        const float gx = box.x + box.width, gy = box.y + box.height;
        const Color gc = previewDrag_ == 2 ? kAccent : gfx::fade(WHITE, 0.45f);
        for (int i = 1; i <= 3; ++i)
            DrawLineEx({gx - 4.0f * i - 2, gy - 2}, {gx - 2, gy - 4.0f * i - 2}, 1.5f, gc);
        DrawRectangleRoundedLinesEx(box, 0.03f, 6, 1.5f, Color{110, 92, 150, 220});
    }

    // Notes only: the strums, and the notes coming up (down, in downscroll) to them.
    void drawPreview(const Rectangle box) {
        const int cols = 2 * keys_;
        const float lw = std::min(26.0f * std::max(1.0f, box.width / 228.0f), (box.width - 16) / float(cols));
        const bool down = previewDown_;
        const float x0 = box.x + (box.width - lw * cols) * 0.5f, recY = down ? box.y + box.height - 26 : box.y + 26;
        const double pp = 0.45 * speed_ * (lw / 112.0) * 1.6;  // pixels per ms, as Psych scales it
        const float sign = down ? -1.0f : 1.0f;
        const double ahead = (down ? recY - box.y : box.y + box.height - recY) / pp;
        const double behind = (down ? box.y + box.height - recY : recY - box.y) / pp;
        const Vector2 o = gfx::canvasOrigin();
        const float cs = gfx::canvasScale();
        BeginScissorMode(int(o.x + box.x * cs), int(o.y + box.y * cs), int(box.width * cs), int(box.height * cs));
        for (int c = 0; c < cols; ++c)
            gfx::drawReceptor(gfx::laneDir(keys_, c % keys_), {x0 + (c + 0.5f) * lw, recY}, lw * 0.9f, Color{200, 190, 230, 150});
        float lastY[2 * kMaxKeys];
        std::fill(std::begin(lastY), std::end(lastY), -1e9f);
        const Stats& st = stats();
        auto r = notesIn(cur_ - behind - st.maxLen, cur_ + ahead);
        for (auto it = r.first; it != r.second; ++it) {
            const EdNote& n = *it;
            if (n.col >= 2 * kMaxKeys) continue;
            const float y = recY + sign * float((n.t - cur_) * pp);
            const float cx = x0 + (n.col + 0.5f) * lw;
            const int dir = gfx::laneDir(keys_, n.col % keys_);
            if (n.len > 0) {
                const float yEnd = recY + sign * float((n.t + n.len - cur_) * pp);
                const float y0 = n.t < cur_ ? recY : y;
                if (n.t + n.len > cur_) gfx::drawSustain(dir == gfx::kCenter ? gfx::kUp : dir, cx, y0, yEnd, lw * 0.3f, 0.8f, true);
            }
            if (n.t < cur_ - 1 || std::fabs(y - lastY[n.col]) < 2.0f) continue;  // played already / same pixel row
            lastY[n.col] = y;
            VisNote v;
            v.cx = cx;
            v.y = y;
            v.dir = dir;
            v.mine = n.type < typeHurt_.size() && typeHurt_[n.type];
            vis_.push_back(v);
            if (vis_.size() > 20000) break;
        }
        for (int d = 0; d <= gfx::kCenter; ++d)
            for (const VisNote& v : vis_)
                if (!v.mine && v.dir == d) gfx::drawNote(d, {v.cx, v.y}, lw * 0.9f, 1.0f);
        for (const VisNote& v : vis_)
            if (v.mine) DrawCircleV({v.cx, v.y}, lw * 0.3f, Color{220, 40, 60, 255});
        vis_.clear();
        EndScissorMode();
    }

    // While the preview plays: its own downscroll, no BOTPLAY text and no
    // sound effects (the editor's sound is the song's).
    struct PreviewScope {
        Settings& s;
        const bool down, botText;
        PreviewScope(Settings& st, bool d) : s(st), down(st.downscroll), botText(st.botplayText) {
            s.downscroll = d;
            s.botplayText = false;
            sfxMute(true);
        }
        ~PreviewScope() {
            s.downscroll = down;
            s.botplayText = botText;
            sfxMute(false);
        }
        PreviewScope(const PreviewScope&) = delete;
        PreviewScope& operator=(const PreviewScope&) = delete;
    };

    void edited() {
        ++editGen_;
        editAt_ = app().now;
    }
    // Changes to the chart start the preview again by themselves, unless the
    // chart is so large that writing it out takes a while (then the button).
    bool autoRebuild() const { return buildMs_ < 120.0; }

    // The game's own play screen, made again from the editor's chart when the
    // chart changes, the time goes back or downscroll is switched; between
    // those it plays on at the editor's time.
    void updateFullPreview(double dt) {
        App& a = app();
        if (previewMode_ != kPreviewFull) {
            full_.reset();
            fullDrawn_ = false;
            fullError_.clear();
            return;
        }
        const bool idle = !IsMouseButtonDown(MOUSE_BUTTON_LEFT) && a.now - editAt_ > 0.35;
        bool rebuild = reloadFull_ || fullDown_ != previewDown_ || (editGen_ != fullGen_ && idle && autoRebuild());
        if (!full_ && fullError_.empty()) rebuild = true;  // just switched on
        // Back in time: what the scripts did cannot be undone, so it starts again from there.
        if (full_ && !full_->previewFailed() && cur_ < fullMs_ - 1.0) rebuild = true;
        if (rebuild) buildFull();
        if (!full_) return;
        fullMs_ = cur_;
        PreviewScope scope(a.settings, previewDown_);
        full_->setPreviewTime(cur_);
        full_->update(dt);
    }

    void buildFull() {
        App& a = app();
        reloadFull_ = false;
        fullGen_ = editGen_;
        fullDown_ = previewDown_;
        fullMs_ = cur_;
        fullError_.clear();
        full_.reset();  // one at a time: the old one gives back what it took first
        std::error_code ec;
        fs::create_directories(toPath(a.userDir + "cache"), ec);
        // Stacked notes (a count chart's, of any size) go to the preview as
        // a .ghn - each stack one note counting for all of them, as the game
        // plays it - never written out one by one.
        bool counted = autoCharted_ || compressedSpam_;  // an AutoChart chart keeps its mark (the shame watermark) in the preview
        for (const EdNote& n : notes_)
            if (n.stack != 1) {
                counted = true;
                break;
            }
        const std::string path = a.userDir + (counted ? "cache/editor-preview.ghn" : "cache/editor-preview.json");
        const double t0 = nowSec();
        if (counted) {
            Chart c;
            std::string err;
            const bool built = chartForCount(c, err, true);
            c.autoCharted = autoCharted_;
            if (!built || !writeGhnPreview(path, c, err)) {  // compressed spam stays compressed spam (issue #51)
                fullError_ = err.empty() ? "cannot write " + path : err;
                return;
            }
        } else if (!writeText(toPath(path), buildJson(true))) {
            fullError_ = "cannot write " + path;
            return;
        }
        buildMs_ = (nowSec() - t0) * 1000.0;
        PlayRequest r;
        r.songId = songId_;
        r.diff = diff_;
        r.preview = true;
        r.chartFile = path;
        r.previewFromMs = std::max(0.0, cur_);
        full_ = std::make_unique<PlayState>(r);
        PreviewScope scope(a.settings, previewDown_);
        full_->setPreviewTime(r.previewFromMs);
        full_->enter();
    }

    // The play screen drawn into a picture the size of the window, shown there.
    void drawFullPreview(const Rectangle view) {
        App& a = app();
        const float cs = gfx::canvasScale();
        const int w = std::max(16, int(view.width * cs)), h = std::max(16, int(view.height * cs));
        if (full_ && full_->previewReady() && !gfx::frameTargetActive()) {
            if (!fullRt_.id || fullRt_.texture.width != w || fullRt_.texture.height != h) {
                if (fullRt_.id) UnloadRenderTexture(fullRt_);
                fullRt_ = LoadRenderTexture(w, h);
                SetTextureFilter(fullRt_.texture, TEXTURE_FILTER_BILINEAR);
            }
            gfx::endCanvas();
            gfx::beginFrameTarget(fullRt_);
            ClearBackground(BLACK);
            {
                PreviewScope scope(a.settings, previewDown_);
                full_->draw();
            }
            gfx::drawLetterbox();  // what is past the game's picture, as in the game's window
            gfx::endFrameTarget();
            gfx::beginCanvas();
            fullDrawn_ = true;
        }
        if (fullDrawn_ && fullRt_.id)
            DrawTexturePro(fullRt_.texture, {0, 0, float(fullRt_.texture.width), -float(fullRt_.texture.height)}, view, {0, 0}, 0, WHITE);
        std::string msg;
        if (!fullError_.empty()) msg = fullError_;
        else if (!full_) msg = "";
        else if (full_->previewFailed()) msg = full_->previewError().empty() ? "the song cannot be played" : full_->previewError();
        else if (!full_->previewReady()) msg = "Loading...";
        if (!msg.empty()) {
            if (fullDrawn_) DrawRectangleRec(view, gfx::fade(BLACK, 0.55f));
            gfx::text(FontId::Ui, msg, view.x + view.width * 0.5f, view.y + view.height * 0.5f - 10, 18, gfx::fade(WHITE, 0.85f),
                      Align::Center);
        }
    }

    // The chart a number of snaps further on (back, when negative).
    void stepBy(int steps) {
        if (playing_) stopPlay();
        const double b = snapBeat(beatAt(cur_)) + steps * snapBeats();
        cur_ = std::max(0.0, msAtBeat(b));
    }

    void drawInfo() {
        const float x = 18;
        float y = 56;
        auto line = [&](const std::string& s, Color c = kInk, float size = 18) {
            gfx::text(FontId::Ui, s, x, y, size, c);
            y += size + 5;
        };
        const bool touch = app().touchMode;
        DrawRectangleRounded({8, 48, 232, touch ? 418.0f : 330.0f}, 0.04f, 6, kPanel);
        line(title_, kAccent, 22);
        line(diff_ + (dirty_ ? "  (unsaved)" : ""), gfx::fade(WHITE, 0.7f));
        const int sec = sectionAt(cur_);
        const double beat = beatAt(cur_);
        line("Time  " + fmtTime(cur_ / 1000.0) + TextFormat(".%03d", int(std::fmod(std::max(0.0, cur_), 1000.0))));
        line(TextFormat("Beat %.2f  Step %d", beat, int(std::floor(beat * 4))));
        line(TextFormat("Section %d  BPM %.2f", sec, bpmAt(cur_)));
        line(TextFormat("Snap 1/%d  Zoom %.2fx", kSnaps[snapIdx_], zoom_));
        const Stats& st = stats();
        line("Notes " + st.total.shown());
        line(TextFormat("Events %d", int(events_.size())));
        if (st.selected) line(TextFormat("Selected %d", st.selected), gfx::rgb(0x9AE6FF));
        y += 6;
        if (touch) {
            // Touchscreens (issue #61): the chart moves with these, as the
            // wheel and the keys move it (UP and DOWN go on while held).
            const float bw = 107, bh = 40, x2 = x - 6 + bw + 6;
            if (ui_.button({x - 6, y, bw, bh}, "UP")) {
                stepBy(-1);
                holdDir_ = -1;
                holdNext_ = app().now + 0.35;
            }
            if (ui_.button({x2, y, bw, bh}, "DOWN")) {
                stepBy(1);
                holdDir_ = 1;
                holdNext_ = app().now + 0.35;
            }
            y += bh + 6;
            if (ui_.button({x - 6, y, bw, bh}, "SECTION -")) gotoSection(std::max(0, sectionAt(cur_) - 1));
            if (ui_.button({x2, y, bw, bh}, "SECTION +")) gotoSection(sectionAt(cur_) + 1);
            y += bh + 6;
            if (ui_.button({x - 6, y, bw, bh}, "ZOOM -")) zoom_ = std::max(0.25f, zoom_ / 1.25f);
            if (ui_.button({x2, y, bw, bh}, "ZOOM +")) zoom_ = std::min(8.0f, zoom_ * 1.25f);
            y += bh + 6;
            if (ui_.button({x - 6, y, bw, bh}, "SNAP -")) snapIdx_ = std::max(0, snapIdx_ - 1);
            if (ui_.button({x2, y, bw, bh}, "SNAP +")) snapIdx_ = std::min(int(std::size(kSnaps)) - 1, snapIdx_ + 1);
            return;
        }
        static const char* help[] = {"SPACE play", "Wheel/W/S move", "A/D section (SHIFT: 4)", "LEFT/RIGHT snap",
                                     "Click add/select", "SHIFT+drag select", "Ctrl+C/X/V copy, cut",
                                     "DEL delete", "M mirror", "Ctrl+Z/Y undo", "ENTER save+play"};
        for (const char* h : help) line(h, gfx::fade(WHITE, 0.55f), 15);
        if (wideGrid() && !(previewMode_ != kPreviewOff && CheckCollisionRecs(previewRect_, {x, y, 222, 20})))
            line("Ctrl+wheel / top bar: lanes", gfx::fade(WHITE, 0.55f), 15);
    }

    // Touchscreens: the PLAY, SAVE, UNDO and BACK buttons sit at the top
    // right, over the panel's tabs; the panel then starts below them (as far
    // as they reach into the picture: on a screen of another shape they may
    // sit in the black bar above it).
    float panelShift() const {
        const App& a = app();
        if (!a.touchMode) return 0;
        std::vector<Rectangle> keys;
        a.touch.buttonRects(keys);
        float bottom = 0;
        for (const Rectangle& r : keys) {
            const Vector2 tl = gfx::toCanvas({r.x, r.y}), br = gfx::toCanvas({r.x + r.width, r.y + r.height});
            if (br.x > kPanelX - 8 && tl.y < 88) bottom = std::max(bottom, br.y);
        }
        return std::max(0.0f, bottom + 6 - 46);
    }

    // The tabbed panel. Immediate mode: drawing and clicks happen together.
    void drawPanel() {
        if (ui_.click) ui_.focus.clear();  // a click anywhere ends typing; a text field takes it back
        const float top = panelShift(), gap = top > 0 ? 6.0f : 8.0f;  // the rows a little closer when it moves down
        DrawRectangleRounded({kPanelX - 8, 46 + top, gfx::W - kPanelX, gfx::H - 54 - top}, 0.03f, 6, kPanel);
        static const char* tabs[] = {"Song", "Section", "Note", "Events", "Charting", "EZ Spam"};
        const float tw = (gfx::W - kPanelX - 16) / 6.0f;
        for (int i = 0; i < 6; ++i)
            if (ui_.button({kPanelX + i * tw, 52 + top, tw - 4, 30}, tabs[i], tab_ == i)) tab_ = i;
        const float x = kPanelX, w = gfx::W - kPanelX - 18;
        float y = 96 + top;
        auto row = [&](float h = 30) {
            const Rectangle r{x, y, w, h};
            y += h + gap;
            return r;
        };
        auto half = [&](int i) { return Rectangle{x + i * (w * 0.5f + 4), y, w * 0.5f - 4, 30}; };
        auto heading = [&](const std::string& s) {
            gfx::text(FontId::Ui, s, x, y, 18, kAccent);
            y += 26;
        };
        switch (tab_) {
            case 0: {  // Song
                if (ui_.text("title", row(), "Song", title_)) dirty_ = statsDirty_ = true;
                if (ui_.text("p1", row(), "Player", player_)) dirty_ = statsDirty_ = true;
                if (ui_.text("p2", row(), "Opponent", opponent_)) dirty_ = statsDirty_ = true;
                if (ui_.text("gf", row(), "Girlfriend", gf_)) dirty_ = statsDirty_ = true;
                if (ui_.text("stage", row(), "Stage", stage_)) dirty_ = statsDirty_ = true;
                double bpm = sections_.empty() ? 120 : sections_[0].bpm;
                if (ui_.stepper(row(), "BPM", bpm, 1, 0.01, kNoTop, "%.2f")) setSectionBpm(0, bpm);
                if (ui_.stepper(row(), "Scroll speed", speed_, 0.1, 0.01, kNoTop, "%.2f")) {
                    dirty_ = statsDirty_ = true;
                    edited();  // the full preview scrolls at the speed that will be saved
                }
                double k = keys_;
                if (ui_.stepper(row(), "Keys", k, 1, 1, kMaxKeys, "%.0f")) setKeys(int(k));  // 1 to 1024 a side
                if (ui_.check(row(), "Needs voices", needsVoices_)) dirty_ = statsDirty_ = true;
                if (!eventsFile_.empty() && ui_.check(row(), "Events in events.json", eventsSeparate_)) dirty_ = statsDirty_ = true;
                if (autoCharted_) {
                    const Rectangle r = row();
                    gfx::text(FontId::Ui, "Save as: AutoChart .ghac (only)", r.x, r.y + 4, 17, kAccent);
                } else {
                    ui_.choice(row(), "Save as", {"Psych JSON", "Binary .ghc", "Both", "Count .ghn", "Compressed JSON"}, saveFormat_);
                }
                y += 6;
                if (ui_.button(half(0), "Save (F2)")) save(false);
                if (ui_.button(half(1), "Save and play")) {
                    if (save(true)) return;
                }
                y += 30 + gap;
                if (ui_.button(half(0), "Reload audio")) reloadAudio();
                if (ui_.button(half(1), reloadArmed_ ? "Reload: unsaved, again" : "Reload chart")) reloadChart();
                y += 30 + gap;
                if (ui_.button(half(0), "Clear notes")) {
                    snapshot();
                    notes_.clear();
                    dirty_ = statsDirty_ = true;
                }
                if (ui_.button(half(1), "Clear events")) {
                    snapshot();
                    events_.clear();
                    selEvent_ = -1;
                    dirty_ = statsDirty_ = true;
                }
                y += 30 + gap;
                gfx::text(FontId::Ui, "FL Studio (SNIFF): drop .flp, .fsc or MIDI files here", x, y, 15, kDim);
                y += 20;
                if (ui_.button(half(0), "Open FL Studio files")) {
                    if (platform::touchFirst()) {  // the phone's file manager answers later (update)
                        platform::resetImport();
                        flpPicking_ = true;
                    }
                    pendingFlp_ = platform::pickFiles("FL Studio projects, scores or MIDI files", "*.flp;*.fsc;*.mid;*.midi");
                }
                if (ui_.button(half(1), flpMode_ == 1 ? "Several: overlaid" : flpMode_ == 2 ? "Several: one after another" : "Several: Auto"))
                    flpMode_ = (flpMode_ + 1) % 3;
                y += 30 + gap;
                gfx::text(FontId::Ui, "C3-D#3 player, C4-D#4 opponent, F3/F#3 camera", x, y, 15, kDim);
                y += 24;
                break;
            }
            case 1: {  // Section
                const int s = sectionAt(cur_);
                EdSection& sec = section(s);
                heading(TextFormat("Section %d", s));
                bool must = sec.mustHit, gf = sec.gf, alt = sec.altAnim;
                if (ui_.check(row(), "Must hit section (camera on the player)", must)) { snapshot(); section(s).mustHit = must; dirty_ = statsDirty_ = true; }
                if (ui_.check(row(), "GF section (girlfriend sings)", gf)) { snapshot(); section(s).gf = gf; dirty_ = statsDirty_ = true; }
                if (ui_.check(row(), "Alt animation (opponent)", alt)) { snapshot(); section(s).altAnim = alt; dirty_ = statsDirty_ = true; }
                double beats = section(s).beats;
                if (ui_.stepper(row(), "Beats", beats, 0.25, 0.125, kNoTop, "%.3g")) {
                    snapshot();
                    section(s).beats = beats;
                    rebuildStarts();
                    dirty_ = statsDirty_ = true;
                }
                // Time signature: 7/16 is 7 sixteenth notes, 1.75 beats (Psych's sectionBeats).
                {
                    static const std::vector<std::string> dens = {"/2", "/4", "/8", "/16", "/32"};
                    static const int denVal[] = {2, 4, 8, 16, 32};
                    int di = 1;
                    double num = section(s).beats;
                    for (int k : {1, 2, 3, 4, 0}) {  // 4/4 rather than 2/2, 7/16 for 1.75 beats
                        const double n = section(s).beats * denVal[k] / 4.0;
                        if (std::fabs(n - std::round(n)) < 1e-6) { di = k; num = std::round(n); break; }
                    }
                    const Rectangle r = row();
                    gfx::text(FontId::Ui, "Time signature", r.x, r.y + 6, 18, kDim);
                    double numEdit = num;
                    int denEdit = di;
                    const bool c1 = ui_.stepper({r.x + 130, r.y, 150, r.height}, "", numEdit, 1, 1, kNoTop, "%.0f");
                    const bool c2 = ui_.choice({r.x + 286, r.y, r.width - 286, r.height}, "", dens, denEdit, 0);
                    if (c1 || c2) {
                        snapshot();
                        section(s).beats = std::max(0.125, std::round(numEdit) * 4.0 / denVal[denEdit]);
                        rebuildStarts();
                        dirty_ = statsDirty_ = true;
                    }
                }
                if (ui_.button(row(), "Same length for every section after this")) {
                    snapshot();
                    for (int k = s + 1; k < int(sections_.size()); ++k) sections_[size_t(k)].beats = section(s).beats;
                    rebuildStarts();
                    dirty_ = statsDirty_ = true;
                }
                double sbpm = section(s).bpm;
                if (ui_.stepper(row(), "Section BPM", sbpm, 1, 0.01, kNoTop, "%.2f")) setSectionBpm(s, sbpm);
                y += 4;
                {
                    const float tw3 = (w - 8) / 3.0f;
                    if (ui_.button({x, y, tw3 - 2, 30}, "Copy (Ctrl+C)")) copySelectionOrSection();
                    if (ui_.button({x + tw3 + 2, y, tw3 - 2, 30}, "Cut (Ctrl+X)")) cutSelectionOrSection();
                    if (ui_.button({x + 2 * tw3 + 4, y, tw3 - 2, 30}, "Paste (Ctrl+V)")) paste();
                    y += 30 + gap;
                }
                if (ui_.button(half(0), "Clear notes")) clearSection(true, false);
                if (ui_.button(half(1), "Clear events")) clearSection(false, true);
                y += 30 + gap;
                if (ui_.button(half(0), "Swap sides")) swapSides();
                if (ui_.button(half(1), "Mirror lanes")) mirror();
                y += 30 + gap;
                ui_.stepper(row(), "Sections back", copyBack_, 1, 1, std::max(1.0, double(sections_.size())), "%.0f");
                if (ui_.button(row(), "Copy notes from that section")) copyLastSection(int(copyBack_));
                // JS Engine: a range of sections to the clipboard (paste puts it at the line).
                {
                    const Rectangle r = row();
                    gfx::text(FontId::Ui, "Sections", r.x, r.y + 6, 18, kDim);
                    const double top = std::max(0.0, double(sections_.size()) - 1);
                    ui_.stepper({r.x + 80, r.y, 150, r.height}, "", rangeFrom_, 1, 0, top, "%.0f");
                    gfx::text(FontId::Ui, "to", r.x + 238, r.y + 6, 18, kDim);
                    ui_.stepper({r.x + 262, r.y, r.width - 262, r.height}, "", rangeTo_, 1, 0, top, "%.0f");
                }
                if (ui_.button(row(), "Copy that range of sections")) copySectionRange(int(rangeFrom_), int(rangeTo_));
                if (ui_.button(row(), "Select all notes of the section (Ctrl+A)")) selectSection();
                break;
            }
            case 2: {  // Note
                EdNote* n = firstSelected();
                const int count = selectedCount();
                heading(count == 0 ? std::string("No note selected") : count == 1 ? std::string("Selected note")
                                                                                   : TextFormat("%d notes selected", count));
                if (ui_.choice(row(), "Type", noteTypes_, typeIdx_))
                    applyToSelection([&](EdNote& e) { e.type = typeId(noteTypes_[size_t(typeIdx_)]); });
                if (n) {
                    double t = n->t;
                    if (ui_.stepper(row(), "Time (ms)", t, 60000.0 / bpmAt(n->t) * snapBeats(), 0, kNoTop, "%.1f")) {
                        const double d = t - n->t;
                        applyToSelection([&](EdNote& e) { e.t = std::max(0.0, e.t + d); });
                    }
                    double len = n->len;
                    if (ui_.stepper(row(), "Hold (ms)", len, 60000.0 / bpmAt(n->t) * snapBeats(), 0, kNoTop, "%.1f"))
                        applyToSelection([&](EdNote& e) { e.len = len; });
                    Count st = stackOf(*n);  // any number of notes, typed or stepped (issue #36)
                    if (ui_.countStepper(row(), "Stacked notes", st)) applyToSelection([&](EdNote& e) { setStack(e, st); });
                    if (ui_.button(half(0), "Delete")) deleteSelection();
                    if (ui_.button(half(1), "Unselect")) clearSelection();
                    y += 30 + gap;
                }
                y += 6;
                heading("Spam tools");
                ui_.countStepper(row(), "Stack amount", stackAmount_);
                if (ui_.button(row(), "Stack the selected notes")) {
                    const Count k = stackAmount_;
                    applyToSelection([&](EdNote& e) { setStack(e, k); });
                }
                static const std::vector<std::string> patterns = {"One lane", "Stairs up", "Stairs down", "Random", "Zigzag"};
                static const std::vector<std::string> sides = {"Opponent", "Player", "Both"};
                ui_.choice(row(), "Pattern", patterns, fillPattern_);
                if (fillPattern_ == 0) {
                    double lane = fillLane_;
                    if (ui_.stepper(row(), "Lane", lane, 1, 0, keys_ - 1, "%.0f")) fillLane_ = int(lane);
                }
                ui_.choice(row(), "Side", sides, fillSide_);
                if (ui_.button(row(), "Fill the section (one note per snap)")) fillSection(fillPattern_, fillSide_);
                break;
            }
            case 3: {  // Events
                psych::ChartEvent* e = selEvent_ >= 0 && selEvent_ < long(events_.size()) ? &events_[size_t(selEvent_)] : nullptr;
                if (e) {
                    // Events sharing this time: step through them.
                    int first = int(selEvent_), lastI = int(selEvent_);
                    while (first > 0 && events_[size_t(first - 1)].timeMs == e->timeMs) --first;
                    while (lastI + 1 < int(events_.size()) && events_[size_t(lastI + 1)].timeMs == e->timeMs) ++lastI;
                    heading(TextFormat("Event %d of %d at %.0f ms", int(selEvent_) - first + 1, lastI - first + 1, e->timeMs));
                    if (ui_.button(half(0), "< previous")) selEvent_ = selEvent_ > first ? selEvent_ - 1 : lastI;
                    if (ui_.button(half(1), "next >")) selEvent_ = selEvent_ < lastI ? selEvent_ + 1 : first;
                    y += 30 + gap;
                    int idx = int(std::find(eventNames_.begin(), eventNames_.end(), e->name) - eventNames_.begin());
                    if (idx >= int(eventNames_.size())) {
                        eventNames_.push_back(e->name);
                        idx = int(eventNames_.size()) - 1;
                    }
                    if (ui_.dropdown("evname", row(), "Event", eventNames_, idx, 64)) {
                        snapshot();
                        e->name = eventNames_[size_t(idx)];
                        eventIdx_ = idx;
                        dirty_ = statsDirty_ = true;
                    }
                    if (ui_.text("ev1", row(), "Value 1", e->v1)) dirty_ = statsDirty_ = true;
                    if (ui_.text("ev2", row(), "Value 2", e->v2)) dirty_ = statsDirty_ = true;
                    drawEventHelp(e->name, y);
                    if (ui_.button(half(0), "Add here")) {
                        snapshot();
                        psych::ChartEvent c = *e;
                        events_.insert(events_.begin() + selEvent_ + 1, c);
                        ++selEvent_;
                        dirty_ = statsDirty_ = true;
                    }
                    if (ui_.button(half(1), "Remove")) {
                        snapshot();
                        events_.erase(events_.begin() + selEvent_);
                        selEvent_ = -1;
                        dirty_ = statsDirty_ = true;
                    }
                    y += 30 + gap;
                } else {
                    heading("New events");
                    ui_.dropdown("evnew", row(), "Event", eventNames_, eventIdx_, 64);
                    ui_.text("nv1", row(), "Value 1", eventV1_);
                    ui_.text("nv2", row(), "Value 2", eventV2_);
                    if (!eventNames_.empty()) drawEventHelp(eventNames_[size_t(eventIdx_)], y);
                    if (ui_.button(row(), "Add at the line")) {
                        snapshot();
                        psych::ChartEvent c;
                        c.timeMs = msAtBeat(snapBeat(beatAt(cur_)));
                        c.name = eventNames_.empty() ? std::string("Hey!") : eventNames_[size_t(eventIdx_)];
                        c.v1 = eventV1_;
                        c.v2 = eventV2_;
                        events_.push_back(c);
                        sortEvents();
                        selEvent_ = findEvent(c.timeMs, 0.01);
                        dirty_ = statsDirty_ = true;
                    }
                    gfx::text(FontId::Ui, "Click the EVENTS lane to add or select one;", x, y, 16, kDim);
                    gfx::text(FontId::Ui, "right click removes it.", x, y + 20, 16, kDim);
                }
                break;
            }
            case 4: {  // Charting
                if (ui_.stepper(row(), "Playback rate", playRate_, 0.05, 0.25, 3, "%.2fx") && playing_) app().mixer.setRate(playRate_);
                if (ui_.stepper(row(), "Music volume", instVol_, 0.1, 0, 1, "%.1f")) applyVolumes();
                if (ui_.stepper(row(), "Voices volume", voiceVol_, 0.1, 0, 1, "%.1f")) applyVolumes();
                if (ui_.check(row(), "Mute voices", muteVoices_)) applyVolumes();
                ui_.check(row(), "Hit sounds: player", hitPlayer_);
                ui_.stepper(row(), "Player hitsound volume", hitVolPlayer_, 0.05, 0, 1, "%.2f");
                ui_.check(row(), "Hit sounds: opponent", hitOpponent_);
                ui_.stepper(row(), "Opponent hitsound volume", hitVolOpponent_, 0.05, 0, 1, "%.2f");
                ui_.check(row(), "Exact placement (section starts)", exactPlace_);
                // The preview window (move it by its title bar, resize it by its corner).
                if (ui_.choice(row(), "Preview", {"Off", "Notes only", "Full visuals"}, previewMode_)) savePreview();
                if (previewMode_ != kPreviewOff && ui_.check(row(), "Preview downscroll", previewDown_)) savePreview();
                if (previewMode_ == kPreviewFull && ui_.button(row(), "Reload preview")) reloadFull_ = true;
                ui_.check(row(), "Metronome", metronome_);
                double snap = snapIdx_;
                if (ui_.stepper(row(), "Snap (1/N)", snap, 1, 0, double(std::size(kSnaps) - 1), "%.0f")) snapIdx_ = int(snap);
                gfx::text(FontId::Ui, TextFormat("= 1/%d of a bar", kSnaps[snapIdx_]), x, y, 16, kDim);
                y += 24;
                double z = zoom_;
                if (ui_.stepper(row(), "Zoom", z, 0.25, 0.01, 1000, "%.2fx")) zoom_ = float(z);
                break;
            }
            case 5: {  // EZ Spam: JS Engine's "Note Spamming" tab
                heading("Note Spamming (as in JS Engine)");
                ui_.check(row(), "Enable EZ Spam Mode", ezMode_);
                auto twoButtons = [&](const char* a, const char* b, double& v, double lo, double hi) {
                    if (ui_.button(half(0), a)) v = clampv(v * 2, lo, hi);
                    if (ui_.button(half(1), b)) v = clampv(v / 2, lo, hi);
                    y += 30 + gap;
                };
                ui_.stepper(row(), "Spam Count", ezCount_, 1, 0, kNoTop, "%.4g");
                twoButtons("x2 Amount", "x0.5 Amount", ezCount_, 0, kNoTop);
                ui_.stepper(row(), "Spam Multiplier", ezMult_, 1, 0, kNoTop, "%.4g");
                twoButtons("x2 SM", "x0.5 SM", ezMult_, 0, kNoTop);
                ui_.stepper(row(), "Spam Scroll Amount", ezScroll_, 1, -kNoTop, kNoTop, "%.0f");
                ui_.stepper(row(), "Stretch Amount", ezStretch_, 1, 0, kNoTop, "%.4g");
                twoButtons("x2 SH", "x0.5 SH", ezStretch_, 0, kNoTop);
                if (ui_.button(row(), "Stretch Notes")) ezStretchNotes();
                ui_.stepper(row(), "Steps to Shift By", ezShift_, 1, -kNoTop, kNoTop, "%.4g");
                if (ui_.button(row(), "Shift Notes")) ezShiftNotes();
                ui_.stepper(row(), "Amount of Duplicates", ezDupes_, 1, 0, kNoTop, "%.0f");
                if (ui_.button(row(), "Duplicate Notes")) ezDuplicateNotes();
                const double placed = std::max(1.0, std::floor(ezCount_ * ezMult_));
                gfx::text(FontId::Ui,
                          ezMode_ ? TextFormat("Each note placed becomes %s notes, %.4g per step.", Count::fromDouble(placed).shown().c_str(), ezMult_)
                                  : "Placing a note places Spam Count x Spam Multiplier notes when on.",
                          x, y, 16, kDim);
                y += 22;
                break;
            }
            default: break;
        }
    }

    // ------------------------------------------------- FL Studio (SNIFF) --
    // The notes of an FL Studio pattern replace the chart's (undo brings them
    // back): the pattern named like this difficulty, else the first with notes
    // in SNIFF's lanes. Scores (.fsc) have no tempo: the chart's is kept.
    // What SNIFF reads: FL Studio projects and scores, and MIDI files (what FL
    // Studio Mobile's .flm songs export to).
    static bool isSniffFile(const std::string& f) {
        return endsWithI(f, ".flp") || endsWithI(f, ".fsc") || endsWithI(f, ".mid") || endsWithI(f, ".midi");
    }
    // One FL Studio file's chart: the pattern named like this difficulty,
    // else the first with notes in SNIFF's lanes.
    bool flpPart(const std::string& path, FlpProject& p, int& pattern, Chart& c, std::string& err) {
        if (!readFlpFile(path, p, err)) return false;
        pattern = -1;
        for (const FlpPattern& pat : p.patterns)
            if (equalsI(pat.name, diff_)) pattern = pat.number;
        return flpToChart(p, pattern, c, err, p.bpm > 0 ? 0.0 : bpmAt(0));
    }
    void importFlp(const std::string& path) {
        FlpProject p;
        std::string err;
        int pattern = -1;
        Chart c;
        if (!flpPart(path, p, pattern, c, err)) { flash("FL Studio: " + err); return; }
        loadFlpChart(c);
        flash(TextFormat("Imported %s notes from %s (%s, %.0f BPM)", fmtThousands((long long)c.notes.size()).c_str(),
                         pathStr(toPath(path).filename()).c_str(), flpPatternLabel(p, pattern < 0 ? flpChartPatterns(p, false).front() : pattern).c_str(),
                         c.bpmAt(0)));
    }
    // Several FL Studio files at once (issue #36: a chart split over 13
    // projects): one chart, the parts in their names' order (1, 2, ... 10),
    // put together as the JSON merging does - overlaid (each part the whole
    // song with some of its notes) or one after another (a part starting
    // again from 0 goes where the parts before it end) - as the FL Studio
    // panel says, Auto telling from the parts.
    void importFlpFiles(const std::vector<std::string>& files) {
        if (files.size() == 1) { importFlp(files[0]); return; }
        Chart all;
        std::string err;
        bool appended = false;
        if (!flpFilesToChart(files, diff_, bpmAt(0), flpMode_, all, err, &appended)) { flash("FL Studio: " + err); return; }
        loadFlpChart(all);
        flash(TextFormat("Imported %s notes from %d FL Studio files, %s (%.0f BPM)", fmtThousands((long long)all.notes.size()).c_str(),
                         int(files.size()), appended ? "one after another" : "overlaid", all.bpmAt(0)));
    }
    // A chart from FL Studio in place of the editor's notes (undo brings them back).
    void loadFlpChart(const Chart& c) {
        snapshot();
        keys_ = 4;
        sections_.clear();
        for (const SectionInfo& si : c.sections) {
            EdSection s;
            s.mustHit = si.mustHit;
            s.altAnim = si.alt;
            s.beats = si.beats;
            s.bpm = si.bpm;
            sections_.push_back(s);
        }
        notes_.clear();
        for (const Note& n : c.notes) {
            EdNote e;
            e.t = n.time;
            e.col = n.side ? keys_ + n.lane : n.lane;
            e.len = n.length;
            if (n.side == 1 && (n.flags & kFlagAlt)) e.type = typeId("Alt Animation");
            setStack(e, c.countOf(n));
            notes_.push_back(e);
        }
        sortNotes();
        rebuildStarts();
        dirty_ = statsDirty_ = true;
    }

    // ---------------------------------------------------------- EZ Spam --
    // JS Engine's "Note Spamming" tools, on the section under the line.
    // One step at the section's BPM, as JS Engine's 15000 / BPM.
    double sectionStepMs(int s) { return 15000.0 / std::max(1.0, section(s).bpm); }
    void ezStretchNotes() {
        snapshot();
        const int s = sectionAt(cur_);
        const double a = sectionStart(s), b = sectionStart(s + 1);
        for (EdNote& n : notes_) {
            if (n.t < a - 0.5 || n.t >= b - 0.5) continue;
            if (n.len > 0) n.len *= ezStretch_;
            n.t = std::max(a, a + (n.t - a) * ezStretch_);
        }
        sortNotes();
        dirty_ = statsDirty_ = true;
        flash(TextFormat("Stretched the section's notes x%.4g", ezStretch_));
    }
    void ezShiftNotes() {
        snapshot();
        const int s = sectionAt(cur_);
        const double a = sectionStart(s), b = sectionStart(s + 1), by = ezShift_ * sectionStepMs(s);
        for (EdNote& n : notes_)
            if (n.t >= a - 0.5 && n.t < b - 0.5) n.t = std::max(0.0, n.t + by);
        sortNotes();
        dirty_ = statsDirty_ = true;
        flash(TextFormat("Shifted the section's notes %.4g steps", ezShift_));
    }
    void ezDuplicateNotes() {
        snapshot();
        const int s = sectionAt(cur_);
        const double a = sectionStart(s), b = sectionStart(s + 1), by = ezShift_ * sectionStepMs(s);
        std::vector<EdNote> src;
        for (const EdNote& n : notes_)
            if (n.t >= a - 0.5 && n.t < b - 0.5) src.push_back(n);
        // Each copy moves "Steps to Shift By" further, as in JS Engine; as
        // many copies as memory holds (5,000,000 notes of the editor a click).
        const double dupes = std::floor(std::max(0.0, ezDupes_));
        const size_t room = src.empty() ? 0 : size_t(5000000) / src.size();
        const size_t made = size_t(std::min(dupes, double(room)));
        for (size_t d = 1; d <= made; ++d)
            for (EdNote n : src) {
                n.t = std::max(0.0, n.t + by * double(d));
                n.sel = false;
                notes_.push_back(n);
            }
        sortNotes();
        dirty_ = statsDirty_ = true;
        flash(TextFormat("%s notes added%s", fmtThousands((long long)(src.size() * made)).c_str(),
                         double(made) < dupes ? " (5,000,000 at most a click)" : ""));
    }
    // EZ Spam Mode: a note placed at (t, col) brings Spam Count x Spam
    // Multiplier - 1 more, each 1/Multiplier step later and Scroll Amount
    // lanes over (wrapping round both sides' lanes).
    void ezPlaceSpam(const EdNote& first) {
        const double total = std::floor(ezCount_ * ezMult_) - 1;  // the notes after the first
        if (!(total >= 1) || ezMult_ <= 0) return;
        const double gap = sectionStepMs(sectionAt(first.t)) / ezMult_;
        const int cols = keys_ * 2;
        const long long shift = (long long)std::fmod(std::floor(ezScroll_), double(cols));
        // Note k (1..total) is gap * k after the first and k * shift lanes over:
        // a lane gets every period-th note, gap * period apart. The notes of a
        // lane less than a millisecond apart are one note stacking them all
        // (what the game plays anyway), so a click can place any number of
        // notes: what it adds is a note a millisecond a lane at most.
        const long long g = std::gcd((shift % cols + cols) % cols == 0 ? cols : (shift % cols + cols) % cols, (long long)cols);
        const long long period = shift == 0 ? 1 : cols / g;
        const double laneGap = gap * double(period);
        constexpr size_t kMaxAdded = 5000000;  // notes added by one click: memory, not the count
        size_t added = 0;
        bool cut = false;
        for (long long r = 1; r <= period && double(r) <= total && !cut; ++r) {  // the lane of notes r, r + period, ...
            EdNote n = first;
            n.sel = false;
            n.len = 0;
            n.col = uint16_t(((first.col + r * shift) % cols + cols) % cols);
            const double count = std::floor((total - double(r)) / double(period)) + 1;  // notes in this lane
            double j = 0;  // the lane's notes placed so far
            while (j < count) {
                const double t = first.t + gap * double(r) + laneGap * j;
                // This note and those after it within 1 ms of it.
                double inMs = laneGap > 0 ? std::floor((1.0 - 1e-9) / laneGap) + 1 : count;
                inMs = std::min(inMs, count - j);
                n.t = t;
                setStack(n, Count::fromDouble(inMs));  // one stack, of any size, for the millisecond's notes
                notes_.push_back(n);
                if (++added >= kMaxAdded) cut = true;
                if (cut) break;
                j += inMs;
            }
        }
        sortNotes();
        dirty_ = statsDirty_ = true;
        if (cut) flash("EZ Spam: stopped at 5,000,000 notes of the editor (stacks of notes) for one click");
    }

    void drawEventHelp(const std::string& name, float& y) {
        std::string help;
        for (const EventInfo& e : kEvents)
            if (name == e.name) help = e.help;
        if (help.empty())
            if (auto it = eventHelp_.find(name); it != eventHelp_.end()) help = it->second;
        if (help.empty()) help = "A custom event: its script decides what the values do.";
        // Word wrap to the panel.
        const float maxW = gfx::W - kPanelX - 24;
        std::string lineText, word;
        auto flushLine = [&]() {
            gfx::text(FontId::Ui, lineText, kPanelX, y, 16, kDim);
            y += 20;
            lineText.clear();
        };
        for (size_t i = 0; i <= help.size(); ++i) {
            const char c = i < help.size() ? help[i] : ' ';
            if (c == ' ' || c == '\n') {
                const std::string cand = lineText.empty() ? word : lineText + " " + word;
                if (gfx::measure(FontId::Ui, cand, 16).x > maxW && !lineText.empty()) {
                    flushLine();
                    lineText = word;
                } else {
                    lineText = cand;
                }
                word.clear();
                if (c == '\n') flushLine();
            } else {
                word += c;
            }
        }
        if (!lineText.empty()) flushLine();
        y += 8;
    }

    // ------------------------------------------------------------- state --
    std::string songId_, diff_, error_, title_, player_, opponent_, gf_, stage_, flash_;
    const SongEntry* entry_ = nullptr;
    std::future<Prepared> job_;
    bool loaded_ = false, playing_ = false, dirty_ = false, dragging_ = false, backedUp_ = false, typing_ = false;
    bool needsVoices_ = true, eventsSeparate_ = true, boxing_ = false;
    bool hitPlayer_ = true, hitOpponent_ = true, metronome_ = false, muteVoices_ = false;
    double hitVolPlayer_ = 0.6, hitVolOpponent_ = 0.6, schedUpTo_ = 0;  // hitsound volumes; scheduled up to (ms)
    double rangeFrom_ = 0, rangeTo_ = 0;  // Section tab: a range of sections to copy
    bool audioOnly_ = false, reloadArmed_ = false;
    // The preview window (issue #36): what it shows (PreviewMode), its
    // downscroll, where it is (title bar included); 1 moving it, 2 resizing.
    int previewMode_ = 1, previewDrag_ = 0;
    bool previewDown_ = false;
    Rectangle previewRect_{12, 478, 228, 230};
    Vector2 previewGrab_{};
    // Full visuals: the game itself playing the chart as it is in the editor.
    std::unique_ptr<PlayState> full_;
    RenderTexture2D fullRt_{};
    bool fullDrawn_ = false, fullDown_ = false, reloadFull_ = false;
    unsigned editGen_ = 0, fullGen_ = 0;  // chart changes made / shown in the preview
    double editAt_ = -10, fullMs_ = 0, buildMs_ = 0;
    std::string fullError_;
    int saveFormat_ = kSaveJson;  // Song tab: Psych JSON, a binary .ghc, both (as the chart was found), or a count .ghn
    bool backedUpGhc_ = false, backedUpGhn_ = false;
    bool onceStacks_ = false;  // buildJson writes each stack's note once (for a count chart)
    bool autoCharted_ = false;  // made by AutoChart: saved as .ghac only
    CountTable bigStacks_;      // stacks past 4,294,967,295 notes (EdNote::big)
    std::vector<std::string> bigLabels_;  // their "x..." labels, made when first drawn
    // The chart came with compressed spam (issue #51: iutk's .bin, .raid or a
    // count file of God's Hand before 2.5.0): saved as iutk .bin, never as
    // God's Hand's formats or JSON, which list notes.
    bool compressedSpam_ = false;
    int holdDir_ = 0;        // a touchscreen's UP / DOWN held: the way it goes on
    double holdNext_ = 0;    // and when the next step comes
    Count stackOf(const EdNote& n) const {
        if (n.stack) return Count(n.stack);
        return n.big < bigStacks_.size() ? bigStacks_[n.big] : Count(1);
    }
    // The stack with no copy of a big one (a max-notes chart's are 8 KB each):
    // the table's own, or `small` filled in.
    const Count& stackRef(const EdNote& n, Count& small) const {
        if (!n.stack && n.big < bigStacks_.size()) return bigStacks_[n.big];
        small = Count(n.stack ? n.stack : 1);
        return small;
    }
    void addStackTo(const EdNote& n, Count& sum) const {  // sum += the stack
        if (n.stack) sum += Count(n.stack);
        else if (n.big < bigStacks_.size()) sum += bigStacks_[n.big];
        else sum += Count(1);
    }
    // "x..." over a stacked note, short ("4.2e9", "5.0e19725" past six
    // digits): a big stack's worked out once, not every frame.
    static std::string shortCount(const Count& c) {
        std::string s = c.shown(6, 0);
        if (const size_t e = s.find('e'); e != std::string::npos && e > 3) s.erase(3, e - 3);
        return s;
    }
    std::string stackLabel(const EdNote& n) {
        if (n.stack) return shortCount(Count(n.stack));
        if (n.big >= bigStacks_.size()) return "1";
        if (bigLabels_.size() < bigStacks_.size()) bigLabels_.resize(bigStacks_.size());
        std::string& l = bigLabels_[n.big];
        if (l.empty()) l = shortCount(bigStacks_[n.big]);
        return l;
    }
    void setStack(EdNote& n, const Count& c) {
        if (c.isZero() || (c.fits64() && c.w[0] <= kMaxStack)) {
            n.stack = c.isZero() ? 1u : uint32_t(c.w[0]);
            n.big = 0;
        } else {
            n.stack = 0;
            n.big = bigStacks_.intern(c);
        }
    }
    int flpMode_ = 0;                     // several FL Studio files at once: 0 Auto, 1 overlaid, 2 one after another
    bool flpPicking_ = false;             // a phone's file manager is choosing them
    std::vector<std::string> pendingFlp_;  // chosen, to import on the next update
    int keys_ = 4, snapIdx_ = 3, typeIdx_ = 0, tab_ = 2, eventIdx_ = 0, fillPattern_ = 1, fillSide_ = 1, fillLane_ = 0;
    // EZ Spam (JS Engine's Note Spamming tab)
    bool ezMode_ = false;
    double ezCount_ = 1, ezMult_ = 1, ezScroll_ = 0, ezStretch_ = 1, ezShift_ = 1, ezDupes_ = 1;
    long selEvent_ = -1;
    double cur_ = 0, lastT_ = 0, speed_ = 1, flashAt_ = -10, escAt_ = -10;
    double playRate_ = 1, instVol_ = 1, voiceVol_ = 1, copyBack_ = 1;
    Count stackAmount_{10};  // Spam tools: notes a stack gets (any number)
    float zoom_ = 1.0f;
    float colScroll_ = 0;    // the first lane shown, on charts wider than the screen
    bool laneDrag_ = false;  // the lane bar is being dragged
    Vector2 boxA_{};
    Ui ui_;
    std::vector<EdNote> notes_, clipboard_;
    std::vector<psych::ChartEvent> clipEvents_;
    std::vector<EdSection> sections_;
    std::vector<double> starts_, beatStarts_;
    std::vector<psych::ChartEvent> events_;
    std::vector<std::string> noteTypes_, eventNames_;
    std::map<std::string, std::string> eventHelp_;
    std::string eventV1_, eventV2_, eventsFile_;
    std::vector<UndoStep> undo_, redo_;
    struct VisNote {  // a note on screen this frame
        float cx = 0, y = 0;
        int dir = 0;
        bool mine = false, typed = false, sel = false;
        uint32_t stack = 1;
        std::string count;  // a stack's notes, as its label shows them
    };
    std::vector<VisNote> vis_;
    std::vector<std::string> typeNames_{""};  // EdNote::type -> name
    std::vector<char> typeHurt_{0};           // ... a mine (Hurt Note)
    Stats stats_;
    size_t statsSize_ = size_t(-1);
    bool statsDirty_ = true;
    bool exactPlace_ = false;  // Charting tab: notes only selected in their own cell
    PcmPtr inst_, voiceP_, voiceO_;
};

std::unique_ptr<State> makeChartEditor(const std::string& songId, const std::string& diff) {
    return std::make_unique<ChartEditorState>(songId, diff);
}

}  // namespace gh
