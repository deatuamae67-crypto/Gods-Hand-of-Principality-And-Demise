// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

// Psych Engine's note splashes in songs (issue #76): which pictures and rules
// a song's splashes follow (Psych 0.6.3's or 0.7.3's and later), the looks
// scripts give note types (their splash's picture and colours), and the
// splashes themselves, drawn between the receptors and the notes as Psych
// draws its grpNoteSplashes.

#include <algorithm>
#include <cmath>

#include "common.hpp"
#include "note_colors.hpp"
#include "psych_ui.hpp"
#include "rlgl.h"
#include "state_play.hpp"

namespace gh {

namespace {

// A template's red, green and blue become the three colours (as the Psych
// interface's note skins, PsychUi's palette shader).
const char* kSplashPaletteBody = R"GLSL(
GH_VARYING vec2 fragTexCoord;
GH_VARYING vec4 fragColor;
uniform sampler2D texture0;
uniform vec4 colDiffuse;
uniform vec3 r;
uniform vec3 g;
uniform vec3 b;
void main() {
    vec4 c = GH_TEX(texture0, fragTexCoord);
    GH_FRAG = vec4(min(c.r * r + c.g * g + c.b * b, vec3(1.0)), c.a) * colDiffuse * fragColor;
}
)GLSL";

// Psych 0.6.3's ColorSwap: the hue turned, the saturation added to, the
// brightness multiplied by 1 + b.
const char* kSplashSwapBody = R"GLSL(
GH_VARYING vec2 fragTexCoord;
GH_VARYING vec4 fragColor;
uniform sampler2D texture0;
uniform vec4 colDiffuse;
uniform vec3 hsb;
vec3 rgb2hsv(vec3 c) {
    vec4 K = vec4(0.0, -1.0 / 3.0, 2.0 / 3.0, -1.0);
    vec4 p = mix(vec4(c.bg, K.wz), vec4(c.gb, K.xy), step(c.b, c.g));
    vec4 q = mix(vec4(p.xyw, c.r), vec4(c.r, p.yzx), step(p.x, c.r));
    float d = q.x - min(q.w, q.y);
    float e = 1.0e-10;
    return vec3(abs(q.z + (q.w - q.y) / (6.0 * d + e)), d / (q.x + e), q.x);
}
vec3 hsv2rgb(vec3 c) {
    vec4 K = vec4(1.0, 2.0 / 3.0, 1.0 / 3.0, 3.0);
    vec3 p = abs(fract(c.xxx + K.xyz) * 6.0 - K.www);
    return c.z * mix(K.xxx, clamp(p - K.xxx, 0.0, 1.0), c.y);
}
void main() {
    vec4 c = GH_TEX(texture0, fragTexCoord);
    vec3 h = rgb2hsv(c.rgb);
    h.x = h.x + hsb.x;
    h.y = clamp(h.y + hsb.y, 0.0, 1.0);
    h.z = h.z * (1.0 + hsb.z);
    GH_FRAG = vec4(min(hsv2rgb(h), vec3(1.0)), c.a) * colDiffuse * fragColor;
}
)GLSL";

// Psych's arrows' own colours (0.6.3's noteSplashes.png is drawn in them):
// purple, blue, green, red.
constexpr uint32_t kPsychArrow[4] = {0xC24B99, 0x00FFFF, 0x12FA05, 0xF9393F};

// Psych's note width (160 x 0.7): a splash goes 0.95 of it left of its
// receptor and one up.
constexpr float kSwag = 112.0f;

uint32_t colourOf(Color c) { return (uint32_t(c.r) << 16) | (uint32_t(c.g) << 8) | c.b; }

void toRgb(uint32_t c, float* out) {
    out[0] = float((c >> 16) & 255) / 255.0f;
    out[1] = float((c >> 8) & 255) / 255.0f;
    out[2] = float(c & 255) / 255.0f;
}

// A script's colour (an FlxColor, any sign) as 0xRRGGBB; -1 (Psych's "unset") stays -1.
int32_t scriptColour(const scene::Value& v) {
    const double d = scene::toNum(v, -1);
    if (d == -1 || !std::isfinite(d)) return -1;
    return int32_t(uint32_t(int64_t(d)) & 0xFFFFFFu);
}

}  // namespace

// ------------------------------------------------------------ type looks --

PlayState::TypeLook* PlayState::typeLook(int side, int type, bool create) {
    const uint32_t key = (uint32_t(side & 1) << 16) | uint32_t(type & 0xFFFF);
    auto it = typeLooks_.find(key);
    if (it != typeLooks_.end()) return &it->second;
    if (!create) return nullptr;
    return &typeLooks_[key];
}

const PlayState::TypeLook* PlayState::typeLook(int side, int type) const {
    if (typeLooks_.empty()) return nullptr;
    auto it = typeLooks_.find((uint32_t(side & 1) << 16) | uint32_t(type & 0xFFFF));
    return it == typeLooks_.end() ? nullptr : &it->second;
}

