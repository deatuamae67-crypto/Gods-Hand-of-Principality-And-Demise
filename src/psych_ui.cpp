// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

#include "psych_ui.hpp"
#include "vfs.hpp"
#include "i18n.hpp"

#include "rlgl.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <system_error>

#include "audio.hpp"
#include "common.hpp"
#include "gfx.hpp"
#include "json.hpp"
#include "note_colors.hpp"
#include "note_splash.hpp"
#include "psych.hpp"
#include "scene.hpp"

namespace gh {

namespace {

// The first of `rels` found; the song's mod folders (the first `own`
// roots) one by one with every name first, so a Psych 0.6.3 mod's
// images/NOTE_assets.png comes before a 0.7 copy's noteSkins/ one (issue #150).
std::string findAny(const scene::Files& f, std::initializer_list<std::string> rels, size_t own = 0) {
    return f.findFirst(rels, own);
}

Texture2D loadTex(const std::string& path) {
    if (path.empty()) return Texture2D{};
    Texture2D t = LoadTexture(path.c_str());
    if (t.id) SetTextureFilter(t, TEXTURE_FILTER_BILINEAR);
    return t;
}

// The same, the picture kept in memory as well (in `keep`, to unload).
Texture2D loadTexKeep(const std::string& path, Image& keep) {
    keep = Image{};
    if (path.empty()) return Texture2D{};
    Image img = LoadImage(path.c_str());
    if (!img.data) return Texture2D{};
    Texture2D t = LoadTextureFromImage(img);
    if (!t.id) {
        UnloadImage(img);
        return t;
    }
    SetTextureFilter(t, TEXTURE_FILTER_BILINEAR);
    keep = img;
    return t;
}

void unloadTex(Texture2D& t) {
    if (t.id && IsWindowReady()) UnloadTexture(t);
    t = Texture2D{};
}

// A note skin's picture, and whether it is a colour template (issue #79):
// its four arrows ("purple0000"...) looked at before it goes to the GPU.
Texture2D loadSkinTexture(const std::string& png, const std::vector<psych::AtlasFrame>& frames, bool& tmpl) {
    tmpl = false;
    Image img = LoadImage(png.c_str());
    if (!img.data) return Texture2D{};
    static const char* const kHeads[4] = {"purple", "blue", "green", "red"};
    int rect[4][4] = {};
    for (int d = 0; d < 4; ++d) {
        const std::string pre = kHeads[d];
        long best = -1;
        for (const psych::AtlasFrame& a : frames) {
            if (a.name.size() <= pre.size() || a.name.compare(0, pre.size(), pre) != 0) continue;
            const std::string rest = a.name.substr(pre.size());
            if (!std::all_of(rest.begin(), rest.end(), [](char c) { return std::isdigit((unsigned char)c); }) || rest.size() > 9) continue;
            const long n = std::atol(rest.c_str());
            if (best >= 0 && n >= best) continue;
            best = n;
            rect[d][0] = int(a.x);
            rect[d][1] = int(a.y);
            rect[d][2] = int(a.w);
            rect[d][3] = int(a.h);
        }
    }
    if (img.format != PIXELFORMAT_UNCOMPRESSED_R8G8B8A8) ImageFormat(&img, PIXELFORMAT_UNCOMPRESSED_R8G8B8A8);
    if (img.format == PIXELFORMAT_UNCOMPRESSED_R8G8B8A8)
        tmpl = noteSkinIsTemplate(measureNoteHeads(static_cast<const uint8_t*>(img.data), img.width, img.height, rect), png);
    Texture2D t = LoadTextureFromImage(img);
    UnloadImage(img);
    if (t.id) SetTextureFilter(t, TEXTURE_FILTER_BILINEAR);
    return t;
}

// Psych 0.7's healthBar.png and timeBar.png are frames with a see-through
// middle, drawn over the bar's colours; 0.6's are solid backgrounds under them.
bool seeThroughMiddle(const std::string& path) {
    if (path.empty()) return true;
    Image img = LoadImage(path.c_str());
    if (!img.data) return true;
    const Color c = GetImageColor(img, img.width / 2, img.height / 2);
    UnloadImage(img);
    return c.a < 128;
}

// A TrueType font's em square and line (hhea ascent and descent), to size
// text the way Flash does.
bool fontMetrics(const std::string& path, float& upm, float& ascent, float& descent) {
    int size = 0;
    unsigned char* d = LoadFileData(path.c_str(), &size);
    if (!d) return false;
    auto u16 = [&](int o) { return o + 2 <= size ? int(d[o]) << 8 | d[o + 1] : 0; };
    auto s16 = [&](int o) { return int(int16_t(uint16_t(u16(o)))); };
    bool ok = false;
    int head = -1, hhea = -1;
    const int tables = u16(4);
    for (int i = 0; i < tables && 12 + 16 * i + 16 <= size; ++i) {
        const unsigned char* t = d + 12 + 16 * i;
        const int off = int(uint32_t(t[8]) << 24 | uint32_t(t[9]) << 16 | uint32_t(t[10]) << 8 | t[11]);
        if (std::equal(t, t + 4, "head")) head = off;
        if (std::equal(t, t + 4, "hhea")) hhea = off;
    }
    if (head >= 0 && hhea >= 0 && head + 20 <= size && hhea + 8 <= size) {
        upm = float(u16(head + 18));
        ascent = float(s16(hhea + 4));
        descent = float(s16(hhea + 6));
        ok = upm > 0 && ascent - descent > 0;
    }
    UnloadFileData(d);
    return ok;
}

const char* kColors[4] = {"purple", "blue", "green", "red"};

// red, green and blue of the template become the three colours.
const char* kPaletteBody = R"GLSL(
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
// Note color presets (issue #50): the colour comes in the vertex colour (its
// alpha is the note's), as Psych's arrows show one: that colour, a white
// highlight and an outline a third as bright.
const char* kTintBody = R"GLSL(
GH_VARYING vec2 fragTexCoord;
GH_VARYING vec4 fragColor;
uniform sampler2D texture0;
uniform vec4 colDiffuse;
void main() {
    vec4 c = GH_TEX(texture0, fragTexCoord);
    vec3 col = fragColor.rgb;
    GH_FRAG = vec4(min(c.r * col + vec3(c.g) + c.b * 0.3 * col, vec3(1.0)), c.a * fragColor.a) * colDiffuse;
}
)GLSL";
// A skin with colours of its own under a note color preset (issue #104):
// each note's colour comes in the vertex colour and the picture is turned to
// it as Psych 0.6.3's ColorSwap does - the hue turned, the saturation added
// to, the brightness multiplied - from the direction's own arrow colour
// (`own`, as hue in turns, saturation, brightness).
const char* kSwapTintBody = R"GLSL(
GH_VARYING vec2 fragTexCoord;
GH_VARYING vec4 fragColor;
uniform sampler2D texture0;
uniform vec4 colDiffuse;
uniform vec3 own;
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
    vec3 to = rgb2hsv(fragColor.rgb);
    vec3 h = rgb2hsv(c.rgb);
    h.x = h.x + (to.x - own.x);
    h.y = clamp(h.y + (to.y - own.y), 0.0, 1.0);
    h.z = h.z * (own.z > 0.0 ? to.z / own.z : 1.0);
    GH_FRAG = vec4(min(hsv2rgb(h), vec3(1.0)), c.a * fragColor.a) * colDiffuse;
}
)GLSL";
// Quant-Based (issue #104): as the tint, but a colour that is one of the
// divisions' main ones takes that division's highlight and outline (JS
// Engine's quantRGB). A loop over the 20: OpenGL ES 2 only indexes a uniform
// array by a loop's counter in a fragment shader.
const char* kQuantTintBody = R"GLSL(
GH_VARYING vec2 fragTexCoord;
GH_VARYING vec4 fragColor;
uniform sampler2D texture0;
uniform vec4 colDiffuse;
uniform vec3 qm[20];
uniform vec3 qh[20];
uniform vec3 qo[20];
void main() {
    vec4 c = GH_TEX(texture0, fragTexCoord);
    vec3 col = fragColor.rgb;
    vec3 hi = vec3(1.0);
    vec3 lo = col * 0.3;
    for (int i = 0; i < 20; i++) {
        vec3 d = abs(qm[i] - col);
        if (d.r + d.g + d.b < 0.006) {
            hi = qh[i];
            lo = qo[i];
            break;
        }
    }
    GH_FRAG = vec4(min(c.r * col + c.g * hi + c.b * lo, vec3(1.0)), c.a * fragColor.a) * colDiffuse;
}
)GLSL";
// Psych 0.6.3's ColorSwap: the hue turned, the saturation added to, the
// brightness multiplied by 1 + b (note types' colorSwap, issue #79).
const char* kSwapBody = R"GLSL(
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
// JS Engine 0.6.3's Char-Based (ColoredNoteShader, issue #174): how much
// redder than grey a pixel is takes the note's colour (the vertex's); the
// rest stays grey (the white highlight white). `mainCol` is the picture's
// main colour: pure red for its NOTE_assets_colored (exactly as JS Engine
// draws it), Psych's red arrow for the same made from that (its outline and
// highlight kept, the red's grey part taken out). Grayscale: the same in
// GRAY_NOTE_assets' grey.
const char* kColouredBody = R"GLSL(
GH_VARYING vec2 fragTexCoord;
GH_VARYING vec4 fragColor;
uniform sampler2D texture0;
uniform vec4 colDiffuse;
uniform vec3 mainCol;
void main() {
    vec4 c = GH_TEX(texture0, fragTexCoord);
    float grey = (c.g + c.b) * 0.5;
    float mainGrey = (mainCol.g + mainCol.b) * 0.5;
    float red = mainCol.r - mainGrey;
    float k = red > 0.0 ? (c.r - grey) / red : 0.0;
    GH_FRAG = vec4(clamp(vec3(grey - mainGrey * k) + fragColor.rgb * k, 0.0, 1.0), c.a * fragColor.a) * colDiffuse;
}
)GLSL";
const char* kDirs[4] = {"left", "down", "up", "right"};
// Psych's arrows' own colours (left, down, up, right): what a skin with
// colours of its own shows, and what Note colors start from.
constexpr uint32_t kArrowOwn[4] = {0xC24B99, 0x00FFFF, 0x12FA05, 0xF9393F};

// Hue (in turns), saturation and brightness of 0xRRGGBB, as the shaders' rgb2hsv.
void hsvOf(uint32_t c, float out[3]) {
    const float r = float((c >> 16) & 255) / 255.0f, g = float((c >> 8) & 255) / 255.0f, b = float(c & 255) / 255.0f;
    const float mx = std::max({r, g, b}), mn = std::min({r, g, b}), d = mx - mn;
    float h = 0;
    if (d > 0) {
        if (mx == r) h = (g - b) / d / 6.0f;
        else if (mx == g) h = ((b - r) / d + 2.0f) / 6.0f;
        else h = ((r - g) / d + 4.0f) / 6.0f;
        if (h < 0) h += 1.0f;
    }
    out[0] = h;
    out[1] = mx > 0 ? d / mx : 0.0f;
    out[2] = mx;
}
const char* kArrows[4] = {"arrowLEFT", "arrowDOWN", "arrowUP", "arrowRIGHT"};

}  // namespace

