// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

// Options > Characters... (issues #107, #115): who stands on the game's own
// stage in songs without characters of their own (the game's songs, charts
// with no stage or script). Yours on the right, the opponent on the left:
// Auto / the song's own, the game's own figures, and every character of the
// Psych copy and of the installed mods, the chosen one on show, bouncing to
// a beat and singing. F2 writes the game's figures out as Psych Engine
// characters (mods/Pulseforge Cast/) to be changed; the songs then draw
// them from those files.

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <memory>

#include "app.hpp"
#include "cast_export.hpp"
#include "char_files.hpp"
#include "characters.hpp"
#include "common.hpp"
#include "gfx.hpp"
#include "i18n.hpp"
#include "psych.hpp"
#include "psych_ui.hpp"
#include "pulseforge_ui.hpp"
#include "raylib.h"
#include "rlgl.h"
#include "scene.hpp"
#include "scene_draw.hpp"

namespace gh {

using gfx::Align;
using gfx::FontId;
using gfx::fade;

namespace {

const Color kGold{118, 241, 255, 255};   // the accent: PulseForge's cyan, the engine's look (issue #114)
const Color kIvory{224, 216, 239, 255};  // text: PulseForge's lavender white

struct Pick {
    std::string label;  // as listed
    std::string value;  // the setting: "" (Auto / the song's own), "@herald"..., or a character's file name
    std::string from;   // where it was found ("" for the game's own)
};

struct FigureRow {
    CharId id;
    const char* value;
};
const FigureRow kFigureRows[] = {
    {CharId::Herald, "@herald"}, {CharId::Principality, "@principality"}, {CharId::Hand, "@hand"}, {CharId::Demise, "@demise"}};

std::filesystem::path toPath(const std::string& s) { return std::filesystem::path(std::u8string(s.begin(), s.end())); }

// The preview's beat: 120 BPM, eight beats looped - four bounces, the four
// directions sung an eighth apart, two bounces.
constexpr double kBeat = 0.5;
constexpr int kTicks = 16;  // eighths in the loop

}  // namespace

class CharactersState : public State {
public:
    TouchLayout touchLayout() const override {
        TouchLayout t;
        t.keys = {{side_ == 1 ? "YOURS" : "OPPONENT", KEY_TAB}, {"WRITE OUT", KEY_F2}};
        return t;
    }
    void enter() override {
        start_ = app().now;
        list();
        anim_ = float(sel_);
        loadPreview();
    }
    void update(double dt) override {
        App& a = app();
        Input& in = a.input;
        anim_ = approach(anim_, float(sel_), 14.0f, float(dt));
        if ((in.back() && !in.pressed(KEY_BACKSPACE)) || in.accept()) {
            a.saveSettings();
            sfxPlay(in.accept() ? Sfx::Confirm : Sfx::Cancel);
            a.change(makeOptions());
            return;
        }
        if (in.pressed(KEY_F2)) {
            writeOut();
            return;
        }
        // Yours or the opponent's: LEFT/RIGHT, TAB or a click on the tabs.
        bool turn = in.left() || in.right() || in.pressed(KEY_TAB);
        const bool click = in.mousePressed(MOUSE_BUTTON_LEFT) && !(a.touchMode && a.touch.covers(GetMousePosition()));
        const Vector2 m = gfx::toCanvas(GetMousePosition());
        if (click)
            for (int s = 0; s < 2; ++s)
                if (CheckCollisionPointRec(m, tabBox(s)) && s != side_) turn = true;
        if (turn) {
            side_ = 1 - side_;
            list();
            anim_ = float(sel_);
            loadPreview();
            sfxPlay(Sfx::Scroll);
            return;
        }
        const int n = int(picks_.size());
        int to = sel_;
        if (in.up()) to = (sel_ + n - 1) % n;
        if (in.down()) to = (sel_ + 1) % n;
        if (in.pressed(KEY_PAGE_UP)) to = std::max(0, sel_ - 8);
        if (in.pressed(KEY_PAGE_DOWN)) to = std::min(n - 1, sel_ + 8);
        if (in.pressed(KEY_HOME)) to = 0;
        if (in.pressed(KEY_END)) to = n - 1;
        const float wheel = in.wheel();
        if (wheel > 0.5f) to = std::max(0, sel_ - 1);
        if (wheel < -0.5f) to = std::min(n - 1, sel_ + 1);
        if (click)
            for (int i = 0; i < n; ++i)
                if (CheckCollisionPointRec(m, rowBox(i))) to = i;
        // A letter: the next character whose name starts with it.
        for (char32_t c : in.typed()) {
            if (c >= 128 || !std::isalnum(int(c))) continue;
            const char want = char(std::tolower(int(c)));
            for (int k = 1; k <= n; ++k) {
                const int i = (to + k) % n;
                if (!picks_[size_t(i)].label.empty() && std::tolower((unsigned char)picks_[size_t(i)].label[0]) == want) {
                    to = i;
                    break;
                }
            }
        }
        if (to != sel_) {
            sel_ = to;
            std::string& v = side_ == 1 ? a.settings.playerChar : a.settings.opponentChar;
            v = picks_[size_t(sel_)].value;
            a.saveSettings();  // kept even if the game is closed on this screen
            // Loaded when the choice rests a moment: holding DOWN through a
            // long list does not load every character on the way.
            pending_ = true;
            pendingAt_ = a.now + 0.15;
            sfxPlay(Sfx::Scroll);
        }
        if (pending_ && a.now >= pendingAt_) loadPreview();
        animate(dt);
    }
    void draw() override {
        App& a = app();
        gfx::beginCanvas();
        const bool forge = pf::on();
        const pf::Palette fp = pf::palette();
        const char* keys = "LEFT/RIGHT yours or the opponent's   UP/DOWN, a letter or click: character   F2 write the figures out   "
                           "ENTER/ESC back";
        const std::string summary = std::string(i18n::tr("Yours:")) + " " + shownValue(1) + "   //   " +
                                    std::string(i18n::tr("Opponent:")) + " " + shownValue(0);
        if (forge) {
            pf::frame("CHARACTERS", pf::Surface::Generic, keys, a.now);
            i18n::Untranslated already;
            pf::statusBar(summary, pf::kGood);
        } else {
            drawMenuBackground(a.now, 0x5C9CFF, menuPulse());
            DrawRectangleRec({0, 0, gfx::W, gfx::H}, fade(BLACK, 0.3f));
            gfx::text(FontId::Title, "CHARACTERS", 60, 22, 48, kGold, Align::Left, 2.0f);
            i18n::Untranslated already;
            gfx::text(FontId::Ui, summary, 64, 82, 22, fade(kIvory, 0.8f), Align::Left, 1.0f);
        }

        // The tabs: yours, the opponent's.
        for (int s = 1; s >= 0; --s) {
            const Rectangle b = tabBox(s);
            const bool on = s == side_;
            const char* label = s == 1 ? "YOURS (RIGHT)" : "OPPONENT (LEFT)";
            if (forge) {
                DrawRectangleRec(b, on ? fp.selected : fp.header);
                DrawRectangleLinesEx(b, 1, on ? fp.accent : fade(fp.accent, 0.4f));
                pf::text(i18n::tr(label), b.x + b.width * 0.5f, b.y + 9, 1.3f, on ? fp.title : fp.text, Align::Center);
            } else {
                DrawRectangleRounded(b, 0.3f, 8, on ? Color{100, 71, 220, 170} : Color{0, 0, 0, 120});
                gfx::text(FontId::Ui, i18n::tr(label), b.x + b.width * 0.5f, b.y + 6, 22, on ? kGold : fade(kIvory, 0.7f), Align::Center);
            }
        }

        // The names.
        const float top = listTop(), bottom = listBottom(), mid = (top + bottom) * 0.5f - 22;
        {
            const Vector2 o = gfx::canvasOrigin();
            const float cs = gfx::canvasScale();
            BeginScissorMode(int(o.x + 40 * cs), int(o.y + top * cs), int(500 * cs), int((bottom - top) * cs));
        }
        for (int i = 0; i < int(picks_.size()); ++i) {
            const Rectangle b = rowBox(i);
            if (b.y < top - b.height || b.y > bottom) continue;
            const bool on = i == sel_;
            const float alpha = saturate(1.0f - std::fabs(b.y - mid) / (bottom - top) * 1.2f) * 0.7f + 0.3f;
            const Pick& p = picks_[size_t(i)];
            const std::string name = p.value.empty() ? std::string(i18n::tr(p.label.c_str())) : p.label;
            i18n::Untranslated already;
            if (forge) {  // PulseForge's lit row
                if (on) {
                    DrawRectangleRec(b, fp.selected);
                    DrawRectangleLinesEx(b, 1, fp.accent);
                    DrawRectangleRec({b.x, b.y, 4, b.height}, fp.accent);
                }
                pf::text(pf::fit((on ? "> " : "  ") + name, 1.5f, b.width - 150), b.x + 16, b.y + 13, 1.5f, fade(on ? fp.title : fp.text, alpha));
                if (!p.from.empty())
                    pf::text(pf::fit(p.from, 1.1f, 130), b.x + b.width - 12, b.y + 16, 1.1f, fade(fp.text, alpha * 0.6f), Align::Right);
                continue;
            }
            if (on) DrawRectangleRounded(b, 0.3f, 8, Color{100, 71, 220, 110});
            gfx::text(FontId::Ui, on ? "> " + name : name, b.x + 16, b.y + 7, 26, fade(on ? kGold : kIvory, alpha), Align::Left, 1.5f);
            if (!p.from.empty())
                gfx::text(FontId::Ui, p.from, b.x + b.width - 12, b.y + 12, 18, fade(kIvory, alpha * 0.6f), Align::Right, 1.0f);
        }
        EndScissorMode();

        // The chosen one, bouncing and singing.
        const Rectangle p = panel();
        if (forge) {
            pf::panel(p);
        } else {
            DrawRectangleRounded(p, 0.06f, 8, Color{8, 14, 34, 170});
            DrawRectangleRoundedLinesEx(p, 0.06f, 8, 2, fade(kGold, 0.5f));
        }
        const Vector2 feet{p.x + p.width * 0.5f, p.y + p.height - 64};
        {
            const Vector2 o = gfx::canvasOrigin();
            const float cs = gfx::canvasScale();
            BeginScissorMode(int(o.x + p.x * cs), int(o.y + p.y * cs), int(p.width * cs), int(p.height * cs));
        }
        DrawEllipse(int(feet.x), int(feet.y), 90, 14, fade(BLACK, 0.3f));
        if (shown_) {
            // As large as on the stage, or smaller to fit.
            const float h = std::max(1.0f, characterHeight(*shown_));
            const float k = std::min(1.0f, (p.height - 120) / h);
            SceneRenderer::smoothScaling = a.settings.antialiasing;
            rlDrawRenderBatchActive();
            rlPushMatrix();
            rlTranslatef(feet.x, feet.y, 0);
            rlScalef(k, k, 1);
            renderer_.drawLoose(*shown_);
            rlDrawRenderBatchActive();
            rlPopMatrix();
        } else {
            drawCharacter(figure_, feet, figureScale(), a.now, side_ == 1);
        }
        EndScissorMode();
        // What it is and where it comes from.
        {
            i18n::Untranslated already;
            const std::string caption = shownName_ + (shownFrom_.empty() ? std::string() : "  //  " + shownFrom_);
            if (forge) pf::text(pf::fit(caption, 1.3f, p.width - 40), p.x + p.width * 0.5f, p.y + p.height - 34, 1.3f, fp.text, Align::Center);
            else gfx::text(FontId::Ui, caption, p.x + p.width * 0.5f, p.y + p.height - 38, 22, kIvory, Align::Center);
        }
        if (!error_.empty()) {
            i18n::Untranslated already;
            const std::string line = std::string(i18n::tr("Not loaded:")) + " " + error_;
            if (forge) pf::text(pf::fit(line, 1.1f, p.width - 40), p.x + p.width * 0.5f, p.y + 18, 1.1f, pf::kBad, Align::Center);
            else gfx::text(FontId::Ui, line, p.x + p.width * 0.5f, p.y + 14, 18, Color{255, 154, 154, 255}, Align::Center);
        }
        // A word after F2 (written, or press again).
        if (a.now - noticeAt_ < 7.0 && !notice_.empty()) {
            const float al = saturate(float(7.0 - (a.now - noticeAt_)));
            const Rectangle box{p.x + 20, p.y + 44, p.width - 40, 64};
            DrawRectangleRounded(box, 0.2f, 8, fade(Color{0, 0, 0, 220}, al));
            i18n::Untranslated already;
            float y = box.y + 8;
            for (const std::string& line : wrapLines(notice_, box.width - 24)) {
                gfx::text(FontId::Ui, line, box.x + box.width * 0.5f, y, 18, fade(kIvory, al), Align::Center);
                y += 22;
                if (y > box.y + box.height - 18) break;
            }
        }

        if (!a.touchMode && !forge) {
            DrawRectangleRec({0, gfx::H - 40, gfx::W, 40}, Color{0, 0, 0, 150});
            gfx::text(FontId::Ui, keys, gfx::W / 2, gfx::H - 33, 20, Color{220, 214, 235, 255}, Align::Center);
        }
        gfx::endCanvas();
    }

private:
    int side_ = 1;  // 1 yours (on the right), 0 the opponent's (on the left)
    std::vector<Pick> picks_;
    int sel_ = 0;
    float anim_ = 0;
    double start_ = 0;
    bool pending_ = false;
    double pendingAt_ = 0;
    double confirmAt_ = -10;  // F2 once with figures written out already: again to write over them
    std::string notice_;
    double noticeAt_ = -10;

