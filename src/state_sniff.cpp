// Pulseforge Rewrite. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through
// issues.

// The SNIFF screen (main menu: SNIFF), laid out as FL Studio like
// AutoChart's (state_autochart.cpp): the channel rack on the left - the
// song's sounds, to listen to, and every channel of the FL Studio projects
// and MIDI files added (a MIDI track's channels apart), each with its role
// (sniff.hpp: PLAYER, OPPONENT, SNIFF KEYS or OFF) and ALT - the playlist on
// the right with each one's waveform or notes and a tempo lane whose BPM
// changes go at section starts (where a Psych chart keeps them), and under
// them the chart, the camera's side along its top. Along the top: the
// pattern read (a SNIFF chart's pattern, or the whole song), the difficulty
// the chart is saved as, the BPM (SNIFF asks for it) and the scroll speed.
// The chart follows every change; PLAY CHART plays it, SAVE writes it beside
// the song's charts as the difficulty "Sniff <difficulty>" - Psych's JSON
// (what SNIFF makes) or .ghx - and EDIT opens it in the chart editor.
// No watermark: it is the song's chart as SNIFF would make it. COUNT (C)
// counts the chosen FL Studio file's notes as FL Studio plays its playlist
// (flp_count.hpp, issue #97), on its own thread, and shows the report.
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <tuple>
#include <vector>

#include "app.hpp"
#include "audio.hpp"
#include "bigit_chart.hpp"
#include "chart_binary.hpp"
#include "chart_midi.hpp"
#include "chart_stream.hpp"
#include "common.hpp"
#include "count_charts.hpp"
#include "editor_ui.hpp"
#include "flp_count.hpp"
#include "flp_import.hpp"
#include "flp_song.hpp"
#include "gfx.hpp"
#include "ghx_chart.hpp"
#include "i18n.hpp"
#include "json_merge.hpp"
#include "platform.hpp"
#include "psych.hpp"
#include "raylib.h"
#include "sniff.hpp"
#include "thr_chart.hpp"
#include "adr_chart.hpp"

namespace gh {

namespace {

namespace fs = std::filesystem;
using namespace edui;
using gfx::fade;

const Color kGold{118, 241, 255, 255};  // the accent: PulseForge's cyan, the engine's look (issue #114)
const Color kIvory{224, 216, 239, 255};  // text: PulseForge's lavender white
const Color kBad{255, 130, 130, 255};
const Color kLaneColors[4] = {{194, 75, 153, 255}, {0, 255, 255, 255}, {18, 250, 5, 255}, {249, 57, 63, 255}};
// OFF, PLAYER, OPPONENT, SNIFF KEYS
const Color kRoleColors[kSniffRoles] = {{90, 90, 100, 255}, {80, 170, 255, 255}, {255, 110, 110, 255}, {255, 200, 80, 255}};
const Color kSoundColor{150, 150, 175, 255};
// SAVE's formats: Psych's JSON (what SNIFF makes), the game's .ghx (every
// note listed, past a billion too: issue #124), or any it wrote before
// (2.9.0): its .ghc, .ghb and .ghn, threadripper's .thr, iutk's .bin - each
// listing every note, as a note of its own (no note counting for more) - and
// the .ghx packed with Zstandard as it is written, .ghx.zst (2.9.1), played
// as it is; ADR Engine's .adr and .adrcbinf (3.0.1), every note a record.
// And a MIDI file (issue #233): every note a MIDI note, SNIFF's keys, at the PPQ chosen.
// And the Rust Editor's FNFEBIN3 .bin and FNFEBIN4 .bin.zst (issue #238), every note a record.
// And threadripper's .thr packed whole with Zstandard, .thr.zst (issue #246), every note a record.
constexpr int kSaveFormats = 14;
const char* kFormatNames[kSaveFormats] = {"JSON", ".ghx", ".ghx.zst", ".ghc",      ".ghb", ".ghn",      ".thr",
                                          ".bin", ".adr", ".adrcbinf", ".mid", "Rust .bin", ".bin.zst", ".thr.zst"};
const char* kSaveExts[kSaveFormats] = {".json", kGhxExt, ".ghx.zst",   kBinaryChartExt, kBigitChartExt, kCountChartExt, kThrExt,
                                       ".bin",  kAdrExt, kAdrcBinFExt, ".mid",          ".bin",         ".bin.zst",     kThrZstExt};

// The chart as SAVE's format `format`.
bool writeSniffAs(int format, const std::string& path, const Chart& c, std::string& saved, std::string& err, GhxWriteStats& st) {
    saved = path;
    switch (format) {
        case 0: return writeSniffJson(path, c, err);
        case 1:
        case 2: return writeChartAsOwn(path, c, saved, err, &st);  // (x.ghx.zst: packed as it is written)
        case 3: return writeChartAsOwnGhc(path, c, err, &st);
        case 4: return writeChartAsGhb(path, c, err);
        case 5: return writeGhn(path, c, err);
        case 6:
        case 8:
        case 13: return writeThrChart(path, c, err);  // (x.adr: with ADR Engine's marks; x.thr.zst: packed)
        case 9: return writeAdrcBinF(path, c, err);
        case 10: return writeChartMidi(path, c, midiPpq(), err);
        case 11:
        case 12: return writeFnfBin(path, c, format == 12, err);  // the Rust Editor's (issue #238)
        default: return writeFnc1(path, c, err);
    }
}

// A file of the chart in another format, which the game would play instead
// of the one saved (it plays one chart a name), moved out of the way as
// <name>.bak (.bak2, .bak3...: one there already is kept).
void stepAside(const fs::path& f) {
    std::error_code ec;
    for (int k = 1; k < 1000; ++k) {
        const fs::path to = fs::path(f).concat(k == 1 ? std::string(".bak") : ".bak" + std::to_string(k));
        if (fs::exists(to, ec)) continue;
        fs::rename(f, to, ec);
        return;
    }
}
const char* kLayoutNames[3] = {"FILES: AUTO", "FILES: OVERLAID", "FILES: IN A ROW"};
constexpr const char* kPickPattern = "*.flp;*.fsc;*.mid;*.midi";

fs::path pathOf(const std::string& s) { return fs::path(std::u8string(s.begin(), s.end())); }
std::string textOf(const fs::path& p) {
    const auto u = p.u8string();
    return std::string(u.begin(), u.end());
}

void hints(const char* s) {
    if (app().touchMode) return;
    DrawRectangleRec({0, gfx::H - 26, gfx::W, 26}, Color{0, 0, 0, 170});
    gfx::text(FontId::Ui, s, gfx::W / 2, gfx::H - 23, 16, Color{220, 214, 235, 255}, Align::Center);
}

// The first n bytes of s, not cutting a letter of another alphabet in two.
std::string headOf(const std::string& s, size_t n) {
    n = std::min(n, s.size());
    while (n > 0 && n < s.size() && (static_cast<unsigned char>(s[n]) & 0xC0) == 0x80) --n;
    return s.substr(0, n);
}

bool startsWithI(std::string_view s, std::string_view p) { return s.size() >= p.size() && equalsI(s.substr(0, p.size()), p); }

// A difficulty's name without what the song list adds to it ("Hard (FL Studio)": "Hard").
std::string plainDiff(std::string d) {
    const size_t p = d.find(" (");
    if (p != std::string::npos) d.resize(p);
    return trim(d);
}

bool sniffFileName(const std::string& lowerName) {
    return endsWithI(lowerName, ".flp") || endsWithI(lowerName, ".fsc") || endsWithI(lowerName, ".mid") || endsWithI(lowerName, ".midi");
}

struct SoundTrack {
    std::string name;
    std::shared_ptr<const Pcm> pcm;
    std::vector<float> peaks;  // the waveform: loudest sample each 10 ms (0..1)
    int slot = 0;              // 0 the instrumental, 1 the player's voices, 2 the opponent's
    bool muted = false;
};

std::vector<float> peaksOf(const Pcm& p) {
    std::vector<float> out;
    const size_t step = Mixer::kRate / 100, ch = size_t(std::max(1, p.channels));
    const size_t frames = p.frames();
    out.reserve(frames / step + 1);
    for (size_t f = 0; f < frames; f += step) {
        int m = 0;
        const size_t end = std::min(frames, f + step);
        for (size_t i = f; i < end; i += 4)
            for (size_t c = 0; c < ch; ++c) m = std::max(m, std::abs(int(p.data[i * ch + c])));
        out.push_back(float(m) / 32768.0f);
    }
    return out;
}

// What the screen keeps of the last song it had, for coming back to it
// (after PLAY CHART, EDIT or BACK): its files with the pattern read and the
// channels' roles (the files are read again: their notes are not kept in
// memory meanwhile), the tempo...
struct KeptSource {
    std::string path;
    int pattern = kFlpWholeSong;
    std::vector<std::tuple<int, SniffRole, bool>> roles;  // channel, role, alt
    SniffSource streamed;  // a project too big to keep: its rack (it has no notes)
};
struct Kept {
    std::string songId, diff;
    std::vector<KeptSource> sources;
    std::vector<TempoPoint> tempo;
    int layout = 0, format = 0;
    double speed = 0;
    bool valid = false;
};
Kept& kept() {
    static Kept k;
    return k;
}

// A row of the rack: one of the song's sounds, a file's channel, or a file
// with no channels yet (a project too big to keep, before its first reading).
struct RowRef {
    int sound = -1, source = -1, channel = -1;
};

// What a conversion gave (made on its own thread).
struct Result {
    bool ok = false, stream = false;
    Chart chart;
    SniffInfo info;
    std::string err;
    std::vector<FlpSongChannel> rack;  // a streamed project's channels
    double projectBpm = 0;
};

class SniffStudio : public State {
public:
    bool usesMouse() const override { return true; }  // Options > Hide the cursor leaves it here (issue #197)
    SniffStudio(std::string songId, std::string diff) : songId_(std::move(songId)), diff_(plainDiff(std::move(diff))) {}
    ~SniffStudio() override {
        stop_ = true;
        countStop_ = true;
        if (saver_.joinable()) {
            saveProgress_->cancel = true;
            saver_.join();
        }
        if (loader_.joinable()) loader_.join();
        if (generator_.joinable()) generator_.join();
        if (counter_.joinable()) counter_.join();
        app().mixer.stop();
        app().mixer.clear();
    }
    bool wantsMenuMusic() const override { return false; }

    void enter() override {
        App& a = app();
        a.stopMenuMusic();
        a.mixer.stop();
        entry_ = a.library.find(songId_);
        if (!entry_) {
            status_ = "Song not found.";
            return;
        }
        // The difficulties it can be saved as: Easy, Normal, Hard and the song's own.
        diffs_ = {"Easy", "Normal", "Hard"};
        auto known = [&](const std::string& d) {
            return std::any_of(diffs_.begin(), diffs_.end(), [&](const std::string& x) { return equalsI(x, d); });
        };
        for (const std::string& d0 : entry_->diffs) {
            const std::string d = plainDiff(d0);
            if (!d.empty() && !startsWithI(d, "Sniff") && !startsWithI(d, "AutoChart") && !known(d)) diffs_.push_back(d);
        }
        if (diff_.empty() || startsWithI(diff_, "Sniff") || startsWithI(diff_, "AutoChart")) diff_ = "Normal";
        if (!known(diff_)) diffs_.push_back(diff_);
        readMeta();
        const Kept& k = kept();
        const bool restore = k.valid && k.songId == songId_;
        std::vector<KeptSource> again;
        if (restore) {
            again = k.sources;
            tempo_ = k.tempo;
            layout_ = k.layout;
            format_ = k.format >= 0 && k.format < kSaveFormats ? k.format : 0;
#ifndef GH_ENABLE_GHX
            if(format_==1||format_==2)format_=0;
#endif
            speed_ = k.speed;
            if (!k.diff.empty()) diff_ = k.diff;
        }
        loading_ = true;
        const SongEntry e = *entry_;
        const std::string diff = diff_;
        loader_ = std::thread([this, e, restore, again, diff] {
            std::vector<SoundTrack> sounds = loadSounds(e);
            std::string note;
            std::vector<SniffSource> found = restore ? reload(again, diff, note) : loadSources(findFiles(e), diff, note);
            if (!restore && app().settings.sniffRoles == 1) sniffFileSides(found);  // OPTIONS: a side a file
            std::lock_guard<std::mutex> lk(mtx_);
            sounds_ = std::move(sounds);
            sources_ = std::move(found);
            takeTempo();
            if (!note.empty()) status_ = note;
            else if (sources_.empty()) status_ = "No FL Studio project or MIDI file beside this song: add one (F).";
            loading_ = false;
            dirty_ = true;
        });
    }