void PsychUi::setPalette(const uint32_t colors[4][3]) {
    ++generation_;
    for (int d = 0; d < 4; ++d)
        for (int k = 0; k < 3; ++k) palette_[d][k] = colors[d][k] & 0xFFFFFFu;
}

void PsychUi::setArrowHsv(const int hsv[4][3]) {
    float v[4][3];
    for (int d = 0; d < 4; ++d)
        for (int k = 0; k < 3; ++k) v[d][k] = float(hsv[d][k]) / (k == 0 ? 360.0f : 100.0f);
    if (std::equal(&v[0][0], &v[0][0] + 12, &arrowHsv_[0][0])) return;
    std::copy(&v[0][0], &v[0][0] + 12, &arrowHsv_[0][0]);
    ++generation_;
}

void PsychUi::setQuantPalette(const uint32_t colors[][3], bool on) {
    float rgb[3][20 * 3];
    for (int i = 0; i < 20; ++i)
        for (int k = 0; k < 3; ++k) {
            const uint32_t c = colors[i][k];
            rgb[k][i * 3 + 0] = float((c >> 16) & 255) / 255.0f;
            rgb[k][i * 3 + 1] = float((c >> 8) & 255) / 255.0f;
            rgb[k][i * 3 + 2] = float(c & 255) / 255.0f;
        }
    if (on == quantOn_ && std::equal(&rgb[0][0], &rgb[0][0] + 3 * 60, &quantRgb_[0][0])) return;
    std::copy(&rgb[0][0], &rgb[0][0] + 3 * 60, &quantRgb_[0][0]);
    quantOn_ = on;
    quantSent_ = false;
    ++generation_;  // pictures of notes made before may show other colours
}

void PsychUi::setSmooth(bool smooth) {
    smooth_ = smooth;
    ++generation_;
    const int filter = smooth ? TEXTURE_FILTER_BILINEAR : TEXTURE_FILTER_POINT;
    for (Texture2D* t : {&notes_, &bar_, &timeBar_, &alphabet_})
        if (t->id) SetTextureFilter(*t, filter);
    for (Texture2D& t : ratings_)
        if (t.id) SetTextureFilter(t, filter);
    for (Texture2D& t : nums_)
        if (t.id) SetTextureFilter(t, filter);
    if (popAtlas_.id) SetTextureFilter(popAtlas_, filter);
    for (Texture2D& t : count_)
        if (t.id) SetTextureFilter(t, filter);
    for (ExtraSkin& s : extra_)
        if (s.tex.id) SetTextureFilter(s.tex, filter);
    for (ExtraSkin& s : presetSkin_)
        if (s.tex.id) SetTextureFilter(s.tex, filter);
}

// The engine copy's folders PsychUi::load() looks in, wherever the player
// pointed (the engine's folder, its assets/ or a library folder inside it).
static const char* const kLoadSubdirs[] = {"",        "assets/",  "assets/shared/", "assets/preload/", "assets/embed/",
                                           "shared/", "preload/", "../",            "../shared/",      "../preload/"};

// The Psych copy's folders, then the other roots (the mods', the game's own).
static std::vector<std::string> skinSearch(const std::string& folder, const std::vector<std::string>& modRoots) {
    std::vector<std::string> dirs;
    if (!folder.empty()) {
        std::string root = folder;
        if (root.back() != '/' && root.back() != '\\') root += '/';
        for (const char* sub : kLoadSubdirs) dirs.push_back(root + sub);
    }
    dirs.insert(dirs.end(), modRoots.begin(), modRoots.end());
    return dirs;
}

std::vector<std::string> psychNoteSkins(const std::string& folder, const std::vector<std::string>& modRoots) {
    return listNoteSkins(skinSearch(folder, modRoots));
}

std::string psychNoteSkinFile(const std::string& folder, const std::vector<std::string>& modRoots, const std::string& skin) {
    return findNoteSkin(skinSearch(folder, modRoots), skin);
}

PsychUi& psychUi() {
    static PsychUi ui;
    return ui;
}

int PsychUi::load(const std::string& folder, std::string& report) { return load(folder, report, {}); }

int PsychUi::load(const std::string& folder, std::string& report, const std::vector<std::string>& firstRoots) {
    unload();
    pixel_ = false;
    pixelPng_.clear();
    root_ = folder;
    if (!root_.empty() && root_.back() != '/' && root_.back() != '\\') root_ += '/';
    // The engine's own folder, its assets/ folder or the library folders
    // inside it: wherever the player pointed, the same names are found.
    scene::Files f;
    std::vector<std::string> roots = firstRoots;
    for (const char* sub : kLoadSubdirs) roots.push_back(root_ + sub);
    f.setRoots(roots);
    int found = 0;
    std::vector<std::string> missing;

    roots_ = roots;
    ownRoots_ = firstRoots.size();
    if (loadNotes(f)) ++found;
    else missing.push_back("note skin (NOTE_assets)");

    // The pictures stay in memory until the popups' texture is made of them
    // (issue #117: a texture is not read back from the graphics card, which
    // phones cannot do for grey pictures such as Psych's digits).
    // Perfect (#104): Psych has none; a mod's or the copy's perfect.png when there is one.
    const char* rnames[kRatingPics] = {"sick", "good", "bad", "shit", "perfect"};
    Image ratingImg[kRatingPics] = {}, numImg[10] = {};
    for (int i = 0; i < kRatingPics; ++i) {
        ratings_[i] = loadTexKeep(findAny(f, {std::string("images/ratings/default/") + rnames[i] + ".png",
                                              std::string("images/") + rnames[i] + ".png"}, ownRoots_),
                                  ratingImg[i]);
        if (ratings_[i].id && i < 4) ++found;
    }
    for (int i = 0; i < 10; ++i) {
        nums_[i] = loadTexKeep(findAny(f, {"images/ratings/default/num" + std::to_string(i) + ".png", "images/num" + std::to_string(i) + ".png"}, ownRoots_),
                               numImg[i]);
        if (nums_[i].id) ++found;
    }
    buildPopupAtlas(ratingImg, numImg);
    if (!ratings_[0].id) missing.push_back("ratings (sick.png...)");
    const char* cnames[3] = {"ready", "set", "go"};
    for (int i = 0; i < 3; ++i) {
        count_[i] = loadTex(findAny(f, {std::string("images/") + cnames[i] + ".png"}));
        if (count_[i].id) ++found;
    }
    const std::string barPng = findAny(f, {"images/healthBar.png"}), timePng = findAny(f, {"images/timeBar.png"});
    bar_ = loadTex(barPng);
    barOnTop_ = seeThroughMiddle(barPng);
    if (bar_.id) ++found;
    timeBar_ = loadTex(timePng);
    timeOnTop_ = timePng.empty() ? barOnTop_ : seeThroughMiddle(timePng);
    if (timeBar_.id) ++found;
    // Alphabet: the bold letters of the pause menu and other menus.
    const std::string abc = findAny(f, {"images/alphabet.png"});
    if (!abc.empty()) {
        std::string xml;
        psych::Atlas atlas;
        if (scene::readFile(abc.substr(0, abc.size() - 4) + ".xml", xml) && atlas.parseSparrow(xml)) {
            alphabet_ = loadTex(abc);
            for (const psych::AtlasFrame& a : atlas.frames) {
                Frame fr;
                fr.src = {a.x, a.y, a.w, a.h};
                fr.fx = a.fx;
                fr.fy = a.fy;
                fr.fw = a.fw > 0 ? a.fw : a.w;
                fr.fh = a.fh > 0 ? a.fh : a.h;
                fr.rotated = a.rotated;
                letters_.push_back({a.name, fr});
            }
            letterKnown_.fill(false);  // the cached letters pointed into the old list
            normalKnown_.fill(false);
            letterAnim_.fill(std::string());
            offBold_.fill(Vector2{0, 0});
            offNormal_.fill(Vector2{0, 0});
            std::string js;
            json::Document doc;
            if (scene::readFile(abc.substr(0, abc.size() - 4) + ".json", js) && doc.parse(js))
                if (const json::Value* chars = doc.get(doc.root(), "characters"); chars && chars->type == json::Type::Object)
                    for (size_t i = 0; i < doc.size(*chars); ++i) {
                        const std::string_view key = doc.keyAt(*chars, i);
                        if (key.size() != 1 || (unsigned char)key[0] >= 128) continue;
                        const unsigned char c = (unsigned char)key[0];
                        const json::Value& v = doc.valAt(*chars, i);
                        letterAnim_[c] = std::string(doc.strOr(doc.get(v, "animation"), ""));
                        auto pair = [&](const char* name, Vector2& out) {
                            const json::Value* a = doc.get(v, name);
                            if (a && a->type == json::Type::Array && doc.size(*a) >= 2)
                                out = {float(json::Document::num(&doc.at(*a, 0), 0)), float(json::Document::num(&doc.at(*a, 1), 0))};
                        };
                        pair("bold", offBold_[c]);
                        pair("normal", offNormal_[c]);
                    }
            if (alphabet_.id) ++found;
        }
    }
    if (!alphabet_.id) missing.push_back("alphabet");
    const std::string ttf = findAny(f, {"fonts/vcr.ttf"});
    if (!ttf.empty()) {
        std::vector<int> cps;  // Latin-1 too: the accents of the game's translations
        for (int c = 32; c < 256; ++c) cps.push_back(c);
        font_ = LoadFontEx(ttf.c_str(), 48, cps.data(), int(cps.size()));
        if (font_.texture.id) {
            SetTextureFilter(font_.texture, TEXTURE_FILTER_BILINEAR);
            ++found;
        }
        float upm = 0, asc = 0, desc = 0;
        fontScale_ = 1.0f;
        fontAscent_ = 1.0f;
        if (fontMetrics(ttf, upm, asc, desc)) {
            fontScale_ = (asc - desc) / upm;  // vcr.ttf: 1800 / 2048
            fontAscent_ = asc / upm;
        }
    }
    auto sound = [&](Sfx id, const std::string& name) {
        const std::string p = findAny(f, {"sounds/" + name + ".ogg", "sounds/" + name + ".mp3", "sounds/" + name + ".wav", "sounds/" + name + ".flac"}, ownRoots_);
        if (!p.empty()) {
            sounds_.push_back({int(id), p});
            ++found;
        }
    };
    sound(Sfx::Scroll, "scrollMenu");
    sound(Sfx::Confirm, "confirmMenu");
    sound(Sfx::Cancel, "cancelMenu");
    sound(Sfx::Count3, "intro3");
    sound(Sfx::Count2, "intro2");
    sound(Sfx::Count1, "intro1");
    sound(Sfx::CountGo, "introGo");
    sound(Sfx::Miss, "missnote1");
    sound(Sfx::Hit, "hitsound");
    sound(Sfx::Death, "fnf_loss_sfx");
    if (sounds_.empty()) missing.push_back("sounds");
    menuMusic_ = findAny(f, {"music/freakyMenu.ogg", "music/freakyMenu.mp3"}, ownRoots_);
    if (!menuMusic_.empty()) ++found;
    pauseMusic_ = findAny(f, {"music/breakfast.ogg", "music/breakfast.mp3"}, ownRoots_);
    if (!pauseMusic_.empty()) ++found;
    teaTime_ = findAny(f, {"music/tea-time.ogg", "music/tea-time.mp3"}, ownRoots_);
    if (!teaTime_.empty()) ++found;

    if (!smooth_) setSmooth(false);
    report = std::to_string(found) + " pieces found";
    if (!missing.empty()) {
        report += "; missing: ";
        for (size_t i = 0; i < missing.size(); ++i) report += (i ? ", " : "") + missing[i];
    }
    return found;
}