// Psych's Note fields for a note's look, set from a script on one of its
// notes: every note of its type on its side takes it.
bool PlayState::setTypeLook(int side, int type, std::string_view f, const scene::Value& v) {
    auto rgbIndex = [](std::string_view k) { return k == "r" ? 0 : k == "g" ? 1 : k == "b" ? 2 : -1; };
    TypeLook* L = nullptr;
    auto look = [&]() -> TypeLook& {
        if (!L) L = typeLook(side, type, true);
        return *L;
    };
    auto splashKey = [&](const std::string& key) {
        look().splashTex = trim(key);
        if (splashReady_ && splashRules_ >= 0 && !look().splashTex.empty()) splashSheet(look().splashTex);  // loaded now, not at the hit
    };
    if (f == "texture") {
        const std::string tex = trim(scene::toStr(v));
        if (look().texture != tex) {
            look().texture = tex;
            ++looksGen_;
            if (!tex.empty()) skinForKey(tex);  // loaded now, not when the note comes
        }
        return true;
    }
    if (f.rfind("rgbShader.", 0) == 0) {
        const std::string_view k = f.substr(10);
        if (k == "enabled") look().rgbOn = scene::toBool(v, true) ? 1 : 0;
        else if (const int i = rgbIndex(k); i >= 0) look().rgb[i] = scriptColour(v);
        ++looksGen_;
        return true;
    }
    if (f == "colorSwap.hue" || f == "colorSwap.saturation" || f == "colorSwap.brightness") {
        const int i = f == "colorSwap.hue" ? 0 : f == "colorSwap.saturation" ? 1 : 2;
        look().swap[i] = float(scene::toNum(v));
        look().swapSet = true;
        ++looksGen_;
        return true;
    }
    if (f == "noteSplashTexture") {
        splashKey(scene::toStr(v));
        return true;
    }
    if (f == "noteSplashDisabled") {
        look().splashOff = scene::toBool(v);
        return true;
    }
    if (f == "noteSplashHue" || f == "noteSplashSat" || f == "noteSplashBrt") {
        const int i = f == "noteSplashHue" ? 0 : f == "noteSplashSat" ? 1 : 2;
        look().splashSwap[i] = float(scene::toNum(v));
        look().splashSwapSet = true;
        return true;
    }
    if (f.rfind("noteSplashData.", 0) == 0) {
        const std::string_view k = f.substr(15);
        if (k == "texture") splashKey(scene::toStr(v));
        else if (k == "disabled") look().splashOff = scene::toBool(v);
        else if (const int i = rgbIndex(k); i >= 0) look().splashRgb[i] = scriptColour(v);
        else if (k == "a") look().splashA = float(clampv(scene::toNum(v, 1), 0.0, 1.0));
        else if (k == "useRGBShader") look().splashRgbOn = scene::toBool(v, true) ? 1 : 0;
        else if (k == "useGlobalShader") look().splashGlobal = scene::toBool(v);
        return true;
    }
    return false;
}

bool PlayState::getTypeLook(int side, int type, std::string_view f, scene::Value& out) const {
    const TypeLook* L = typeLook(side, type);
    static const TypeLook none;
    const TypeLook& l = L ? *L : none;
    if (f == "texture") { out = l.texture; return true; }
    if (f == "noteSplashTexture" || f == "noteSplashData.texture") { out = l.splashTex; return true; }
    if (f == "noteSplashDisabled" || f == "noteSplashData.disabled") { out = l.splashOff; return true; }
    if (f == "rgbShader.enabled") { out = l.rgbOn != 0 && !chart_.disableNoteRGB; return true; }
    if (f == "noteSplashData.useRGBShader") { out = l.splashRgbOn != 0; return true; }
    if (f == "noteSplashData.useGlobalShader") { out = l.splashGlobal; return true; }
    if (f == "noteSplashData.a") { out = double(l.splashA >= 0 ? l.splashA : app().settings.splashAlpha); return true; }
    if (f == "noteSplashHue" || f == "noteSplashSat" || f == "noteSplashBrt") {
        out = double(l.splashSwap[f == "noteSplashHue" ? 0 : f == "noteSplashSat" ? 1 : 2]);
        return true;
    }
    return false;
}

// Psych's own Hurt Note: 0.6.3 gives it HURTNOTE_assets and HURTnoteSplashes;
// 0.7.3 and later its black and red colours and the electric splash. Its
// notes follow the note skin in use (a template: 0.7.3's colours), its
// splash the splashes' rules.
void PlayState::builtinTypeLooks() {
    if (noteRules_ < 0 && splashRules_ < 0) return;
    for (size_t t = 0; t < chart_.noteTypes.size(); ++t) {
        if (!equalsI(chart_.noteTypes[t], "Hurt Note")) continue;
        for (int side = 0; side < 2; ++side) {
            if (typeLook(side, int(t))) continue;  // a script's look stays
            TypeLook& L = *typeLook(side, int(t), true);
            if (noteRules_ == int(SplashRules::Psych063)) {
                L.texture = "HURTNOTE_assets";
                L.swapSet = true;
            } else if (noteRules_ == int(SplashRules::Psych073)) {
                L.rgb[0] = 0x101010;
                L.rgb[1] = 0xFF0000;
                L.rgb[2] = 0x990022;
            }
            if (splashRules_ == int(SplashRules::Psych063)) {
                L.splashTex = "HURTnoteSplashes";
                L.splashSwapSet = true;
            } else if (splashRules_ == int(SplashRules::Psych073)) {
                L.splashTex = "noteSplashes/noteSplashes-electric";
                L.splashRgb[0] = 0xFF0000;
                L.splashRgb[1] = 0x101010;
            }
        }
    }
    ++looksGen_;
}

// --------------------------------------------------------------- set up --