    void update(double) override {
        App& a = app();
        Input& in = a.input;
        feedUi();
        if(!saver_.joinable())runActions();
        if(!saver_.joinable())pollPick();
        if (loader_.joinable() && !loading_.load()) loader_.join();
        if (saver_.joinable()) {  // a long save: the screen waits for it (ESC stops it)
            if (!saveDone_.load()) {
                if (in.back()) saveProgress_->cancel = true;
                return;
            }
            saver_.join();
            const SaveOutcome o = std::move(saveOutcome_);
            const bool edit = editAfterSave_;
            editAfterSave_ = false;
            if (afterSave(o.ok, o.path, o.saved, o.err, o.st) && edit) this->edit();
            return;
        }
        if (generator_.joinable() && !generating_.load()) takeResult();
        if (counter_.joinable() && !counting_.load()) counter_.join();
        if (dirty_ && !loading_.load()) {
            if (generating_.load()) {
                if (streaming_) stop_ = true;  // a long reading: again with the change
            } else {
                generate();
            }
        }
        // --sniff-studio <song> --studio-save: saves the first chart made (screenshots and tests).
        if (a.autoRun.studioSave && !studioSaved_ && !chart_.notes.empty() && !generating_.load() && !dirty_) {
            studioSaved_ = true;
            save();
            if(saver_.joinable())return;
        }
        if (countShown_) {  // the count's report: it takes the keys until closed
            countKeys();
            return;
        }
        if (optionsShown_) {  // OPTIONS (issue #235): its keys until closed
            optionKeys();
            return;
        }
        // --studio-count: counts the first file's notes once it is read (screenshots).
        if (a.autoRun.studioCount && !studioCounted_ && !loading_.load() && !sources_.empty()) {
            studioCounted_ = true;
            startCount();
        }
        if (in.back()) {
            stop_ = true;
            remember();
            sfxPlay(Sfx::Cancel);
            a.songListMode = App::SongListMode::Sniff;
            a.change(makeFreeplay());
            return;
        }
        if (loading_.load()) return;
        const std::vector<RowRef> rows = rowList();
        sel_ = rows.empty() ? 0 : std::clamp(sel_, 0, int(rows.size()) - 1);
        const bool shift = in.isDown(KEY_LEFT_SHIFT) || in.isDown(KEY_RIGHT_SHIFT);
        // Its letters are shortcuts: the arrows alone move and change roles,
        // ENTER alone plays (SPACE listens, S saves, A adds audio, D changes the difficulty).
        if (in.pressed(KEY_SPACE)) togglePlay();
        if (in.pressed(KEY_G)) dirty_ = true;
        if (in.enter()) playChart();
        if (in.pressed(KEY_S)) save();
        if(saver_.joinable())return;
        if (in.pressed(KEY_E)) edit();
        if(saver_.joinable())return;
        if (in.pressed(KEY_F)) addFiles();
        if (in.pressed(KEY_A)) addAudio();
        if (in.pressed(KEY_O)) format_ = (format_ + 1) % kSaveFormats;
        if (in.pressed(KEY_L) && sources_.size() > 1) changeLayout();
        if (in.pressed(KEY_D)) changeDiff(shift ? -1 : 1);
        if (in.pressed(KEY_C)) startCount();
        if (in.pressed(KEY_M)) openOptions();
        bool follow = false;  // the rack shows the row the keys chose (the wheel scrolls it freely)
        if (in.arrowUp()) sel_ = std::max(0, sel_ - 1), follow = true;
        if (in.arrowDown()) sel_ = std::max(0, std::min(int(rows.size()) - 1, sel_ + 1)), follow = true;
        if (!rows.empty()) {
            const RowRef r = rows[size_t(sel_)];
            if (in.arrowLeft()) cycleRole(r, -1);
            if (in.arrowRight()) cycleRole(r, 1);
            if (in.pressed(KEY_X)) toggleAlt(r);
            if (in.pressed(KEY_P)) changePattern(r.source >= 0 ? r.source : 0, shift ? -1 : 1);
            if (in.pressed(KEY_DELETE)) removeRow(r);
        }
        if (follow) {
            if (sel_ < rackScroll_) rackScroll_ = sel_;
            if (sel_ >= rackScroll_ + kRows) rackScroll_ = sel_ - kRows + 1;
        }
        rackScroll_ = std::clamp(rackScroll_, 0, std::max(0, int(rows.size()) - kRows));
        playlistMouse();
        if (a.mixer.playing()) playMs_ = a.mixer.time(a.now) * 1000.0;
    }

    void draw() override {
        gfx::beginCanvas();
        DrawRectangleRec({0, 0, gfx::W, gfx::H}, Color{24, 22, 30, 255});
        std::lock_guard<std::mutex> lk(mtx_);
        const bool click = ui_.click;
        const bool saving = saver_.joinable();
        if (countShown_ || optionsShown_ || saving) ui_.click = false;  // the screen under the report (or a save) takes no clicks
        if (optionsShown_) ui_.wheel = 0;
        if(saving){ui_.rclick=false;ui_.wheel=0;}
        drawTop();
        drawRack();
        drawPlaylist();
        drawChartLane();
        drawBottom();
        ui_.click = click;
        if (loading_.load()) {
            DrawRectangleRec({0, 0, gfx::W, gfx::H}, fade(BLACK, 0.6f));
            gfx::text(FontId::Title, "Reading the song's sounds and FL Studio files...", gfx::W / 2, gfx::H / 2 - 20, 28, kIvory, Align::Center, 2.0f);
        }
        if (saving) {
            drawSaving();
            hints("ESC stop saving");
        } else if (countShown_) {
            drawCount();
            hints("UP/DOWN scroll   C, ENTER or ESC close");
        } else if (optionsShown_) {
            ui_.click = click;
            drawOptions();
            hints("UP/DOWN option   LEFT/RIGHT change (SHIFT by 10, CTRL by 100)   BACKSPACE SNIFF's way   M, ENTER or ESC close");
        } else {
            hints("UP/DOWN channel   LEFT/RIGHT role   X alt   P pattern   D difficulty   F add files   SPACE listen   ENTER play   S save   "
                  "E edit   C count   M options   ESC back");
        }
        gfx::endCanvas();
    }

    TouchLayout touchLayout() const override {
        TouchLayout t;
        if (saver_.joinable()) {  // a long save: it can be stopped
            t.keys = {{"STOP", KEY_ESCAPE}};
            return t;
        }
        if (countShown_) {  // the arrows scroll the report
            t.keys = {{"CLOSE", KEY_C}};
            return t;
        }
        if (optionsShown_) {  // the arrows choose and change
            t.keys = {{"SNIFF'S WAY", KEY_BACKSPACE}, {"CLOSE", KEY_M}};
            return t;
        }
        t.pad = false;
        t.keys = {{"PLAY CHART", KEY_ENTER}, {"SAVE", KEY_S}, {"EDIT", KEY_E}, {"LISTEN", KEY_SPACE}, {"COUNT", KEY_C}, {"BACK", KEY_ESCAPE}};
        return t;
    }

private:
    // ------------------------------------------------------------ layout --
    static constexpr float kTopH = 64, kRackW = 380, kRowH = 62, kRulerY = 70, kTempoY = 92, kTracksY = 120, kChartY = 556,
                           kChartH = 88, kBottomY = 652;
    static constexpr int kRows = 6;  // rack rows that fit above its buttons
    float laneX() const { return kRackW + 10; }
    float laneW() const { return gfx::W - laneX() - 10; }
    double xToMs(float x) const { return viewMs_ + double(x - laneX()) * msPerPx_; }
    float msToX(double ms) const { return laneX() + float((ms - viewMs_) / msPerPx_); }
    double songMs() const {
        double len = 0;
        for (const SoundTrack& t : sounds_)
            if (t.pcm) len = std::max(len, double(t.pcm->frames()) * 1000.0 / Mixer::kRate);
        return std::max(len, chart_.lengthMs);
    }

    // ------------------------------------------------------------- input --
    void feedUi() {
        App& a = app();
        ui_.in = &a.input;
        ui_.gameLook = true;  // a screen of the game's, not an editor
        ui_.mouse = gfx::toCanvas(GetMousePosition());
        ui_.click = a.input.mousePressed(MOUSE_BUTTON_LEFT) && !(a.touchMode && a.touch.covers(GetMousePosition()));
        ui_.rclick = a.input.mousePressed(MOUSE_BUTTON_RIGHT);
        ui_.wheel = a.input.wheel();
        ui_.used = false;
    }
    void runActions() {
        std::vector<std::function<void()>> act;
        act.swap(actions_);
        for (auto& f : act) {if(saver_.joinable())break;f();}
    }
    void later(std::function<void()> f) { actions_.push_back(std::move(f)); }

    std::vector<RowRef> rowList() const {
        std::vector<RowRef> r;
        for (size_t i = 0; i < sounds_.size(); ++i) r.push_back({int(i), -1, -1});
        for (size_t s = 0; s < sources_.size(); ++s) {
            if (sources_[s].channels.empty()) r.push_back({-1, int(s), -1});
            for (size_t c = 0; c < sources_[s].channels.size(); ++c) r.push_back({-1, int(s), int(c)});
        }
        return r;
    }
    SniffChannel* channelOf(const RowRef& r) {
        if (r.source < 0 || r.channel < 0 || r.source >= int(sources_.size())) return nullptr;
        SniffSource& s = sources_[size_t(r.source)];
        return r.channel < int(s.channels.size()) ? &s.channels[size_t(r.channel)] : nullptr;
    }

    // The chart follows each change.
    void changed() {
        dirty_ = true;
        savedFresh_ = false;
    }
    void cycleRole(const RowRef& r, int dir) {
        std::lock_guard<std::mutex> lk(mtx_);
        if (SniffChannel* c = channelOf(r)) {
            c->role = SniffRole((int(c->role) + dir + kSniffRoles) % kSniffRoles);
            changed();
        }
    }
    void toggleAlt(const RowRef& r) {
        std::lock_guard<std::mutex> lk(mtx_);
        if (SniffChannel* c = channelOf(r)) {
            c->alt = !c->alt;
            changed();
        }
    }
    void changePattern(int source, int dir) {
        std::lock_guard<std::mutex> lk(mtx_);
        if (source < 0 || source >= int(sources_.size())) return;
        SniffSource& s = sources_[size_t(source)];
        if (s.streamed) {
            status_ = "A project this big is read whole: the whole song.";
            return;
        }
        const std::vector<int> pats = sniffPatterns(s);
        if (pats.size() < 2) return;
        size_t at = 0;
        for (size_t k = 0; k < pats.size(); ++k)
            if (pats[k] == s.pattern) at = k;
        sniffUsePattern(s, pats[(at + pats.size() + size_t(dir)) % pats.size()]);
        changed();
    }
    // A SNIFF chart's patterns follow the difficulty: the one named as it, when there is one.
    void changeDiff(int dir) {
        if (diffs_.empty()) return;
        size_t at = 0;
        for (size_t k = 0; k < diffs_.size(); ++k)
            if (equalsI(diffs_[k], diff_)) at = k;
        diff_ = diffs_[(at + diffs_.size() + size_t(dir)) % diffs_.size()];
        std::lock_guard<std::mutex> lk(mtx_);
        for (SniffSource& s : sources_) {
            if (!s.project || s.pattern == kFlpWholeSong) continue;
            for (int p : flpChartPatterns(*s.project, true))
                if (p != s.pattern && equalsI(flpPatternLabel(*s.project, p), diff_)) {
                    sniffUsePattern(s, p);
                    dirty_ = true;
                }
        }
        savedFresh_ = false;
    }
    void changeLayout() {
        layout_ = (layout_ + 1) % 3;
        changed();
    }
    void removeRow(const RowRef& r) {
        std::lock_guard<std::mutex> lk(mtx_);
        if (r.sound >= 0 && r.sound < int(sounds_.size())) {
            app().mixer.stop();
            sounds_.erase(sounds_.begin() + r.sound);
        } else if (r.source >= 0 && r.source < int(sources_.size())) {
            if (generating_.load()) stop_ = true;
            sources_.erase(sources_.begin() + r.source);
            if (sources_.empty()) tempo_.clear();
            changed();
        }
    }