// The note skin: images/noteSkins/NOTE_assets-<skin>.png of the roots (or of
// another installed mod, or the game's own), else the plain NOTE_assets.
bool PsychUi::loadNotes(const scene::Files& f) {
    std::string notePng = pixelPng_;  // a pixel stage's (usePixelNotes)
    if (notePng.empty() && !skin_.empty()) {
        const std::string key = noteSkinKey(skin_);  // "Future": NOTE_assets-future.png, as Psych
        notePng = findAny(f, {"images/noteSkins/NOTE_assets-" + key + ".png", "images/noteskins/NOTE_assets-" + key + ".png",
                              "images/noteSkins/NOTE_assets-" + skin_ + ".png", "images/noteskins/NOTE_assets-" + skin_ + ".png"});
        if (notePng.empty()) notePng = findNoteSkin(roots_, skin_);  // in any case
        if (notePng.empty()) notePng = findNoteSkin(skinRoots_, skin_);  // a skin another mod brings, or the game's own
    }
    if (notePng.empty())
        notePng = findAny(f, {"images/noteskins/NOTE_assets.png", "images/noteSkins/NOTE_assets.png", "images/NOTE_assets.png"}, ownRoots_);
    if (!notePng.empty()) {
        std::string xml;
        psych::Atlas atlas;
        bool tmpl = false;
        if (scene::readFile(notePng.substr(0, notePng.size() - 4) + ".xml", xml) && atlas.parseSparrow(xml)) {
            notes_ = loadSkinTexture(notePng, atlas.frames, tmpl);
            if (notes_.id) notePath_ = notePng;
            for (const psych::AtlasFrame& a : atlas.frames) {
                Frame fr;
                fr.src = {a.x, a.y, a.w, a.h};
                fr.fx = a.fx;
                fr.fy = a.fy;
                fr.fw = a.fw > 0 ? a.fw : a.w;
                fr.fh = a.fh > 0 ? a.fh : a.h;
                fr.rotated = a.rotated;
                atlas_.push_back({a.name, fr});
            }
        }
        // Skins in noteSkins/ (Psych 0.7, JS Engine) are colour templates -
        // unless their arrows have colours of their own (JS Engine's Classic).
        template_ = tmpl;
        if (template_) {
            paletteShader_ = gfx::loadFragmentShader(kPaletteBody);
            locR_ = GetShaderLocation(paletteShader_, "r");
            locG_ = GetShaderLocation(paletteShader_, "g");
            locB_ = GetShaderLocation(paletteShader_, "b");
            tintShader_ = gfx::loadFragmentShader(kTintBody);
            if (!paletteShader_.id || !tintShader_.id) template_ = false;
            // Quant-Based's own colours; the tint (a white highlight, the
            // outline a third as bright) where this one can't be made.
            quantShader_ = template_ ? gfx::loadFragmentShader(kQuantTintBody) : Shader{};
            const char* names[3] = {"qm", "qh", "qo"};
            for (int k = 0; k < 3; ++k) quantLoc_[k] = quantShader_.id ? GetShaderLocation(quantShader_, names[k]) : -1;
            quantSent_ = false;
        }
        findDirFrames(atlas_, dirFrames_);
    }
    // JS Engine 0.6.3's preset skins (issue #174), drawn in place of Psych's
    // own NOTE_assets: not for a skin of another look, a template or pixel notes.
    for (int k = 0; k < 2; ++k) presetPng_[k].clear();
    if (notes_.id && !template_ && pixelPng_.empty() && skin_.empty()) {
        presetPng_[0] = findAny(f, {"images/GRAY_NOTE_assets.png"}, ownRoots_);
        presetPng_[1] = findAny(f, {"images/NOTE_assets_colored.png"}, ownRoots_);
    }
    loadPresetSkin();
    return notes_.id != 0;
}

void PsychUi::findDirFrames(const AtlasList& atlas, DirFrames out[4]) {
    for (int d = 0; d < 4; ++d) {
        DirFrames& df = out[d];
        df.note = frames(atlas, kColors[d]);
        df.idle = frames(atlas, kArrows[d]);
        df.confirm = frames(atlas, std::string(kDirs[d]) + " confirm");
        df.press = frames(atlas, std::string(kDirs[d]) + " press");
        df.piece = frames(atlas, std::string(kColors[d]) + " hold piece");
        df.end = frames(atlas, std::string(kColors[d]) + " hold end");
        if (df.end.empty() && d == 0) df.end = frames(atlas, "pruple end hold");  // the original game's spelling
    }
}

// ----------------------------------------------- other skins (issue #79) --

bool PsychUi::readSkin(const std::string& png, ExtraSkin& s) const {
    s.path = png;
    std::string xml;
    psych::Atlas atlas;
    if (scene::readFile(png.substr(0, png.size() - 4) + ".xml", xml) && atlas.parseSparrow(xml)) {
        s.tex = loadSkinTexture(png, atlas.frames, s.tmpl);
        if (s.tex.id && !smooth_) SetTextureFilter(s.tex, TEXTURE_FILTER_POINT);
        AtlasList list;
        list.reserve(atlas.frames.size());
        for (const psych::AtlasFrame& a : atlas.frames) {
            Frame fr;
            fr.src = {a.x, a.y, a.w, a.h};
            fr.fx = a.fx;
            fr.fy = a.fy;
            fr.fw = a.fw > 0 ? a.fw : a.w;
            fr.fh = a.fh > 0 ? a.fh : a.h;
            fr.rotated = a.rotated;
            list.push_back({a.name, fr});
        }
        findDirFrames(list, s.dirs);
        bool any = false;  // not a note skin: no arrow or receptor in it
        for (const DirFrames& d : s.dirs) any = any || !d.note.empty() || !d.idle.empty();
        if (!any) unloadTex(s.tex);
    }
    return s.tex.id != 0;
}

int PsychUi::extraSkin(const std::string& png) {
    if (png.empty() || png == notePath_) return -1;
    for (size_t i = 0; i < extra_.size(); ++i)
        if (extra_[i].path == png) return extra_[i].tex.id ? int(i) : -1;
    ExtraSkin s;
    readSkin(png, s);
    extra_.push_back(std::move(s));  // a missing one too: not looked for again
    return extra_.back().tex.id ? int(extra_.size()) - 1 : -1;
}

// ------------------------------------------- Psych 0.6.3's presets (#174) --

void PsychUi::setPreset(int preset) {
    if (preset == preset_) return;
    preset_ = preset;
    ++generation_;  // pictures of notes made before are of other arrows
    loadPresetSkin();
}

bool PsychUi::presetArrows() const {
    return preset_ != notecolor::kNormal && active_ && notes_.id && !template_ && !pixel_ && !dirFrames_[3].note.empty() &&
           !dirFrames_[3].idle.empty();
}

void PsychUi::loadPresetSkin() {
    const int k = preset_ == notecolor::kGrayscale ? 0 : preset_ == notecolor::kCharacter ? 1 : -1;
    if (k < 0 || presetTried_[k] || presetPng_[k].empty() || !notes_.id) return;
    presetTried_[k] = true;  // once: a missing or broken one is not looked for again
    ExtraSkin& s = presetSkin_[k];
    // Its right arrow, receptor and hold are what the preset draws.
    if (readSkin(presetPng_[k], s) && (s.dirs[3].note.empty() || s.dirs[3].idle.empty())) unloadTex(s.tex);
    s.tmpl = false;  // pictures of their own (NOTE_assets_colored's pure red is no colour template)
}

const PsychUi::ExtraSkin* PsychUi::presetSkin() const {
    const int k = preset_ == notecolor::kGrayscale ? 0 : preset_ == notecolor::kCharacter ? 1 : -1;
    return k >= 0 && presetSkin_[k].tex.id ? &presetSkin_[k] : nullptr;
}

PsychUi::Pics PsychUi::picsOf(int skin, int dir) const {
    Pics p;
    p.df = dirsOf(skin, dir);
    if (!p.df) return p;
    if (skin < 0 && presetArrows()) {
        // JS Engine 0.6.3: the receptors are the right one turned (left
        // 180, down 90, up 270 degrees) and the notes copy their angle.
        static constexpr float kTurn[4] = {180.0f, 90.0f, 270.0f, 0.0f};
        p.turn = kTurn[dir];
        if (const ExtraSkin* ps = presetSkin()) {
            p.df = &ps->dirs[3];
            p.tex = &ps->tex;
            return p;
        }
        p.df = &dirFrames_[3];
    }
    p.tex = &texOf(skin);
    p.tmpl = tmplOf(skin);
    return p;
}

void PsychUi::clearExtraSkins() {
    for (ExtraSkin& s : extra_) unloadTex(s.tex);
    extra_.clear();
    ++extraEpoch_;
}

bool PsychUi::skinTemplate(int skin) const {
    if (skin < 0) return active_ && template_;
    return size_t(skin) < extra_.size() && extra_[size_t(skin)].tmpl;
}

bool PsychUi::hasPiece(int skin, int dir, int what) const {
    const DirFrames* d = picsOf(skin, dir).df;
    if (!d) return false;
    if (what == 0) return !d->note.empty();
    if (what == 1) return !d->idle.empty();
    return !d->piece.empty() && !d->end.empty() && !d->note.empty();
}

const PsychUi::DirFrames* PsychUi::dirsOf(int skin, int dir) const {
    if (dir < 0 || dir > 3) return nullptr;
    if (skin < 0) return active_ && notes_.id ? &dirFrames_[dir] : nullptr;
    if (size_t(skin) >= extra_.size() || !extra_[size_t(skin)].tex.id) return nullptr;
    return &extra_[size_t(skin)].dirs[dir];
}

// One width for the whole skin, as Psych scales every strum and note by the
// same 0.7: the widest receptor of the four. Each direction measured by its
// own frame made a skin's narrower arrows bigger than its wide ones (the
// "future" skin's up and down 11% bigger than left and right, #104), and its
// notes the size of its receptors whatever their pictures. Another skin is
// measured by the interface's own when there is one (its pictures keep their
// size next to it, as in Psych).
float PsychUi::refWidth(int skin, float own) const {
    const DirFrames* d = active_ && notes_.id ? dirFrames_
                         : skin >= 0 && size_t(skin) < extra_.size() && extra_[size_t(skin)].tex.id ? extra_[size_t(skin)].dirs
                                                                                                    : nullptr;
    if (d) {
        float widest = 0;
        for (int k = 0; k < 4; ++k) {
            const std::vector<Frame>& v = !d[k].idle.empty() ? d[k].idle : d[k].note;
            if (!v.empty()) widest = std::max(widest, v[0].fw);
        }
        if (widest > 0) return widest;
    }
    return std::max(1.0f, own);
}