void PlayState::setupSplashes() {
    App& a = app();
    const Settings& s = a.settings;
    splashReady_ = true;
    splashRules_ = -1;
    splashSheets_.clear();
    splashSheetOf_.clear();
    splashes_.clear();
    holdCoverSheet_ = -2;  // looked for again (its sheet went with the others)
    holdCoverStart_.clear();
    holdCoverLoop_.clear();
    holdCoverEnd_.clear();
    for (auto& side : holdCovers_)
        for (HoldCover& h : side) h = HoldCover{};
    // Note types' own skins (issue #79): this song's, from now.
    psychUi().clearExtraSkins();
    skinOfKey_.clear();
    looksEpoch_ = psychUi().extraEpoch();
    ++looksGen_;
    // They follow the note skin in use: a colour template is Psych 0.7.3's
    // and later, a picture with its own colours 0.6.3's.
    noteRules_ = !psychUi().active() ? -1 : psychUi().skinTemplate(-1) ? int(SplashRules::Psych073) : int(SplashRules::Psych063);
    // Where Psych would look: the song's mod, then the other mods, the Psych
    // copy and the folders the interface was read from.
    std::vector<std::string> shared = scene_->files.sharedRoots();
    for (const std::string& r : psychUi().roots()) shared.push_back(r);
    if (s.psychUi && !a.psychFolderInUse.empty()) {
        std::string base = a.psychFolderInUse;
        if (base.back() != '/' && base.back() != '\\') base += '/';
        for (const char* sub : {"assets/shared/", "assets/", ""})
            if (DirectoryExists((base + sub).c_str())) shared.push_back(base + sub);
    }
    splashFiles_.setRoots(scene_->files.roots());
    splashFiles_.setSharedRoots(shared);
    splashGfx_ = std::make_unique<scene::GraphicCache>(splashFiles_);

    int style = s.splashStyle;
    const bool has073 = !splashFiles_.find("images/noteSplashes/noteSplashes.png").empty();
    const bool has063 = !splashFiles_.find("images/noteSplashes.png").empty();
    if (style == kSplashAuto) {
        // The song's mod made for 0.6.3 (its own old picture, not the new
        // one), or a Psych copy that has only the old one: 0.6.3's rules.
        const bool own063 = !splashFiles_.findOwn("images/noteSplashes.png").empty() &&
                            splashFiles_.findOwn("images/noteSplashes/noteSplashes.png").empty();
        if (!psychUi().active()) style = kSplashGodsHand;
        else if (has063 && (own063 || !has073)) style = kSplashPsych063;
        else if (has073) style = kSplashPsych073;
        else style = kSplashGodsHand;
    }
    if (style == kSplashPsych063) {
        splashRules_ = int(SplashRules::Psych063);
        splashDefault_ = splashDefKey_ = "noteSplashes";
    } else if (style == kSplashPsych073) {
        splashRules_ = int(SplashRules::Psych073);
        splashDefault_ = "noteSplashes/noteSplashes";
        // The skin chosen (Options, Note splash skin): 0.7.3 writes its
        // spaces as "_", 1.0 as "-".
        splashDefKey_ = splashDefault_;
        for (bool psych1 : {false, true}) {
            const std::string post = splashSkinPostfix(s.splashSkin, psych1);
            if (!post.empty() && splashSheet(splashDefault_ + post) >= 0) {
                splashDefKey_ = splashDefault_ + post;
                break;
            }
        }
    }
    if (splashRules_ >= 0 && splashSheet(splashDefKey_) < 0 && splashSheet(splashDefault_) < 0)
        splashRules_ = -1;  // no picture: God's Hand's bursts
    if (splashRules_ >= 0 && !chart_.splashSkin.empty()) splashSheet(chart_.splashSkin);
    builtinTypeLooks();
    for (const auto& [key, look] : typeLooks_) {
        if (!look.splashTex.empty()) splashSheet(look.splashTex);
        if (!look.texture.empty()) skinForKey(look.texture);
    }
}

// ------------------------------------------- note types' skins (#79) --

// A note picture as Psych finds it: images/<key><note skin postfix>.png
// (Psych 0.7.3 tries the chosen skin's first), else images/<key>.png - in the
// song's mod, the other mods or the Psych copy.
int PlayState::skinForKey(std::string_view key0) {
    if (!splashReady_) return -1;
    if (psychUi().extraEpoch() != looksEpoch_) {  // another song cleared them
        skinOfKey_.clear();
        looksEpoch_ = psychUi().extraEpoch();
        ++looksGen_;
    }
    if (auto it = skinOfKey_.find(key0); it != skinOfKey_.end()) return it->second;
    std::string key = trim(key0);
    for (char& c : key)
        if (c == '\\') c = '/';
    int idx = -1;
    if (!key.empty()) {
        std::string png;
        const std::string& skin = app().settings.noteSkin;
        if (!skin.empty()) png = splashFiles_.find("images/" + key + "-" + noteSkinKey(skin) + ".png");
        if (png.empty()) png = splashFiles_.find("images/" + key + ".png");
        if (png.empty() && endsWithI(key, ".png")) png = splashFiles_.find("images/" + key);
        if (!png.empty()) idx = psychUi().extraSkin(png);
    }
    skinOfKey_.emplace(std::string(key0), idx);
    return idx;
}