    // The preview: a character from a file, or one of the game's figures.
    std::unique_ptr<scene::Scene> scene_ = std::make_unique<scene::Scene>();
    SceneRenderer renderer_;
    scene::CharacterPtr shown_;
    CharacterState figure_;
    std::string shownName_, shownFrom_, error_;
    int lastTick_ = -1;

    std::string sourceOf(const std::string& root) const {
        const App& a = app();
        std::string r = root;
        std::replace(r.begin(), r.end(), '\\', '/');
        std::string copy = a.psychFolderInUse;
        std::replace(copy.begin(), copy.end(), '\\', '/');
        if (!copy.empty() && r.rfind(copy, 0) == 0) return std::string(i18n::tr("Psych copy"));
        std::string base = a.base;
        std::replace(base.begin(), base.end(), '\\', '/');
        if (!base.empty() && r.rfind(base, 0) == 0) r = r.substr(base.size());
        if (r.rfind("./", 0) == 0) r = r.substr(2);
        size_t at = r.rfind("mods/", 0) == 0 ? 5 : std::string::npos;
        if (at == std::string::npos)
            if (const size_t m = r.find("/mods/"); m != std::string::npos) at = m + 6;
        if (at != std::string::npos) {
            const std::string rest = r.substr(at);
            return rest.substr(0, rest.find('/'));
        }
        while (!r.empty() && r.back() == '/') r.pop_back();
        const size_t slash = r.rfind('/');
        return slash == std::string::npos ? r : r.substr(slash + 1);
    }
    bool exists(const std::string& n) const {
        return !n.empty() && (!scene_->files.find("characters/" + n + ".json").empty() ||
                              !scene_->files.find("data/characters/" + n + ".json").empty());
    }
    // A figure: its written-out spritesheet when there is one.
    std::string castFile(CharId id) const {
        const char* n = castFileName(int(id));
        return n && exists(n) ? std::string(n) : std::string();
    }
    void list() {
        App& a = app();
        scene_ = std::make_unique<scene::Scene>();
        scene_->files.setSharedRoots(a.characterRoots());
        picks_.clear();
        picks_.push_back({side_ == 1 ? "Auto" : "The song's own", "", ""});
        for (const FigureRow& f : kFigureRows) picks_.push_back({charDisplayName(f.id), f.value, ""});
        for (const CharacterFile& c : listCharacterFiles(scene_->files.sharedRoots())) {
            if (castIdOfFile(c.name) >= 0) continue;  // the figures' spritesheets: the rows above
            picks_.push_back({c.name, c.name, sourceOf(c.root)});
        }
        const std::string& cur = side_ == 1 ? a.settings.playerChar : a.settings.opponentChar;
        sel_ = 0;
        for (size_t k = 1; k < picks_.size(); ++k)
            if (toLower(picks_[k].value) == toLower(cur)) sel_ = int(k);
        if (!cur.empty() && sel_ == 0) {  // chosen before, not found now: kept
            picks_.push_back({cur, cur, std::string(i18n::tr("not found"))});
            sel_ = int(picks_.size() - 1);
        }
    }
    std::string shownValue(int side) const {
        const std::string& v = side == 1 ? app().settings.playerChar : app().settings.opponentChar;
        if (v.empty()) return std::string(i18n::tr(side == 1 ? "Auto" : "The song's own"));
        if (v[0] == '@') return charDisplayName(charFromName(v.substr(1)));
        return v;
    }
    float figureScale() const { return figure_.id == CharId::Demise ? 0.95f : 1.0f; }
    // What the chosen row shows, as a song would.
    void loadPreview() {
        pending_ = false;
        const App& a = app();
        shown_.reset();
        error_.clear();
        const Pick& p = picks_[size_t(clampv(sel_, 0, int(picks_.size()) - 1))];
        CharId fig = side_ == 1 ? CharId::Herald : CharId::Principality;
        std::string file;
        shownFrom_ = p.from;
        if (p.value.empty()) {
            if (side_ == 1) {
                file = !a.psychFolderInUse.empty() && exists("bf") ? std::string("bf") : castFile(CharId::Herald);
            } else {
                file = castFile(CharId::Principality);
                shownFrom_ = i18n::tr("Principal P's song; each song its own");
            }
        } else if (p.value[0] == '@') {
            fig = charFromName(p.value.substr(1));
            file = castFile(fig);
        } else {
            file = p.value;
        }
        if (!file.empty()) {
            psych::CharacterDef def;
            std::string path, text, err;
            if (loadCharacterDef(*scene_, file, def, path, text, err)) shown_ = buildCharacter(*scene_, def, side_ == 1, err);
            if (shown_) {
                for (const char* mname : {"singLEFTmiss", "singDOWNmiss", "singUPmiss", "singRIGHTmiss"})
                    if (shown_->hasAnim(mname)) shown_->hasMiss = true;
                shown_->recalcDance(true);
                standCharacterAt(*shown_, 0, 0);
                shownName_ = file;
                if (shownFrom_.empty() && !path.empty()) {
                    for (const CharacterFile& c : listCharacterFiles(scene_->files.sharedRoots()))
                        if (toLower(c.name) == toLower(file)) shownFrom_ = sourceOf(c.root);
                }
            } else {
                error_ = file + ": " + err;
            }
        }
        if (!shown_) {
            figure_ = CharacterState{};
            figure_.id = fig;
            figure_.tint = charColor(fig);
            shownName_ = charDisplayName(fig);
            if (p.value.empty() || p.value[0] == '@') shownFrom_ = i18n::tr("drawn by the game");
        }
        lastTick_ = -1;
    }
    // The preview's beat: bounces, then the four directions.
    void animate(double dt) {
        const double now = app().now;
        const int tick = int(std::floor((now - start_) / (kBeat * 0.5)));
        if (tick != lastTick_) {
            for (int t = std::max(lastTick_ + 1, tick - 2); t <= tick; ++t) {
                const int k = ((t % kTicks) + kTicks) % kTicks;
                if (k >= 8 && k <= 11) {
                    static const char* kSing[4] = {"singLEFT", "singDOWN", "singUP", "singRIGHT"};
                    if (shown_) shown_->sing(kSing[k - 8]);
                    else figure_.sing(k - 8, now, 0.0);
                } else if (k % 2 == 0) {
                    const int b = t / 2;
                    if (shown_) {
                        const int every = std::max(1, shown_->danceEvery);
                        if (((b % every) + every) % every == 0 && shown_->curAnimName().rfind("sing", 0) != 0) shown_->dance();
                    } else {
                        figure_.beat(now);
                    }
                }
            }
            lastTick_ = tick;
        }
        if (shown_) {
            shown_->updateAnim(dt);
            scene::Character::setPoseTiming(1, 1);  // not a song's rate
            shown_->updateChar(dt, kBeat * 1000.0 / 4.0, false);
        }
    }
    void say(const std::string& s) {
        notice_ = s;
        noticeAt_ = app().now;
    }
    // F2: the game's figures as Psych characters in mods/Pulseforge Cast/,
    // once more over what is there after a second F2.
    void writeOut() {
        App& a = app();
        const std::string dir = a.base + "mods/" + kCastModFolder + "/";
        std::error_code ec;
        const bool there = std::filesystem::exists(toPath(dir + "characters"), ec);
        if (there && a.now - confirmAt_ > 4.0) {
            confirmAt_ = a.now;
            say(std::string(i18n::tr("F2 again to write them over: what was changed in mods/Pulseforge Cast is replaced.")));
            sfxPlay(Sfx::Scroll);
            return;
        }
        confirmAt_ = -10;
        auto screen = [](const std::string& line, double f) {
            BeginDrawing();
            ClearBackground(Color{12, 8, 20, 255});
            const int w = GetScreenWidth(), h = GetScreenHeight();
            DrawText(line.c_str(), (w - MeasureText(line.c_str(), 24)) / 2, h / 2 - 30, 24, RAYWHITE);
            if (f >= 0) {
                DrawRectangle(w / 4, h / 2 + 10, w / 2, 10, Color{60, 50, 80, 255});
                DrawRectangle(w / 4, h / 2 + 10, int(w / 2 * f), 10, Color{200, 160, 255, 255});
            }
            EndDrawing();
            PollInputEvents();
        };
        std::string report;
        const bool ok = exportCast(dir, report, [&](const std::string& what, double f) {
            screen(what.empty() ? std::string(i18n::tr("Done")) : TextFormat(i18n::trf("Drawing %s"), what.c_str()), f);
        });
        if (ok) {
            // The new mod's folders, for the songs and this list.
            screen(i18n::trText("Reloading the songs..."), -1);
            a.library.scan(a.base, [&](const std::string& zip, double f) { screen(TextFormat(i18n::trf("Installing %s"), zip.c_str()), f); });
            psychUi().setSkinRoots(a.skinRoots());
        }
        sfxPlay(ok ? Sfx::Confirm : Sfx::Cancel);
        say(ok ? std::string(i18n::tr("Written to mods/Pulseforge Cast: the songs draw the figures from those files now.")) +
                     (report.find("edge") != std::string::npos ? " (" + report + ")" : std::string())
               : std::string(i18n::tr("Not written:")) + " " + report);
        list();
        anim_ = float(sel_);
        loadPreview();
    }
    std::vector<std::string> wrapLines(const std::string& s, float width) const {
        std::vector<std::string> lines;
        std::string cur;
        size_t i = 0;
        while (i < s.size()) {
            const size_t sp = s.find(' ', i);
            const std::string word = s.substr(i, sp == std::string::npos ? std::string::npos : sp - i);
            i = sp == std::string::npos ? s.size() : sp + 1;
            if (word.empty()) continue;
            const std::string longer = cur.empty() ? word : cur + " " + word;
            if (!cur.empty() && gfx::measure(FontId::Ui, longer, 18).x > width) {
                lines.push_back(cur);
                cur = word;
            } else {
                cur = longer;
            }
        }
        if (!cur.empty()) lines.push_back(cur);
        return lines;
    }
    // Touchscreens: the arrows and OK/BACK buttons cover the bottom corners.
    float listTop() const { return pf::on() ? 178.0f : 170.0f; }
    float listBottom() const { return app().touchMode ? 390.0f : pf::on() ? 650.0f : 640.0f; }
    Rectangle tabBox(int s) const {
        const float y = pf::on() ? 128.0f : 118.0f;
        return s == 1 ? Rectangle{50, y, 230, 38} : Rectangle{290, y, 230, 38};
    }
    Rectangle rowBox(int i) const {
        const float mid = (listTop() + listBottom()) * 0.5f - 22;
        return {50, mid + (float(i) - anim_) * 46, 470, 42};
    }
    Rectangle panel() const {
        if (pf::on()) return {560, 124, 660, app().touchMode ? 396.0f : 536.0f};
        return {560, 100, 660, app().touchMode ? 420.0f : 540.0f};
    }
};

std::unique_ptr<State> makeCharacters() { return std::make_unique<CharactersState>(); }

}  // namespace gh
