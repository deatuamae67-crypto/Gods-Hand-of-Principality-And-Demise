// Pulseforge Rewrite. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

// MODS on the main menu (issue #104: "Add a Mods Manager from JS Engine and
// H-Slice+JS"): Psych 1.0's Mods menu, which JS Engine and H-Slice have. The
// mods of mods/ in the order they load, on the left (the mouse drags one to
// another place); the chosen one's picture, name and description on the
// right, with the buttons that move it to the top, up or down, open its
// settings (data/settings.json, Psych's Mod Settings: getModSetting reads what
// is chosen there) and turn it on or off; RELOAD and ENABLE ALL / DISABLE ALL
// under the list. The list is kept in mods/modsList.txt as Psych keeps it, and
// leaving with changes reloads the songs (Psych restarts the game for it). In
// the engine's own look, or in Psych's with Psych menus on.
#include <algorithm>
#include <cmath>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "app.hpp"
#include "audio.hpp"
#include "chart.hpp"
#include "common.hpp"
#include "gfx.hpp"
#include "i18n.hpp"
#include "mods_list.hpp"
#include "psych_menus.hpp"
#include "psych_ui.hpp"
#include "pulseforge_ui.hpp"
#include "raylib.h"
#include "scene.hpp"

namespace gh {

namespace {

using gfx::Align;
using gfx::fade;
namespace ml = modslist;

// Psych's ModsMenuState on its 1280 x 720 screen.
constexpr Rectangle kList{40, 40, 340, 440};
constexpr Rectangle kReload{40, 500, 340, 80}, kAll{40, 600, 340, 80};
constexpr Rectangle kTitle{400, 40, 840, 180}, kDesc{400, 240, 840, 450}, kBar{400, 590, 840, 100};
constexpr float kItemStep = 86;
// The engine's own look: the list, and the chosen mod beside it.
constexpr Rectangle kForgeList{150, 118, 470, 546}, kForgeInfo{636, 118, 494, 546};
constexpr float kForgeRowH = 30, kForgeScale = 1.15f;

// The buttons: the bar under the description, then the two under the list.
enum Button { kTop, kUp, kDown, kSettings, kOnOff, kBarCount, kReloadButton = -2, kAllButton = -1 };
const char* const kButtonNames[kBarCount] = {"TOP", "UP", "DOWN", "SETTINGS", "ON/OFF"};

const Color kPsychGreen{0, 128, 0, 255};       // FlxColor.GREEN
const Color kPsychRed{255, 102, 102, 255};     // 0xFFFF6666: a mod turned off
const Color kPsychGray{128, 128, 128, 255};    // FlxColor.GRAY

Color rgbOf(uint32_t c) { return Color{uint8_t(c >> 16), uint8_t(c >> 8), uint8_t(c), 255}; }
Color mix(Color a, Color b, float t) {
    t = saturate(t);
    return Color{uint8_t(a.r + (b.r - a.r) * t), uint8_t(a.g + (b.g - a.g) * t), uint8_t(a.b + (b.b - a.b) * t), 255};
}

// A panel with some of its corners rounded (Psych's drawRoundRectComplex),
// drawn once over each pixel so its transparency is even.
void roundPanel(Rectangle r, float rad, bool top, bool bottom, Color c) {
    const float rt = top ? rad : 0, rb = bottom ? rad : 0;
    DrawRectangleRec({r.x, r.y + rt, r.width, r.height - rt - rb}, c);
    if (top) {
        DrawRectangleRec({r.x + rad, r.y, r.width - 2 * rad, rad}, c);
        DrawCircleSector({r.x + rad, r.y + rad}, rad, 180, 270, 8, c);
        DrawCircleSector({r.x + r.width - rad, r.y + rad}, rad, 270, 360, 8, c);
    }
    if (bottom) {
        DrawRectangleRec({r.x + rad, r.y + r.height - rad, r.width - 2 * rad, rad}, c);
        DrawCircleSector({r.x + rad, r.y + r.height - rad}, rad, 90, 180, 8, c);
        DrawCircleSector({r.x + r.width - rad, r.y + r.height - rad}, rad, 0, 90, 8, c);
    }
}

bool inside(Vector2 p, Rectangle r) { return p.x >= r.x && p.y >= r.y && p.x < r.x + r.width && p.y < r.y + r.height; }

// vcr.ttf text cut into lines at most `maxW` wide (FlxText's word wrap).
std::vector<std::string> vcrLines(const std::string& s, float size, float maxW) {
    std::vector<std::string> out;
    size_t p = 0;
    while (p <= s.size()) {
        size_t nl = s.find('\n', p);
        if (nl == std::string::npos) nl = s.size();
        std::string cur;
        size_t q = p;
        while (q < nl) {
            size_t sp = s.find(' ', q);
            if (sp == std::string::npos || sp > nl) sp = nl;
            const std::string word = s.substr(q, sp - q), tryLine = cur.empty() ? word : cur + " " + word;
            if (!cur.empty() && pm::vcrWidth(tryLine, size) > maxW) {
                out.push_back(cur);
                cur = word;
            } else {
                cur = tryLine;
            }
            q = sp + 1;
        }
        out.push_back(cur);
        p = nl + 1;
    }
    return out;
}

// The key pressed, as FlxKey names it (what a mod's keybind setting holds).
std::string flxKey(int code) {
    static const char* const kDigits[10] = {"ZERO", "ONE", "TWO", "THREE", "FOUR", "FIVE", "SIX", "SEVEN", "EIGHT", "NINE"};
    if (code >= KEY_A && code <= KEY_Z) return std::string(1, char(code));
    if (code >= KEY_ZERO && code <= KEY_NINE) return kDigits[code - KEY_ZERO];
    if (code >= KEY_KP_0 && code <= KEY_KP_9) return std::string("NUMPAD") + kDigits[code - KEY_KP_0];
    if (code >= KEY_F1 && code <= KEY_F12) return "F" + std::to_string(code - KEY_F1 + 1);
    switch (code) {
        case KEY_SPACE: return "SPACE";
        case KEY_ENTER: return "ENTER";
        case KEY_LEFT: return "LEFT";
        case KEY_RIGHT: return "RIGHT";
        case KEY_UP: return "UP";
        case KEY_DOWN: return "DOWN";
        case KEY_LEFT_SHIFT:
        case KEY_RIGHT_SHIFT: return "SHIFT";
        case KEY_LEFT_CONTROL:
        case KEY_RIGHT_CONTROL: return "CONTROL";
        case KEY_LEFT_ALT:
        case KEY_RIGHT_ALT: return "ALT";
        case KEY_TAB: return "TAB";
        case KEY_COMMA: return "COMMA";
        case KEY_PERIOD: return "PERIOD";
        case KEY_SLASH: return "SLASH";
        case KEY_SEMICOLON: return "SEMICOLON";
        case KEY_APOSTROPHE: return "QUOTE";
        case KEY_LEFT_BRACKET: return "LBRACKET";
        case KEY_RIGHT_BRACKET: return "RBRACKET";
        case KEY_BACKSLASH: return "BACKSLASH";
        case KEY_MINUS: return "MINUS";
        case KEY_EQUAL: return "PLUS";
        case KEY_GRAVE: return "GRAVEACCENT";
        case KEY_DELETE: return "DELETE";
        case KEY_INSERT: return "INSERT";
        case KEY_HOME: return "HOME";
        case KEY_END: return "END";
        case KEY_PAGE_UP: return "PAGEUP";
        case KEY_PAGE_DOWN: return "PAGEDOWN";
        case KEY_CAPS_LOCK: return "CAPSLOCK";
        default: return "";
    }
}

struct Icon {
    Texture2D tex{};
    int frames = 1;  // pack.png's 150 x 150 frames
    bool tried = false;
};

Texture2D loadPng(const std::string& path, bool smooth) {
    Texture2D t{};
    std::string bytes;
    if (path.empty() || !scene::readFile(path, bytes)) return t;
    Image img = LoadImageFromMemory(".png", reinterpret_cast<const unsigned char*>(bytes.data()), int(bytes.size()));
    if (!img.data) return t;
    t = LoadTextureFromImage(img);
    UnloadImage(img);
    if (t.id) SetTextureFilter(t, smooth ? TEXTURE_FILTER_BILINEAR : TEXTURE_FILTER_POINT);
    return t;
}

class ModsState : public State {
public:
    ~ModsState() override {
        if (!IsWindowReady()) return;
        dropIcons();
        for (Texture2D* t : {&buttonsTex_, &unknownTex_})
            if (t->id) UnloadTexture(*t);
    }
    void presence(discord::Activity& a) const override { a.details = "In the Mods menu"; }