// What each note type of each side is drawn with, made again when a script
// changes a look, a side's character (its noteskin) or the note skin changes.
void PlayState::refreshNoteLooks() {
    const PsychUi& ui = psychUi();
    if (ui.extraEpoch() != looksEpoch_) skinForKey({});  // clears what another song left
    for (int side = 0; side < 2; ++side) {
        // JS Engine: a character's noteskin (images/noteskins/<name>.png).
        std::string key;
        if (const scene::Character* ch = charForSide(side); ch && !ch->def.noteskin.empty()) key = "noteskins/" + ch->def.noteskin;
        if (key != sideSkinKey_[side]) {
            sideSkinKey_[side] = std::move(key);
            ++looksGen_;
        }
    }
    if (looksBuilt_ == looksGen_ && looksUiGen_ == ui.generation()) return;
    looksBuilt_ = looksGen_;
    looksUiGen_ = ui.generation();
    noteLooks_.clear();
    // The chart's arrowSkin (Psych's SONG.arrowSkin) for both sides, unless
    // it names the usual picture.
    int chartSkin = -1;
    if (std::string a = toLower(trim(chart_.arrowSkin)); !a.empty() && a != "note_assets" && a != "noteskins/note_assets")
        chartSkin = skinForKey(chart_.arrowSkin);
    // The note skin chosen in the options when the Psych Engine interface does
    // not draw the notes (it is off, or no Psych copy was found): the game's
    // own skins and the mods' are drawn all the same (issue #104).
    if (chartSkin < 0 && !ui.active() && !app().settings.noteSkin.empty()) {
        if (ownSkinName_ != app().settings.noteSkin) {
            ownSkinName_ = app().settings.noteSkin;
            ownSkinPng_ = psychNoteSkinFile({}, app().skinRoots(), ownSkinName_);
        }
        if (!ownSkinPng_.empty()) chartSkin = psychUi().extraSkin(ownSkinPng_);
    }
    const size_t types = std::max<size_t>(1, chart_.noteTypes.size());
    for (int side = 0; side < 2; ++side) {
        const int charSkin = sideSkinKey_[side].empty() ? -1 : skinForKey(sideSkinKey_[side]);
        sideSkin_[side] = charSkin >= 0 ? charSkin : chartSkin;
        sideOwn_[side] = charSkin >= 0;  // JS Engine draws a noteskin without the note colours
        sideLook_[side] = -1;
        // A chart's disableNoteRGB: a colour template's notes and receptors
        // as the picture is (Psych 0.7.3 and later).
        if (sideSkin_[side] >= 0 || (chart_.disableNoteRGB && ui.skinTemplate(-1))) {
            NoteLook L;
            L.skin = sideSkin_[side];
            L.tmpl = ui.skinTemplate(L.skin);
            L.own = sideOwn_[side] || chart_.disableNoteRGB;
            sideLook_[side] = int(noteLooks_.size());
            noteLooks_.push_back(L);
        }
        std::vector<int16_t>& of = noteLookOf_[side];
        of.assign(types, int16_t(sideLook_[side]));
        for (size_t t = 0; t < types && noteLooks_.size() < 30000; ++t) {
            const TypeLook* T = typeLook(side, int(t));
            if (!T) continue;
            NoteLook L;
            const int own = T->texture.empty() ? -1 : skinForKey(T->texture);
            L.skin = own >= 0 ? own : sideSkin_[side];
            L.tmpl = ui.skinTemplate(L.skin);
            L.own = T->rgbOn == 0 || chart_.disableNoteRGB || (own < 0 && sideOwn_[side]);
            for (int k = 0; k < 3; ++k) L.rgb[k] = T->rgb[k];
            L.swap = T->swapSet && (T->swap[0] != 0 || T->swap[1] != 0 || T->swap[2] != 0);
            for (int k = 0; k < 3; ++k) L.hsb[k] = T->swap[k];
            // Nothing to change from the usual look: none of its own.
            const bool fixed = L.rgb[0] >= 0 || L.rgb[1] >= 0 || L.rgb[2] >= 0;
            const bool differs = L.skin >= 0 || (L.tmpl && (L.own || fixed)) || (L.swap && !L.tmpl);
            if (!differs) continue;
            of[t] = int16_t(noteLooks_.size());
            noteLooks_.push_back(L);
        }
    }
}

int PlayState::splashSheet(const std::string& key) {
    if (key.empty() || !splashGfx_ || splashRules_ < 0) return -1;
    if (auto it = splashSheetOf_.find(key); it != splashSheetOf_.end()) return it->second;
    int idx = -1;
    const scene::GraphicPtr g = splashGfx_->atlas(key);
    if (g && !g->files.empty() && !g->frames.empty()) {
        const SplashRules rules = SplashRules(splashRules_);
        SplashSheet sh;
        sh.key = key;
        sh.files = g->files;
        sh.frames = g->frames;
        // Its settings next to it: Psych 1.0's .json, else 0.7.3's .txt.
        SplashConfig cfg;
        if (rules == SplashRules::Psych073) {
            std::string text;
            bool have = false;
            if (const std::string js = splashFiles_.find("images/" + key + ".json"); !js.empty() && scene::readFile(js, text))
                have = parseSplashJson(text, cfg);
            if (!have)
                if (const std::string tx = splashFiles_.find("images/" + key + ".txt"); !tx.empty() && scene::readFile(tx, text))
                    have = parseSplashTxt(text, cfg);
            if (!have) cfg = SplashConfig{};
        }
        sh.skin = buildSplashSkin(sh.frames, cfg, rules);
        if (sh.skin.empty() && cfg.json) {  // a .json naming no animation the atlas has: its frames by Psych's names
            cfg.json = false;
            sh.skin = buildSplashSkin(sh.frames, cfg, rules);
        }
        if (!sh.skin.empty()) {
            const psych::AtlasFrame& f0 = sh.frames.front();
            sh.originX = 0.5f * (f0.fw > 0 ? f0.fw : (f0.rotated ? f0.h : f0.w));
            sh.originY = 0.5f * (f0.fh > 0 ? f0.fh : (f0.rotated ? f0.w : f0.h));
            sh.tmpl = rules == SplashRules::Psych073 && isSplashTemplateKey(key);
            for (const std::string& file : sh.files)  // loaded now, not at the first hit
                if (Texture2D* t = renderer_.texture(file))
                    SetTextureFilter(*t, app().settings.antialiasing ? TEXTURE_FILTER_BILINEAR : TEXTURE_FILTER_POINT);
            idx = int(splashSheets_.size());
            splashSheets_.push_back(std::move(sh));
        }
    }
    splashSheetOf_[key] = idx;
    return idx;
}

// ----------------------------------------------------------------- spawn --