    void playlistMouse() {
        const Vector2 m = ui_.mouse;
        const bool overLanes = m.x >= laneX() && m.y >= kRulerY && m.y < kChartY + kChartH;
        const bool ctrl = app().input.isDown(KEY_LEFT_CONTROL) || app().input.isDown(KEY_RIGHT_CONTROL);
        if (overLanes && ui_.wheel != 0 && !(m.y >= kTempoY && m.y < kTracksY && markerAt(m.x) >= 0)) {
            if (ctrl) {  // zoom around the mouse
                const double at = xToMs(m.x);
                msPerPx_ = std::clamp(msPerPx_ * (ui_.wheel > 0 ? 0.8 : 1.25), 0.05, 400.0);
                viewMs_ = at - double(m.x - laneX()) * msPerPx_;
            } else {
                viewMs_ -= double(ui_.wheel) * 80.0 * msPerPx_;
            }
            viewMs_ = std::clamp(viewMs_, -2000.0, std::max(0.0, songMs() - laneW() * msPerPx_ * 0.5));
        }
        if (m.x < kRackW && m.y >= kTracksY && m.y < kChartY && ui_.wheel != 0)
            rackScroll_ = std::clamp(rackScroll_ - int(ui_.wheel), 0, std::max(0, int(rowList().size()) - kRows));
        // The ruler: a click moves the song there.
        if (ui_.click && !ui_.used && m.x >= laneX() && m.y >= kRulerY && m.y < kTempoY) {
            playMs_ = std::max(0.0, xToMs(m.x));
            if (app().mixer.playing()) app().mixer.seek(playMs_ / 1000.0);
        }
        // The tempo lane: a click adds a BPM change at the nearest section
        // start, a right click removes one, the wheel changes its BPM.
        if (m.x >= laneX() && m.y >= kTempoY && m.y < kTracksY) {
            const int hit = markerAt(m.x);
            if (ui_.click && !ui_.used && hit < 0) {
                const Chart g = grid();
                const double bar = std::max(0.0, std::round(g.beatAt(xToMs(m.x)) / 4.0) * 4.0);
                const double at = g.msAtBeat(bar);
                std::lock_guard<std::mutex> lk(mtx_);
                if (std::none_of(tempo_.begin(), tempo_.end(), [&](const TempoPoint& t) { return std::fabs(t.timeMs - at) < 1.0; })) {
                    if (tempo_.empty()) tempo_.push_back({0, g.bpmAt(0), 0});
                    if (at > 0.5) tempo_.push_back({at, g.bpmAt(at), 0});
                    sortTempo();
                    changed();
                    status_ = "BPM change added at a section's start: the wheel over it changes it, a right click removes it.";
                }
            } else if (ui_.rclick && hit > 0) {
                std::lock_guard<std::mutex> lk(mtx_);
                if (hit < int(tempo_.size())) {
                    std::vector<double> beats = tempoBeats();
                    tempo_.erase(tempo_.begin() + hit);
                    beats.erase(beats.begin() + hit);
                    retime(beats);
                    changed();
                }
            } else if (hit >= 0 && ui_.wheel != 0) {
                const bool shift = app().input.isDown(KEY_LEFT_SHIFT) || app().input.isDown(KEY_RIGHT_SHIFT);
                std::lock_guard<std::mutex> lk(mtx_);
                if (tempo_.empty()) tempo_.push_back({0, grid().bpmAt(0), 0});
                const std::vector<double> beats = tempoBeats();
                TempoPoint& t = tempo_[size_t(std::min<int>(hit, int(tempo_.size()) - 1))];
                t.bpm = std::clamp(t.bpm + (ui_.wheel > 0 ? 1 : -1) * (shift ? 0.1 : 1.0), 1.0, 10000.0);
                retime(beats);
                ui_.wheel = 0;
                changed();
            }
        }
    }
    int markerAt(float x) const {
        const std::vector<TempoPoint> t = tempoShown();
        for (size_t i = 0; i < t.size(); ++i)
            if (std::fabs(msToX(t[i].timeMs) - x) < 38) return int(i);
        return -1;
    }
    void sortTempo() {
        std::stable_sort(tempo_.begin(), tempo_.end(), [](const TempoPoint& a, const TempoPoint& b) { return a.timeMs < b.timeMs; });
    }
    // Each BPM change's beat, and its time again from those beats: a change
    // to an earlier BPM (or one removed) keeps the later ones on their
    // sections' starts, where they were put (and where a Psych chart keeps them).
    std::vector<double> tempoBeats() const {
        std::vector<double> b(tempo_.size(), 0.0);
        for (size_t i = 1; i < tempo_.size(); ++i)
            b[i] = b[i - 1] + (tempo_[i].timeMs - tempo_[i - 1].timeMs) * tempo_[i - 1].bpm / 60000.0;
        return b;
    }
    void retime(const std::vector<double>& beats) {
        for (size_t i = 1; i < tempo_.size() && i < beats.size(); ++i)
            tempo_[i].timeMs = tempo_[i - 1].timeMs + (beats[i] - beats[i - 1]) * 60000.0 / tempo_[i - 1].bpm;
    }
    // The tempo: as set, else the first file's (SNIFF's BPM), else 120.
    std::vector<TempoPoint> tempoShown() const {
        if (!tempo_.empty()) return tempo_;
        for (const SniffSource& s : sources_)  // a MIDI file's tempo map too (issue #233)
            if (std::vector<TempoPoint> m = s.tempoMap(); !m.empty()) return m;
        return {{0, 120, 0}};
    }
    Chart grid() const {
        Chart g;
        for (const TempoPoint& t : tempoShown()) g.tempo.push_back({t.timeMs, t.bpm, 0});
        g.tempo.front().timeMs = 0;
        g.finalize(g.tempo.front().bpm);
        return g;
    }
    // The first file's tempo, when none was set.
    void takeTempo() {
        if (!tempo_.empty()) return;
        for (const SniffSource& s : sources_)
            if (!(tempo_ = s.tempoMap()).empty()) return;
    }

    // ----------------------------------------------------------- loading --
    static std::vector<SoundTrack> loadSounds(const SongEntry& e) {
        std::vector<SoundTrack> out;
        auto add = [&](const std::string& name, std::shared_ptr<const Pcm> pcm, int slot) {
            if (!pcm || pcm->data.empty()) return;
            SoundTrack t;
            t.name = name;
            t.pcm = std::move(pcm);
            t.slot = slot;
            t.peaks = peaksOf(*t.pcm);
            out.push_back(std::move(t));
        };
        auto load = [&](const std::string& path) -> std::shared_ptr<const Pcm> {
            if (path.empty()) return nullptr;
            auto p = std::make_shared<Pcm>();
            std::string err;
            return loadAudioFile(path, *p, err) ? p : nullptr;
        };
        if (e.builtin) {
            Prepared p = app().library.reloadAudio(e);
            add("Instrumental", p.inst, 0);
            add("Voices (player)", p.voiceP, 1);
            add("Voices (opponent)", p.voiceO, 2);
        } else {
            auto vp = load(e.voicesP), vo = load(e.voicesO), shared = (vp || vo) ? nullptr : load(e.voices);
            add("Instrumental", load(e.inst), 0);
            add("Voices (player)", vp, 1);
            add("Voices (opponent)", vo, 2);
            add("Voices", shared, 1);
        }
        return out;
    }
    // The song's FL Studio projects (its charts, and those beside them or
    // its audio); MIDI files when there is no project.
    static std::vector<std::string> findFiles(const SongEntry& e) {
        std::vector<std::string> flp, midi;
        auto add = [](std::vector<std::string>& v, const std::string& f) {
            if (std::find(v.begin(), v.end(), f) == v.end()) v.push_back(f);
        };
        for (const std::string& cp : e.chartPaths) {
            std::string file;
            int pattern = 0;
            if (!cp.empty() && flpChartPath(cp, file, pattern) && file != "-")
                add(endsWithI(file, ".mid") || endsWithI(file, ".midi") ? midi : flp, file);
        }
        std::vector<std::pair<std::string, bool>> dirs;  // folder, only files named as the song
        const std::string key = songPathName(e.songKey.empty() ? e.title : e.songKey);
        if (!e.dataDir.empty()) dirs.push_back({e.dataDir, false});
        if (!e.inst.empty()) {
            const fs::path d = pathOf(e.inst).parent_path();
            dirs.push_back({textOf(d), equalsI(textOf(d.filename()), "songs")});  // the game's songs/: this song's files only
        }
        // A song of the mod's songs/ with its FL Studio project in data/<song>/ (no chart the game reads there).
        if (!e.modRoot.empty())
            for (const std::string& k : {e.songKey, key})
                if (!k.empty()) dirs.push_back({e.modRoot + "data/" + k, false});
        for (const auto& [d, named] : dirs) {
            std::error_code ec;
            for (fs::directory_iterator it(pathOf(d), ec), end; !ec && it != end; it.increment(ec)) {
                if (!it->is_regular_file(ec)) continue;
                const std::string n = toLower(textOf(it->path().filename()));
                if (!sniffFileName(n)) continue;
                if (named && songPathName(textOf(it->path().stem())).rfind(key, 0) != 0) continue;
                add(endsWithI(n, ".mid") || endsWithI(n, ".midi") ? midi : flp, textOf(it->path()));
            }
        }
        return flp.empty() ? midi : flp;
    }
    // The files kept from the last visit, read again with their patterns and roles.
    static std::vector<SniffSource> reload(const std::vector<KeptSource>& kept, const std::string& diff, std::string& note) {
        std::vector<SniffSource> out;
        for (const KeptSource& k : kept) {
            if (k.streamed.streamed) {
                out.push_back(k.streamed);
                continue;
            }
            SniffSource s;
            std::string err;
            if (!sniffLoad(k.path, s, err, diff)) {
                note = err;
                continue;
            }
            if (s.pattern != k.pattern) sniffUsePattern(s, k.pattern);
            for (SniffChannel& c : s.channels) {
                c.role = SniffRole::Off;
                c.alt = false;
                for (const auto& [index, role, alt] : k.roles)
                    if (index == c.index) {
                        c.role = role;
                        c.alt = alt;
                    }
            }
            out.push_back(std::move(s));
        }
        return out;
    }
    // Files in the order their names give (1.flp, 2.flp, ... 10.flp); a
    // project too big to keep goes alone.
    static std::vector<SniffSource> loadSources(const std::vector<std::string>& files, const std::string& diff, std::string& note) {
        std::vector<MergePart> order;
        for (const std::string& f : files) {
            MergePart m;
            m.path = f;
            m.name = textOf(pathOf(f).filename());
            order.push_back(m);
        }
        orderParts(order);
        std::vector<SniffSource> out;
        for (const MergePart& m : order) {
            SniffSource s;
            std::string err;
            if (!sniffLoad(m.path, s, err, diff)) {
                note = err;
                continue;
            }
            out.push_back(std::move(s));
        }
        if (out.size() > 1) {
            std::vector<SniffSource> kept;
            for (SniffSource& s : out) {
                if (s.streamed) note = TextFormat(i18n::trf("%s is too big to read with other files: add it alone."), s.name.c_str());
                else kept.push_back(std::move(s));
            }
            out = std::move(kept);
        }
        return out;
    }
    // The song's characters and stage, for the chart (SNIFF asks for them).
    void readMeta() {
        meta_ = psych::SongMeta();
        if (!entry_) return;
        for (const std::string& cp : entry_->chartPaths) {
            if (cp.empty() || !endsWithI(cp, ".json")) continue;
            if (fileSize(cp) <= (uint64_t(8) << 20)) {
                std::string text;
                if (readTextFile(cp, text)) meta_ = psych::parseSongMeta(text);
            } else {
                const ChartPeek pk = peekChart(cp);
                if (!pk.player2.empty()) meta_.opponent = pk.player2;
                meta_.stage = pk.stage;
            }
            return;
        }
    }