    void enter() override {
        reload(std::string());
        // Psych's pictures for the buttons and a mod without one, from the player's copy.
        if (psychUi().active()) {
            scene::Files f;
            f.setRoots(psychUi().roots());
            buttonsTex_ = loadPng(f.find("images/modsMenuButtons.png"), true);
            unknownTex_ = loadPng(f.find("images/unknownMod.png"), true);
        }
    }

    void update(double dt) override {
        App& a = app();
        Input& in = a.input;
        if (settingsOpen_) {
            updateSettings(dt);
            return;
        }
        const int n = int(mods_.size());
        const Vector2 m = gfx::toCanvas(GetMousePosition());
        hover_ = buttonAt(m);
        if (onMods_ && in.back()) {
            leave();
            return;
        }
        if (n == 0) {
            // Psych: no mods, the list is looked at again every second (a mod copied in appears).
            if (a.now - lookedAt_ > 1.0) {
                lookedAt_ = a.now;
                if (!ml::load(modsDir()).empty()) reload(std::string());
            }
            if (in.accept() || (in.mousePressed(0) && inside(m, pm::on() ? kReload : forgeButton(kReloadButton)))) press(kReloadButton);
            return;
        }
        // The mouse: a click picks a mod (and a held one is dragged to
        // another place), the wheel scrolls, the buttons are clicked.
        if (in.mousePressed(0)) {
            const int at = modAt(m);
            if (at >= 0) {
                onMods_ = true;
                if (at != sel_) {
                    sel_ = at;
                    selected();
                    sfxPlay(Sfx::Scroll);
                }
                dragFrom_ = m;
                dragging_ = false;
                holding_ = true;
            } else if (hover_ != kNoButton && enabled(hover_)) {
                press(hover_);
            }
        }
        if (holding_ && !IsMouseButtonDown(MOUSE_BUTTON_LEFT)) holding_ = dragging_ = false;
        if (holding_ && n > 1) {
            if (!dragging_ && std::hypot(m.x - dragFrom_.x, m.y - dragFrom_.y) > 6) dragging_ = true;
            if (dragging_) {
                const int at = modAt(m);
                if (at >= 0 && at != sel_) move(at);
                // Above or below the list: it scrolls, faster the further.
                const Rectangle area = pm::on() ? kList : kForgeList;
                const float off = m.y < area.y ? area.y - m.y : m.y > area.y + area.height ? m.y - area.y - area.height : 0;
                if (off > 0 && a.now - dragStepAt_ > std::clamp(0.5 - off / 200.0, 0.1, 0.5)) {
                    dragStepAt_ = a.now;
                    move(std::clamp(sel_ + (m.y < area.y ? -1 : 1), 0, n - 1));
                }
            }
        }
        if (in.wheel() != 0) {
            onMods_ = true;
            changeMod(int(-in.wheel()) * shiftMult(), true);
        }
        if (onMods_) {
            if (in.down()) changeMod(shiftMult());
            else if (in.up()) changeMod(-shiftMult());
            else if (in.pressed(KEY_HOME) || in.pressed(KEY_END)) {
                sel_ = in.pressed(KEY_END) ? n - 1 : 0;
                selected();
                sfxPlay(Sfx::Scroll);
            } else if (in.right()) {
                onMods_ = false;
                button_ = kTop;
                sfxPlay(Sfx::Scroll);
            } else if (in.accept()) {
                press(kOnOff);  // a shortcut Psych lacks: ENTER on a mod turns it on or off
            }
            return;
        }
        if (in.back()) {
            onMods_ = true;
            sfxPlay(Sfx::Scroll);
        } else if (in.accept()) {
            if (enabled(button_)) press(button_);
        } else if (button_ < 0) {
            // Psych: RELOAD and ENABLE ALL are under the list, one above the other.
            if (in.up()) {
                if (button_ == kReloadButton) toMods(n - 1);
                else changeButton(-1);
            } else if (in.down()) {
                if (button_ == kReloadButton) changeButton(1);
                else toMods(0);
            } else if (in.right()) {
                button_ = kTop;
                sfxPlay(Sfx::Scroll);
            }
        } else if (in.left()) {
            changeButton(-1);
        } else if (in.right()) {
            changeButton(1);
        }
    }