bool PlayState::psychSplash(int side, int lane, int type, uint32_t hitColour) {
    if (splashRules_ < 0) return false;
    const int K = chart_.keysOf(side);
    const int dir = gfx::laneDir(K, lane);
    if (dir < 0 || dir > 3) return false;  // a centre lane: Psych has none
    const Settings& s = app().settings;
    const TypeLook* look = typeLook(side, type);
    if (look && look->splashOff) return true;  // the type has no splash
    const bool v063 = splashRules_ == int(SplashRules::Psych063);
    // Psych: the note's own splash, else the chart's, else the default (with the skin chosen).
    int sh = -1;
    if (look && !look->splashTex.empty()) sh = splashSheet(look->splashTex);
    if (sh < 0 && !chart_.splashSkin.empty()) sh = splashSheet(chart_.splashSkin);
    if (sh < 0) sh = splashSheet(splashDefKey_);
    if (sh < 0) sh = splashSheet(splashDefault_);
    if (sh < 0) return false;
    const SplashSheet& S = splashSheets_[size_t(sh)];
    const std::vector<SplashAnim>& vars = S.skin.variants[dir];
    if (vars.empty()) return true;  // the atlas has none for this direction: none shows, as in Psych

    LiveSplash sp;
    sp.sheet = sh;
    sp.side = uint8_t(side);
    sp.lane = uint16_t(lane);
    sp.dir = uint8_t(dir);
    sp.variant = uint8_t(splashRandomInt(splashSeed_, 0, int(std::min<size_t>(vars.size(), 255)) - 1));
    const SplashAnim& an = vars[sp.variant];
    sp.fps = float(splashRandomInt(splashSeed_, an.fpsMin, std::max(an.fpsMin, an.fpsMax)));
    sp.start = songMs_;
    const Vector2 c = strumCenter(side, lane);
    sp.x = c.x;
    sp.y = c.y;
    sp.k = laneWidth(K) / kSwag * std::fabs(strum(side, lane).scaleX) / 0.7f;
    sp.alpha = look && look->splashA >= 0 && !v063 ? look->splashA : clampv(s.splashAlpha, 0.0f, 1.0f);

    // The colour the note was drawn in: the preset's, else its direction's.
    const PsychUi& ui = psychUi();
    const bool own = hitColour == notecolor::kOwn;
    if (v063) {
        // Psych 0.6.3: the picture's own colours, turned by its colour swap -
        // the note's (the player's colours) or the type's own.
        float hsb[3] = {0, 0, 0};
        if (look && look->splashSwapSet) {
            for (int k = 0; k < 3; ++k) hsb[k] = look->splashSwap[k];
        } else if (look && look->swapSet) {
            for (int k = 0; k < 3; ++k) hsb[k] = look->swap[k];
        } else if (ui.active() && !ui.colourTemplate() && own) {
            // A skin with colours of its own: 0.6.3's Note Colors of the
            // direction, as its notes have them (issue #174).
            for (int k = 0; k < 3; ++k) hsb[k] = ui.arrowHsv(dir)[k];
        } else {
            // The colour the note was drawn in (a preset's, issue #174, or
            // the direction's Note colors).
            uint32_t to = own ? kPsychArrow[dir] : hitColour;
            if (!ui.active()) to = own ? colourOf(gfx::dirColor(dir)) : hitColour;
            else if (ui.colourTemplate() && own) to = ui.paletteColor(dir, 0);
            if (to != kPsychArrow[dir]) colorSwapBetween(kPsychArrow[dir], to, hsb);
        }
        if (std::fabs(hsb[0]) + std::fabs(hsb[1]) + std::fabs(hsb[2]) > 1e-4f) {
            sp.mode = 2;
            for (int k = 0; k < 3; ++k) sp.p[k] = hsb[k];
        }
    } else {
        // Psych 0.7.3: a template takes the note's three colours - its
        // direction's (Note colors), the type's own, then the splash's -
        // unless the song or the type turns them off.
        const bool scriptRgb = look && (look->splashRgbOn == 1 || look->splashRgb[0] >= 0 || look->splashRgb[1] >= 0 ||
                                        look->splashRgb[2] >= 0);
        const bool recolour = (S.tmpl || scriptRgb) && S.skin.allowRGB && !chart_.disableNoteRGB && !(look && look->splashRgbOn == 0);
        if (recolour) {
            uint32_t c[3];
            if (own) {
                for (int k = 0; k < 3; ++k) c[k] = ui.paletteColor(dir, k);
            } else {
                // A preset's colour, as the tinted notes show it: that colour,
                // a white highlight and an outline a third as bright.
                c[0] = hitColour & 0xFFFFFFu;
                c[1] = 0xFFFFFF;
                c[2] = ((((c[0] >> 16) & 255) * 3 / 10) << 16) | ((((c[0] >> 8) & 255) * 3 / 10) << 8) | ((c[0] & 255) * 3 / 10);
            }
            if (look && !look->splashGlobal) {
                for (int k = 0; k < 3; ++k)
                    if (look->rgb[k] >= 0) c[k] = uint32_t(look->rgb[k]);
                for (int k = 0; k < 3; ++k)
                    if (look->splashRgb[k] >= 0) c[k] = uint32_t(look->splashRgb[k]);
            }
            // Psych 1.0's "rgb" in the splash's .json: fixed parts of the colours.
            for (int k = 0; k < 3; ++k) {
                if (!S.skin.rgbSet[k]) continue;
                for (int j = 0; j < 3; ++j)
                    if (S.skin.rgb[k][j] >= 0) {
                        const int shift = 16 - 8 * j;
                        c[k] = (c[k] & ~(0xFFu << shift)) | (uint32_t(S.skin.rgb[k][j] & 255) << shift);
                    }
            }
            sp.mode = 1;
            for (int k = 0; k < 3; ++k) toRgb(c[k], &sp.p[3 * k]);
        }
    }
    // Spam: the oldest go first beyond what anyone could see.
    if (splashes_.size() >= 2048) splashes_.erase(splashes_.begin(), splashes_.begin() + 512);
    splashLimit(side, lane);
    splashes_.push_back(sp);
    return true;
}

