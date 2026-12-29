// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

#include "char_files.hpp"
#include "vfs.hpp"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <unordered_set>

#include "basegame.hpp"
#include "common.hpp"
#include "psych.hpp"
#include "scene.hpp"

namespace gh {

std::vector<CharacterFile> listCharacterFiles(const std::vector<std::string>& roots) {
    namespace fs = std::filesystem;
    std::vector<CharacterFile> out;
    std::unordered_set<std::string> keys;  // the names found so far, lower case
    std::vector<fs::path> seen;
    for (std::string root : roots) {
        if (root.empty()) continue;
        if (root.back() != '/' && root.back() != '\\') root += '/';
        for (const char* sub : {"characters", "data/characters"}) {
            const std::string dir = root + sub;
            const fs::path p(std::u8string(dir.begin(), dir.end()));
            std::error_code ec;
            if (!vfs::isDir(dir)) continue;  // a mod's zips too
            const fs::path canon = fs::weakly_canonical(p, ec);
            if (std::find(seen.begin(), seen.end(), canon) != seen.end()) continue;
            seen.push_back(canon);
            std::vector<CharacterFile> here;
            for (const vfs::Entry& e : vfs::list(dir)) {
                if (e.dir) continue;
                const std::string& n = e.name;
                // Psych's and V-Slice's JSON; Codename Engine's XML (data/characters).
                const size_t ext = endsWithI(n, ".json") ? 5 : endsWithI(n, ".xml") && std::string_view(sub) == "data/characters" ? 4 : 0;
                if (ext == 0 || n.size() <= ext) continue;
                const auto full = (p / fs::path(std::u8string(n.begin(), n.end()))).u8string();
                here.push_back({n.substr(0, n.size() - ext), std::string(full.begin(), full.end()), root});
            }
            // The same order on every system (a directory's own order is not).
            std::sort(here.begin(), here.end(), [](const CharacterFile& a, const CharacterFile& b) { return a.name < b.name; });
            for (CharacterFile& c : here) {
                if (!keys.insert(toLower(c.name)).second) continue;
                out.push_back(std::move(c));
            }
        }
    }
    std::stable_sort(out.begin(), out.end(),
                     [](const CharacterFile& a, const CharacterFile& b) { return toLower(a.name) < toLower(b.name); });
    return out;
}

bool loadCharacterDef(const scene::Scene& sc, const std::string& name, psych::CharacterDef& def, std::string& path, std::string& text,
                      std::string& err) {
    def = psych::CharacterDef{};
    text.clear();
    path = sc.files.find("characters/" + name + ".json");
    if (path.empty()) path = sc.files.find("data/characters/" + name + ".json");
    if (!path.empty()) {
        if (!scene::readFile(path, text)) {
            err = "could not read " + path;
            return false;
        }
        return psych::parseCharacter(text, def, err);
    }
    path = sc.files.find("data/characters/" + name + ".xml");  // Codename Engine's
    if (!path.empty()) {
        if (!scene::readFile(path, text)) {
            err = "could not read " + path;
            return false;
        }
        return psych::parseCodenameCharacter(text, name, def, err);
    }
    if (const char* base = basegame::characterJson(name)) {  // older engines' hard-coded characters
        path.clear();
        return psych::parseCharacter(base, def, err);
    }
    err = "characters/" + name + ".json not found";
    return false;
}

std::string imageKeys(const psych::CharacterDef& def) {
    std::string keys;
    for (const std::string& im : def.images) keys += (keys.empty() ? "" : ",") + im;
    return keys;
}

// The character as the play state builds it (Psych's Character), or nullptr
// when its image cannot be found.
scene::CharacterPtr buildCharacter(scene::Scene& sc, const psych::CharacterDef& def, bool isPlayer, std::string& err) {
    const std::string keys = imageKeys(def);
    scene::GraphicPtr g = keys.empty() ? nullptr : sc.gfx.atlas(keys);
    if (!g) {
        err = "image not found: " + (keys.empty() ? std::string("(none)") : keys);
        return nullptr;
    }
    auto c = std::make_shared<scene::Character>();
    c->kind = scene::Kind::Character;
    c->def = def;
    c->isPlayer = isPlayer;
    c->setGraphic(g);
    for (const psych::AnimDef& ad : def.anims) {
        scene::Anim a;
        a.name = ad.anim;
        a.frames = scene::animFrames(*g, ad.prefix, ad.indices, def.animateLabels, def.stageMatrix);
        if (a.frames.empty()) continue;
        a.fps = ad.fps;
        a.loop = ad.loop;
        a.hasOffset = true;
        a.offX = ad.offX;
        a.offY = ad.offY;
        c->addAnim(std::move(a));
    }
    if (def.scale != 1.0) {
        c->setGraphicSize(std::floor(c->width * float(def.scale)), 0);
        c->updateHitbox();
    }
    c->flipX = def.flipX != isPlayer;
    c->antialiasing = def.antialiasing;
    c->camX = def.camX;
    c->camY = def.camY;
    c->posX = def.posX;
    c->posY = def.posY;
    c->icon = def.icon;
    c->barColor = def.barColor;
    c->singDuration = def.singDuration;
    if (!def.anims.empty()) c->playAnim(def.anims[0].anim, true);
    return c;
}

namespace {

// The middle of the bottom edge of what the current frame draws, in the
// character's own frame (as its flips turn it), false with no frame.
bool drawnBottom(const scene::Character& c, float& cx, float& by) {
    if (!c.graphic || c.graphic->frames.empty()) return false;
    const psych::AtlasFrame& f = c.graphic->frames[size_t(clampv(c.frame, 0, int(c.graphic->frames.size()) - 1))];
    const float dw = f.rotated ? f.h : f.w, dh = f.rotated ? f.w : f.h;
    const float x0 = -f.fx, y0 = -f.fy;
    cx = x0 + dw * 0.5f;
    by = y0 + dh;
    if (c.graphic->animate) return true;  // an Adobe Animate frame flips where it is
    if (c.flipX) cx = f.fw - cx;
    if (c.flipY) by = f.fh - y0;
    return true;
}

// Where Psych Engine's stages have BF's soles: his file's idle pose is drawn
// 762 pixels under his place on the stage and 209 in from it, and so are
// the characters made for Psych, tried on its stages.
constexpr float kPsychFeetX = 210, kPsychFeetY = 765;

}  // namespace

void standCharacterAt(scene::Character& c, float feetX, float feetY) {
    c.dance();  // the idle pose's first frame, with its offset
    float cx = 0, by = 0;
    if (!drawnBottom(c, cx, by)) return;
    // SceneRenderer::drawSprite's transform (no angle, no scroll), solved for x and y.
    c.x = feetX + c.offsetX - c.originX - (cx - c.originX) * c.scaleX;
    c.y = feetY + c.offsetY - c.originY - (by - c.originY) * c.scaleY;
}

void placeCharacterAt(scene::Character& c, float feetX, float feetY) {
    c.dance();
    c.x = feetX - kPsychFeetX + c.posX;
    c.y = feetY - kPsychFeetY + c.posY;
    float cx = 0, by = 0;
    if (!drawnBottom(c, cx, by)) return;
    const float sx = c.x - c.offsetX + c.originX + (cx - c.originX) * c.scaleX;
    const float sy = c.y - c.offsetY + c.originY + (by - c.originY) * c.scaleY;
    // Made for some other place (Girlfriend's, a stage of its own): stood on
    // the spot instead, each way on its own.
    if (std::fabs(sy - feetY) > 60) c.y += feetY - sy;
    if (std::fabs(sx - feetX) > 250) c.x += feetX - sx;
}

bool drawnExtent(const scene::Character& c, float& left, float& right, float& bottom) {
    if (!c.graphic || c.graphic->frames.empty()) return false;
    const psych::AtlasFrame& f = c.graphic->frames[size_t(clampv(c.frame, 0, int(c.graphic->frames.size()) - 1))];
    const float dw = f.rotated ? f.h : f.w, dh = f.rotated ? f.w : f.h;
    float x0 = -f.fx, x1 = x0 + dw, y1 = -f.fy + dh;
    if (c.flipX && !c.graphic->animate) {
        const float l = f.fw - x1;
        x1 = f.fw - x0;
        x0 = l;
    }
    if (c.flipY && !c.graphic->animate) y1 = f.fh + f.fy;
    auto sx = [&](float fx) { return c.x - c.offsetX + c.originX + (fx - c.originX) * c.scaleX; };
    left = std::min(sx(x0), sx(x1));
    right = std::max(sx(x0), sx(x1));
    bottom = c.y - c.offsetY + c.originY + (y1 - c.originY) * c.scaleY;
    return true;
}

float characterHeight(const scene::Character& c) {
    if (!c.graphic || c.graphic->frames.empty()) return 0;
    const psych::AtlasFrame& f = c.graphic->frames[size_t(clampv(c.frame, 0, int(c.graphic->frames.size()) - 1))];
    return (f.rotated ? f.w : f.h) * std::fabs(c.scaleY);
}

namespace {
// In CharId's order: Herald (Hype), Principality, Hand, Demise.
const char* const kCast[4] = {"hype", "principal-p", "dj-hand", "d-mize"};
}  // namespace

const char* castFileName(int charId) { return charId >= 0 && charId < 4 ? kCast[charId] : nullptr; }

int castIdOfFile(const std::string& name) {
    const std::string n = toLower(name);
    for (int i = 0; i < 4; ++i)
        if (n == kCast[i]) return i;
    return -1;
}

}  // namespace gh