    void draw() override {
        gfx::beginCanvas();
        if (pm::on()) drawPsych();
        else drawForge();
        if (settingsOpen_) {
            if (pm::on()) drawPsychSettings();
            else drawForgeSettings();
        }
        gfx::endCanvas();
    }

private:
    static constexpr int kNoButton = -99;

    std::vector<ml::Mod> mods_;
    std::string savedList_;  // modsList.txt as read (or last written)
    int sel_ = 0, center_ = 2;  // center_: Psych's centerMod, the middle of the five rows shown
    bool onMods_ = true;
    int button_ = kTop, hover_ = kNoButton;
    Color tintFrom_{}, tintTo_{};
    double tintAt_ = -10, lookedAt_ = 0, dragStepAt_ = 0;
    bool holding_ = false, dragging_ = false, restartTouched_ = false;
    Vector2 dragFrom_{};
    std::map<std::string, Icon> icons_;
    Texture2D buttonsTex_{}, unknownTex_{};
    // A mod's settings (Psych's ModSettingsSubState).
    bool settingsOpen_ = false, binding_ = false;
    std::vector<ml::Setting> settings_;
    std::vector<ml::Value> values_;
    std::vector<double> changedAt_;
    int setSel_ = 0;
    float setAnim_ = 0;
    std::string setFolder_, setName_;

    static std::string modsDir() { return app().base + "mods/"; }
    int shiftMult() const {
        const Input& in = app().input;
        return in.isDown(KEY_LEFT_SHIFT) || in.isDown(KEY_RIGHT_SHIFT) ? 4 : 1;
    }

    // ------------------------------------------------------------ the list --
    void reload(const std::string& keep) {
        mods_ = ml::load(modsDir());
        savedList_ = ml::listText(mods_);
        sel_ = 0;
        for (int i = 0; i < int(mods_.size()); ++i)
            if (mods_[size_t(i)].folder == keep) sel_ = i;
        center_ = 2;
        dropIcons();
        selected();
        tintFrom_ = tintTo_;
    }
    void dropIcons() {
        if (IsWindowReady())
            for (auto& [f, ic] : icons_)
                if (ic.tex.id) UnloadTexture(ic.tex);
        icons_.clear();
    }
    Color modColor(int i) const { return i >= 0 && i < int(mods_.size()) ? rgbOf(mods_[size_t(i)].color) : rgbOf(0x665AFF); }
    Color tintNow() const { return mix(tintFrom_, tintTo_, float(app().now - tintAt_)); }
    // Psych's updateModDisplayData: the background goes to the mod's colour in
    // a second, and the five rows shown follow the chosen one.
    void selected() {
        tintFrom_ = tintNow();
        tintTo_ = modColor(sel_);
        tintAt_ = app().now;
        if (std::abs(center_ - sel_) > 2) center_ = center_ < sel_ ? sel_ - 2 : sel_ + 2;
    }
    void changeMod(int add, bool wheel = false) {
        const int n = int(mods_.size());
        if (n == 0) return;
        const int want = sel_ + add, s = std::clamp(want, 0, n - 1);
        if (!wheel && want != s && std::abs(add) == 1) {
            // Psych: up on the first mod is ENABLE ALL, down on the last RELOAD.
            onMods_ = false;
            button_ = add < 0 ? kAllButton : kReloadButton;
            sfxPlay(Sfx::Scroll);
            return;
        }
        if (s == sel_) return;
        sel_ = s;
        selected();
        sfxPlay(Sfx::Scroll);
    }
    void toMods(int i) {
        onMods_ = true;
        sel_ = std::clamp(i, 0, std::max(0, int(mods_.size()) - 1));
        selected();
        sfxPlay(Sfx::Scroll);
    }
    void changeButton(int add) {
        button_ = std::clamp(button_ + add, int(kReloadButton), int(kBarCount) - 1);
        sfxPlay(Sfx::Scroll);
    }
    void move(int to) {
        if (mods_.empty()) return;
        const int from = sel_;
        sel_ = int(ml::moveTo(mods_, size_t(sel_), to));
        if (sel_ == from) return;
        if (mods_[size_t(sel_)].restart || mods_[size_t(from)].restart) restartTouched_ = true;
        selected();
        sfxPlay(Sfx::Scroll);
    }
    bool anyOff() const {
        return std::any_of(mods_.begin(), mods_.end(), [](const ml::Mod& m) { return !m.enabled; });
    }
    bool enabled(int b) const {
        const int n = int(mods_.size());
        switch (b) {
            case kReloadButton: return true;
            case kAllButton: return n > 0;
            case kTop:
            case kUp:
            case kDown: return n > 1;
            case kSettings: return n > 0 && mods_[size_t(sel_)].hasSettings;
            case kOnOff: return n > 0;
            default: return false;
        }
    }
    void press(int b) {
        switch (b) {
            case kReloadButton: reloadAll(); break;
            case kAllButton: {
                const bool on = anyOff();  // ENABLE ALL while one is off, else DISABLE ALL
                for (ml::Mod& m : mods_) {
                    if (m.enabled != on && m.restart) restartTouched_ = true;
                    m.enabled = on;
                }
                sfxPlay(Sfx::Scroll, 0.6f);
                break;
            }
            case kTop: move(0); break;
            case kUp: move(sel_ - 1); break;
            case kDown: move(sel_ + 1); break;
            case kSettings: openSettings(); break;
            case kOnOff:
                if (mods_.empty()) break;
                mods_[size_t(sel_)].enabled = !mods_[size_t(sel_)].enabled;
                if (mods_[size_t(sel_)].restart) restartTouched_ = true;
                sfxPlay(Sfx::Scroll, 0.6f);
                break;
            default: break;
        }
    }