bool PsychUi::loadExtraShaders() const {
    if (extraShaders_) return colourShader_.id != 0;
    extraShaders_ = true;
    colourShader_ = gfx::loadFragmentShader(kPaletteBody);
    swapShader_ = gfx::loadFragmentShader(kSwapBody);
    swapTintShader_ = gfx::loadFragmentShader(kSwapTintBody);
    colouredShader_ = gfx::loadFragmentShader(kColouredBody);
    const char* names[3] = {"r", "g", "b"};
    for (int k = 0; k < 3; ++k) colourLoc_[k] = colourShader_.id ? GetShaderLocation(colourShader_, names[k]) : -1;
    swapLoc_ = swapShader_.id ? GetShaderLocation(swapShader_, "hsb") : -1;
    swapTintLoc_ = swapTintShader_.id ? GetShaderLocation(swapTintShader_, "own") : -1;
    colouredLoc_ = colouredShader_.id ? GetShaderLocation(colouredShader_, "mainCol") : -1;
    return colourShader_.id != 0;
}

void PsychUi::beginColours(const uint32_t c[3]) const {
    if (!loadExtraShaders()) return;
    BeginShaderMode(colourShader_);
    for (int k = 0; k < 3; ++k) {
        const float v[3] = {float((c[k] >> 16) & 255) / 255.0f, float((c[k] >> 8) & 255) / 255.0f, float(c[k] & 255) / 255.0f};
        if (colourLoc_[k] >= 0) SetShaderValue(colourShader_, colourLoc_[k], v, SHADER_UNIFORM_VEC3);
    }
}

void PsychUi::beginSwap(const float hsb[3]) const {
    loadExtraShaders();
    if (!swapShader_.id) return;
    BeginShaderMode(swapShader_);
    if (swapLoc_ >= 0) SetShaderValue(swapShader_, swapLoc_, hsb, SHADER_UNIFORM_VEC3);
}

void PsychUi::endColours() const { EndShaderMode(); }

void PsychUi::unloadNotes() {
    ++generation_;
    unloadTex(notes_);
    for (Shader* sh : {&paletteShader_, &tintShader_, &quantShader_}) {
        if (sh->id && sh->id != rlGetShaderIdDefault() && IsWindowReady()) UnloadShader(*sh);
        *sh = Shader{};
    }
    template_ = false;
    notePath_.clear();
    atlas_.clear();
    for (DirFrames& df : dirFrames_) df = DirFrames{};
    for (int k = 0; k < 2; ++k) {
        unloadTex(presetSkin_[k].tex);
        presetSkin_[k] = ExtraSkin{};
        presetTried_[k] = false;
        presetPng_[k].clear();
    }
}

bool PsychUi::changeNoteSkin(const std::string& skin) {
    setNoteSkin(skin);
    if (!active_) return false;
    unloadNotes();
    scene::Files f;
    f.setRoots(roots_);
    const bool ok = loadNotes(f);
    if (notes_.id && !smooth_) SetTextureFilter(notes_, TEXTURE_FILTER_POINT);
    return ok;
}

// Psych's pixel notes as a Sparrow atlas the rest of the interface reads:
// NOTE_assets.png's grid (4 x 5: receptors, notes, pressed, two confirm
// rows - Psych's StrumNote and Note frames) over ENDS.png's (4 x 2: hold
// pieces, hold ends), with the frame names an XML skin has.
static std::string makePixelAtlas(const std::string& notes, const std::string& ends, const std::string& cacheDir) {
    Image a = LoadImage(notes.c_str());
    Image b = LoadImage(ends.c_str());
    std::string out;
    if (a.data && b.data && a.width >= 4 && a.height >= 5 && b.width >= 4 && b.height >= 2) {
        ImageFormat(&a, PIXELFORMAT_UNCOMPRESSED_R8G8B8A8);
        ImageFormat(&b, PIXELFORMAT_UNCOMPRESSED_R8G8B8A8);
        Image c = GenImageColor(std::max(a.width, b.width), a.height + b.height, BLANK);
        ImageDraw(&c, a, {0, 0, float(a.width), float(a.height)}, {0, 0, float(a.width), float(a.height)}, WHITE);
        ImageDraw(&c, b, {0, 0, float(b.width), float(b.height)}, {0, float(a.height), float(b.width), float(b.height)}, WHITE);
        const int cw = a.width / 4, ch = a.height / 5, ew = b.width / 4, eh = b.height / 2;
        std::string xml = "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n<TextureAtlas imagePath=\"pixel-notes.png\">\n";
        auto add = [&](const std::string& name, int x, int y, int w, int h) {
            xml += TextFormat("  <SubTexture name=\"%s\" x=\"%d\" y=\"%d\" width=\"%d\" height=\"%d\"/>\n", name.c_str(), x, y, w, h);
        };
        auto cell = [&](const std::string& name, int i) { add(name, (i % 4) * cw, (i / 4) * ch, cw, ch); };
        for (int d = 0; d < 4; ++d) {
            cell(std::string(kArrows[d]) + "0000", d);
            cell(std::string(kColors[d]) + "0000", 4 + d);
            cell(std::string(kDirs[d]) + " press0000", 4 + d);
            cell(std::string(kDirs[d]) + " press0001", 8 + d);
            cell(std::string(kDirs[d]) + " confirm0000", 12 + d);
            cell(std::string(kDirs[d]) + " confirm0001", 16 + d);
            add(std::string(kColors[d]) + " hold piece0000", d * ew, a.height, ew, eh);
            add(std::string(kColors[d]) + " hold end0000", d * ew, a.height + eh, ew, eh);
        }
        xml += "</TextureAtlas>\n";
        std::error_code ec;
        std::filesystem::create_directories(std::filesystem::path(std::u8string(cacheDir.begin(), cacheDir.end())), ec);
        std::string dir = cacheDir;
        if (!dir.empty() && dir.back() != '/' && dir.back() != '\\') dir += '/';
        const std::string png = dir + "pixel-notes.png";
        std::ofstream x(std::filesystem::path(std::u8string((dir + "pixel-notes.xml").begin(), (dir + "pixel-notes.xml").end())),
                        std::ios::binary);
        x << xml;
        if (x.good() && ExportImage(c, png.c_str())) out = png;
        UnloadImage(c);
    }
    if (a.data) UnloadImage(a);
    if (b.data) UnloadImage(b);
    return out;
}

bool PsychUi::usePixelNotes(bool on, const std::string& cacheDir) {
    if (!active_ || on == pixel_) return pixel_;
    std::string png;
    if (on) {
        scene::Files f;
        f.setRoots(roots_);
        // Psych 0.7's colour template first, then 0.6's picture.
        const std::string notes =
            f.findFirst({"images/pixelUI/noteSkins/NOTE_assets.png", "images/pixelUI/NOTE_assets.png"}, ownRoots_);
        const std::string ends = notes.empty() ? std::string() : notes.substr(0, notes.size() - 4) + "ENDS.png";
        if (!ends.empty() && vfs::isFile(ends)) png = makePixelAtlas(notes, ends, cacheDir);
        if (png.empty()) return false;
    }
    pixel_ = on;
    pixelPng_ = png;
    unloadNotes();
    scene::Files f;
    f.setRoots(roots_);
    const bool ok = loadNotes(f);
    if (notes_.id) SetTextureFilter(notes_, pixel_ || !smooth_ ? TEXTURE_FILTER_POINT : TEXTURE_FILTER_BILINEAR);
    if (!ok && pixel_) {  // not readable after all: the usual notes
        pixel_ = false;
        pixelPng_.clear();
        unloadNotes();
        loadNotes(f);
        if (notes_.id && !smooth_) SetTextureFilter(notes_, TEXTURE_FILTER_POINT);
    }
    return pixel_;
}

void PsychUi::unload() {
    unloadNotes();
    clearExtraSkins();
    for (Shader* sh : {&colourShader_, &swapShader_, &swapTintShader_, &colouredShader_}) {
        if (sh->id && sh->id != rlGetShaderIdDefault() && IsWindowReady()) UnloadShader(*sh);
        *sh = Shader{};
    }
    extraShaders_ = false;
    for (Texture2D& t : ratings_) unloadTex(t);
    for (Texture2D& t : nums_) unloadTex(t);
    unloadTex(popAtlas_);
    commaRef_ = 0;
    for (Texture2D& t : count_) unloadTex(t);
    unloadTex(bar_);
    unloadTex(timeBar_);
    unloadTex(alphabet_);
    letters_.clear();
    letterKnown_.fill(false);
    pauseMusic_.clear();
    teaTime_.clear();
    fontScale_ = fontAscent_ = 1.0f;
    barOnTop_ = timeOnTop_ = true;
    if (font_.texture.id && IsWindowReady()) UnloadFont(font_);
    font_ = Font{};
    roots_.clear();
    sounds_.clear();
    menuMusic_.clear();
    active_ = false;
}

void PsychUi::applySounds() const {
    sfxClearOverrides();
    if (!active_) return;
    for (const auto& [id, path] : sounds_) sfxOverride(Sfx(id), path);
}