    void addFiles() {
        if (platform::touchFirst()) {
            platform::resetImport();
            picking_ = 2;
            platform::pickFiles(std::string(i18n::tr("Choose FL Studio projects or MIDI files")), kPickPattern);
            return;
        }
        addFileList(platform::pickFiles(std::string(i18n::tr("Choose FL Studio projects or MIDI files")), kPickPattern));
    }
    void addFileList(const std::vector<std::string>& files) {
        if (files.empty() || loading_.load()) return;
        if (loader_.joinable()) loader_.join();
        loading_ = true;
        const std::string diff = diff_;
        loader_ = std::thread([this, files, diff] {
            std::string note;
            std::vector<SniffSource> fresh = loadSources(files, diff, note);
            std::lock_guard<std::mutex> lk(mtx_);
            const bool streamedHere = std::any_of(sources_.begin(), sources_.end(), [](const SniffSource& s) { return s.streamed; });
            const bool streamedNew = std::any_of(fresh.begin(), fresh.end(), [](const SniffSource& s) { return s.streamed; });
            if ((streamedHere || streamedNew) && !sources_.empty() && !fresh.empty()) {
                note = "A project too big to keep in memory is read alone: remove the other files first (DEL).";
            } else {
                const size_t added = fresh.size(), from = sources_.size();
                for (SniffSource& s : fresh) sources_.push_back(std::move(s));
                if (app().settings.sniffRoles == 1) sniffFileSides(sources_, from);  // OPTIONS: a side a file
                takeTempo();
                if (added && note.empty()) note = TextFormat(i18n::trf("%d file(s) added: give each channel a role."), int(added));
                dirty_ = true;
                savedFresh_ = false;
            }
            status_ = note;
            loading_ = false;
        });
    }
    void addAudio() {
        if (platform::touchFirst()) {
            platform::resetImport();
            picking_ = 1;
            platform::pickFiles(std::string(i18n::tr("Choose audio files")), "*.ogg");
            return;
        }
        addAudioFiles(platform::pickFiles(std::string(i18n::tr("Choose audio files (stems of the song)")), "*.ogg"));
    }
    void addAudioFiles(const std::vector<std::string>& files) {
        int added = 0;
        for (const std::string& f : files) {
            auto p = std::make_shared<Pcm>();
            std::string err;
            if (!loadAudioFile(f, *p, err)) {
                std::lock_guard<std::mutex> lk(mtx_);
                status_ = textOf(pathOf(f).filename()) + ": " + err;
                continue;
            }
            SoundTrack t;
            t.name = textOf(pathOf(f).stem());
            t.pcm = p;
            t.peaks = peaksOf(*p);
            std::lock_guard<std::mutex> lk(mtx_);
            sounds_.push_back(std::move(t));
            ++added;
        }
        std::lock_guard<std::mutex> lk(mtx_);
        if (added) status_ = TextFormat(i18n::trf("%d sound(s) added, to listen to with the chart."), added);
    }
    void pollPick() {
        if (!picking_) return;
        int count = 0;
        const platform::Import st = platform::importStatus(&count);
        if (st != platform::Import::Done && st != platform::Import::Nothing) return;
        const int kind = picking_;
        picking_ = 0;
        platform::resetImport();
        if (st != platform::Import::Done) return;
        const auto files = platform::pickedFiles();
        if (kind == 1) addAudioFiles(files);
        else addFileList(files);
    }

    // -------------------------------------------------------- conversion --
    void generate() {
        if (generator_.joinable()) generator_.join();
        dirty_ = false;
        std::vector<SniffSource> sources;
        SniffOptions opt;
        {
            std::lock_guard<std::mutex> lk(mtx_);
            sources = sources_;
            opt.tempo = tempo_;
        }
        if (sources.empty()) {
            chart_ = Chart();
            return;
        }
        opt.layout = layout_;
        opt.speed = speed_;
        {
            const Settings& st = app().settings;  // OPTIONS (issue #235)
            opt.lanes = st.sniffLanes;
            opt.keys = st.sniffKeys;
            opt.holds = st.sniffHolds;
            opt.stacks = st.sniffStacks;
            opt.minVelocity = st.sniffVelocity;
            opt.offsetMs = st.sniffOffsetMs;
            opt.emptyCamera = st.sniffCamera;
            opt.flpAccurate = st.sniffAccurate != 0;
        }
        opt.title = entry_ ? entry_->title : std::string();
        opt.player = meta_.player;
        opt.opponent = meta_.opponent;
        opt.gf = meta_.gf;
        opt.stage = meta_.stage;
        streaming_ = sources.size() == 1 && sources[0].streamed;
        generating_ = true;
        stop_ = false;
        progress_ = 0;
        generator_ = std::thread([this, sources = std::move(sources), opt]() {
            Result r;
            if (sources.size() == 1 && sources[0].streamed) {
                // A project too big to keep: read as it converts (flp_song.hpp), the whole song.
                const SniffSource& s = sources[0];
                FlpSongOptions fo;
                for (const SniffChannel& c : s.channels) {
                    switch (c.role) {
                        case SniffRole::Player: fo.playerChannels.push_back(c.index); break;
                        case SniffRole::Opponent: fo.opponentChannels.push_back(c.index); break;
                        case SniffRole::Keys: fo.keyChannels.push_back(c.index); break;
                        default: fo.offChannels.push_back(c.index); break;
                    }
                    if (c.alt) fo.altChannels.push_back(c.index);
                }
                fo.altByName = s.channels.empty();  // the first reading: as the project names them
                fo.flpAccurate = opt.flpAccurate;
                fo.bpm = opt.tempo.empty() ? 0 : opt.tempo.front().bpm;
                fo.tempo = opt.tempo;  // with its BPM changes
                fo.stop = &stop_;
                FlpSongStats st;
                r.ok = flpSongToChart(s.path, r.chart, r.err, fo, &st, [this](double p) { progress_ = p; });
                if (r.ok) {
                    r.stream = true;
                    r.rack = st.rack;
                    r.projectBpm = st.projectBpm;
                    r.info.cameraMarks = size_t(std::min<uint64_t>(st.cameraMarks, SIZE_MAX));
                    r.info.altMarks = size_t(std::min<uint64_t>(st.altMarks, SIZE_MAX));
                    r.chart.title = opt.title.empty() ? r.chart.title : opt.title;
                    r.chart.player = opt.player;
                    r.chart.opponent = opt.opponent;
                    r.chart.gf = opt.gf;
                    r.chart.stage = opt.stage;
                    if (opt.speed > 0) r.chart.speed = opt.speed;
                }
            } else {
                r.ok = sniffToChart(sources, opt, r.chart, r.err, &r.info);
            }
            std::lock_guard<std::mutex> lk(mtx_);
            result_ = std::move(r);
            generating_ = false;
        });
    }
    void takeResult() {
        generator_.join();
        std::lock_guard<std::mutex> lk(mtx_);
        Result r = std::move(result_);
        result_ = Result();
        if (!r.ok) {
            if (r.err != "stopped") {
                chart_ = Chart();
                status_ = std::string(i18n::tr("No chart: ")) + r.err;
            }
            return;
        }
        chart_ = std::move(r.chart);
        info_ = std::move(r.info);
        if (r.stream && sources_.size() == 1 && sources_[0].streamed) {
            sniffStreamedRack(sources_[0], r.rack);
            if (tempo_.empty() && r.projectBpm > 0) tempo_ = {{0, r.projectBpm, 0}};
        }
        std::string s = chart_.playerNotes.str() + " " + std::string(i18n::tr("player notes")) + ", " + chart_.opponentNotes.str() + " " +
                        std::string(i18n::tr("opponent notes"));
        if (info_.cameraMarks) s += TextFormat(i18n::trf(", camera from %d marks"), int(info_.cameraMarks));
        if (info_.appended) s += std::string(i18n::tr(", files one after another"));
        if (info_.skipped) s += TextFormat(i18n::trf(", %d keys off the lanes left out"), int(info_.skipped));
        if (info_.quiet) s += TextFormat(i18n::trf(", %d soft notes left out"), int(std::min<size_t>(info_.quiet, INT32_MAX)));  // OPTIONS
        if (info_.spread) s += TextFormat(i18n::trf(", %d notes spread inside their tick"), int(std::min<size_t>(info_.spread, INT32_MAX)));
        status_ = s;
    }

    // ----------------------------------------------------------- actions --
    void togglePlay() {
        App& a = app();
        if (a.mixer.playing()) {
            a.mixer.stop();
            return;
        }
        PcmPtr slot[3];
        for (const SoundTrack& t : sounds_) {
            if (!t.pcm || t.muted) continue;
            int k = std::clamp(t.slot, 0, 2);
            for (int n = 0; n < 3 && slot[k]; ++n) k = (k + 1) % 3;
            if (!slot[k]) slot[k] = t.pcm;
        }
        a.mixer.setTracks(slot[0], slot[1], slot[2]);
        a.mixer.setRate(1.0);
        a.mixer.setLoop(false);
        a.mixer.play(std::max(0.0, playMs_) / 1000.0);
    }

    void remember() {
        std::lock_guard<std::mutex> lk(mtx_);
        Kept& k = kept();
        k.valid = true;
        k.songId = songId_;
        k.diff = diff_;
        k.sources.clear();
        for (const SniffSource& src : sources_) {
            KeptSource ks;
            ks.path = src.path;
            ks.pattern = src.pattern;
            if (src.streamed) ks.streamed = src;
            for (const SniffChannel& c : src.channels) ks.roles.emplace_back(c.index, c.role, c.alt);
            k.sources.push_back(std::move(ks));
        }
        k.tempo = tempo_;
        k.layout = layout_;
        k.format = format_;
        k.speed = speed_;
    }

    // The chart, played over the song as it is (no file).
    void playChart() {
        if (generating_.load() || dirty_ || chart_.notes.empty() || !entry_) {
            if (!generating_.load() && !dirty_) status_ = "Nothing to play yet: give a channel with notes a role.";
            return;
        }
        App& a = app();
        remember();
        a.mixer.stop();
        PlayRequest r;
        r.songId = songId_;
        r.diff = entry_->diffs.empty() ? "Normal" : entry_->diffs.front();
        r.chart = std::make_shared<const Chart>(chart_);
        sfxPlay(Sfx::Confirm);
        a.change(makePlay(r));
    }