    // Leaving, or RELOAD: the list written if it changed, and the songs found again.
    bool commit() {
        if (ml::listText(mods_) == savedList_) return false;
        ml::save(modsDir(), mods_);
        savedList_ = ml::listText(mods_);
        return true;
    }
    void rescan() {
        App& a = app();
        auto screen = [](const std::string& line, double f) {
            BeginDrawing();
            ClearBackground(Color{12, 8, 20, 255});
            const int w = GetScreenWidth(), h = GetScreenHeight();
            DrawText(line.c_str(), (w - MeasureText(line.c_str(), 24)) / 2, h / 2 - 30, 24, RAYWHITE);
            if (f >= 0) DrawRectangle(w / 4, h / 2 + 10, int(w / 2 * f), 10, Color{200, 160, 255, 255});
            EndDrawing();
            PollInputEvents();
            SwapScreenBuffer();
        };
        screen(i18n::trText("Reloading the songs..."), -1);
        a.library.scan(a.base, [&](const std::string& zip, double f) { screen(TextFormat(i18n::trf("Installing %s"), zip.c_str()), f); });
        // What Psych restarts for: the interface again (a mod may have brought
        // the Psych copy or the note skins); else only the note skins' folders.
        if (restartTouched_) a.applyPsychUi();
        else psychUi().setSkinRoots(a.library.allAssetRoots());
        restartTouched_ = false;
    }
    void reloadAll() {
        sfxPlay(Sfx::Confirm);
        commit();
        rescan();  // and new .zip mods unpacked
        reload(mods_.empty() ? std::string() : mods_[size_t(sel_)].folder);
        onMods_ = true;
    }
    void leave() {
        sfxPlay(Sfx::Cancel);
        if (commit() || restartTouched_) rescan();
        app().change(makeMainMenu());
    }

    // ------------------------------------------------------- the settings --
    void openSettings() {
        if (mods_.empty()) return;
        const ml::Mod& m = mods_[size_t(sel_)];
        std::string text;
        if (!m.hasSettings || !readTextFile(ml::settingsFile(modsDir(), m.folder), text)) return;
        settings_ = ml::readSettings(text);
        if (settings_.empty()) {
            app().notify(i18n::trText("This mod's settings.json has no settings the game can read."));
            return;
        }
        values_.clear();
        for (const ml::Setting& s : settings_) values_.push_back(ml::chosen(m.folder, s));
        changedAt_.assign(settings_.size(), -10.0);
        setFolder_ = m.folder;
        setName_ = m.name;
        setSel_ = 0;
        setAnim_ = 0;
        binding_ = false;
        settingsOpen_ = true;
        sfxPlay(Sfx::Confirm);
    }
    void closeSettings() {
        // What differs from the mod's own value is kept (a mod's new default then shows through).
        for (size_t i = 0; i < settings_.size(); ++i)
            ml::choose(setFolder_, settings_[i].save, values_[i] == settings_[i].def ? ml::Value() : values_[i]);
        ml::saveChosen();
        settingsOpen_ = false;
        sfxPlay(Sfx::Cancel);
    }
    void updateSettings(double dt) {
        App& a = app();
        Input& in = a.input;
        const int n = int(settings_.size());
        setAnim_ = approach(setAnim_, float(setSel_), 12.0f, float(dt));
        if (binding_) {
            // Psych's keybind: the next key; ESC leaves it, BACKSPACE clears it.
            if (in.pressed(KEY_ESCAPE)) {
                binding_ = false;
                sfxPlay(Sfx::Cancel);
            } else if (in.pressed(KEY_BACKSPACE)) {
                values_[size_t(setSel_)].s = "NONE";
                binding_ = false;
                sfxPlay(Sfx::Confirm);
            } else if (const int code = in.firstPressed(); code > 0) {
                const std::string k = flxKey(code);
                if (!k.empty()) {
                    values_[size_t(setSel_)].s = k;
                    binding_ = false;
                    sfxPlay(Sfx::Confirm);
                }
            }
            return;
        }
        if (in.back()) {
            closeSettings();
            return;
        }
        if (in.up() || in.wheel() > 0) setSel_ = (setSel_ + n - 1) % n, sfxPlay(Sfx::Scroll);
        if (in.down() || in.wheel() < 0) setSel_ = (setSel_ + 1) % n, sfxPlay(Sfx::Scroll);
        const ml::Setting& s = settings_[size_t(setSel_)];
        ml::Value& v = values_[size_t(setSel_)];
        if (s.type == ml::Setting::Bool) {
            if (in.accept() || in.left() || in.right()) {
                v = s.stepped(v, 1);
                changedAt_[size_t(setSel_)] = a.now;
                sfxPlay(Sfx::Scroll);
            }
        } else if (s.type == ml::Setting::Keybind) {
            if (in.accept()) {
                binding_ = true;
                sfxPlay(Sfx::Scroll);
            }
        } else if (in.left() || in.right()) {
            v = s.stepped(v, in.left() ? -1 : 1);
            sfxPlay(Sfx::Scroll);
        }
    }