// Frames named exactly prefix + number, in order ("purple0000"...).
std::vector<PsychUi::Frame> PsychUi::frames(const AtlasList& atlas, const std::string& prefix) {
    std::vector<std::pair<int, Frame>> found;
    for (const auto& [name, fr] : atlas) {
        if (name.size() <= prefix.size() || name.compare(0, prefix.size(), prefix) != 0) continue;
        const std::string rest = name.substr(prefix.size());
        if (!std::all_of(rest.begin(), rest.end(), [](char c) { return std::isdigit((unsigned char)c); })) continue;
        found.push_back({std::atoi(rest.c_str()), fr});
    }
    std::sort(found.begin(), found.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    std::vector<Frame> out;
    for (auto& p : found) out.push_back(p.second);
    return out;
}

Color PsychUi::tintOf(float alpha, uint32_t rgb, bool tmpl) const {
    if (rgb > 0xFFFFFFu || !(tmpl || swapTint_)) return gfx::fade(WHITE, alpha);
    return Color{(unsigned char)(rgb >> 16), (unsigned char)(rgb >> 8), (unsigned char)rgb,
                 (unsigned char)std::lround(255.0f * std::clamp(alpha, 0.0f, 1.0f))};
}

bool PsychUi::drawFrame(const Texture2D& tex, bool tmpl, const Frame& f, Vector2 c, float scale, float alpha, float angle,
                        bool flipY, uint32_t rgb) const {
    if (!tex.id) return false;
    // The untrimmed frame is centred on c; the stored part sits inside it.
    const float w = f.rotated ? f.src.height : f.src.width, h = f.rotated ? f.src.width : f.src.height;
    const float ox = (-f.fx + w * 0.5f - f.fw * 0.5f) * scale, oy = (-f.fy + h * 0.5f - f.fh * 0.5f) * scale;
    const float rad = angle * DEG2RAD;
    const Vector2 center{c.x + ox * std::cos(rad) - oy * std::sin(rad), c.y + ox * std::sin(rad) + oy * std::cos(rad)};
    Rectangle src = f.src;
    if (flipY) src.height = -src.height;
    const Color tint = tintOf(alpha, rgb, tmpl);
    if (f.rotated) {
        const Rectangle dst{center.x, center.y, f.src.width * scale, f.src.height * scale};
        DrawTexturePro(tex, src, dst, {dst.width * 0.5f, dst.height * 0.5f}, angle - 90.0f, tint);
    } else {
        const Rectangle dst{center.x, center.y, w * scale, h * scale};
        DrawTexturePro(tex, src, dst, {dst.width * 0.5f, dst.height * 0.5f}, angle, tint);
    }
    return true;
}

void PsychUi::beginDir(int dir) const {
    if (!active_ || dir < 0 || dir > 3) return;
    if (template_) {
        BeginShaderMode(paletteShader_);
        const int locs[3] = {locR_, locG_, locB_};
        for (int k = 0; k < 3; ++k) {
            const unsigned c = palette_[dir][k];
            const float v[3] = {float((c >> 16) & 255) / 255.0f, float((c >> 8) & 255) / 255.0f, float(c & 255) / 255.0f};
            if (locs[k] >= 0) SetShaderValue(paletteShader_, locs[k], v, SHADER_UNIFORM_VEC3);
        }
        laneShader_ = true;
        return;
    }
    // Colours of its own: shifted by 0.6.3's Note Colors, as its colour
    // swap does (issue #150); nothing to do while unshifted, nor under a
    // preset (its red arrow as it is: JS Engine 0.6.3's pressed receptor).
    if (presetArrows()) return;
    const float* hsb = arrowHsv_[dir];
    if ((hsb[0] == 0.0f && hsb[1] == 0.0f && hsb[2] == 0.0f) || !loadExtraShaders() || !swapShader_.id) return;
    BeginShaderMode(swapShader_);
    if (swapLoc_ >= 0) SetShaderValue(swapShader_, swapLoc_, hsb, SHADER_UNIFORM_VEC3);
    laneShader_ = true;
}

void PsychUi::beginTinted(int dir) const {
    if (!active_) return;
    if (template_) {
        laneShader_ = true;
        if (!quantOn_ || !quantShader_.id) {
            BeginShaderMode(tintShader_);
            return;
        }
        BeginShaderMode(quantShader_);
        if (!quantSent_) {  // the uniforms stay in the program until they change
            for (int k = 0; k < 3; ++k)
                if (quantLoc_[k] >= 0) SetShaderValueV(quantShader_, quantLoc_[k], quantRgb_[k], SHADER_UNIFORM_VEC3, 20);
            quantSent_ = true;
        }
        return;
    }
    // Colours of its own: each note's colour (the vertex's) reached from
    // the direction's own arrow colour by 0.6.3's colour swap.
    if (dir < 0 || dir > 3 || !loadExtraShaders()) return;
    if (presetArrows()) {
        // Psych 0.6.3's presets (issue #174): every lane is the red arrow.
        // Grayscale and Char-Based as JS Engine's ColoredNoteShader (its own
        // GRAY_NOTE_assets drawn as it is); the others swapped from red.
        const ExtraSkin* ps = presetSkin();
        if (preset_ == notecolor::kGrayscale && ps) return;
        if (preset_ == notecolor::kGrayscale || preset_ == notecolor::kCharacter) {
            if (!colouredShader_.id) return;
            const uint32_t m = ps ? 0xFF0000u : kArrowOwn[3];
            const float mainCol[3] = {float((m >> 16) & 255) / 255.0f, float((m >> 8) & 255) / 255.0f, float(m & 255) / 255.0f};
            BeginShaderMode(colouredShader_);
            if (colouredLoc_ >= 0) SetShaderValue(colouredShader_, colouredLoc_, mainCol, SHADER_UNIFORM_VEC3);
            laneShader_ = swapTint_ = true;
            return;
        }
        dir = 3;
    }
    if (!swapTintShader_.id) return;
    float own[3];
    hsvOf(kArrowOwn[dir], own);
    BeginShaderMode(swapTintShader_);
    if (swapTintLoc_ >= 0) SetShaderValue(swapTintShader_, swapTintLoc_, own, SHADER_UNIFORM_VEC3);
    laneShader_ = swapTint_ = true;
}

void PsychUi::endDir() const {
    if (!laneShader_) return;
    EndShaderMode();
    laneShader_ = swapTint_ = false;
}

bool PsychUi::fixedSkinShaded(bool preset) const {
    if (!active_ || template_ || !notes_.id) return false;
    if (preset) return true;
    for (int d = 0; d < 4; ++d)
        if (arrowHsv_[d][0] != 0.0f || arrowHsv_[d][1] != 0.0f || arrowHsv_[d][2] != 0.0f) return true;
    return false;
}

bool PsychUi::note(int dir, Vector2 c, float size, float alpha, float angle, uint32_t rgb, int skin) const {
    const Pics p = picsOf(skin, dir);
    if (!p.df || p.df->note.empty()) return false;
    const Frame& f = p.df->note[0];
    return drawFrame(*p.tex, p.tmpl, f, c, size / refWidth(skin, f.fw), alpha, angle + p.turn, false, rgb);
}

bool PsychUi::noteSprite(int dir, Vector2 pos, float scale, float alpha) const {
    const DirFrames* df = dirsOf(-1, dir);
    if (!df || df->note.empty()) return false;
    const Frame& f = df->note[0];
    return drawFrame(texOf(-1), tmplOf(-1), f, {pos.x + f.fw * 0.5f, pos.y + f.fh * 0.5f}, scale, alpha, 0, false);
}

Vector2 PsychUi::noteExtent(int dir, float size, int skin) const {
    const Pics p = picsOf(skin, dir);
    if (!p.df || p.df->note.empty()) return {0, 0};
    // As drawFrame places it: the stored part, moved by its trim offsets.
    const Frame& f = p.df->note[0];
    const float scale = size / refWidth(skin, f.fw);
    const float w = f.rotated ? f.src.height : f.src.width, h = f.rotated ? f.src.width : f.src.height;
    const float ox = (-f.fx + w * 0.5f - f.fw * 0.5f) * scale, oy = (-f.fy + h * 0.5f - f.fh * 0.5f) * scale;
    const Vector2 e{2.0f * (std::fabs(ox) + w * scale * 0.5f), 2.0f * (std::fabs(oy) + h * scale * 0.5f)};
    return p.turn == 90.0f || p.turn == 270.0f ? Vector2{e.y, e.x} : e;  // the red arrow turned up or down
}

float PsychUi::strumReach(int dir, float size, int skin) const {
    const DirFrames* df = picsOf(skin, dir).df;
    if (!df || df->idle.empty()) return 0;
    const float scale = size / refWidth(skin, df->idle[0].fw);
    float reach = 0;
    auto take = [&](const Frame& f) {
        // As drawFrame places it: the stored part, moved by its trim offsets.
        const float w = f.rotated ? f.src.height : f.src.width, h = f.rotated ? f.src.width : f.src.height;
        const float ox = (-f.fx + w * 0.5f - f.fw * 0.5f) * scale, oy = (-f.fy + h * 0.5f - f.fh * 0.5f) * scale;
        reach = std::max(reach, std::sqrt(ox * ox + oy * oy) + 0.5f * scale * std::sqrt(w * w + h * h));
    };
    take(df->idle[0]);
    if (!df->press.empty()) take(df->press[0]);
    for (const Frame& f : df->confirm) take(f);
    return reach;
}

double PsychUi::confirmSeconds(int dir) const {
    if (!active_ || dir < 0 || dir > 3) return 0;
    const DirFrames* df = picsOf(-1, dir).df;
    return df ? double(df->confirm.size()) / 24.0 : 0.0;
}

bool PsychUi::strum(int dir, Vector2 c, float size, int state, float alpha, float angle0, double t, uint32_t rgb, int skin) const {
    const Pics p = picsOf(skin, dir);
    if (!p.df || p.df->idle.empty()) return false;
    const DirFrames& df = *p.df;
    const Texture2D& tex = *p.tex;
    const bool tmpl = p.tmpl;
    const float angle = angle0 + p.turn;
    const float scale = size / refWidth(skin, df.idle[0].fw);
    if (state == 2) {  // as Psych: 24 frames a second from the hit, then the last one held
        const std::vector<Frame>& hit = df.confirm;
        if (!hit.empty())
            return drawFrame(tex, tmpl, hit[size_t(std::clamp(int(std::max(0.0, t) * 24.0), 0, int(hit.size()) - 1))], c, scale, alpha,
                             angle, false, rgb);
    } else if (state == 1) {
        if (!df.press.empty()) return drawFrame(tex, tmpl, df.press[0], c, scale, alpha, angle, false, rgb);
    }
    return drawFrame(tex, tmpl, df.idle[0], c, scale, alpha, angle);
}

bool PsychUi::hold(int dir, float x, float y0, float y1, float width, float alpha, uint32_t rgb, bool cap, int skin) const {
    const Pics pics = picsOf(skin, dir);  // a preset's red hold is not turned (JS Engine's copyAngle is off)
    const DirFrames* df = pics.df;
    if (!df || y0 == y1) return false;
    const std::vector<Frame>& piece = df->piece;
    const std::vector<Frame>& end = df->end;
    const std::vector<Frame>& noteFr = df->note;
    if (piece.empty() || end.empty() || noteFr.empty()) return false;
    const Texture2D& tex = *pics.tex;  // this skin's picture
    const float scale = (width / 0.3f) / refWidth(skin, noteFr[0].fw);  // callers pass 0.3 x the note size
    const Frame& p = piece[0];
    const Frame& e = end[0];
    const float pw = p.src.width * scale, eh = e.src.height * scale;
    const bool down = y1 > y0;
    const float len = std::fabs(y1 - y0);
    const float capStart = down ? y1 - std::min(eh, len) : y1 + std::min(eh, len);
    const Color tint = tintOf(alpha * holdAlpha, rgb, pics.tmpl);
    if (!cap) {
        // A piece of a hold: the body alone, from the middle of the piece's
        // picture (its top and bottom rows, filtered with the atlas around
        // them, would show a seam between pieces).
        Rectangle mid = p.src;
        mid.y += mid.height * 0.25f;
        mid.height *= 0.5f;
        if (len > 0.5f) DrawTexturePro(tex, mid, {x - pw * 0.5f, std::min(y0, y1), pw, len}, {0, 0}, 0, tint);
        return true;
    }
    // Body: the piece stretched from the note to the cap - its middle, as a
    // piece's, so a Rainbow hold's last piece meets the one before it without
    // a seam (issue #156).
    const float bodyLen = std::max(0.0f, len - eh);
    if (bodyLen > 0.5f) {
        // The two pictures share their edge exactly: no line between them,
        // and none doubled where holds are see-through (#104: the end never
        // comes apart from the hold).
        const float top = down ? y0 : capStart;
        Rectangle mid = p.src;
        mid.y += mid.height * 0.25f;
        mid.height *= 0.5f;
        DrawTexturePro(tex, mid, {x - pw * 0.5f, top, pw, bodyLen}, {0, 0}, 0, tint);
    }
    // Cap (flipped when the notes come from below).
    Rectangle src = e.src;
    if (!down) src.height = -src.height;
    const float ch = std::min(eh, len);
    DrawTexturePro(tex, src, {x - e.src.width * scale * 0.5f, down ? capStart : y1, e.src.width * scale, ch}, {0, 0}, 0, tint);
    return true;
}

float PsychUi::holdEndLength(int dir, float width, int skin) const {
    const DirFrames* df = picsOf(skin, dir).df;
    if (!df || df->piece.empty() || df->end.empty() || df->note.empty()) return 0.0f;
    const float scale = (width / 0.3f) / refWidth(skin, df->note[0].fw);
    return df->end[0].src.height * scale;
}

bool PsychUi::rating(int which, Vector2 c, float scale, float alpha) const {
    if (!active_ || which < 0 || which >= kRatingPics || !ratings_[which].id) return false;
    const Texture2D& t = ratings_[which];
    const float w = t.width * scale, h = t.height * scale;
    DrawTexturePro(t, {0, 0, float(t.width), float(t.height)}, {c.x - w * 0.5f, c.y - h * 0.5f, w, h}, {0, 0}, 0, gfx::fade(WHITE, alpha));
    return true;
}

bool PsychUi::combo(long long value, Vector2 c, float scale, float alpha) const {
    if (!active_ || !nums_[0].id) return false;
    std::string digits = std::to_string(std::max(0LL, value));
    while (digits.size() < 3) digits = "0" + digits;  // Psych shows at least three digits
    // Many digits (spam charts) shrink to stay within 900 pixels.
    if (43.0f * scale / 0.5f * float(digits.size()) > 900.0f) scale = 900.0f * 0.5f / (43.0f * float(digits.size()));
    const float step = 43.0f * scale / 0.5f;
    float x = c.x - step * float(digits.size() - 1) * 0.5f;
    for (char d : digits) {
        const Texture2D& t = nums_[d - '0'];
        if (t.id) {
            const float w = t.width * scale, h = t.height * scale;
            DrawTexturePro(t, {0, 0, float(t.width), float(t.height)}, {x - w * 0.5f, c.y - h * 0.5f, w, h}, {0, 0}, 0,
                           gfx::fade(WHITE, alpha));
        }
        x += step;
    }
    return true;
}

Vector2 PsychUi::ratingSize(int which) const {
    if (which < 0 || which >= kRatingPics || !ratings_[which].id) return {0, 0};
    return {float(ratings_[which].width), float(ratings_[which].height)};
}

Vector2 PsychUi::numSize(int digit) const {
    if (digit < 0 || digit > 9 || !nums_[digit].id) return {0, 0};
    return {float(nums_[digit].width), float(nums_[digit].height)};
}

static void drawAt(const Texture2D& t, float x, float y, float scale, float alpha) {
    DrawTexturePro(t, {0, 0, float(t.width), float(t.height)}, {x, y, t.width * scale, t.height * scale}, {0, 0}, 0,
                   gfx::fade(WHITE, alpha));
}

// A piece of the popups' texture, its top left at (x, y).
static void drawPiece(const Texture2D& atlas, const Rectangle& src, float x, float y, float scale, float alpha) {
    DrawTexturePro(atlas, src, {x, y, src.width * scale, src.height * scale}, {0, 0}, 0, gfx::fade(WHITE, alpha));
}

bool PsychUi::ratingAt(int which, float x, float y, float scale, float alpha) const {
    if (!active_ || which < 0 || which >= kRatingPics || !ratings_[which].id) return false;
    if (popAtlas_.id && ratingSrc_[which].width > 0) drawPiece(popAtlas_, ratingSrc_[which], x, y, scale, alpha);
    else drawAt(ratings_[which], x, y, scale, alpha);
    return true;
}

bool PsychUi::numAt(int digit, float x, float y, float scale, float alpha) const {
    if (!active_ || digit < 0 || digit > 9 || !nums_[digit].id) return false;
    if (popAtlas_.id && numSrc_[digit].width > 0) drawPiece(popAtlas_, numSrc_[digit], x, y, scale, alpha);
    else drawAt(nums_[digit], x, y, scale, alpha);
    return true;
}

namespace {
// H-Slice+JS's comma between combo digits, `h` pixels tall (the digits'
// height): a rounded drop on their baseline and a tail going down to the
// left, white with a black outline (the shape again, around it, eight ways).
// Whether a point is in the shape moved by (dx, dy); (x, y) the point
// commaAt is given.
struct CommaShape {
    float b, o, bx, by;
    explicit CommaShape(float h) : b(h * 0.22f), o(std::max(1.5f, h * 0.065f)), bx(3.0f), by(h * 0.86f - h * 0.22f) {}
    bool in(float px, float py, float dx, float dy) const {
        const float x = bx + dx, y = by + dy, r = b * 0.45f * 0.5f;  // raylib's roundness 0.45 of the side
        const float cx = std::clamp(px, x + r, x + b - r), cy = std::clamp(py, y + r, y + b - r);
        if ((px - cx) * (px - cx) + (py - cy) * (py - cy) <= r * r) return true;
        const Vector2 a{x + b * 0.30f, y + b * 0.70f}, q{x + b, y + b * 0.70f}, t{x - b * 0.20f, y + b * 1.75f};
        auto side = [&](Vector2 u, Vector2 v) { return (v.x - u.x) * (py - u.y) - (v.y - u.y) * (px - u.x); };
        const float s1 = side(a, t), s2 = side(t, q), s3 = side(q, a);
        return (s1 >= 0 && s2 >= 0 && s3 >= 0) || (s1 <= 0 && s2 <= 0 && s3 <= 0);
    }
};
constexpr float kCommaDirs[8][2] = {{1, 0}, {0.707f, 0.707f}, {0, 1}, {-0.707f, 0.707f}, {-1, 0}, {-0.707f, -0.707f}, {0, -1}, {0.707f, -0.707f}};

// The comma as a picture (4 x 4 samples a pixel); `off`: its top left from commaAt's point.
Image commaImage(float h, Vector2& off) {
    const CommaShape sh(h);
    const float x0 = sh.bx - sh.b * 0.20f - sh.o - 1.0f, x1 = sh.bx + sh.b + sh.o + 1.0f;
    const float y0 = sh.by - sh.o - 1.0f, y1 = sh.by + sh.b * 1.75f + sh.o + 1.0f;
    const int w = std::max(1, int(std::ceil(x1 - x0))), hh = std::max(1, int(std::ceil(y1 - y0)));
    off = {x0, y0};
    Image img = GenImageColor(w, hh, BLANK);
    auto* px = static_cast<Color*>(img.data);
    for (int j = 0; j < hh; ++j)
        for (int i = 0; i < w; ++i) {
            int white = 0, black = 0;
            for (int sy = 0; sy < 4; ++sy)
                for (int sx = 0; sx < 4; ++sx) {
                    const float qx = x0 + float(i) + (float(sx) + 0.5f) * 0.25f, qy = y0 + float(j) + (float(sy) + 0.5f) * 0.25f;
                    if (sh.in(qx, qy, 0, 0)) {
                        ++white;
                        continue;
                    }
                    for (const auto& d : kCommaDirs)
                        if (sh.in(qx, qy, d[0] * sh.o, d[1] * sh.o)) {
                            ++black;
                            break;
                        }
                }
            if (white + black == 0) continue;
            const unsigned char v = (unsigned char)(255 * white / (white + black));
            px[j * w + i] = Color{v, v, v, (unsigned char)(255 * (white + black) / 16)};
        }
    return img;
}
}  // namespace

void PsychUi::buildPopupAtlas(Image (&ratings)[kRatingPics], Image (&nums)[10]) {
    unloadTex(popAtlas_);
    commaRef_ = 0;
    struct Piece {
        Image img{};
        Rectangle* src = nullptr;
    };
    std::vector<Piece> pieces;
    // Made of the pictures as loaded (grey ones made colour), each given up.
    auto take = [&](Image& img, const Texture2D& t, Rectangle* src) {
        *src = Rectangle{};
        if (!img.data || !t.id) {
            if (img.data) UnloadImage(img);
            img = Image{};
            return;
        }
        ImageFormat(&img, PIXELFORMAT_UNCOMPRESSED_R8G8B8A8);
        pieces.push_back({img, src});
        img = Image{};
    };
    for (int i = 0; i < kRatingPics; ++i) take(ratings[i], ratings_[i], &ratingSrc_[i]);
    for (int i = 0; i < 10; ++i) take(nums[i], nums_[i], &numSrc_[i]);
    commaSrc_ = Rectangle{};
    if (nums_[0].id) {
        commaRef_ = float(nums_[0].height);  // twice the size it is shown at (the digits at 50%)
        pieces.push_back({commaImage(commaRef_, commaOff_), &commaSrc_});
    }
    // Shelves, 2 pixels apart (bilinear filtering takes nothing of a neighbour).
    constexpr int kPad = 2;
    int width = 1024;
    for (const Piece& p : pieces) width = std::max(width, p.img.width + 2 * kPad);
    int x = kPad, y = kPad, shelf = 0;
    for (Piece& p : pieces) {
        if (x + p.img.width + kPad > width) {
            x = kPad;
            y += shelf + kPad;
            shelf = 0;
        }
        *p.src = Rectangle{float(x), float(y), float(p.img.width), float(p.img.height)};
        x += p.img.width + kPad;
        shelf = std::max(shelf, p.img.height);
    }
    const int height = y + shelf + kPad;
    if (!pieces.empty() && width <= 8192 && height <= 8192) {
        Image atlas = GenImageColor(width, height, BLANK);
        auto* dst = static_cast<Color*>(atlas.data);
        for (const Piece& p : pieces) {
            const auto* src = static_cast<const Color*>(p.img.data);
            for (int j = 0; j < p.img.height; ++j)
                std::memcpy(dst + size_t(p.src->y + float(j)) * size_t(width) + size_t(p.src->x), src + size_t(j) * size_t(p.img.width),
                            size_t(p.img.width) * sizeof(Color));
        }
        popAtlas_ = LoadTextureFromImage(atlas);
        UnloadImage(atlas);
        if (popAtlas_.id) SetTextureFilter(popAtlas_, smooth_ ? TEXTURE_FILTER_BILINEAR : TEXTURE_FILTER_POINT);
    }
    for (Piece& p : pieces) UnloadImage(p.img);
    if (!popAtlas_.id) {
        for (Rectangle& r : ratingSrc_) r = Rectangle{};
        for (Rectangle& r : numSrc_) r = Rectangle{};
        commaSrc_ = Rectangle{};
        commaRef_ = 0;
    }
}

void PsychUi::commaAt(float x, float y, float h, float alpha) const {
    if (h <= 0 || alpha <= 0) return;
    if (popAtlas_.id && commaRef_ > 0 && commaSrc_.width > 0) {
        const float k = h / commaRef_;
        DrawTexturePro(popAtlas_, commaSrc_, {x + commaOff_.x * k, y + commaOff_.y * k, commaSrc_.width * k, commaSrc_.height * k},
                       {0, 0}, 0, gfx::fade(WHITE, alpha));
        return;
    }
    // A rounded drop on the digits' baseline and a tail going down to the
    // left, white with a black outline, as H-Slice+JS's comma between its
    // combo numbers.
    const float b = h * 0.22f;                  // the drop's side
    const float o = std::max(1.5f, h * 0.065f);  // the outline
    const float bx = x + 3.0f, by = y + h * 0.86f - b;
    const auto shape = [&](float dx, float dy, Color c) {
        DrawRectangleRounded({bx + dx, by + dy, b, b}, 0.45f, 4, c);
        const Vector2 a{bx + dx + b * 0.30f, by + dy + b * 0.70f}, r{bx + dx + b, by + dy + b * 0.70f},
            t{bx + dx - b * 0.20f, by + dy + b * 1.75f};
        DrawTriangle(a, t, r, c);
    };
    static constexpr float kDirs[8][2] = {{1, 0}, {0.707f, 0.707f}, {0, 1}, {-0.707f, 0.707f}, {-1, 0}, {-0.707f, -0.707f}, {0, -1}, {0.707f, -0.707f}};
    const Color k = gfx::fade(BLACK, alpha);
    for (const auto& d : kDirs) shape(d[0] * o, d[1] * o, k);  // the outline: the shape around it in black
    shape(0, 0, gfx::fade(WHITE, alpha));
}

std::string PsychUi::pauseMusic(int which) const {
    if (which <= 0) return {};
    if (which == 2) return teaTime_.empty() ? pauseMusic_ : teaTime_;
    return pauseMusic_.empty() ? teaTime_ : pauseMusic_;
}

bool PsychUi::countdown(int i, Vector2 c, float alpha) const {
    if (!active_ || i < 0 || i > 2 || !count_[i].id) return false;
    const Texture2D& t = count_[i];
    DrawTexturePro(t, {0, 0, float(t.width), float(t.height)}, {c.x - t.width * 0.5f, c.y - t.height * 0.5f, float(t.width), float(t.height)},
                   {0, 0}, 0, gfx::fade(WHITE, alpha));
    return true;
}

Vector2 PsychUi::healthBarSize() const {
    if (!active_ || !bar_.id) return {0, 0};
    return {float(bar_.width), float(bar_.height)};
}

// Psych's Bar: the left colour fills leftFrac of the bar, the right colour
// the rest; 0.7 draws healthBar.png over them, 0.6 under them.
bool PsychUi::healthBar(Rectangle frame, Color left, Color right, float leftFrac, float alpha, float frameAlpha,
                        const std::function<void(Rectangle, int, Color)>& fill) const {
    if (!active_ || !bar_.id) return false;
    if (frameAlpha < 0) frameAlpha = alpha;
    const float in = barInset();
    const Rectangle bar{frame.x + in, frame.y + in, frame.width - 2 * in, frame.height - 2 * in};
    const Rectangle src{0, 0, float(bar_.width), float(bar_.height)};
    if (!barOnTop_) DrawTexturePro(bar_, src, frame, {0, 0}, 0, gfx::fade(WHITE, frameAlpha));
    const float split = bar.width * std::clamp(leftFrac, 0.0f, 1.0f);
    const Rectangle l{bar.x, bar.y, split, bar.height}, r{bar.x + split, bar.y, bar.width - split, bar.height};
    if (fill) {
        fill(l, 0, left);
        fill(r, 1, right);
    } else {
        DrawRectangleRec(l, gfx::fade(left, alpha));
        DrawRectangleRec(r, gfx::fade(right, alpha));
    }
    if (barOnTop_) DrawTexturePro(bar_, src, frame, {0, 0}, 0, gfx::fade(WHITE, frameAlpha));
    return true;
}

Vector2 PsychUi::timeBarSize() const {
    return timeBar_.id ? Vector2{float(timeBar_.width), float(timeBar_.height)} : Vector2{400, 19};
}

bool PsychUi::timeBar(Rectangle frame, float frac, float alpha, float frameAlpha) const {
    if (!active_) return false;
    if (frameAlpha < 0) frameAlpha = alpha;
    // Psych: timeBar.png around a white filled part and a black empty part.
    const float in = timeOnTop_ ? 3.0f : 4.0f;
    const Rectangle bar{frame.x + in, frame.y + in, frame.width - 2 * in, frame.height - 2 * in};
    const Rectangle src{0, 0, float(timeBar_.width), float(timeBar_.height)};
    if (!timeOnTop_ || !timeBar_.id) {
        if (timeBar_.id) DrawTexturePro(timeBar_, src, frame, {0, 0}, 0, gfx::fade(WHITE, frameAlpha));
        else DrawRectangleRec(frame, gfx::fade(BLACK, frameAlpha));
    }
    const float fill = bar.width * std::clamp(frac, 0.0f, 1.0f);
    DrawRectangleRec({bar.x, bar.y, fill, bar.height}, gfx::fade(WHITE, alpha));
    DrawRectangleRec({bar.x + fill, bar.y, bar.width - fill, bar.height}, gfx::fade(BLACK, alpha));
    if (timeOnTop_ && timeBar_.id) DrawTexturePro(timeBar_, src, frame, {0, 0}, 0, gfx::fade(WHITE, frameAlpha));
    return true;
}

// FlxText: the text sits 2 pixels in from its box, and its OUTLINE border is
// the text drawn in black around itself, in rings a pixel apart (borderSize
// 2: rings at 1 and 2 pixels; 1.25: one ring at 1.25).
bool PsychUi::text(const std::string& s0, float x, float y, float size, Color c, int align, float border, Color edgeColour) const {
    if (!active_ || !font_.texture.id) return false;
    const std::string s(i18n::trText(s0));
    const float px = size * fontScale_;
    const float w = MeasureTextEx(font_, s.c_str(), px, 0).x;
    const float left = align == 0 ? x - w * 0.5f : align < 0 ? x + 2 : x - 2 - w;
    const float top = y + 2;
    if (border > 0) {
        const Color edge{edgeColour.r, edgeColour.g, edgeColour.b, (unsigned char)(int(edgeColour.a) * int(c.a) / 255)};
        const int rings = std::max(1, int(border));
        for (int r = 1; r <= rings; ++r) {
            const float d = border * float(r) / float(rings);
            for (const Vector2 o : {Vector2{-d, -d}, Vector2{0, -d}, Vector2{d, -d}, Vector2{d, 0}, Vector2{d, d}, Vector2{0, d},
                                    Vector2{-d, d}, Vector2{-d, 0}})
                DrawTextEx(font_, s.c_str(), {left + o.x, top + o.y}, px, 0, edge);
        }
    }
    DrawTextEx(font_, s.c_str(), {left, top}, px, 0, c);
    return true;
}

float PsychUi::textWidth(const std::string& s, float size) const {
    if (!font_.texture.id) return 0;
    return MeasureTextEx(font_, i18n::trText(s).c_str(), size * fontScale_, 0).x;
}

float PsychUi::lineHeight(float size) const { return size * fontScale_; }

// Alphabet's bold letters: "A bold0000" in the original game, "a bold
// instance 10000" in Psych 0.7 and later; symbols go by the character itself
// ("& bold") or by name ("question bold", "question mark bold"...).
const PsychUi::Frame* PsychUi::letter(char c, bool bold) const {
    const unsigned char u = (unsigned char)c;
    if (u >= letterOf_.size()) return findLetter(c, bold);
    auto& of = bold ? letterOf_ : normalOf_;
    auto& known = bold ? letterKnown_ : normalKnown_;
    if (!known[u]) {
        of[u] = findLetter(c, bold);
        known[u] = true;
    }
    return of[u];
}

// Plain letters: "a lowercase" and "A uppercase" (Psych 0.7 on; the original
// game: "A capital"), digits and symbols "<c> normal".
const PsychUi::Frame* PsychUi::findLetter(char c, bool bold) const {
    std::vector<std::string> wants;
    if ((unsigned char)c < 128 && !letterAnim_[(unsigned char)c].empty())
        wants.push_back(letterAnim_[(unsigned char)c] + (bold ? " bold" : " normal"));
    if (!bold) {
        if (std::isalpha((unsigned char)c)) {
            const char lo = char(std::tolower((unsigned char)c)), up = char(std::toupper((unsigned char)c));
            if (c == up) wants.insert(wants.end(), {std::string(1, up) + " uppercase", std::string(1, up) + " capital", std::string(1, lo) + " uppercase"});
            else wants.insert(wants.end(), {std::string(1, lo) + " lowercase", std::string(1, up) + " lowercase"});
        } else {
            wants.push_back(std::string(1, c) + " normal");
        }
    } else if (std::isalpha((unsigned char)c)) {
        wants.insert(wants.end(), {std::string(1, char(std::toupper((unsigned char)c))) + " bold",
                                   std::string(1, char(std::tolower((unsigned char)c))) + " bold"});
    } else if (std::isdigit((unsigned char)c)) {
        wants.push_back(std::string(1, c) + " bold");
    } else {
        static const std::pair<char, std::vector<const char*>> names[] = {
            {'?', {"question", "question mark"}}, {'!', {"exclamation", "exclamation point"}}, {'.', {"period"}},
            {',', {"comma"}}, {'\'', {"apostrophe"}}, {'"', {"quote"}}, {'-', {"dash"}}, {'&', {"amp"}},
            {'(', {"start parentheses"}}, {')', {"end parentheses"}}, {'/', {"forward slash"}}};
        wants.push_back(std::string(1, c) + " bold");
        for (const auto& [ch, list] : names)
            if (ch == c)
                for (const char* n : list) wants.push_back(std::string(n) + " bold");
    }
    if (!bold && !std::isalpha((unsigned char)c)) {
        static const std::pair<char, std::vector<const char*>> names[] = {
            {'?', {"question", "question mark"}}, {'!', {"exclamation", "exclamation point"}}, {'.', {"period"}},
            {',', {"comma"}}, {'\'', {"apostrophe"}}, {'"', {"quote"}}, {'-', {"dash"}}, {'&', {"amp"}},
            {'(', {"start parentheses"}}, {')', {"end parentheses"}}, {'/', {"forward slash"}}};
        for (const auto& [ch, list] : names)
            if (ch == c)
                for (const char* n : list) wants.push_back(std::string(n) + " normal");
    }
    for (const std::string& want : wants)
        for (const auto& [name, fr] : letters_) {
            if (name.size() <= want.size() || name.compare(0, want.size(), want) != 0) continue;
            const std::string rest = name.substr(want.size());
            const bool frameNo = std::all_of(rest.begin(), rest.end(), [](char d) { return std::isdigit((unsigned char)d); });
            if (frameNo || rest.rfind(" instance", 0) == 0) return &fr;
        }
    return nullptr;
}

float PsychUi::alphabet(const std::string& s, float x, float y, float height, float alpha) const {
    return drawLetters(s, x, y, height, alpha, true, true);
}

float PsychUi::alphabetNormal(const std::string& s, float x, float y, float height, float alpha) const {
    return drawLetters(s, x, y, height, alpha, false, true);
}

float PsychUi::alphabetLetterHeight(bool bold) const {
    if (!active_ || !alphabet_.id) return -1;
    const Frame* ref = letter('A', bold);
    if (!ref) ref = letter('A', true);
    return ref ? ref->fh : 70.0f;
}

float PsychUi::alphabetWidth(const std::string& s, float height, bool bold) const {
    return drawLetters(s, 0, 0, height, 1, bold, false);
}

float PsychUi::alphabet063(const std::string& s, float x, float y, float scale, float alpha) const {
    if (!active_ || !alphabet_.id) return -1;
    float pen = x;
    for (char c : s) {
        if (c == ' ' || c == '_') { pen += 28.0f * scale; continue; }
        const Frame* f = letter(c, true);
        if (!f) f = letter('?', true);
        if (!f) { pen += 28.0f * scale; continue; }
        // AlphaCharacter.allLetters' offsetsBold (y: up), as 0.6.3 has them.
        float oy = 0;
        switch (c) {
            case '&': oy = 2; break;
            case '(': case ')': oy = 5; break;
            case '+': oy = -12; break;
            case '-': oy = -30; break;
            case '<': case '>': case '?': oy = 4; break;
            case '!': oy = 10; break;
            case '.': oy = -44; break;
            default: break;
        }
        const float w = f->rotated ? f->src.height : f->src.width, h = f->rotated ? f->src.width : f->src.height;
        const float dx = pen - f->fx * scale, dy = y - oy * scale - f->fy * scale;
        if (f->rotated)
            DrawTexturePro(alphabet_, f->src, {dx + w * scale * 0.5f, dy + h * scale * 0.5f, f->src.width * scale, f->src.height * scale},
                           {f->src.width * scale * 0.5f, f->src.height * scale * 0.5f}, -90.0f, gfx::fade(WHITE, alpha));
        else
            DrawTexturePro(alphabet_, f->src, {dx, dy, w * scale, h * scale}, {0, 0}, 0, gfx::fade(WHITE, alpha));
        pen += f->fw * scale;
    }
    return pen - x;
}

// Latin letters with accents (a translation's) as Alphabet's letters without
// them - its sheet has the 26 letters alone: "Opções" draws as "Opcoes".
static std::string plainLetters(std::string_view s) {
    std::string o;
    o.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        const unsigned char c = (unsigned char)s[i];
        if (c < 0x80) { o += char(c); continue; }
        unsigned cp = 0;
        size_t n = 0;
        if ((c & 0xE0) == 0xC0) cp = c & 0x1F, n = 1;
        else if ((c & 0xF0) == 0xE0) cp = c & 0x0F, n = 2;
        else if ((c & 0xF8) == 0xF0) cp = c & 0x07, n = 3;
        for (size_t k = 0; k < n && i + 1 < s.size(); ++k) cp = cp << 6 | ((unsigned char)s[++i] & 0x3F);
        static const char* const latin1 =  // U+00C0 to U+00FF
            "AAAAAAACEEEEIIII" "DNOOOOO*OUUUUYPs" "aaaaaaaceeeeiiii" "dnooooo/ouuuuypy";
        if (cp >= 0xC0 && cp <= 0xFF) o += latin1[cp - 0xC0];
        else if (cp == 0xA1) o += '!';
        else if (cp == 0xBF) o += '?';
        else if (cp >= 0x100 && cp < 0x180) {  // Latin Extended-A: pairs of capital and small letters
            static const char* const ext = "AaAaAaCcCcCcCcDdDdEeEeEeEeEeGgGgGgGgHhHhIiIiIiIiIiIiJjKkkLlLlLlLlLlNnNnNnnNnOoOoOoOoRrRrRrSsSsSsSsTtTtTtUuUuUuUuUuUuWwYyYZzZzZzs";
            o += ext[std::min<size_t>(cp - 0x100, std::char_traits<char>::length(ext) - 1)];
        } else o += ' ';
    }
    return o;
}