// Options > Splash count (issue #104, H-Slice+JS's): a receptor shows that
// many splashes at most - the oldest of its own go for a new one.
void PlayState::splashLimit(int side, int lane) {
    const int cap = app().settings.splashCount;
    if (cap <= 0) return;
    int live = 0;
    for (const LiveSplash& sp : splashes_) live += sp.side == side && sp.lane == lane;
    for (size_t i = 0; live >= cap && i < splashes_.size();) {
        if (splashes_[i].side == side && splashes_[i].lane == lane) {
            splashes_.erase(splashes_.begin() + std::ptrdiff_t(i));
            --live;
        } else {
            ++i;
        }
    }
}

// The game's own bursts under the same count: one more while fewer than that
// many of this receptor's are still going (a burst lasts about 0.35 s).
bool PlayState::burstRoom(int side, int lane, double now) {
    const int cap = app().settings.splashCount;
    if (cap <= 0) return true;
    if (lane < 0 || lane >= kMaxKeys) return false;
    double* at = burstAt_[side & 1][lane];
    int live = 0, oldest = 0;
    for (int k = 0; k < kBurstSlots; ++k) {
        live += at[k] > 0 && now - at[k] < 0.35;
        if (at[k] < at[oldest]) oldest = k;
    }
    if (live >= cap) return false;
    at[oldest] = now;  // fewer live than slots: the oldest is one gone
    return true;
}

// ------------------------------------------------------------ hold covers --

void PlayState::startHoldCover(int side, int lane, double until, uint32_t colour) {
    if (lane < 0 || lane >= kMaxKeys) return;
    HoldCover& h = holdCovers_[side & 1][lane];
    if (!h.on || h.ending) {
        h.since = songMs_;
        h.ending = false;
        h.until = until;
        h.sparkAt = 0;
    } else {
        h.until = std::max(h.until, until);  // the holds of the receptor, to the last one's end
    }
    h.on = true;
    h.colour = colour;
}