    static std::string describe(const ml::Setting& s) { return s.desc.empty() ? i18n::trText("No description provided.") : s.desc; }

    // ---------------------------------------------------------- the mouse --
    // The mod row under the mouse (-1 none).
    int modAt(Vector2 m) const {
        const int n = int(mods_.size());
        if (pm::on()) {
            for (int i = std::max(0, center_ - 2); i <= std::max(4, center_ + 2) && i < n; ++i)
                if (inside(m, {kList.x + 5, psychRowY(i), 330, 85})) return i;
            return -1;
        }
        const int fit = std::max(1, int((kForgeList.height - 8) / kForgeRowH));
        const int first = n > fit ? std::clamp(sel_ - fit / 2, 0, n - fit) : 0;
        if (m.x < kForgeList.x + 20 || m.x > kForgeList.x + kForgeList.width - 20 || m.y < kForgeList.y + 4) return -1;
        const int i = first + int((m.y - kForgeList.y - 4) / kForgeRowH);
        return i < std::min(n, first + fit) ? i : -1;
    }
    float psychRowY(int i) const { return kList.y + kItemStep * float(i - center_ + 2) + 5; }
    Rectangle psychButton(int b) const {
        if (b == kReloadButton) return kReload;
        if (b == kAllButton) return kAll;
        return {kBar.x + 320 + 100.0f * float(b), kBar.y + 10, 80, 80};
    }
    Rectangle forgeButton(int b) const {
        if (b == kReloadButton) return {kForgeInfo.x + 16, kForgeInfo.y + kForgeInfo.height - 54, 225, 38};
        if (b == kAllButton) return {kForgeInfo.x + 253, kForgeInfo.y + kForgeInfo.height - 54, 225, 38};
        return {kForgeInfo.x + 16 + 93.0f * float(b), kForgeInfo.y + kForgeInfo.height - 104, 87, 38};
    }
    int buttonAt(Vector2 m) const {
        for (int b = kReloadButton; b < kBarCount; ++b)
            if (inside(m, pm::on() ? psychButton(b) : forgeButton(b))) return b;
        return kNoButton;
    }
    bool focused(int b) const { return enabled(b) && ((!onMods_ && button_ == b) || hover_ == b); }