float PsychUi::drawLetters(const std::string& s0, float x, float y, float height, float alpha, bool bold, bool draw) const {
    if (!active_ || !alphabet_.id) return -1;
    const std::string s = plainLetters(i18n::trText(s0));
    const Frame* ref = letter('A', bold);
    if (!ref) ref = letter('A', true);
    const float scale = height / std::max(1.0f, ref ? ref->fh : 70.0f);
    float pen = x;
    for (char c : s) {
        if (c == ' ') { pen += 40.0f * scale; continue; }
        const Frame* f = letter(c, bold);
        if (!f && !bold) f = letter(c, true);  // a copy without plain letters
        if (!f) { pen += 40.0f * scale; continue; }
        if (!draw) {
            pen += f->fw * scale;
            continue;
        }
        // Letters sit on a shared baseline: the bottom of their untrimmed box,
        // moved by the character's offset (alphabet.json), as Flixel does.
        const Vector2 off = (unsigned char)c < 128 ? (bold ? offBold_[(unsigned char)c] : offNormal_[(unsigned char)c]) : Vector2{0, 0};
        const float w = f->rotated ? f->src.height : f->src.width, h = f->rotated ? f->src.width : f->src.height;
        const float dx = pen - f->fx * scale - off.x * scale, dy = y + (height - f->fh * scale) - f->fy * scale - off.y * scale;
        if (f->rotated)
            DrawTexturePro(alphabet_, f->src, {dx + w * scale * 0.5f, dy + h * scale * 0.5f, f->src.width * scale, f->src.height * scale},
                           {f->src.width * scale * 0.5f, f->src.height * scale * 0.5f}, -90.0f, gfx::fade(WHITE, alpha));
        else
            DrawTexturePro(alphabet_, f->src, {dx, dy, w * scale, h * scale}, {0, 0}, 0, gfx::fade(WHITE, alpha));
        pen += f->fw * scale;
    }
    return pen - x;
}