    std::string key() const {
        std::string k = songPathName(entry_->songKey.empty() ? entry_->title : entry_->songKey);
        for (char& c : k)
            if (c == '/' || c == '\\' || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' || c == '|') c = '_';
        return k;
    }
    // Where SAVE writes: with the song's charts; a song of loose audio in the
    // game's songs/ gets a folder of its own with its audio, as the chart editor makes one.
    std::string saveDir(std::string& err) const {
        const SongEntry& e = *entry_;
        if (e.builtin) {
            err = "Built-in songs keep their own charts: PLAY CHART plays this one.";
            return {};
        }
        if (e.autoChart && !e.inst.empty()) {
            const fs::path dir = pathOf(e.inst).parent_path();
            if (equalsI(textOf(dir.filename()), "songs")) return textOf(dir / pathOf(key())) + "/";
            return textOf(dir) + "/";
        }
        if (!e.dataDir.empty()) return e.dataDir;
        err = "This song has no folder to save in.";
        return {};
    }
    // Beside the song's charts as <song>-sniff-<difficulty>: the song list's
    // "Sniff <difficulty>".
    bool save() {
        if(saver_.joinable())return false;
        if (generating_.load() || dirty_) {
            status_ = "Wait for the chart to be made.";
            return false;
        }
        if (chart_.notes.empty() || !entry_) {
            status_ = "Nothing to save yet: give a channel with notes a role.";
            return false;
        }
        std::string err;
        const std::string dir = saveDir(err);
        if (dir.empty()) {
            status_ = err;
            return false;
        }
        std::error_code ec;
        fs::create_directories(pathOf(dir), ec);
        // Its audio goes with it, by the name the song list finds it by.
        if (entry_->autoChart && !entry_->inst.empty()) keepSongAudio(entry_->inst, dir);
        const std::string stem = dir + key() + "-sniff-" + songPathName(diff_);
        const std::string path = stem + kSaveExts[format_];
        // The same chart saved before in another format would be read
        // instead (the game plays one chart a name): it steps aside as .bak.
        // A .thr of several charts (a song's difficulties) stays; a MIDI
        // file is no chart the game plays: the charts stay beside it.
        if (!isMidiName(path))
        for (const char* o : {".json", kGhxExt, ".ghx.zst", kBinaryChartExt, kBigitChartExt, kCountChartExt, kAutoChartExt, kThrExt, ".bin",
                              ".raid", kAdrExt, ".tbl", kAdrcBinFExt, ".adrcbin", ".adrcx", ".adrc", ".bin.zst", kThrZstExt}) {
            if (std::string_view(o) == kSaveExts[format_]) continue;
            const fs::path f = pathOf(stem + o);
            if (!fs::exists(f, ec)) continue;
            if (thrBundleName(o) && thrPartNames(stem + o).size() > 1) continue;
            if ((std::string_view(o) == ".bin" || std::string_view(o) == ".raid" || adrChartName(o) || thrBundleName(o)) &&
                std::string_view(o) != kThrExt && !isCountChart(stem + o))
                continue;
            stepAside(f);
        }
        // Every format lists every note, past a billion too (issue #124).
        // Listing billions takes minutes: a thread writes them, the screen
        // showing how far (ESC stops it, and nothing is written).
        // A .ghx is written, read back and checked before it replaces
        // anything (2.8.0 GHX): every save but the JSON's on a thread too.
        const int format = format_;
        if (format != 0) {
            saveProgress_ = std::make_unique<GhxProgress>();
            saveDone_ = false;
            saver_ = std::thread([this, path, format, snapshot = chart_] {
                setGhxProgress(saveProgress_.get());
                SaveOutcome o;
                o.path = path;
                o.ok = writeSniffAs(format, path, snapshot, o.saved, o.err, o.st);
                setGhxProgress(nullptr);
                saveOutcome_ = std::move(o);
                saveDone_ = true;
            });
            return false;  // afterSave() once it is written
        }
        GhxWriteStats st;
        std::string saved;
        const bool ok = writeSniffAs(format, path, chart_, saved, err, st);
        return afterSave(ok, path, saved, err, st);
    }
    // The rest of a save, its file written (or not).
    bool afterSave(bool ok, const std::string& path, const std::string& saved, const std::string& err, const GhxWriteStats& st) {
        std::error_code ec;
        if (!ok) {
            status_ = err == kGhxStopped ? std::string(i18n::tr("Saving stopped: nothing was saved."))
                                         : std::string(i18n::tr("Not saved: ")) + err;
            return false;
        }
        App& a = app();
        a.library.scan(a.base);
        savedSong_.clear();
        savedLabel_.clear();
        auto isSaved = [&](const std::string& p) { return fs::equivalent(pathOf(p), pathOf(saved), ec); };
        for (const SongEntry& e : a.library.songs())
            for (size_t i = 0; i < e.chartPaths.size() && i < e.diffs.size(); ++i)
                if (!e.chartPaths[i].empty() && isSaved(e.chartPaths[i])) {
                    savedSong_ = e.id;
                    savedLabel_ = e.diffs[i];
                }
        entry_ = a.library.find(songId_);
        // An AutoChart song (loose audio, or a folder of audio alone) is now
        // the song its chart was saved in: the screen goes on with that one.
        if (!savedSong_.empty() && (!entry_ || entry_->autoChart)) {
            songId_ = savedSong_;
            entry_ = a.library.find(songId_);
        }
        savedFresh_ = true;
        const std::string file = textOf(pathOf(saved).filename());
        status_ = savedLabel_.empty() ? TextFormat(i18n::trf("Saved %s."), file.c_str())
                                      : TextFormat(i18n::trf("Saved %s: in the song list as %s."), file.c_str(), savedLabel_.c_str());
        if (st.listed) status_ += i18n::tr(" Past a billion notes: every one listed in the .ghx.");
        else if (chart_.playerNotes + chart_.opponentNotes > Count(ghxListedPast())) status_ += i18n::tr(" Past a billion notes: every one listed.");
        sfxPlay(Sfx::Confirm);
        return entry_ != nullptr;
    }
    // In the chart editor (saved first).
    void edit() {
        if (!savedFresh_ && !save()) {
            editAfterSave_ = saver_.joinable();  // a long save: the editor opens once it is written
            return;
        }
        if (savedSong_.empty() || savedLabel_.empty()) {
            status_ = "Saved, but the song list does not list it here: open it from the song list's chart editor (7).";
            return;
        }
        remember();
        app().mixer.stop();
        sfxPlay(Sfx::Confirm);
        app().change(makeChartEditor(savedSong_, savedLabel_));
    }

    // ------------------------------------------------------------- count --
    // The chosen FL Studio file's notes, as FL Studio plays its playlist
    // (issue #97): counted on a thread of their own, the report shown over the screen.
    void startCount() {
        if (counting_.load()) {
            countShown_ = true;
            return;
        }
        const int src = selectedSource();
        if (src < 0) {
            status_ = "Nothing to count: add an FL Studio project (F).";
            return;
        }
        const SniffSource& s = sources_[size_t(src)];
        if (s.midi) {
            status_ = "COUNT reads FL Studio projects: a MIDI file's notes are in its channels' counts.";
            return;
        }
        if (counter_.joinable()) counter_.join();
        const std::string path = s.path, name = s.name;
        {
            std::lock_guard<std::mutex> lk(mtx_);
            countLines_.clear();
            countName_ = name;
        }
        countScroll_ = 0;
        countShown_ = true;
        countStop_ = false;
        countProgress_ = 0;
        counting_ = true;
        sfxPlay(Sfx::Confirm);
        counter_ = std::thread([this, path, name] {
            FlpCountResult r;
            std::string err;
            FlpCountOptions o;
            o.stop = &countStop_;
            const bool ok = flpCountNotes(path, r, err, o, [this](double p) { countProgress_ = p; });
            std::lock_guard<std::mutex> lk(mtx_);
            countOk_ = ok;
            countResult_ = std::move(r);
            if (ok) {
                rebuildCountLocked();
            } else {
                countLines_ = {name + ": " + std::string(i18n::tr(err))};
                countFirstPattern_ = countLines_.size();
                countWrapped_.clear();
                countKinds_.clear();
            }
            counting_ = false;
        });
    }
    // The report again, its patterns in the order chosen (under mtx_).
    void rebuildCountLocked() {
        countLines_ = flpCountReport(countResult_, countName_, true, FlpOrder(countOrder_));
        countFirstPattern_ = countLines_.size() - countResult_.patterns.size();
        countWrapped_.clear();
        countKinds_.clear();
    }
    // ORDER (O): the patterns by number, name, notes, clips, notes x clips or
    // the notes played, each way (issue #110, as Note Counter TD orders them).
    void cycleCountOrder() {
        if (counting_.load() || !countOk_) return;
        std::lock_guard<std::mutex> lk(mtx_);
        countOrder_ = (countOrder_ + 1) % int(FlpOrder::kCount);
        rebuildCountLocked();
        status_ = TextFormat(i18n::trf("Patterns ordered by %s"), std::string(i18n::tr(flpOrderName(FlpOrder(countOrder_)))).c_str());
        sfxPlay(Sfx::Scroll);
    }
    // SAVE (S): the report as a text file in saves/ (Note Counter TD's Save report).
    void saveCountReport() {
        if (counting_.load()) return;
        std::string all, name;
        {
            std::lock_guard<std::mutex> lk(mtx_);
            if (countLines_.empty()) return;
            for (const std::string& l : countLines_) all += l + "\n";
            name = countName_;
        }
        const size_t dot = name.rfind('.');
        if (dot != std::string::npos && dot > 0) name.resize(dot);
        for (char& c : name)
            if (std::strchr("\\/:*?\"<>|", c)) c = '_';
        namespace fs = std::filesystem;
        const std::string dir = app().userDir + "saves/";
        const std::string path = dir + name + " note count.txt";
        std::error_code ec;
        fs::create_directories(fs::path(std::u8string(dir.begin(), dir.end())), ec);
        std::ofstream f(fs::path(std::u8string(path.begin(), path.end())), std::ios::binary);
        f << all;
        f.close();
        if (f) {
            status_ = TextFormat(i18n::trf("The report is saved: %s"), path.c_str());
            sfxPlay(Sfx::Confirm);
        } else {
            status_ = TextFormat(i18n::trf("Could not save %s"), path.c_str());
            sfxPlay(Sfx::Cancel);
        }
    }
    static constexpr int kCountRows = 22;  // report lines shown at once
    void countKeys() {
        Input& in = app().input;
        int rows = 0;
        {
            std::lock_guard<std::mutex> lk(mtx_);
            rows = int(countWrapped_.size());
        }
        if (in.arrowUp()) --countScroll_;
        if (in.arrowDown()) ++countScroll_;
        if (in.pressed(KEY_PAGE_UP)) countScroll_ -= kCountRows - 1;
        if (in.pressed(KEY_PAGE_DOWN)) countScroll_ += kCountRows - 1;
        if (in.pressed(KEY_HOME)) countScroll_ = 0;
        if (in.pressed(KEY_END)) countScroll_ = rows;
        countScroll_ -= int(ui_.wheel) * 3;
        countScroll_ = std::clamp(countScroll_, 0, std::max(0, rows - kCountRows));
        if (in.pressed(KEY_O)) cycleCountOrder();
        if (in.pressed(KEY_S)) saveCountReport();
        if (in.back() || in.pressed(KEY_C) || in.enter()) closeCount();
    }
    void closeCount() {
        if (counting_.load()) countStop_ = true;  // closed while counting: stopped
        countShown_ = false;
        sfxPlay(Sfx::Cancel);
    }
    // The report, each line wrapped to the panel's width (made again when it changes).
    void wrapCount(float width) {
        if (!countWrapped_.empty() || countLines_.empty()) return;
        const i18n::Untranslated asIs;  // the report is in the game's language already
        for (size_t k = 0; k < countLines_.size(); ++k) {
            std::string rest = countLines_[k];
            const uint8_t kind = k == 0 ? 0 : k >= countFirstPattern_ ? 2 : 1;
            bool first = true;
            while (!rest.empty()) {
                const std::string lead = first ? "" : "    ";
                size_t fit = rest.size();
                while (fit > 1 && gfx::measure(FontId::Ui, lead + headOf(rest, fit), 16).x > width) {
                    const size_t sp = rest.rfind(' ', fit - 1);
                    fit = sp != std::string::npos && sp > 0 ? sp : fit - 1;
                }
                fit = headOf(rest, fit).size();
                if (fit == 0)  // one letter at least
                    for (fit = 1; fit < rest.size() && (static_cast<unsigned char>(rest[fit]) & 0xC0) == 0x80;) ++fit;
                countWrapped_.push_back(lead + rest.substr(0, fit));
                countKinds_.push_back(kind);
                rest = trim(rest.substr(fit));
                first = false;
            }
        }
    }
    // The bar follows the current phase of a separate GHX export.
    void drawSaving() {
        DrawRectangleRec({0, 0, gfx::W, gfx::H}, fade(BLACK, 0.7f));
        const GhxProgress& p = *saveProgress_;
        const double f = p.fraction();
        gfx::text(FontId::Title, "Saving the .ghx: every note listed...", gfx::W / 2, gfx::H / 2 - 70, 30, kIvory, Align::Center, 2.0f);
        const Rectangle bar{gfx::W / 2 - 300, gfx::H / 2 - 16, 600, 26};
        DrawRectangleRec(bar, Color{48, 44, 60, 255});
        DrawRectangleRec({bar.x, bar.y, float(bar.width * f), bar.height}, kGold);
        DrawRectangleLinesEx(bar, 2, kIvory);
        gfx::text(FontId::Ui,ghxProgressText(p),gfx::W/2,gfx::H/2+30,22,kIvory,Align::Center);
    }

    // ----------------------------------------------------------- options --
    // OPTIONS (M, issue #235 - after MegaOllz's MIDI-to-chart converter): how
    // the instruments' notes and MIDI files become a chart, each first choice
    // SNIFF's own way (sniff.hpp). Kept in the settings.
    static constexpr int kOptRows = 10;
    static const char* optionName(int row) {
        static const char* const names[kOptRows] = {"Instrument lanes", "Lanes a side", "Instrument holds",
                                                    "Notes at one tick", "Velocity cutoff", "Offset",
                                                    "Empty sections", "Files' roles", "Playlist", "Tempo lane"};
        return names[std::clamp(row, 0, kOptRows - 1)];
    }
    static const char* optionHelp(int row) {
        static const char* const help[kOptRows] = {
            "PLAYER and OPPONENT channels: a note's lane is its pitch modulo the lanes (C, C#, D, D#...), or balanced - each side's "
            "pitches by how many notes they have, the most first, each to the side's lane with the fewest notes yet.",
            "Lanes a side, 1 to 1024: the instruments' pitches go round them, and SNIFF KEYS' four too when there are fewer.",
            "PLAYER and OPPONENT holds: SNIFF's (a note played softly or a beat long holds for its length less a step), every note "
            "for its length, or none. SNIFF KEYS keep SNIFF's: their velocity tells holds.",
            "Notes on one lane of a side at one tick: kept together (a stack), or spread evenly inside that tick - the first on it, "
            "none reaching the next - so each comes on its own (closer than a millisecond, they still play as one stack). Every "
            "note stays listed.",
            "PLAYER and OPPONENT notes played softer than this (a MIDI velocity, 1 to 127) are left out.",
            "Every note this much later, or sooner when negative (none before 0); the camera and alt marks stay on their sections.",
            "With no F3 / F#3 marks the camera goes to the side with more notes in each section: one with none goes to the "
            "player, or the camera stays where it was.",
            "By instrument (the first the player's, the second the opponent's, the others the player's), or a side a file (the "
            "first file the player's, the second the opponent's). A change gives every file's channels these roles again.",
            "An FL Studio project's whole song: every playlist clip counted as SNIFF reads it, or FL Studio's way - muted clips "
            "skipped and overlapping clips of the same pattern cut to play once at a time.",
            "Every BPM of the tempo lane halved (LEFT) or doubled (RIGHT), its changes kept on their beats: for a MIDI file made "
            "at another tempo. FILE BPM takes the file's again."};
        return help[std::clamp(row, 0, kOptRows - 1)];
    }
    // A choice that is not SNIFF's own (the button shows it).
    bool sniffOptionsSet() const {
        const Settings& s = app().settings;
        return s.sniffLanes || s.sniffKeys != 4 || s.sniffHolds || s.sniffStacks || s.sniffVelocity || s.sniffOffsetMs ||
               s.sniffCamera || s.sniffRoles || s.sniffAccurate;
    }
    std::string optionValue(int row) const {
        const Settings& s = app().settings;
        const auto tr = [](const char* english) { return std::string(i18n::tr(english)); };
        switch (row) {
            case 0: return tr(s.sniffLanes ? "Balanced" : "By pitch (SNIFF)");
            case 1: return s.sniffKeys == 4 ? tr("4 (SNIFF)") : std::to_string(s.sniffKeys);
            case 2: return tr(s.sniffHolds == 1 ? "Every note its length" : s.sniffHolds == 2 ? "None: every note a tap" : "SNIFF's");
            case 3: return tr(s.sniffStacks ? "Spread inside the tick" : "Kept together (SNIFF)");
            case 4: return s.sniffVelocity <= 1 ? tr("None (SNIFF)") : std::string(TextFormat(i18n::trf("Softer than %d left out"), s.sniffVelocity));
            case 5: return s.sniffOffsetMs ? std::string(TextFormat("%+d ms", s.sniffOffsetMs)) : tr("0 ms (SNIFF)");
            case 6: return tr(s.sniffCamera ? "The camera stays" : "The player's (SNIFF)");
            case 7: return tr(s.sniffRoles ? "A side a file" : "By instrument (SNIFF)");
            case 8: return tr(s.sniffAccurate ? "FL Studio (once at a time)" : "Every clip (SNIFF)");
            default: {
                const std::vector<TempoPoint> t = tempoShown();
                return TextFormat("%.2f BPM%s   (x0.5  x2)", t.front().bpm, t.size() > 1 ? " +" : "");
            }
        }
    }
    void openOptions() {
        optionsShown_ = true;
        sfxPlay(Sfx::Confirm);
    }
    void closeOptions() {
        optionsShown_ = false;
        app().saveSettings();
        sfxPlay(Sfx::Cancel);
    }
    // The tempo lane's every BPM times f, its changes on their beats.
    void scaleTempo(double f) {
        std::lock_guard<std::mutex> lk(mtx_);
        if (tempo_.empty()) tempo_ = tempoShown();
        const std::vector<double> beats = tempoBeats();
        for (TempoPoint& t : tempo_) t.bpm = std::clamp(t.bpm * f, 1.0, 10000.0);
        retime(beats);
        changed();
    }
    // Every file's channels the roles of the choice made (OPTIONS), anew.
    void applyRoles() {
        std::lock_guard<std::mutex> lk(mtx_);
        for (SniffSource& s : sources_)
            if (!s.streamed) sniffDefaultRoles(s);
        if (app().settings.sniffRoles == 1) sniffFileSides(sources_);
        changed();
    }
    void changeOption(int row, int dir, int by) {
        Settings& s = app().settings;
        const auto step = [&](int& v, int lo, int hi) {
            const int was = v;
            v = std::clamp(v + dir * by, lo, hi);
            return v != was;
        };
        const auto cycle = [&](int& v, int n) {
            v = ((v + dir) % n + n) % n;
            return true;
        };
        bool done = false;
        switch (row) {
            case 0: done = cycle(s.sniffLanes, 2); break;
            case 1: done = step(s.sniffKeys, 1, kSniffMaxKeys); break;
            case 2: done = cycle(s.sniffHolds, 3); break;
            case 3: done = cycle(s.sniffStacks, 2); break;
            case 4: done = step(s.sniffVelocity, 0, 127); break;
            case 5: done = step(s.sniffOffsetMs, -60000, 60000); break;
            case 6: done = cycle(s.sniffCamera, 2); break;
            case 7:
                done = cycle(s.sniffRoles, 2);
                applyRoles();
                break;
            case 8: done = cycle(s.sniffAccurate, 2); break;
            default:
                scaleTempo(dir > 0 ? 2.0 : 0.5);
                done = true;
                break;
        }
        if (!done) return;
        if (row != 7 && row != 9) changed();
        sfxPlay(Sfx::Scroll);
    }
    void resetOption(int row) {
        Settings& s = app().settings;
        const Settings d;
        switch (row) {
            case 0: s.sniffLanes = d.sniffLanes; break;
            case 1: s.sniffKeys = d.sniffKeys; break;
            case 2: s.sniffHolds = d.sniffHolds; break;
            case 3: s.sniffStacks = d.sniffStacks; break;
            case 4: s.sniffVelocity = d.sniffVelocity; break;
            case 5: s.sniffOffsetMs = d.sniffOffsetMs; break;
            case 6: s.sniffCamera = d.sniffCamera; break;
            case 7:
                if (s.sniffRoles != d.sniffRoles) {
                    s.sniffRoles = d.sniffRoles;
                    applyRoles();
                }
                break;
            case 8: s.sniffAccurate = d.sniffAccurate; break;
            default: {  // the file's tempo again
                std::lock_guard<std::mutex> lk(mtx_);
                tempo_.clear();
                takeTempo();
                break;
            }
        }
        changed();
        sfxPlay(Sfx::Scroll);
    }
    void optionKeys() {
        Input& in = app().input;
        const bool shift = in.isDown(KEY_LEFT_SHIFT) || in.isDown(KEY_RIGHT_SHIFT);
        const bool ctrl = in.isDown(KEY_LEFT_CONTROL) || in.isDown(KEY_RIGHT_CONTROL);
        const int by = ctrl ? 100 : shift ? 10 : 1;
        if (in.arrowUp()) optSel_ = (optSel_ + kOptRows - 1) % kOptRows;
        if (in.arrowDown()) optSel_ = (optSel_ + 1) % kOptRows;
        if (in.arrowLeft()) changeOption(optSel_, -1, by);
        if (in.arrowRight()) changeOption(optSel_, 1, by);
        if (in.pressed(KEY_BACKSPACE)) resetOption(optSel_);
        if (in.back() || in.pressed(KEY_M) || in.enter()) closeOptions();
    }
    void drawOptions() {
        DrawRectangleRec({0, 0, gfx::W, gfx::H}, fade(BLACK, 0.72f));
        const Rectangle p{110, 40, gfx::W - 220, gfx::H - 106};
        DrawRectangleRec(p, Color{32, 30, 42, 252});
        DrawRectangleLinesEx(p, 2, kGold);
        gfx::text(FontId::Title, "OPTIONS", p.x + 18, p.y + 10, 26, kGold, Align::Left, 2.0f);
        gfx::text(FontId::Ui, "how instruments and MIDI files become a chart - after MegaOllz's MIDI-to-chart converter", p.x + p.width - 18,
                  p.y + 18, 14, fade(kIvory, 0.55f), Align::Right);
        const float top = p.y + 54, rowH = 36;
        for (int r = 0; r < kOptRows; ++r) {
            const float y = top + float(r) * rowH;
            const Rectangle line{p.x + 12, y, p.width - 24, rowH - 4};
            const bool on = r == optSel_;
            DrawRectangleRec(line, on ? Color{58, 50, 80, 255} : Color{44, 40, 58, 255});
            if (ui_.click && !ui_.used && CheckCollisionPointRec(ui_.mouse, {line.x, line.y, 300, line.height})) optSel_ = r;
            gfx::text(FontId::Ui, optionName(r), line.x + 14, y + 7, 17, on ? kGold : kIvory);
            const float vx = line.x + 330, vw = line.width - 330 - 12;
            if (button({vx, y + 3, 30, rowH - 10}, "<")) later([this, r] { changeOption(r, -1, 1); });
            {
                const i18n::Untranslated asIs;  // already in the game's language
                gfx::text(FontId::Ui, optionValue(r), vx + vw / 2, y + 7, 17, kIvory, Align::Center);
            }
            if (button({vx + vw - 30, y + 3, 30, rowH - 10}, ">")) later([this, r] { changeOption(r, 1, 1); });
        }
        // The chosen option's help, wrapped to the panel.
        const float hy = top + float(kOptRows) * rowH + 8;
        {
            const std::string help(i18n::tr(optionHelp(optSel_)));
            const i18n::Untranslated asIs;
            std::string line, word;
            float ly = hy;
            auto flush = [&] {
                if (!line.empty()) gfx::text(FontId::Ui, line, p.x + 22, ly, 15, fade(kIvory, 0.85f));
                line.clear();
                ly += 20;
            };
            for (size_t i = 0; i <= help.size(); ++i) {
                if (i < help.size() && help[i] != ' ') {
                    word += help[i];
                    continue;
                }
                const std::string next = line.empty() ? word : line + " " + word;
                if (!line.empty() && gfx::measure(FontId::Ui, next, 15).x > p.width - 44) {
                    flush();
                    line = word;
                } else {
                    line = next;
                }
                word.clear();
            }
            flush();
        }
        const float by = p.y + p.height - 44;
        gfx::text(FontId::Ui, "Each first choice is SNIFF's own way. A project too big to keep in memory keeps SNIFF's ways.", p.x + 22, by + 9, 14,
                  fade(kIvory, 0.55f));
        if (button({p.x + p.width - 168, by, 150, 34}, "CLOSE (M)")) later([this] { closeOptions(); });
    }

    void drawCount() {
        DrawRectangleRec({0, 0, gfx::W, gfx::H}, fade(BLACK, 0.72f));
        const Rectangle p{50, 30, gfx::W - 100, gfx::H - 86};
        DrawRectangleRec(p, Color{32, 30, 42, 252});
        DrawRectangleLinesEx(p, 2, kGold);
        gfx::text(FontId::Title, "NOTE COUNT", p.x + 18, p.y + 10, 26, kGold, Align::Left, 2.0f);
        gfx::text(FontId::Ui, "as FL Studio plays the playlist - after twiddlefinger4734's FLPBM Counter", p.x + p.width - 18, p.y + 18, 14,
                  fade(kIvory, 0.55f), Align::Right);
        const float top = p.y + 52, lineH = 21;
        if (counting_.load()) {
            const double v = std::clamp(countProgress_.load(), 0.0, 1.0);
            gfx::text(FontId::Ui, TextFormat(i18n::trf("Counting %s: %d%%"), countName_.c_str(), int(v * 100)), p.x + p.width / 2, top + 150, 20,
                      kIvory, Align::Center);
            const Rectangle bar{p.x + 80, top + 186, p.width - 160, 10};
            DrawRectangleRec(bar, fade(BLACK, 0.6f));
            DrawRectangleRec({bar.x, bar.y, bar.width * float(v), bar.height}, kGold);
            gfx::text(FontId::Ui, "A project of gigabytes takes a little while: closing it stops the count.", p.x + p.width / 2, top + 210, 15,
                      fade(kIvory, 0.6f), Align::Center);
        } else {
            wrapCount(p.width - 60);
            const int rows = int(countWrapped_.size());
            countScroll_ = std::clamp(countScroll_, 0, std::max(0, rows - kCountRows));
            for (int i = 0; i < kCountRows && countScroll_ + i < rows; ++i) {
                const size_t at = size_t(countScroll_ + i);
                const uint8_t kind = at < countKinds_.size() ? countKinds_[at] : 1;  // the file, a total, a pattern
                const i18n::Untranslated asIs;  // already in the game's language
                gfx::text(FontId::Ui, countWrapped_[at], p.x + 22, top + float(i) * lineH, 16,
                          kind == 0 ? kGold : kind == 2 ? fade(kIvory, 0.75f) : kIvory);
            }
            if (rows > kCountRows) {  // where the view is
                const float h = kCountRows * lineH, th = std::max(20.0f, h * float(kCountRows) / float(rows));
                const float ty = top + (h - th) * float(countScroll_) / float(rows - kCountRows);
                DrawRectangleRec({p.x + p.width - 14, top, 6, h}, fade(BLACK, 0.5f));
                DrawRectangleRec({p.x + p.width - 14, ty, 6, th}, fade(kGold, 0.8f));
            }
        }
        const float by = p.y + p.height - 46;
        if (button({p.x + p.width - 168, by, 150, 34}, counting_.load() ? "STOP (C)" : "CLOSE (C)")) later([this] { closeCount(); });
        if (!counting_.load() && !countLines_.empty() && !platform::touchFirst() &&
            button({p.x + p.width - 326, by, 150, 34}, "COPY"))
            later([this] {
                std::string all;
                {
                    std::lock_guard<std::mutex> lk(mtx_);
                    for (const std::string& l : countLines_) all += l + "\n";
                }
                SetClipboardText(all.c_str());
                status_ = "The count's report is on the clipboard.";
            });
        if (!counting_.load() && !countLines_.empty()) {
            const float bx = p.x + (platform::touchFirst() ? p.width - 326 : p.width - 484);
            if (button({bx, by, 150, 34}, "SAVE (S)")) later([this] { saveCountReport(); });
            if (countOk_ && button({p.x + 18, by, 330, 34}, TextFormat(i18n::trf("ORDER: %s (O)"),
                                                                     std::string(i18n::tr(flpOrderName(FlpOrder(countOrder_)))).c_str())))
                later([this] { cycleCountOrder(); });
        }
    }

    // -------------------------------------------------------------- draw --
    bool button(Rectangle r, const std::string& label, bool enabled = true, bool on = false, Color fill = {0, 0, 0, 0}) {
        if (!enabled || loading_.load()) {
            ui_.box(r);
            gfx::text(FontId::Ui, label, r.x + r.width * 0.5f, r.y + (r.height - 16) * 0.5f, 16, fade(kIvory, 0.35f), Align::Center);
            return false;
        }
        const bool h = ui_.hover(r);
        ui_.box(r, on, h);
        if (fill.a) DrawRectangleRounded({r.x + 3, r.y + 3, 6, r.height - 6}, 0.5f, 4, fill);
        gfx::text(FontId::Ui, label, r.x + r.width * 0.5f + (fill.a ? 4 : 0), r.y + (r.height - 16) * 0.5f, 16, kIvory, Align::Center);
        if (h && ui_.click && !ui_.used) {
            ui_.used = true;
            return true;
        }
        return false;
    }
    int selectedSource() const {
        const std::vector<RowRef> rows = rowList();
        if (sel_ >= 0 && sel_ < int(rows.size()) && rows[size_t(sel_)].source >= 0) return rows[size_t(sel_)].source;
        return sources_.empty() ? -1 : 0;
    }

    void drawTop() {
        DrawRectangleRec({0, 0, gfx::W, kTopH - 4}, Color{40, 36, 52, 255});
        gfx::text(FontId::Title, "SNIFF", 16, 8, 30, kGold, Align::Left, 2.0f);
        std::string title = entry_ ? entry_->title : std::string("?");
        if (title.size() > 22) title = title.substr(0, 20) + "..";
        gfx::text(FontId::Ui, title, 16, 40, 15, fade(kIvory, 0.8f));
        float x = 190;
        if (button({x, 12, 96, 34}, app().mixer.playing() ? "STOP" : "LISTEN")) later([this] { togglePlay(); });
        x += 102;
        gfx::text(FontId::Ui, TextFormat("%d:%05.2f", int(playMs_ / 60000), std::fmod(playMs_ / 1000.0, 60.0)), x, 20, 18, kIvory);
        x += 76;
        // The difficulty it is saved as.
        gfx::text(FontId::Ui, "DIFFICULTY", x + 92, 2, 11, fade(kIvory, 0.5f), Align::Center);
        if (button({x, 14, 26, 32}, "<")) later([this] { changeDiff(-1); });
        std::string d = diff_;
        if (d.size() > 12) d = d.substr(0, 11) + ".";
        gfx::text(FontId::Ui, d, x + 92, 21, 17, kGold, Align::Center);
        if (button({x + 158, 14, 26, 32}, ">")) later([this] { changeDiff(1); });
        x += 194;
        // The pattern read, of the chosen channel's file.
        const int src = selectedSource();
        std::string pat = "-";
        if (src >= 0) pat = sniffPatternLabel(sources_[size_t(src)], sources_[size_t(src)].pattern);
        if (pat.size() > 20) pat = pat.substr(0, 19) + ".";
        gfx::text(FontId::Ui, "PATTERN", x + 112, 2, 11, fade(kIvory, 0.5f), Align::Center);
        const bool canPat = src >= 0 && !sources_[size_t(src)].streamed && sniffPatterns(sources_[size_t(src)]).size() > 1;
        if (button({x, 14, 26, 32}, "<", canPat)) later([this, src] { changePattern(src, -1); });
        gfx::text(FontId::Ui, pat, x + 112, 21, 16, canPat ? kIvory : fade(kIvory, 0.5f), Align::Center);
        if (button({x + 198, 14, 26, 32}, ">", canPat)) later([this, src] { changePattern(src, 1); });
        x += 234;
        // The BPM (SNIFF asks for the song's): the tempo lane's first.
        const std::vector<TempoPoint> t = tempoShown();
        gfx::text(FontId::Ui, "BPM", x + 50, 2, 11, fade(kIvory, 0.5f), Align::Center);
        gfx::text(FontId::Ui, TextFormat("%.2f%s", t.front().bpm, t.size() > 1 ? " +" : ""), x + 50, 21, 17, kIvory, Align::Center);
        if (button({x + 104, 14, 84, 32}, "FILE BPM", !sources_.empty() && sources_.front().bpm() > 0))
            later([this] {
                std::lock_guard<std::mutex> lk(mtx_);
                tempo_.clear();
                takeTempo();
                changed();
            });
        x += 196;
        // The scroll speed: SNIFF's (the BPM / 50), or as set (a click on it: SNIFF's again).
        gfx::text(FontId::Ui, "SPEED", x + 64, 2, 11, fade(kIvory, 0.5f), Align::Center);
        if (button({x, 14, 26, 32}, "-")) later([this] {
            const double s = speed_ > 0 ? speed_ : chart_.speed;
            speed_ = std::max(0.1, std::round((s - 0.1) * 10) / 10);
            changed();
        });
        if (button({x + 30, 14, 68, 32}, speed_ > 0 ? std::string(TextFormat("%.1f", speed_)) : std::string(TextFormat("%.1f auto", chart_.speed)),
                   true, speed_ > 0))
            later([this] {
                speed_ = 0;
                changed();
            });
        if (button({x + 102, 14, 26, 32}, "+")) later([this] {
            const double s = speed_ > 0 ? speed_ : chart_.speed;
            speed_ = std::min(20.0, std::round((s + 0.1) * 10) / 10);
            changed();
        });
        x += 140;
        // OPTIONS (issue #235): how instruments and MIDI files become a chart.
        if (button({x, 14, gfx::W - x - 10, 32}, "OPTIONS (M)", true, sniffOptionsSet())) later([this] { openOptions(); });
    }

    void drawRack() {
        DrawRectangleRec({0, kTopH, kRackW, kChartY - kTopH}, Color{32, 30, 42, 255});
        gfx::text(FontId::Ui, "CHANNEL RACK", 12, kRulerY + 2, 16, fade(kIvory, 0.6f));
        gfx::text(FontId::Ui, "role / alt", kRackW - 12, kRulerY + 2, 14, fade(kIvory, 0.45f), Align::Right);
        const std::vector<RowRef> rows = rowList();
        if (rows.empty() && !loading_.load())
            gfx::text(FontId::Ui, "No files: add an FL Studio project or a MIDI file (F).", 12, kTracksY + 10, 15, kIvory);
        for (int r = 0; r < kRows; ++r) {
            const int i = rackScroll_ + r;
            if (i >= int(rows.size())) break;
            const RowRef ref = rows[size_t(i)];
            const float y = kTracksY + float(r) * kRowH;
            const bool on = i == sel_;
            DrawRectangleRec({4, y + 2, kRackW - 8, kRowH - 4}, on ? Color{58, 50, 80, 255} : Color{44, 40, 58, 255});
            if (ui_.click && !ui_.used && CheckCollisionPointRec(ui_.mouse, {4, y + 2, kRackW - 8, 24})) sel_ = i;
            if (ref.sound >= 0) {
                const SoundTrack& t = sounds_[size_t(ref.sound)];
                DrawRectangleRec({4, y + 2, 6, kRowH - 4}, kSoundColor);
                std::string name = t.name;
                if (name.size() > 34) name = name.substr(0, 32) + "..";
                gfx::text(FontId::Ui, name, 18, y + 6, 16, t.muted ? fade(kIvory, 0.4f) : kIvory);
                gfx::text(FontId::Ui, "SOUND (to listen to)", 18, y + 34, 14, fade(kIvory, 0.5f));
                if (button({kRackW - 40, y + 30, 28, 24}, "M", true, t.muted))
                    later([this, k = ref.sound] {
                        if (k < int(sounds_.size())) sounds_[size_t(k)].muted = !sounds_[size_t(k)].muted;
                    });
                continue;
            }
            const SniffSource& s = sources_[size_t(ref.source)];
            if (ref.channel < 0) {  // a project too big to keep, before its first reading
                DrawRectangleRec({4, y + 2, 6, kRowH - 4}, kRoleColors[0]);
                std::string name = s.name;
                if (name.size() > 34) name = name.substr(0, 32) + "..";
                gfx::text(FontId::Ui, name, 18, y + 6, 16, kIvory);
                gfx::text(FontId::Ui,
                          generating_.load() ? std::string(TextFormat(i18n::trf("reading it: %d%%"), int(progress_.load() * 100)))
                                             : std::string(i18n::tr("its channels come with its first reading")),
                          18, y + 34, 14, fade(kIvory, 0.6f));
                continue;
            }
            const SniffChannel& c = s.channels[size_t(ref.channel)];
            DrawRectangleRec({4, y + 2, 6, kRowH - 4}, kRoleColors[int(c.role)]);
            std::string name = c.name;
            if (name.size() > 28) name = name.substr(0, 26) + "..";
            gfx::text(FontId::Ui, name, 18, y + 6, 16, c.role == SniffRole::Off ? fade(kIvory, 0.45f) : kIvory);
            const std::string count = c.notes ? fmtThousands(Count(uint64_t(c.size()))) : fmtThousands(Count(c.records));
            gfx::text(FontId::Ui, count, kRackW - 12, y + 7, 13, fade(kIvory, 0.55f), Align::Right);
            const float by = y + 30;
            if (button({18, by, 140, 26}, sniffRoleName(c.role), true, false, kRoleColors[int(c.role)]))
                later([this, ref] { cycleRole(ref, 1); });
            if (button({164, by, 56, 26}, "ALT", true, c.alt)) later([this, ref] { toggleAlt(ref); });
            if (sources_.size() > 1) {
                std::string file = s.name;
                if (file.size() > 18) file = file.substr(0, 16) + "..";
                gfx::text(FontId::Ui, file, kRackW - 12, by + 6, 13, fade(kIvory, 0.45f), Align::Right);
            }
        }
        const float by = kChartY - 40;
        if (button({8, by, 148, 32}, "+ FLP / MIDI (F)")) later([this] { addFiles(); });
        if (button({162, by, 106, 32}, "+ AUDIO (A)")) later([this] { addAudio(); });
        if (button({274, by, 98, 32}, "REMOVE", !rows.empty())) later([this] {
            const std::vector<RowRef> rr = rowList();
            if (sel_ >= 0 && sel_ < int(rr.size())) removeRow(rr[size_t(sel_)]);
        });
    }

    void drawPlaylist() {
        const float x0 = laneX(), w = laneW();
        DrawRectangleRec({x0, kRulerY, w, kChartY - kRulerY}, Color{30, 34, 40, 255});
        const Chart g = grid();
        // Bars and beats.
        const double t0 = xToMs(x0), t1 = xToMs(x0 + w);
        const double b0 = std::floor(g.beatAt(std::max(0.0, t0))), b1 = std::ceil(g.beatAt(std::max(0.0, t1)));
        const double pxPerBeat = 60000.0 / std::max(1.0, g.bpmAt(std::max(0.0, t0))) / msPerPx_;
        const int every = pxPerBeat < 1.5 ? 64 : pxPerBeat < 6 ? 16 : pxPerBeat < 14 ? 4 : 1;
        for (double b = b0; b <= b1; b += 1) {
            const long long bi = std::llround(b);
            if (bi % every) continue;
            const float x = msToX(g.msAtBeat(b));
            const bool bar = bi % 4 == 0;
            DrawLineEx({x, kTracksY}, {x, kChartY + kChartH}, 1, bar ? Color{80, 84, 96, 255} : Color{50, 54, 62, 255});
            if (bar && bi % (every * 4 >= 16 ? every * 4 : 4) == 0)
                gfx::text(FontId::Ui, std::to_string(bi / 4 + 1), x + 3, kRulerY + 2, 14, fade(kIvory, 0.6f));
        }
        DrawRectangleRec({x0, kTempoY, w, kTracksY - kTempoY - 2}, Color{40, 36, 30, 255});
        gfx::text(FontId::Ui, "TEMPO", x0 + 4, kTempoY + 4, 13, fade(kGold, 0.6f));
        const std::vector<TempoPoint> tp = tempoShown();
        for (const TempoPoint& t : tp) {
            const float x = msToX(t.timeMs);
            if (x < x0 - 60 || x > x0 + w) continue;
            DrawTriangle({x, kTempoY + 4}, {x - 6, kTempoY + 18}, {x + 6, kTempoY + 18}, kGold);
            gfx::text(FontId::Ui, TextFormat("%.2f", t.bpm), x + 8, kTempoY + 4, 15, kGold);
        }
        // Each row: a sound's waveform, or a channel's notes.
        const std::vector<RowRef> rows = rowList();
        for (int r = 0; r < kRows; ++r) {
            const int i = rackScroll_ + r;
            if (i >= int(rows.size())) break;
            const RowRef ref = rows[size_t(i)];
            const float y = kTracksY + float(r) * kRowH, mid = y + kRowH * 0.5f;
            DrawLineEx({x0, y + kRowH - 1}, {x0 + w, y + kRowH - 1}, 1, Color{20, 22, 28, 255});
            if (ref.sound >= 0) {
                const SoundTrack& t = sounds_[size_t(ref.sound)];
                const Color c = fade(kSoundColor, t.muted ? 0.3f : 0.9f);
                for (float x = x0; x < x0 + w; x += 2) {
                    const double ms = xToMs(x);
                    if (ms < 0) continue;
                    const size_t k0 = size_t(ms / 10.0), k1 = std::max(k0 + 1, size_t((ms + msPerPx_ * 2) / 10.0));
                    float m = 0;
                    for (size_t k = k0; k < k1 && k < t.peaks.size(); ++k) m = std::max(m, t.peaks[k]);
                    const float h = m * (kRowH * 0.45f);
                    if (h > 0.5f) DrawLineEx({x, mid - h}, {x, mid + h}, 2, c);
                }
                continue;
            }
            if (ref.channel < 0) continue;
            drawChannelNotes(sources_[size_t(ref.source)], ref.source, sources_[size_t(ref.source)].channels[size_t(ref.channel)], y, g);
        }
        // The song's position.
        const float px = msToX(playMs_);
        if (px >= x0 && px <= x0 + w) DrawLineEx({px, kRulerY}, {px, kChartY + kChartH}, 2, Color{255, 255, 255, 200});
    }
    // A channel's notes where the song plays them: by pitch, coloured by its
    // role (SNIFF keys: by lane, the marks white).
    void drawChannelNotes(const SniffSource& s, int source, const SniffChannel& c, float y, const Chart& g) {
        if (!c.notes || c.notes->empty()) {
            if (!c.notes)
                gfx::text(FontId::Ui, "(a project this big shows its notes in the chart only)", laneX() + 8, y + 22, 14, fade(kIvory, 0.4f));
            return;
        }
        const std::vector<FlpNote>& v = *c.notes;
        auto& range = pitchRange_[&v];
        if (range.second < range.first || (range.first == 0 && range.second == 0)) {
            uint32_t lo = 127, hi = 0;
            for (const FlpNote& n : v) {
                lo = std::min(lo, n.pitch);
                hi = std::max(hi, n.pitch);
            }
            range = {lo, std::max(lo, hi)};
        }
        const double span = std::max(1.0, double(range.second - range.first));
        const double tpb = std::max(1.0, s.ticksPerBeat());
        const double start = source < int(info_.startBeat.size()) ? info_.startBeat[size_t(source)] : 0.0;
        const float x0 = laneX(), w = laneW();
        const double beatFrom = g.beatAt(std::max(0.0, xToMs(x0))) - 16.0, beatTo = g.beatAt(std::max(0.0, xToMs(x0 + w)));
        const uint32_t tickFrom = uint32_t(std::clamp((beatFrom - start) * tpb, 0.0, 4294967295.0));
        auto it = std::lower_bound(v.begin(), v.end(), tickFrom, [](const FlpNote& n, uint32_t t) { return n.time < t; });
        const bool off = c.role == SniffRole::Off;
        float lastX = -1e9f, lastY = -1e9f;
        for (; it != v.end(); ++it) {
            const double beat = start + it->time / tpb;
            if (beat > beatTo) break;
            const float x = msToX(g.msAtBeat(beat));
            const float ny = y + 4 + float((range.second - it->pitch) / span) * (kRowH - 12);
            if (std::fabs(x - lastX) < 1.0f && std::fabs(ny - lastY) < 1.0f) continue;  // a thousand notes on a pixel: once
            lastX = x;
            lastY = ny;
            const float xe = msToX(g.msAtBeat(beat + double(std::max<uint32_t>(it->duration, 1)) / tpb));
            Color col = kRoleColors[int(c.role)];
            if (c.role == SniffRole::Keys) {
                if (flpChartPitch(it->pitch)) col = kLaneColors[(it->pitch >= 60 ? it->pitch - 60 : it->pitch - 48) & 3];
                else col = flpMarkPitch(it->pitch) ? WHITE : Color{110, 110, 120, 255};
            }
            DrawRectangleRec({std::max(x, x0), ny, std::max(2.0f, xe - std::max(x, x0)), 4}, fade(col, off ? 0.35f : 0.95f));
        }
    }

    void drawChartLane() {
        const float x0 = laneX(), w = laneW();
        DrawRectangleRec({x0, kChartY, w, kChartH}, Color{18, 18, 24, 255});
        DrawRectangleRec({0, kChartY, kRackW, kChartH}, Color{32, 30, 42, 255});
        gfx::text(FontId::Ui, "THE CHART", 12, kChartY + 6, 16, fade(kIvory, 0.6f));
        gfx::text(FontId::Ui, "opponent", 12, kChartY + 28, 14, Color{255, 110, 110, 220});
        gfx::text(FontId::Ui, "player", 12, kChartY + 28 + kChartH * 0.5f - 6, 14, Color{80, 170, 255, 220});
        gfx::text(FontId::Ui, "camera: top band", kRackW - 12, kChartY + 6, 13, fade(kIvory, 0.45f), Align::Right);
        // The camera's side in each section.
        for (size_t k = 0; k < chart_.sections.size(); ++k) {
            const double a = chart_.sections[k].timeMs;
            const double b = k + 1 < chart_.sections.size() ? chart_.sections[k + 1].timeMs : chart_.lengthMs;
            const float xa = std::max(x0, msToX(a)), xb = std::min(x0 + w, msToX(b));
            if (xb <= x0 || xa >= x0 + w) continue;
            DrawRectangleRec({xa, kChartY, std::max(1.0f, xb - xa - 1), 3},
                             chart_.sections[k].mustHit ? Color{80, 170, 255, 230} : Color{255, 110, 110, 230});
        }
        // A row a lane: the opponent's above, the player's below (any number a side, OPTIONS).
        const int keys = std::clamp(chart_.keys, 1, kSniffMaxKeys);
        const float rowH = (kChartH - 8) / float(2 * keys);
        const auto first = std::lower_bound(chart_.notes.begin(), chart_.notes.end(), xToMs(x0) - 500,
                                            [](const Note& n, double t) { return n.time < t; });
        std::vector<float> lastX(size_t(2 * keys), -1e9f);
        for (auto it = first; it != chart_.notes.end(); ++it) {
            const float x = msToX(it->time);
            if (x > x0 + w) break;
            const int row = (it->side ? keys : 0) + std::min<int>(it->lane, keys - 1);
            if (x - lastX[size_t(row)] < 1.0f && it->length <= 0) continue;
            lastX[size_t(row)] = x;
            const float y = kChartY + 4 + float(row) * rowH;
            const float len = it->length > 0 ? float(it->length / msPerPx_) : 0.0f;
            const Color c = (it->flags & kFlagAlt) ? Color{255, 255, 255, 255} : kLaneColors[it->lane & 3];
            if (len > 0) DrawRectangleRec({x, y + rowH * 0.35f, len, std::max(1.0f, rowH * 0.3f)}, fade(kLaneColors[it->lane & 3], 0.5f));
            DrawRectangleRec({x - 1, y, 3, std::max(1.0f, rowH - 1)}, c);
        }
        DrawLineEx({x0, kChartY + kChartH * 0.5f}, {x0 + w, kChartY + kChartH * 0.5f}, 1, Color{60, 60, 70, 255});
        if (generating_.load() && streaming_) {
            DrawRectangleRec({x0, kChartY + kChartH - 6, w, 6}, fade(BLACK, 0.6f));
            DrawRectangleRec({x0, kChartY + kChartH - 6, w * float(std::clamp(progress_.load(), 0.0, 1.0)), 6}, kGold);
        }
    }

    void drawBottom() {
        DrawRectangleRec({0, kBottomY - 6, gfx::W, gfx::H - kBottomY + 6}, Color{40, 36, 52, 255});
        float x = 10;
        const bool can = !chart_.notes.empty() && !generating_.load();
        if (button({x, kBottomY, 160, 38}, "PLAY CHART (ENTER)", can)) later([this] { playChart(); });
        x += 166;
        if (button({x, kBottomY, 112, 38}, "SAVE (S)", can && entry_ && !entry_->builtin)) later([this] { save(); });
        x += 118;
        if (button({x, kBottomY, 92, 38}, kFormatNames[format_])) later([this] { format_ = (format_ + 1) % kSaveFormats; });
        x += 98;
        if (button({x, kBottomY, 100, 38}, "EDIT (E)", can && entry_ && !entry_->builtin)) later([this] { edit(); });
        x += 106;
        const int src = selectedSource();
        if (button({x, kBottomY, 108, 38}, "COUNT (C)", src >= 0 && !sources_[size_t(src)].midi)) later([this] { startCount(); });
        x += 114;
        if (sources_.size() > 1) {
            if (button({x, kBottomY, 196, 38}, kLayoutNames[layout_])) later([this] { changeLayout(); });
            x += 202;
        }
        std::string s = generating_.load() ? (streaming_ ? std::string(TextFormat(i18n::trf("Reading the project: %d%%"), int(progress_.load() * 100)))
                                                         : std::string(i18n::tr("Making the chart...")))
                                           : status_;
        if (counting_.load() && !countShown_)
            s = TextFormat(i18n::trf("Counting %s: %d%%"), countName_.c_str(), int(std::clamp(countProgress_.load(), 0.0, 1.0) * 100));
        while (s.size() > 4 && gfx::measure(FontId::Ui, s, 15).x > gfx::W - x - 14) s = headOf(s, s.size() - 4) + "..";
        const bool bad = s.rfind("No chart", 0) == 0 || s.rfind("Not saved", 0) == 0 || s.rfind("Cannot", 0) == 0;
        gfx::text(FontId::Ui, s, x + 4, kBottomY + 11, 15, bad ? kBad : kIvory);
    }

    std::string songId_, diff_;
    const SongEntry* entry_ = nullptr;
    std::vector<std::string> diffs_;
    psych::SongMeta meta_;
    std::vector<SoundTrack> sounds_;
    std::vector<SniffSource> sources_;
    std::vector<TempoPoint> tempo_;
    int layout_ = 0, format_ = 0, sel_ = 0, rackScroll_ = 0, picking_ = 0;
    double speed_ = 0;
    Chart chart_;
    SniffInfo info_;
    Result result_;
    std::string status_, savedSong_, savedLabel_;
    bool dirty_ = false, savedFresh_ = false, studioSaved_ = false, studioCounted_ = false, streaming_ = false;
    double viewMs_ = -500, msPerPx_ = 20, playMs_ = 0;
    std::map<const void*, std::pair<uint32_t, uint32_t>> pitchRange_;
    Ui ui_;
    std::vector<std::function<void()>> actions_;
    std::mutex mtx_;
    // A save past a billion notes, written on a thread of its own (issue #124).
    struct SaveOutcome {
        bool ok = false;
        std::string path, saved, err;
        GhxWriteStats st;
    };
    std::thread saver_;
    std::unique_ptr<GhxProgress> saveProgress_;
    std::atomic<bool> saveDone_{false};
    SaveOutcome saveOutcome_;
    bool editAfterSave_ = false;
    std::thread loader_, generator_;
    std::atomic<bool> loading_{false}, generating_{false}, stop_{false};
    std::atomic<double> progress_{0};
    // The note count (issue #97): its thread, and the report (under mtx_).
    std::thread counter_;
    std::atomic<bool> counting_{false}, countStop_{false};
    std::atomic<double> countProgress_{0};
    std::vector<std::string> countLines_, countWrapped_;
    std::vector<uint8_t> countKinds_;  // each wrapped line's: 0 the file, 1 a total, 2 a pattern
    size_t countFirstPattern_ = 0;     // the report's first pattern line
    FlpCountResult countResult_;       // the last count, for ORDER (under mtx_)
    bool countOk_ = false;
    int countOrder_ = 0;               // FlpOrder
    std::string countName_;
    bool countShown_ = false;
    int countScroll_ = 0;
    bool optionsShown_ = false;  // OPTIONS (issue #235)
    int optSel_ = 0;
};

}  // namespace

std::unique_ptr<State> makeSniffStudio(const std::string& songId, const std::string& difficulty) {
    return std::make_unique<SniffStudio>(songId, difficulty);
}

}  // namespace gh