// The hold splash at its receptor: its start, then its loop at 24 frames a
// second while the notes are held, its end animation once they end; held
// notes let go of early just stop it. Psych's hold splashes (issue #142,
// Psych 1.0 forks' SustainSplash: noteSplashes/holdSplashes/holdSplash, the
// note splash skin's own first, "start", "hold" and "end" in a 300x400
// frame round its middle), else H-Slice's hold cover (its frame's corner
// 106.25 and 100 pixels from the receptor's). The game's own: a glow and
// sparks, then a burst.
void PlayState::drawHoldCovers() {
    const Settings& s = app().settings;
    bool any = false;
    for (const auto& side : holdCovers_)
        for (const HoldCover& h : side) any = any || h.on;
    if (!any) return;
    if (holdCoverSheet_ == -2) {
        holdCoverSheet_ = -1;
        if (psychUi().active() && splashGfx_) {
            struct Look {
                std::string key;
                const char *start, *loop, *end;
                Vector2 anchor;
            };
            std::vector<Look> looks;
            const std::string psychKey = "noteSplashes/holdSplashes/holdSplash";
            for (bool psych1 : {true, false})
                if (const std::string post = splashSkinPostfix(s.splashSkin, psych1); !post.empty())
                    looks.push_back({psychKey + post, "start", "hold", "end", {160.0f, 150.0f}});
            looks.push_back({psychKey, "start", "hold", "end", {160.0f, 150.0f}});
            looks.push_back({"holdCovers/holdCover-Vanilla", nullptr, "holdCover0", "holdCoverEnd0", {106.25f + kSwag * 0.5f, 100.0f + kSwag * 0.5f}});
            for (const Look& l : looks) {
                const scene::GraphicPtr g = splashGfx_->atlas(l.key);
                if (!g || g->files.empty() || g->frames.empty()) continue;
                std::vector<int> loop = psych::framesByPrefix(g->frames, l.loop);
                if (loop.empty()) continue;
                holdCoverStart_ = l.start ? psych::framesByPrefix(g->frames, l.start) : std::vector<int>{};
                holdCoverLoop_ = std::move(loop);
                holdCoverEnd_ = psych::framesByPrefix(g->frames, l.end);
                holdCoverAnchor_ = l.anchor;
                SplashSheet sh;
                sh.key = l.key;
                sh.files = g->files;
                sh.frames = g->frames;
                for (const std::string& file : sh.files)
                    if (Texture2D* tx = renderer_.texture(file))
                        SetTextureFilter(*tx, s.antialiasing ? TEXTURE_FILTER_BILINEAR : TEXTURE_FILTER_POINT);
                holdCoverSheet_ = int(splashSheets_.size());
                splashSheets_.push_back(std::move(sh));
                break;
            }
        }
    }
    float hudAlpha = 1;
    const bool shown = hudShown("grpNoteSplashes", &hudAlpha);
    const PsychUi& ui = psychUi();
    const double now = app().now;
    if (holdCoverSheet_ >= 0) ensureSplashShaders();
    for (int side = 0; side < 2; ++side) {
        const int K = chart_.keysOf(side);
        for (int lane = 0; lane < K && lane < kMaxKeys; ++lane) {
            HoldCover& h = holdCovers_[side][lane];
            if (!h.on) continue;
            if (songMs_ < h.since - 1.0) {  // the song went back
                h.on = false;
                continue;
            }
            if (!h.ending && songMs_ >= h.until) {
                h.ending = true;
                h.since = h.until;
            }
            const double t = std::max(0.0, (songMs_ - h.since) / 1000.0);
            const scene::Strum& st = strum(side, lane);
            const bool hidden = !shown || !st.visible || (side == 0 && !oppStrumsShown());
            const float alpha = clampv(s.splashAlpha - (1.0f - st.alpha), 0.0f, 1.0f) * hudAlpha;
            const int dir = gfx::laneDir(K, lane);
            const Vector2 c = strumCenter(side, lane);
            const float k = laneWidth(K) / kSwag * std::fabs(st.scaleX) / 0.7f;
            const Color col = h.colour == notecolor::kOwn ? gfx::dirColor(std::clamp(dir, 0, 3))
                                                          : Color{(unsigned char)(h.colour >> 16), (unsigned char)(h.colour >> 8), (unsigned char)h.colour, 255};
            if (holdCoverSheet_ < 0) {
                // The game's own: a glow that beats with the hold and sparks
                // off it, then a ring as it ends.
                if (h.ending) {
                    h.on = false;
                    if (hidden || alpha <= 0.002f) continue;
                    gfx::Particle ring{};
                    ring.p = c;
                    ring.kind = 2;
                    ring.c = col;
                    ring.c.a = (unsigned char)(255 * alpha);
                    ring.size = noteSize() * 0.85f;
                    ring.life = ring.maxLife = 0.35f;
                    fx_.add(ring);
                    continue;
                }
                if (hidden || alpha <= 0.002f) continue;
                const float pulse = 0.5f + 0.5f * std::sin(float(t) * 18.0f);
                gfx::glow(c, noteSize() * (0.55f + 0.12f * pulse), gfx::fade(col, alpha * (0.55f + 0.25f * pulse)));
                if (now - h.sparkAt > 0.05) {
                    h.sparkAt = now;
                    for (int i = 0; i < 2; ++i) {
                        gfx::Particle sp{};
                        const float ang = gfx::randf(-2.6f, -0.55f), v = gfx::randf(180, 360);  // upwards and out
                        sp.p = c;
                        sp.v = {std::cos(ang) * v, std::sin(ang) * v};
                        sp.kind = 1;
                        sp.c = gfx::brighten(col, 0.35f);
                        sp.c.a = (unsigned char)(255 * alpha);
                        sp.size = 3.0f;
                        sp.life = sp.maxLife = gfx::randf(0.15f, 0.3f);
                        fx_.add(sp);
                    }
                }
                continue;
            }
            const SplashSheet& S = splashSheets_[size_t(holdCoverSheet_)];
            const size_t step = size_t(t * 24.0);
            int frame = -1;
            if (h.ending) {
                if (step < holdCoverEnd_.size()) frame = holdCoverEnd_[step];
            } else if (step < holdCoverStart_.size()) {
                frame = holdCoverStart_[step];
            } else {
                frame = holdCoverLoop_[(step - holdCoverStart_.size()) % holdCoverLoop_.size()];
            }
            if (frame < 0 || size_t(frame) >= S.frames.size()) {
                h.on = false;
                continue;
            }
            if (hidden || alpha <= 0.002f) continue;
            const psych::AtlasFrame& f = S.frames[size_t(frame)];
            if (f.tex >= S.files.size()) continue;
            Texture2D* tex = renderer_.texture(S.files[f.tex]);
            if (!tex) continue;
            // In the note's colours: its direction's three, or a preset's
            // colour with a white highlight and an outline a third as bright.
            uint32_t cc[3];
            if (h.colour == notecolor::kOwn) {
                for (int j = 0; j < 3; ++j) cc[j] = ui.paletteColor(std::clamp(dir, 0, 3), j);
            } else {
                cc[0] = h.colour & 0xFFFFFFu;
                cc[1] = 0xFFFFFF;
                cc[2] = ((((cc[0] >> 16) & 255) * 3 / 10) << 16) | ((((cc[0] >> 8) & 255) * 3 / 10) << 8) | ((cc[0] & 255) * 3 / 10);
            }
            float p[9];
            for (int j = 0; j < 3; ++j) toRgb(cc[j], &p[3 * j]);
            const bool shader = splashPalette_.id != 0;
            if (shader) {
                BeginShaderMode(splashPalette_);
                for (int j = 0; j < 3; ++j)
                    if (splashLoc_[j] >= 0) SetShaderValue(splashPalette_, splashLoc_[j], &p[3 * j], SHADER_UNIFORM_VEC3);
            }
            const float tlx = c.x - k * holdCoverAnchor_.x, tly = c.y - k * holdCoverAnchor_.y;
            const float x = tlx - k * f.fx, y = tly - k * f.fy;
            const float dw = (f.rotated ? f.h : f.w) * k, dh = (f.rotated ? f.w : f.h) * k;
            const Color tint = gfx::fade(WHITE, alpha);
            if (f.rotated) {
                const Rectangle dst{x + dw * 0.5f, y + dh * 0.5f, f.w * k, f.h * k};
                DrawTexturePro(*tex, {f.x, f.y, f.w, f.h}, dst, {dst.width * 0.5f, dst.height * 0.5f}, -90.0f, tint);
            } else {
                DrawTexturePro(*tex, {f.x, f.y, f.w, f.h}, {x, y, dw, dh}, {0, 0}, 0.0f, tint);
            }
            if (shader) EndShaderMode();
        }
    }
}

// ------------------------------------------------------------------ draw --

void PlayState::unloadSplashShaders() {
    if (!IsWindowReady()) return;
    if (splashPalette_.id) UnloadShader(splashPalette_);
    if (splashSwap_.id) UnloadShader(splashSwap_);
    splashPalette_ = Shader{};
    splashSwap_ = Shader{};
    splashShaders_ = false;
}