// ------------------------------------------------- engine copies on disk --

namespace {

namespace fs = std::filesystem;

fs::path u8path(const std::string& s) { return fs::path(std::u8string(s.begin(), s.end())); }
std::string u8str(const fs::path& p) {
    const std::u8string u = p.u8string();
    return std::string(u.begin(), u.end());
}

// The same library folders PsychUi::load() looks in.
scene::Files libraryRoots(const std::string& folder) {
    std::string root = folder;
    if (!root.empty() && root.back() != '/' && root.back() != '\\') root += '/';
    std::vector<std::string> roots;
    for (const char* sub : {"", "assets/", "assets/shared/", "assets/preload/", "assets/embed/", "shared/", "preload/"})
        roots.push_back(root + sub);
    scene::Files f;
    f.setRoots(roots);
    return f;
}

// A folder holding an engine build: its assets/ has a note skin.
// On the disk or in a mod's zips: an engine build installed from the mods
// list is read inside its zips (issue #204: H-Slice's assets were not found).
bool isEngineFolder(const fs::path& d) {
    static const char* const kMarks[] = {
        "assets/shared/images/NOTE_assets.png", "assets/shared/images/noteSkins/NOTE_assets.png",
        "assets/shared/images/noteskins/NOTE_assets.png", "assets/images/NOTE_assets.png",
        "assets/images/noteSkins/NOTE_assets.png", "assets/preload/images/NOTE_assets.png",
    };
    const std::string dir = u8str(d);
    for (const char* m : kMarks)
        if (vfs::isFile(dir + "/" + m)) return true;
    return false;
}

// Folders that hold a mod's or an engine's content, never another engine.
bool skipWhenSearching(const std::string& name) {
    static const char* const kSkip[] = {"assets", "images", "songs", "data", "music", "sounds", "characters", "stages",
                                        "videos", "shaders", "scripts", "weeks", "fonts", "custom_events", "custom_notetypes",
                                        "manifest", "plugins", "lime", "flixel", "openfl", "achievements", "replays"};
    if (name.empty() || name[0] == '.') return true;
    const std::string low = toLower(name);
    for (const char* s : kSkip)
        if (low == s) return true;
    return false;
}

}  // namespace