    // ------------------------------------------------------- Psych's look --
    void drawIcon(const ml::Mod& m, Rectangle r, Color tint) {
        Icon& ic = icons_[m.folder];
        if (!ic.tried) {
            ic.tried = true;
            ic.tex = loadPng(m.icon, !m.pixelIcon);
            if (ic.tex.id) ic.frames = std::max(1, (ic.tex.width / 150) * (ic.tex.height / 150));
        }
        const Texture2D& t = ic.tex.id ? ic.tex : unknownTex_;
        if (!t.id) {  // no picture: Psych's unknownMod, drawn here
            DrawRectangleRec(r, fade(Color{40, 36, 60, 255}, tint.a / 255.0f));
            DrawRectangleLinesEx(r, 2, fade(tint, 0.6f));
            const float s = r.height * 0.6f;
            pm::vcr("?", r.x + r.width * 0.5f, r.y + (r.height - s) * 0.5f, s, tint, 0, 0);
            return;
        }
        const int frames = ic.tex.id ? ic.frames : std::max(1, (t.width / 150) * (t.height / 150));
        const int f = int(app().now * (ic.tex.id ? m.iconFps : 10)) % frames, cols = std::max(1, t.width / 150);
        const Rectangle src = t.width < 150 || t.height < 150 ? Rectangle{0, 0, float(t.width), float(t.height)}
                                                               : Rectangle{float(f % cols) * 150, float(f / cols) * 150, 150, 150};
        DrawTexturePro(t, src, r, {0, 0}, 0, tint);
    }
    // Psych's MenuButton: a rounded box, black (white when it has the focus),
    // its label in the bold letters (the plain ones, dark, with the focus).
    void psychButtonBox(int b, const std::string& label, Color idle) {
        const Rectangle r = psychButton(b);
        const bool on = focused(b), usable = enabled(b);
        const float a = usable ? 1.0f : 0.4f;
        roundPanel(r, 15, true, true, fade(on ? WHITE : idle, (on ? 0.8f : 0.6f) * a));
        if (!label.empty()) {
            const float h = on ? 0.6f * 60 : 0.52f * 68;
            const float w = on ? pm::plainWidth(label, h) : pm::boldWidth(label, h);
            const float x = r.x + (r.width - w) * 0.5f, y = r.y + (r.height - h) * 0.5f;
            if (on) pm::plain(label, x, y, h, a);
            else pm::bold(label, x, y, h, 0.6f * a);
            return;
        }
        // The bar's pictures: modsMenuButtons' 54 x 54 frames, white (black with the focus).
        const Color c = fade(on ? BLACK : WHITE, (on ? 1.0f : 0.6f) * a);
        const Rectangle box{r.x + 13, r.y + 13, 54, 54};
        if (buttonsTex_.id) {
            DrawTexturePro(buttonsTex_, {54.0f * float(b), 0, 54, 54}, box, {0, 0}, 0, c);
            return;
        }
        drawGlyph(b, box, c);
    }
    // The same pictures drawn, without the copy's.
    static void drawGlyph(int b, Rectangle r, Color c) {
        const float cx = r.x + r.width * 0.5f, cy = r.y + r.height * 0.5f;
        switch (b) {
            case kTop:
                DrawRectangleRec({r.x + 8, r.y + 8, r.width - 16, 6}, c);
                DrawTriangle({cx, r.y + 18}, {r.x + 10, r.y + 44}, {r.x + r.width - 10, r.y + 44}, c);
                break;
            case kUp: DrawTriangle({cx, r.y + 10}, {r.x + 8, r.y + 42}, {r.x + r.width - 8, r.y + 42}, c); break;
            case kDown: DrawTriangle({r.x + 8, r.y + 12}, {cx, r.y + 44}, {r.x + r.width - 8, r.y + 12}, c); break;
            case kSettings:
                DrawRing({cx, cy}, 9, 17, 0, 360, 24, c);
                for (int k = 0; k < 8; ++k) {
                    const float ang = float(k) * 45.0f * DEG2RAD;
                    DrawCircleV({cx + std::cos(ang) * 19, cy + std::sin(ang) * 19}, 5, c);
                }
                break;
            case kOnOff:
                DrawRing({cx, cy + 3}, 15, 21, -50, 230, 24, c);
                DrawRectangleRec({cx - 3, r.y + 6, 6, 24}, c);
                break;
            default: break;
        }
    }
    void drawPsych() {
        App& a = app();
        const int n = int(mods_.size());
        const auto bg = [&] { pm::background(pm::kDesat, tintNow()); };
        if (a.settings.menuBlur) gfx::drawBlurred(bg);
        else bg();
        roundPanel(kList, 15, true, true, fade(BLACK, 0.6f));
        if (n == 0) {
            pm::vcr(i18n::trText("No Mods found."), kList.x + 15, kList.y + 15, 16);
            const float al = 1.0f - float(std::sin(a.now * kPi));
            const float cx = (kList.x + kList.width + 20 + gfx::W - 20) * 0.5f;
            const std::string l1 = i18n::trText("NO MODS INSTALLED"), l2 = i18n::trText("PRESS BACK TO EXIT OR INSTALL A MOD");
            pm::vcr(l1, cx, gfx::H * 0.5f - 40, 32, fade(WHITE, saturate(al)), 0, 2);
            pm::vcr(l2, cx, gfx::H * 0.5f, 32, fade(WHITE, saturate(al)), 0, 2);
            psychButtonBox(kReloadButton, i18n::trText("RELOAD"), BLACK);
            psychButtonBox(kAllButton, i18n::trText("ENABLE ALL"), kPsychGreen);
            return;
        }
        // The five rows shown: the picture, the name (grey with a red picture: off).
        for (int i = std::max(0, center_ - 2); i <= std::max(4, center_ + 2) && i < n; ++i) {
            const ml::Mod& m = mods_[size_t(i)];
            const float y = psychRowY(i), al = i == sel_ ? 1.0f : 0.6f;
            if (i == sel_ && onMods_) DrawRectangleRec({kList.x + 5, y, 330, 85}, fade(WHITE, 0.8f));
            drawIcon(m, {kList.x + 10, y + 5, 75, 75}, fade(m.enabled ? WHITE : kPsychRed, al));
            const std::vector<std::string> lines = vcrLines(m.name, 16, 230);
            const float lh = 18, top = y + 38 - lh * float(std::min<size_t>(lines.size(), 4)) * 0.5f;
            for (size_t k = 0; k < lines.size() && k < 4; ++k)
                pm::vcr(lines[k], kList.x + 100, top + lh * float(k), 16, fade(m.enabled ? WHITE : kPsychGray, al), -1, 2);
        }
        psychButtonBox(kReloadButton, i18n::trText("RELOAD"), BLACK);
        const bool off = anyOff();
        psychButtonBox(kAllButton, i18n::trText(off ? "ENABLE ALL" : "DISABLE ALL"), off ? kPsychGreen : kPsychRed);
        // The chosen mod: its picture and name, its description, the buttons.
        const ml::Mod& m = mods_[size_t(sel_)];
        roundPanel(kTitle, 15, true, false, fade(BLACK, 0.6f));
        drawIcon(m, {kTitle.x + 15, kTitle.y + 15, 150, 150}, WHITE);
        {
            i18n::Untranslated asIs;
            const float full = pm::boldWidth(m.name, 68 * 0.8f), h = full > 620 ? 68 * 0.8f * 620 / full : 68 * 0.8f;
            pm::bold(m.name, kTitle.x + 180, kTitle.y + 95 - h * 0.5f, h);
        }
        roundPanel(kDesc, 15, false, true, fade(BLACK, 0.6f));
        const std::string desc = m.desc.empty() ? i18n::trText("No description provided.") : m.desc;
        float y = kDesc.y + 15;
        for (const std::string& l : vcrLines(desc, 24, kDesc.width - 30)) {
            if (y > kBar.y - 60) break;
            pm::vcr(l, kDesc.x + 15, y, 24);
            y += 27;
        }
        if (m.restart)
            pm::vcr(i18n::trText("* Moving or Toggling On/Off this Mod will reload the game's interface."), kDesc.x + kDesc.width - 15,
                    kDesc.y + kDesc.height - 100 - 25, 16, WHITE, 1, 0);
        roundPanel(kBar, 15, false, true, !onMods_ && button_ >= 0 ? fade(WHITE, 0.8f) : fade(BLACK, 0.2f));
        for (int b = 0; b < kBarCount; ++b)
            psychButtonBox(b, "", b == kOnOff ? (m.enabled ? kPsychGreen : kPsychRed) : BLACK);
        // H-Slice's band along the bottom.
        DrawRectangleRec({0, gfx::H - 26.0f, float(gfx::W), 26}, fade(BLACK, 0.6f));
        pm::vcr(i18n::trText(platform::kMobile ? "Press B To Leave" : "Press BACKSPACE To Leave"), gfx::W * 0.5f, gfx::H - 22.0f, 16, WHITE, 0, 0);
    }
    // ModSettingsSubState: Psych's options list (BaseOptionsMenu) over
    // menuDesat at three quarters, the description in a box at the bottom.
    void drawPsychSettings() {
        App& a = app();
        pm::background(pm::kDesat, WHITE, 0, 1.0f, 0.75f);
        for (int i = 0; i < int(settings_.size()); ++i) {
            const ml::Setting& s = settings_[size_t(i)];
            const float target = float(i) - setAnim_;
            const bool isBool = s.type == ml::Setting::Bool;
            const float x = (isBool ? 220.0f : 140.0f) + 20.0f * target, y = 260.0f + 156.0f * target;
            if (y < -160 || y > gfx::H + 40) continue;
            const float al = i == setSel_ ? 1.0f : 0.6f;
            i18n::Untranslated asIs;
            const float w = pm::plain(s.name, x, y, 60, al);
            if (isBool) pm::checkbox({x - 130, y + 30}, values_[size_t(i)].b, a.now - changedAt_[size_t(i)], al);
            else pm::plain(binding_ && i == setSel_ ? "..." : s.shown(values_[size_t(i)]), x + w + 60, y, 60, al);
        }
        const ml::Setting& s = settings_[size_t(setSel_)];
        const std::string help = binding_ ? i18n::trText("Press a key (ESC: leave it, BACKSPACE: none)") : describe(s);
        std::vector<std::string> lines = vcrLines(help, 32, 1180);
        const float lh = 32 * 1.15f, th = lh * float(lines.size());
        float tw = 0;
        for (const std::string& l : lines) tw = std::max(tw, pm::vcrWidth(l, 32));
        const float ty = std::min((gfx::H - th) * 0.5f + 270.0f, gfx::H - th - 25.0f);
        DrawRectangleRec({(gfx::W - tw) * 0.5f - 10, ty - 10, tw + 20, th + 25}, fade(BLACK, 0.6f));
        for (size_t k = 0; k < lines.size(); ++k) pm::vcr(lines[k], gfx::W * 0.5f, ty + lh * float(k), 32, WHITE, 0, 2.4f);
    }