void PlayState::ensureSplashShaders() {
    if (splashShaders_) return;
    splashShaders_ = true;
    splashPalette_ = gfx::loadFragmentShader(kSplashPaletteBody);
    splashSwap_ = gfx::loadFragmentShader(kSplashSwapBody);
    splashLoc_[0] = splashPalette_.id ? GetShaderLocation(splashPalette_, "r") : -1;
    splashLoc_[1] = splashPalette_.id ? GetShaderLocation(splashPalette_, "g") : -1;
    splashLoc_[2] = splashPalette_.id ? GetShaderLocation(splashPalette_, "b") : -1;
    splashLoc_[3] = splashSwap_.id ? GetShaderLocation(splashSwap_, "hsb") : -1;
}

void PlayState::drawSplashes() {
    if (splashes_.empty()) return;
    // Those that have played through go (Psych kills them then); a song
    // that went back in time takes its splashes with it.
    splashes_.erase(std::remove_if(splashes_.begin(), splashes_.end(),
                                   [&](const LiveSplash& sp) {
                                       if (songMs_ < sp.start - 1.0) return true;
                                       const SplashSheet& S = splashSheets_[size_t(sp.sheet)];
                                       const SplashAnim& an = S.skin.variants[sp.dir][sp.variant];
                                       return splashFrameAt(an, sp.fps, (songMs_ - sp.start) / 1000.0) < 0;
                                   }),
                    splashes_.end());
    if (splashes_.empty()) return;
    float hudAlpha = 1;
    if (!hudShown("grpNoteSplashes", &hudAlpha)) return;
    ensureSplashShaders();
    auto drawOne = [&](const LiveSplash& sp) {
        const SplashSheet& S = splashSheets_[size_t(sp.sheet)];
        const SplashAnim& an = S.skin.variants[sp.dir][sp.variant];
        const int fi = splashFrameAt(an, sp.fps, (songMs_ - sp.start) / 1000.0);
        if (fi < 0) return;
        const psych::AtlasFrame& f = S.frames[size_t(an.frames[size_t(fi)])];
        if (f.tex >= S.files.size()) return;
        Texture2D* tex = renderer_.texture(S.files[f.tex]);
        if (!tex) return;
        // Psych: the splash at its receptor's corner less 0.95 of a note's
        // width and one, less its offset; scaled (its .json's scale) about its
        // origin. Lanes narrower or receptors smaller than Psych's 4 keys
        // shrink it with them, about the receptor's centre.
        const Vector2 c{sp.x, sp.y};
        const float k = sp.k;
        const float sc = S.skin.scale;
        const float tlx = -kSwag * 0.5f - kSwag * 0.95f - an.offX, tly = -kSwag * 0.5f - kSwag - an.offY;
        const float dw = f.rotated ? f.h : f.w, dh = f.rotated ? f.w : f.h;
        // The stored part's top-left inside the untrimmed frame, scaled about the origin.
        const float px = S.originX + sc * (-f.fx - S.originX), py = S.originY + sc * (-f.fy - S.originY);
        const float x = c.x + k * (tlx + px), y = c.y + k * (tly + py);
        const float w = dw * sc * k, h = dh * sc * k;
        const Color tint = gfx::fade(WHITE, sp.alpha * hudAlpha);
        if (f.rotated) {
            // Stored turned 90 degrees clockwise: drawn turned back about its centre.
            const Rectangle src{f.x, f.y, f.w, f.h};
            const Rectangle dst{x + w * 0.5f, y + h * 0.5f, f.w * sc * k, f.h * sc * k};
            DrawTexturePro(*tex, src, dst, {dst.width * 0.5f, dst.height * 0.5f}, -90.0f, tint);
        } else {
            DrawTexturePro(*tex, {f.x, f.y, f.w, f.h}, {x, y, w, h}, {0, 0}, 0.0f, tint);
        }
    };
    // The same colours drawn together, each colour's in the order they came:
    // a shader's colours change between runs only (a sort, not a search for
    // each splash's fellows, so a rainbow of 2,048 stays cheap).
    std::vector<uint32_t>& order = splashOrder_;
    order.resize(splashes_.size());
    for (size_t i = 0; i < order.size(); ++i) order[i] = uint32_t(i);
    auto sameColour = [&](const LiveSplash& a, const LiveSplash& b) {
        return a.mode == b.mode && (a.mode == 0 || std::equal(a.p, a.p + 9, b.p));
    };
    std::stable_sort(order.begin(), order.end(), [&](uint32_t x, uint32_t y) {
        const LiveSplash& a = splashes_[x];
        const LiveSplash& b = splashes_[y];
        if (a.mode != b.mode) return a.mode < b.mode;
        return a.mode != 0 && std::lexicographical_compare(a.p, a.p + 9, b.p, b.p + 9);
    });
    for (size_t i = 0; i < order.size();) {
        const LiveSplash& a = splashes_[order[i]];
        Shader sh{};
        if (a.mode == 1 && splashPalette_.id) sh = splashPalette_;
        else if (a.mode == 2 && splashSwap_.id) sh = splashSwap_;
        if (sh.id) {
            BeginShaderMode(sh);
            if (a.mode == 1)
                for (int k = 0; k < 3; ++k)
                    if (splashLoc_[k] >= 0) SetShaderValue(sh, splashLoc_[k], &a.p[3 * k], SHADER_UNIFORM_VEC3);
            if (a.mode == 2 && splashLoc_[3] >= 0) SetShaderValue(sh, splashLoc_[3], a.p, SHADER_UNIFORM_VEC3);
        }
        size_t j = i;
        for (; j < order.size() && sameColour(a, splashes_[order[j]]); ++j) drawOne(splashes_[order[j]]);
        if (sh.id) EndShaderMode();
        i = j;
    }
}

}  // namespace gh