bool hasPsychPieces(const std::vector<std::string>& roots) {
    scene::Files f;
    f.setRoots(roots);
    for (const char* rel : {"images/NOTE_assets.png", "images/noteSkins/NOTE_assets.png", "images/noteskins/NOTE_assets.png",
                            "images/healthBar.png", "images/timeBar.png", "fonts/vcr.ttf", "images/sick.png",
                            "images/ratings/default/sick.png", "images/num0.png", "images/alphabet.png", "images/ready.png",
                            "sounds/scrollMenu.ogg", "sounds/confirmMenu.ogg", "sounds/missnote1.ogg", "music/breakfast.ogg"})
        if (!f.find(rel).empty()) return true;
    return false;
}

int psychFolderScore(const std::string& folder) {
    const scene::Files f = libraryRoots(folder);
    int score = 0;
    if (!findAny(f, {"images/noteskins/NOTE_assets.png", "images/noteSkins/NOTE_assets.png", "images/NOTE_assets.png"}).empty())
        score += 4;
    for (const char* r : {"sick", "good", "bad", "shit"})
        if (!findAny(f, {std::string("images/ratings/default/") + r + ".png", std::string("images/") + r + ".png"}).empty()) ++score;
    if (!findAny(f, {"images/ratings/default/num0.png", "images/num0.png"}).empty()) ++score;
    for (const char* c : {"ready", "set", "go"})
        if (!f.find(std::string("images/") + c + ".png").empty()) ++score;
    for (const char* rel : {"images/healthBar.png", "images/timeBar.png", "fonts/vcr.ttf", "music/freakyMenu.ogg", "music/breakfast.ogg",
                            "sounds/scrollMenu.ogg", "sounds/confirmMenu.ogg", "sounds/cancelMenu.ogg"})
        if (!f.find(rel).empty()) ++score;
    if (!f.find("images/alphabet.png").empty()) score += 2;
    return score;
}

std::vector<PsychFolder> findPsychFolders(const std::string& gameBase) {
    std::vector<PsychFolder> out;
    std::error_code ec;
    const fs::path base = u8path(gameBase.empty() ? std::string("./") : gameBase);
    struct Item {
        fs::path dir;
        int depth;
    };
    std::deque<Item> todo;
    todo.push_back({base / "mods", 4});  // engine builds installed as mod packs
    todo.push_back({base, 3});            // unpacked inside the game's folder
#if !defined(__ANDROID__) && !defined(GH_IOS)
    const fs::path game = fs::weakly_canonical(base, ec);
    if (!ec && game.has_parent_path() && game.parent_path() != game.root_path()) todo.push_back({game.parent_path(), 2});  // or next to it
#endif
    std::vector<fs::path> seen;
    int visited = 0;
    while (!todo.empty() && visited < 6000) {
        const Item it = todo.front();
        todo.pop_front();
        const fs::path canon = fs::weakly_canonical(it.dir, ec);
        if (ec || std::find(seen.begin(), seen.end(), canon) != seen.end()) continue;
        seen.push_back(canon);
        ++visited;
        if (isEngineFolder(it.dir)) {
            const std::string p = u8str(it.dir);
            const int sc = psychFolderScore(p);
            if (sc >= 6) out.push_back({p, sc});
            continue;
        }
        if (it.depth <= 0) continue;
        // Its folders, the mods mounted from their zips among them.
        for (const vfs::Entry& e : vfs::list(u8str(it.dir))) {
            if (!e.dir || skipWhenSearching(e.name)) continue;
            todo.push_back({it.dir / u8path(e.name), it.depth - 1});
        }
    }
    // Most complete first; an engine's own build (its name says engine,
    // psych, slice...) before a mod built on one; then the shorter path.
    auto engineName = [](const std::string& p) {
        const std::string low = toLower(p);
        for (const char* k : {"engine", "psych", "slice", "s2x"})
            if (low.find(k) != std::string::npos) return 1;
        return 0;
    };
    std::stable_sort(out.begin(), out.end(), [&](const PsychFolder& a, const PsychFolder& b) {
        if (a.score != b.score) return a.score > b.score;
        if (engineName(a.path) != engineName(b.path)) return engineName(a.path) > engineName(b.path);
        return a.path.size() < b.path.size();
    });
    return out;
}

}  // namespace gh