    // ------------------------------------------------- the engine's look --
    void forgeButtonBox(int b, const std::string& label, Color mark) {
        const pf::Palette p = pf::palette();
        const Rectangle r = forgeButton(b);
        // The keys' focus shows on a button that cannot be used too (it is where RIGHT went).
        const bool usable = enabled(b), on = (!onMods_ && button_ == b) || (hover_ == b && usable);
        DrawRectangleRec(r, on ? p.selected : fade(p.panel, 0.9f));
        DrawRectangleLinesEx(r, 1, on ? p.accent : fade(p.accent, 0.35f));
        if (mark.a) DrawRectangleRec({r.x, r.y + r.height - 3, r.width, 3}, mark);
        const std::string shown = i18n::trText(label);  // shrunk to fit in any language
        const float sc = std::clamp((r.width - 10) / std::max(1.0f, pf::width(shown, 1.0f)), 0.6f, 1.0f);
        i18n::Untranslated already;
        pf::text(shown, r.x + r.width * 0.5f, r.y + (r.height - 8 * sc) * 0.5f, sc,
                 !usable ? fade(p.muted, 0.5f) : on ? p.title : p.text, Align::Center);
    }
    void drawForge() {
        App& a = app();
        const double now = a.now;
        const pf::Palette p = pf::palette();
        const int n = int(mods_.size());
        pf::frame("MODS", pf::Surface::Mods,
                  "UP/DOWN mod   RIGHT/LEFT buttons   ENTER on/off   ESC save and back", now);
        pf::panel(kForgeList);
        pf::panel(kForgeInfo);
        if (n == 0) {
            pf::text("NO MODS INSTALLED", kForgeList.x + kForgeList.width * 0.5f, kForgeList.y + 230, 1.6f, p.title, Align::Center);
            pf::text("Put mods in the mods folder (or a .zip),", kForgeList.x + kForgeList.width * 0.5f, kForgeList.y + 270, 1.0f, p.text,
                     Align::Center);
            pf::text("then RELOAD.", kForgeList.x + kForgeList.width * 0.5f, kForgeList.y + 286, 1.0f, p.text, Align::Center);
            forgeButtonBox(kReloadButton, "RELOAD", {0, 0, 0, 0});
            pf::statusBar(TextFormat(i18n::trf("No mods  //  %s"), modsDir().c_str()), pf::kBad);
            return;
        }
        const std::string onText = i18n::trText("ON"), offText = i18n::trText("OFF");  // rows() draws as given
        pf::rows(n, [&](int i) {
            const ml::Mod& m = mods_[size_t(i)];
            return pf::Row{TextFormat("%d. %s", i + 1, m.name.c_str()), m.enabled ? onText : offText, false, m.enabled ? pf::kGood : pf::kBad};
        }, sel_, kForgeList, kForgeRowH, kForgeScale, now, pf::kAccent, onMods_ ? 1.0f : 0.7f);
        const ml::Mod& m = mods_[size_t(sel_)];
        const float x = kForgeInfo.x + 16;
        // The mod's colour behind its picture, as Psych tints the background with it.
        DrawRectangleRec({x, kForgeInfo.y + 16, 120, 120}, fade(rgbOf(m.color), 0.35f));
        drawIcon(m, {x, kForgeInfo.y + 16, 120, 120}, m.enabled ? WHITE : kPsychRed);
        DrawRectangleLinesEx({x, kForgeInfo.y + 16, 120, 120}, 1, p.accent);
        {
            i18n::Untranslated asIs;
            float ty = kForgeInfo.y + 24;
            for (const std::string& l : pf::wrap(m.name, 1.45f, 330)) {
                if (ty > kForgeInfo.y + 90) break;
                pf::text(l, x + 136, ty, 1.45f, p.title);
                ty += 16;
            }
            pf::text(pf::fit("mods/" + m.folder, 1.0f, 330), x + 136, kForgeInfo.y + 104, 1.0f, p.muted);
        }
        pf::text(m.enabled ? "ON" : "OFF", x + 136, kForgeInfo.y + 122, 1.0f, m.enabled ? pf::kGood : pf::kBad);
        float y = kForgeInfo.y + 152;
        const float descEnd = kForgeInfo.y + kForgeInfo.height - (m.restart ? 156 : 140);
        {
            const std::string desc = m.desc.empty() ? i18n::trText("No description provided.") : m.desc;
            i18n::Untranslated asIs;
            for (const std::string& l : pf::wrap(desc, 1.0f, kForgeInfo.width - 32)) {
                if (y > descEnd) break;
                pf::text(l, x, y, 1.0f, p.text);
                y += 13;
            }
        }
        if (m.restart) {
            const std::vector<std::string> note =
                pf::wrap(i18n::trText("* Moving or Toggling On/Off this Mod will reload the game's interface."), 1.0f, kForgeInfo.width - 32);
            i18n::Untranslated already;
            for (size_t k = 0; k < note.size() && k < 2; ++k)
                pf::text(note[k], x, kForgeInfo.y + kForgeInfo.height - 136 + 13.0f * float(k) - (note.size() > 1 ? 0.0f : -13.0f), 1.0f, p.muted);
        }
        for (int b = 0; b < kBarCount; ++b)
            forgeButtonBox(b, kButtonNames[b], b == kOnOff ? (m.enabled ? pf::kGood : pf::kBad) : Color{0, 0, 0, 0});
        forgeButtonBox(kReloadButton, "RELOAD", {0, 0, 0, 0});
        const bool off = anyOff();
        forgeButtonBox(kAllButton, off ? "ENABLE ALL" : "DISABLE ALL", off ? pf::kGood : pf::kBad);
        int on = 0;
        for (const ml::Mod& x2 : mods_) on += x2.enabled;
        const bool changed = ml::listText(mods_) != savedList_;
        pf::statusBar(TextFormat(i18n::trf("%d mods, %d on  //  %s"), n, on,
                                 i18n::trText(changed ? "changed: the songs reload when you leave" : "the order they load in").c_str()),
                      changed ? pf::kAccent : pf::kGood);
    }
    void drawForgeSettings() {
        App& a = app();
        const pf::Palette p = pf::palette();
        DrawRectangle(0, 0, gfx::W, gfx::H, fade(BLACK, 0.55f));
        const Rectangle box{190, 110, 900, 470};
        pf::panel(box);
        {
            i18n::Untranslated asIs;
            pf::text(pf::fit(pf::upper(setName_), 2.1f, box.width - 40), box.x + 20, box.y + 16, 2.1f, p.title);
        }
        pf::text("SETTINGS", box.x + box.width - 20, box.y + 22, 1.0f, p.muted, Align::Right);
        const std::string onText = i18n::trText("ON"), offText = i18n::trText("OFF");  // rows() draws as given
        pf::rows(int(settings_.size()), [&](int i) {
            const ml::Setting& s = settings_[size_t(i)];
            const ml::Value& v = values_[size_t(i)];
            const std::string shown = binding_ && i == setSel_ ? "..." : s.type == ml::Setting::Bool ? (v.b ? onText : offText) : s.shown(v);
            return pf::Row{s.name, shown, false, {0, 0, 0, 0}};
        }, setSel_, {box.x, box.y + 52, box.width, box.height - 60}, 30, 1.15f, a.now);
        const ml::Setting& s = settings_[size_t(setSel_)];
        const Rectangle d{190, 590, 900, 80};
        pf::panel(d);
        float y = d.y + 14;
        const std::string help = binding_ ? i18n::trText("Press a key (ESC: leave it, BACKSPACE: none)") : describe(s);
        i18n::Untranslated asIs;
        for (const std::string& l : pf::wrap(help, 1.0f, d.width - 32)) {
            if (y > d.y + d.height - 14) break;
            pf::text(l, d.x + 16, y, 1.0f, p.text);
            y += 13;
        }
    }
};

}  // namespace

std::unique_ptr<State> makeMods() { return std::make_unique<ModsState>(); }

}  // namespace gh
