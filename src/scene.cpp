// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

#include "scene.hpp"
#include "vfs.hpp"
#include "flixel_default.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <system_error>
#include <utility>

#include "common.hpp"

namespace gh::scene {

namespace fs = std::filesystem;

namespace {
fs::path toPath(const std::string& s) { return fs::path(std::u8string(s.begin(), s.end())); }

bool fileExists(const std::string& p) { return vfs::isFile(p); }  // on the disk or in a mod's zip

std::string fmtNum(double d) {
    char buf[64];
    if (d == std::floor(d) && std::fabs(d) < 1e15) std::snprintf(buf, sizeof buf, "%.0f", d);
    else std::snprintf(buf, sizeof buf, "%.10g", d);
    return buf;
}

// "a.b.c" -> head "a", rest "b.c"; "a[2].x" -> head "a", rest "[2].x"
void splitHead(std::string_view path, std::string_view& head, std::string_view& rest) {
    size_t i = 0;
    while (i < path.size() && path[i] != '.' && path[i] != '[') ++i;
    head = path.substr(0, i);
    rest = i < path.size() ? path.substr(path[i] == '.' ? i + 1 : i) : std::string_view();
}

uint32_t lerpRgb(uint32_t a, uint32_t b, double t) {
    auto ch = [&](int s) {
        const double x = double((a >> s) & 255), y = double((b >> s) & 255);
        return uint32_t(clampv(x + (y - x) * t, 0.0, 255.0) + 0.5) << s;
    };
    return ch(16) | ch(8) | ch(0);
}

float frand(unsigned& s) {
    s = s * 1664525u + 1013904223u;
    return float((s >> 8) & 0xFFFF) / 65535.0f * 2.0f - 1.0f;
}

// PlayState.boyfriendCameraOffset / opponentCameraOffset / girlfriendCameraOffset
// (the stage's camera offsets), by lower-case name.
const float* camOffsetOf(const psych::StageDef& st, const std::string& lower) {
    if (lower == "boyfriendcameraoffset") return st.camBf;
    if (lower == "opponentcameraoffset") return st.camDad;
    if (lower == "girlfriendcameraoffset") return st.camGf;
    return nullptr;
}
}  // namespace

double toNum(const Value& v, double def) {
    if (auto d = std::get_if<double>(&v)) return *d;
    if (auto b = std::get_if<bool>(&v)) return *b ? 1.0 : 0.0;
    if (auto s = std::get_if<std::string>(&v)) {
        char* end = nullptr;
        const std::string t = trim(*s);
        const double d = std::strtod(t.c_str(), &end);
        if (end != t.c_str() && std::isfinite(d)) return d;
    }
    return def;
}

bool toBool(const Value& v, bool def) {
    if (auto b = std::get_if<bool>(&v)) return *b;
    if (auto d = std::get_if<double>(&v)) return *d != 0;
    if (auto s = std::get_if<std::string>(&v)) {
        const std::string l = toLower(trim(*s));
        if (l == "true" || l == "1") return true;
        if (l == "false" || l == "0" || l.empty()) return false;
    }
    return def;
}

std::string toStr(const Value& v) {
    if (auto s = std::get_if<std::string>(&v)) return *s;
    if (auto d = std::get_if<double>(&v)) return fmtNum(*d);
    if (auto b = std::get_if<bool>(&v)) return *b ? "true" : "false";
    return "";
}

// ---------------------------------------------------------------- Files --

void Files::setRoots(std::vector<std::string> roots) {
    roots_.clear();
    for (std::string& r : roots) {
        if (r.empty()) continue;
        if (r.back() != '/' && r.back() != '\\') r += '/';
        if (std::find(roots_.begin(), roots_.end(), r) == roots_.end()) roots_.push_back(r);
    }
    dirCache_.clear();
    sharedFound_.clear();
}

void Files::setSharedRoots(std::vector<std::string> roots) {
    shared_.clear();
    sharedFound_.clear();
    for (std::string& r : roots) {
        if (r.empty()) continue;
        if (r.back() != '/' && r.back() != '\\') r += '/';
        if (std::find(roots_.begin(), roots_.end(), r) == roots_.end() &&
            std::find(shared_.begin(), shared_.end(), r) == shared_.end())
            shared_.push_back(r);
    }
}

const std::vector<std::string>& Files::dirEntries(const std::string& dir) const {
    auto it = dirCache_.find(dir);
    if (it != dirCache_.end()) return it->second;
    std::vector<std::string> names;
    for (vfs::Entry& e : vfs::list(dir)) names.push_back(std::move(e.name));  // sorted
    return dirCache_.emplace(dir, std::move(names)).first->second;
}

std::string Files::resolveIn(const std::string& root, const std::string& rel) const {
    const std::string direct = root + rel;
    if (fileExists(direct)) return direct;
    // Case-insensitive walk, one path component at a time.
    std::string cur = root;
    size_t p = 0;
    while (p < rel.size()) {
        size_t s = rel.find_first_of("/\\", p);
        if (s == std::string::npos) s = rel.size();
        const std::string part = rel.substr(p, s - p);
        p = s + 1;
        if (part.empty() || part == ".") continue;
        const auto& entries = dirEntries(cur);
        const std::string* match = nullptr;
        for (const std::string& e : entries)
            if (equalsI(e, part)) { match = &e; break; }
        if (!match) return "";
        cur += *match;
        if (s < rel.size()) cur += '/';
    }
    return fileExists(cur) ? cur : "";
}

std::string Files::find(const std::string& relIn) const {
    std::string rel = relIn;
    while (!rel.empty() && (rel[0] == '/' || rel[0] == '\\')) rel.erase(0, 1);
    if (rel.empty() || rel.find("..") != std::string::npos) return "";
    for (const std::string& r : roots_) {
        std::string f = resolveIn(r, rel);
        if (!f.empty()) return f;
    }
    if (shared_.empty()) return "";
    // Hundreds of folders when many mods are installed: each answer is kept.
    auto it = sharedFound_.find(rel);
    if (it != sharedFound_.end()) return it->second;
    std::string found;
    for (const std::string& r : shared_)
        if (!(found = resolveIn(r, rel)).empty()) break;
    sharedFound_.emplace(rel, found);
    return found;
}

std::string Files::findFirst(std::initializer_list<std::string> rels, size_t rootFirst) const {
    for (size_t i = 0; i < std::min(rootFirst, roots_.size()); ++i)
        for (const std::string& relIn : rels) {
            std::string rel = relIn;
            while (!rel.empty() && (rel[0] == '/' || rel[0] == '\\')) rel.erase(0, 1);
            if (rel.empty() || rel.find("..") != std::string::npos) continue;
            std::string f = resolveIn(roots_[i], rel);
            if (!f.empty()) return f;
        }
    for (const std::string& rel : rels) {
        std::string f = find(rel);
        if (!f.empty()) return f;
    }
    return "";
}

std::string Files::findOwn(const std::string& relIn) const {
    std::string rel = relIn;
    while (!rel.empty() && (rel[0] == '/' || rel[0] == '\\')) rel.erase(0, 1);
    if (rel.empty() || rel.find("..") != std::string::npos) return "";
    for (const std::string& r : roots_) {
        std::string f = resolveIn(r, rel);
        if (!f.empty()) return f;
    }
    return "";
}

std::vector<std::string> Files::list(const std::string& relDir, const std::string& ext) const {
    std::vector<std::string> out, seen;
    for (const std::string& r : roots_) {
        std::string dir = r;
        size_t p = 0;
        bool ok = true;
        while (p < relDir.size() && ok) {
            size_t s = relDir.find('/', p);
            if (s == std::string::npos) s = relDir.size();
            const std::string part = relDir.substr(p, s - p);
            p = s + 1;
            if (part.empty()) continue;
            ok = false;
            for (const std::string& e : dirEntries(dir))
                if (equalsI(e, part)) { dir += e + "/"; ok = true; break; }
        }
        if (!ok) continue;
        for (const std::string& e : dirEntries(dir)) {
            if (!endsWithI(e, ext) || !fileExists(dir + e)) continue;
            const std::string low = toLower(e);
            if (std::find(seen.begin(), seen.end(), low) != seen.end()) continue;
            seen.push_back(low);
            out.push_back(dir + e);
        }
    }
    return out;
}

// --------------------------------------------------------- GraphicCache --

bool GraphicCache::loadPng(const std::string& key, std::string& path, int& w, int& h) {
    path = files_.find("images/" + key + ".png");
    if (path.empty()) path = files_.find(key + ".png");
    if (path.empty()) return false;
    // Its size from its first bytes, on the disk or in a mod's zip (issue
    // #222: a mod installed from its zip is read there since 2.9.1, and a
    // file stream found none of its pictures - no characters, no stages).
    std::string head;
    return vfs::readHead(path, head, 32) && psych::pngSize(head, w, h);
}

GraphicPtr GraphicCache::image(const std::string& key, int gw, int gh, bool animated) {
    gw = std::max(gw, 0);
    gh = std::max(gh, 0);
    animated = animated || gw > 0 || gh > 0;
    const std::string ck = "img:" + key + ":" + std::to_string(gw) + "x" + std::to_string(gh) + (animated ? "a" : "");
    if (auto it = cache_.find(ck); it != cache_.end()) return it->second;
    auto g = std::make_shared<Graphic>();
    std::string path;
    int w = 0, h = 0;
    if (!loadPng(key, path, w, h)) {
        missing.push_back(key);
        cache_[ck] = nullptr;
        return nullptr;
    }
    g->files.push_back(path);
    g->sizes.push_back({w, h});
    g->healthIcon = key.size() > 6 && equalsI(std::string_view(key).substr(0, 6), "icons/");
    // Flixel's sizes: no width -> the image's height (at most its width); no
    // height -> the width. So loadGraphic(tag, 'icons/icon-x', 150) cuts a
    // 300x150 icon in two 150x150 frames (issue #196: it was left whole, and
    // the extra icons showed both faces). A size past the image: one frame.
    if (animated) {
        if (gw == 0) gw = std::min(h, w);
        else if (gw > w) animated = false;
    }
    if (animated) {
        if (gh == 0) gh = std::min(gw, h);
        else if (gh > h) animated = false;
    }
    if (animated && gw > 0 && gh > 0) {
        for (int y = 0; y + gh <= h; y += gh)
            for (int x = 0; x + gw <= w; x += gw) {
                psych::AtlasFrame f;
                f.name = std::to_string(g->frames.size());
                f.x = float(x); f.y = float(y); f.w = f.fw = float(gw); f.h = f.fh = float(gh);
                g->frames.push_back(f);
            }
    } else {
        psych::AtlasFrame f;
        f.name = key;
        f.w = f.fw = float(w);
        f.h = f.fh = float(h);
        g->frames.push_back(f);
    }
    cache_[ck] = g;
    return g;
}

// An Adobe Animate texture atlas: images/<key>/Animation.json with its
// spritemaps (spritemap1.json and its picture, spritemap2...). Its frame 0 is
// the first frame of its main timeline, whose size every frame takes.
bool GraphicCache::loadAnimate(Graphic& g, const std::string& key, const std::string& animationJson) {
    std::string anim;
    if (!readFile(animationJson, anim)) return false;
    std::vector<std::string> maps;
    for (int i = 0; i <= 64; ++i) {
        const std::string path = files_.find("images/" + key + "/spritemap" + (i ? std::to_string(i) : std::string()) + ".json");
        if (path.empty()) {
            if (i >= 1) break;
            continue;
        }
        std::string t;
        if (readFile(path, t)) maps.push_back(std::move(t));
    }
    auto a = std::make_shared<psych::AnimateAtlas>();
    std::string err;
    if (!a->parse(anim, maps, &err)) {
        missing.push_back(key + " (" + err + ")");
        return false;
    }
    for (const std::string& image : a->images) {
        std::string stem = image;
        if (endsWithI(stem, ".png")) stem.resize(stem.size() - 4);
        std::string png;
        int w = 0, h = 0;
        if (!loadPng(key + "/" + stem, png, w, h)) {
            missing.push_back(key + "/" + stem);
            return false;
        }
        g.files.push_back(png);
        g.sizes.push_back({w, h});
    }
    int symbol = -1;  // the main timeline, else the first symbol with frames
    if (a->length(-1) <= 0)
        for (int i = 0; symbol < 0 && a->length(i) > 0; ++i) symbol = i;
    std::vector<psych::AnimatePiece> pieces;
    a->flatten(symbol, 0, false, pieces);
    // Its box as a trimmed frame's: drawn from (-fx, -fy) of the symbol's
    // space, whose (0, 0) is the sprite's place.
    psych::AtlasFrame f;
    f.name = key;
    float box[4];
    if (a->bounds(pieces, box)) {
        f.fw = std::max(1.0f, box[2] - box[0]);
        f.fh = std::max(1.0f, box[3] - box[1]);
        f.fx = -box[0];
        f.fy = -box[1];
    } else {
        f.fw = f.fh = 1;
    }
    f.w = f.fw;
    f.h = f.fh;
    g.frames.assign(1, f);
    g.pieces.assign(1, std::move(pieces));
    g.made[std::make_tuple(symbol, 0, false)] = 0;
    g.animate = std::move(a);
    return true;
}

std::vector<int> animFrames(const Graphic& g, std::string_view prefix, const std::vector<int>& indices, bool labelsFirst,
                            bool stageMatrix) {
    if (!g.animate)
        return indices.empty() ? psych::framesByPrefix(g.frames, prefix) : psych::framesByIndices(g.frames, prefix, indices);
    psych::AnimateAtlas::Clip clip;
    if (g.frames.empty() || !g.animate->find(prefix, labelsFirst, clip)) return {};
    std::vector<int> out;
    auto add = [&](int i) {
        if (i < 0 || i >= clip.length) return;  // as addByIndices skips a frame it does not have
        const auto key = std::make_tuple(clip.symbol, clip.start + i, stageMatrix);
        if (auto it = g.made.find(key); it != g.made.end()) {
            out.push_back(it->second);
            return;
        }
        std::vector<psych::AnimatePiece> pieces;
        g.animate->flatten(clip.symbol, clip.start + i, stageMatrix, pieces);
        psych::AtlasFrame f = g.frames[0];
        f.name = std::string(prefix) + std::to_string(i);
        const int idx = int(g.frames.size());
        g.frames.push_back(std::move(f));
        g.pieces.push_back(std::move(pieces));
        g.made.emplace(key, idx);
        out.push_back(idx);
    };
    if (indices.empty())
        for (int i = 0; i < clip.length; ++i) add(i);
    else
        for (int i : indices) add(i);
    return out;
}

GraphicPtr GraphicCache::atlas(const std::string& keys) {
    const std::string ck = "atlas:" + keys;
    if (auto it = cache_.find(ck); it != cache_.end()) return it->second;
    auto g = std::make_shared<Graphic>();
    bool anyData = false;  // a key with an XML, JSON or packer text
    size_t p = 0;
    while (p <= keys.size()) {
        size_t c = keys.find(',', p);
        if (c == std::string::npos) c = keys.size();
        const std::string key = trim(std::string_view(keys).substr(p, c - p));
        p = c + 1;
        if (key.empty()) continue;
        // An Adobe Animate atlas is a graphic of its own (the first key that is one).
        if (g->frames.empty())
            if (const std::string anim = files_.find("images/" + key + "/Animation.json"); !anim.empty()) {
                if (loadAnimate(*g, key, anim)) {
                    anyData = true;
                    break;
                }
                g = std::make_shared<Graphic>();
            }
        std::string png;
        int w = 0, h = 0;
        if (!loadPng(key, png, w, h)) { missing.push_back(key); continue; }
        psych::Atlas a;
        std::string text;
        std::string xml = files_.find("images/" + key + ".xml");
        bool ok = false;
        if (!xml.empty() && readFile(xml, text)) ok = a.parseSparrow(text);
        if (!ok) {  // Psych 0.7's order: the XML, TexturePacker's JSON, the packer's text
            const std::string js = files_.find("images/" + key + ".json");
            if (!js.empty() && readFile(js, text)) ok = a.parseTexturePacker(text);
        }
        if (!ok) {
            const std::string txt = files_.find("images/" + key + ".txt");
            if (!txt.empty() && readFile(txt, text)) ok = a.parsePacker(text);
        }
        anyData = anyData || ok;
        if (!ok) {  // plain image: one frame
            a.frames.clear();
            psych::AtlasFrame f;
            f.name = key;
            f.w = f.fw = float(w);
            f.h = f.fh = float(h);
            a.frames.push_back(f);
        }
        const uint16_t tex = uint16_t(g->files.size());
        if (tex == 0) g->healthIcon = key.size() > 6 && equalsI(std::string_view(key).substr(0, 6), "icons/");  // animated icons
        g->files.push_back(png);
        g->sizes.push_back({w, h});
        for (psych::AtlasFrame& f : a.frames) {
            f.tex = tex;
            g->frames.push_back(std::move(f));
        }
    }
    g->noFrameData = !anyData;
    GraphicPtr out = g->frames.empty() ? nullptr : g;
    cache_[ck] = out;
    return out;
}

GraphicPtr GraphicCache::solid(int w, int h, uint32_t argb) {
    auto g = std::make_shared<Graphic>();
    g->solid = true;
    g->solidColor = argb;
    psych::AtlasFrame f;
    f.w = f.fw = float(std::max(1, w));
    f.h = f.fh = float(std::max(1, h));
    g->frames.push_back(f);
    return g;
}

std::vector<std::string> GraphicCache::pngFiles() const {
    std::vector<std::string> out;
    for (const auto& kv : cache_)
        if (kv.second)
            for (const std::string& f : kv.second->files)
                if (std::find(out.begin(), out.end(), f) == out.end()) out.push_back(f);
    return out;
}

// --------------------------------------------------------------- Sprite --

void Sprite::setGraphic(GraphicPtr g) {
    graphic = std::move(g);
    anims.clear();
    cur = -1;
    frame = 0;
    finished = true;
    if (graphic && !graphic->frames.empty()) {
        frameW = graphic->frames[0].fw;
        frameH = graphic->frames[0].fh;
    } else {
        frameW = frameH = 0;
    }
    width = frameW;
    height = frameH;
    centerOrigin();
}

void Sprite::updateHitbox() {
    width = std::fabs(scaleX) * frameW;
    height = std::fabs(scaleY) * frameH;
    offsetX = -0.5f * (width - frameW);
    offsetY = -0.5f * (height - frameH);
    hitboxOffset = true;
    centerOrigin();
}

void Sprite::setGraphicSize(float w, float h) {
    if ((w <= 0 && h <= 0) || frameW <= 0 || frameH <= 0) return;
    const float nx = w / frameW, ny = h / frameH;
    scaleX = nx;
    scaleY = ny;
    if (w <= 0) scaleX = ny;
    else if (h <= 0) scaleY = nx;
}

void Sprite::screenCenter(bool cx, bool cy) {
    if (cx) x = (kW - width) * 0.5f;
    if (cy) y = (kH - height) * 0.5f;
}

bool Sprite::hasAnim(std::string_view n) const {
    for (const Anim& a : anims)
        if (a.name == n) return true;
    return false;
}

Anim* Sprite::anim(std::string_view n) {
    for (Anim& a : anims)
        if (a.name == n) return &a;
    return nullptr;
}

void Sprite::addAnim(Anim a) {
    for (Anim& e : anims)
        if (e.name == a.name) {
            const bool keepOff = e.hasOffset && !a.hasOffset;
            const float ox = e.offX, oy = e.offY;
            e = std::move(a);
            if (keepOff) { e.hasOffset = true; e.offX = ox; e.offY = oy; }
            return;
        }
    anims.push_back(std::move(a));
}

namespace {
// Flixel's FlxVelocity.computeVelocity.
float computeVelocity(float v, float a, float drag, float max, float dt) {
    if (a != 0) {
        v += a * dt;
    } else if (drag != 0) {
        const float d = drag * dt;
        v = v - d > 0 ? v - d : v + d < 0 ? v + d : 0;
    }
    if (v != 0 && max != 0) v = clampv(v, -max, max);
    return v;
}
}  // namespace

void Sprite::updateMotion(double dtd) {
    if (velX == 0 && velY == 0 && accX == 0 && accY == 0 && angVel == 0 && angAcc == 0) return;
    const float dt = float(dtd);
    // Half the change before moving and half after, as FlxObject.updateMotion.
    float half = 0.5f * (computeVelocity(angVel, angAcc, angDrag, maxAngular, dt) - angVel);
    angVel += half;
    angle += angVel * dt;
    angVel += half;
    half = 0.5f * (computeVelocity(velX, accX, dragX, maxVelX, dt) - velX);
    velX += half;
    x += velX * dt;
    velX += half;
    half = 0.5f * (computeVelocity(velY, accY, dragY, maxVelY, dt) - velY);
    velY += half;
    y += velY * dt;
    velY += half;
}

bool Sprite::play(const std::string& name, bool force, bool rev, int startFrame) {
    int idx = -1;
    for (size_t i = 0; i < anims.size(); ++i)
        if (anims[i].name == name) { idx = int(i); break; }
    if (idx < 0) return false;
    const Anim& a = anims[size_t(idx)];
    if (!force && idx == cur && !finished && reversed == rev) {
        paused = false;
        return true;
    }
    cur = idx;
    reversed = rev;
    paused = false;
    animTime = 0;
    const int n = int(a.frames.size());
    finished = a.fps <= 0 || n == 0;
    int f = clampv(startFrame, 0, std::max(0, n - 1));
    if (rev) f = std::max(0, n - 1 - f);
    animFrame = f;
    if (n > 0) frame = a.frames[size_t(f)];
    if (a.hasOffset) {
        offsetX = a.offX;
        offsetY = a.offY;
        hitboxOffset = false;
    }
    return true;
}

void Sprite::finishAnim() {
    const Anim* a = curAnim();
    if (!a || a->frames.empty()) return;
    animFrame = reversed ? 0 : int(a->frames.size()) - 1;
    frame = a->frames[size_t(animFrame)];
    finished = true;
}

void Sprite::updateAnim(double dt) {
    const Anim* a = curAnim();
    if (!a || finished || paused || a->fps <= 0 || a->frames.empty()) return;
    const double delay = 1.0 / a->fps;
    const int last = int(a->frames.size()) - 1;
    animTime += dt;
    while (animTime > delay && !finished) {
        animTime -= delay;
        if (!reversed) {
            if (animFrame >= last) {
                if (a->loop) animFrame = 0;
                else finished = true;
            } else {
                ++animFrame;
            }
        } else {
            if (animFrame <= 0) {
                if (a->loop) animFrame = last;
                else finished = true;
            } else {
                --animFrame;
            }
        }
    }
    frame = a->frames[size_t(clampv(animFrame, 0, last))];
}

namespace {
constexpr std::string_view kCtMul[4] = {"redMultiplier", "greenMultiplier", "blueMultiplier", "alphaMultiplier"};
constexpr std::string_view kCtOff[4] = {"redOffset", "greenOffset", "blueOffset", "alphaOffset"};
}  // namespace

float Sprite::ctMultiplier(int c) const {
    if (ctOwn || c == 3) return ctMul[c];
    return float((color >> (16 - 8 * c)) & 255) / 255.0f;
}

void Sprite::setCtMultiplier(int c, float v) {
    if (!ctOwn) {  // from now on the multipliers are the script's: color's as they were
        for (int k = 0; k < 3; ++k) ctMul[k] = ctMultiplier(k);
        ctOwn = true;
    }
    ctMul[c] = v;
}

void Sprite::setColorTransform(const float mul[4], const float off[4]) {
    auto byte = [](float m) { return uint32_t(clampv(m, 0.0f, 1.0f) * 255.0f + 0.5f); };
    color = byte(mul[0]) << 16 | byte(mul[1]) << 8 | byte(mul[2]);
    alpha = clampv(mul[3], 0.0f, 1.0f);
    for (int c = 0; c < 4; ++c) {
        ctMul[c] = c < 3 ? mul[c] : 1.0f;  // the alpha multiplier went into alpha
        ctOff[c] = off[c];
    }
    ctOwn = mul[0] < 0 || mul[0] > 1 || mul[1] < 0 || mul[1] > 1 || mul[2] < 0 || mul[2] > 1;  // past what color holds
}

bool Sprite::get(std::string_view f, Value& out) const {
    auto num = [&](double v) { out = v; return true; };
    if (f == "repeatAxes") return num(double((repeatAxes & 1 ? 0x01 : 0) | (repeatAxes & 2 ? 0x10 : 0)));
    if (f == "spacing.x") return num(spacingX);
    if (f == "spacing.y") return num(spacingY);
    if (f.size() > 15 && f.substr(0, 15) == "colorTransform.") {
        const std::string_view k = f.substr(15);
        for (int c = 0; c < 4; ++c) {
            if (k == kCtMul[c]) return num(ctMultiplier(c));
            if (k == kCtOff[c]) return num(ctOff[c]);
        }
        return false;
    }
    if (f == "x") return num(x);
    if (f == "y") return num(y);
    if (f == "alpha") return num(alpha);
    if (f == "angle") return num(angle);
    if (f == "visible") { out = visible; return true; }
    if (f == "active") { out = active; return true; }
    if (f == "color") return num(double(color | 0xFF000000u));
    if (f == "flipX") { out = flipX; return true; }
    if (f == "flipY") { out = flipY; return true; }
    if (f == "antialiasing") { out = antialiasing; return true; }
    if (f == "width") return num(width);
    if (f == "height") return num(height);
    if (f == "frameWidth") return num(frameW);
    if (f == "frameHeight") return num(frameH);
    if (f == "velocity.x") return num(velX);
    if (f == "velocity.y") return num(velY);
    if (f == "acceleration.x") return num(accX);
    if (f == "acceleration.y") return num(accY);
    if (f == "drag.x") return num(dragX);
    if (f == "drag.y") return num(dragY);
    if (f == "maxVelocity.x") return num(maxVelX);
    if (f == "maxVelocity.y") return num(maxVelY);
    if (f == "angularVelocity") return num(angVel);
    if (f == "angularAcceleration") return num(angAcc);
    if (f == "angularDrag") return num(angDrag);
    if (f == "maxAngular") return num(maxAngular);
    if (f == "moves") { out = moves; return true; }
    if (f == "scale.x") return num(scaleX);
    if (f == "scale.y") return num(scaleY);
    if (f == "scrollFactor.x") return num(scrollX);
    if (f == "scrollFactor.y") return num(scrollY);
    if (f == "offset.x") return num(offsetX);
    if (f == "offset.y") return num(offsetY);
    if (f == "origin.x") return num(originX);
    if (f == "origin.y") return num(originY);
    if (f == "animation.curAnim.name" || f == "animation.name") { out = curAnimName(); return true; }
    if (f == "animation.curAnim.finished" || f == "animation.finished") { out = finished; return true; }
    if (f == "animation.curAnim.curFrame") return num(animFrame);
    if (f == "animation.curAnim.numFrames") return num(curAnim() ? double(curAnim()->frames.size()) : 0.0);
    if (f == "animation.curAnim.frameRate") return num(curAnim() ? curAnim()->fps : 0.0);
    if (f == "animation.curAnim.paused" || f == "animation.paused") { out = paused; return true; }
    if (f == "animation.frameIndex") return num(frame);
    if (f == "animation.frameName") {  // the frame shown, by its atlas name (Psych's Toggle Trail copies it: issue #74)
        out = graphic && frame >= 0 && frame < int(graphic->frames.size()) ? graphic->frames[size_t(frame)].name : std::string();
        return true;
    }
    if (f == "text") { out = text.text; return true; }
    if (f == "size") return num(text.size);
    if (f == "borderSize") return num(text.borderSize);
    if (f == "fieldWidth") return num(text.fieldWidth);
    if (f == "blend") return num(blend);
    return false;
}

uint8_t axesBits(const CtorArg& a) {
    if (a.kind == CtorArg::Str) {
        std::string l = a.str;
        for (char& c : l) c = char(std::tolower((unsigned char)c));
        if (l == "none") return 0;
        return uint8_t((l.find('x') != std::string::npos ? 1 : 0) | (l.find('y') != std::string::npos ? 2 : 0));
    }
    if (a.kind == CtorArg::Num) {
        const int n = int(a.num);
        return uint8_t((n & 0x01 ? 1 : 0) | (n & 0x10 ? 2 : 0));
    }
    if (a.kind == CtorArg::Bool) return a.flag ? 3 : 0;
    return 3;  // left out: XY
}

void initBackdrop(Sprite& s, const std::vector<CtorArg>& a) {
    auto at = [&](size_t i) { return i < a.size() ? a[i] : CtorArg{}; };
    auto num = [&](size_t i, double d) { return at(i).kind == CtorArg::Num ? at(i).num : d; };
    auto flag = [&](size_t i) { return at(i).kind == CtorArg::None ? true : at(i).kind == CtorArg::Bool ? at(i).flag : at(i).num != 0; };
    // The old form: booleans for its repeats, more than four arguments, or a
    // scroll factor that is no FlxAxes value.
    const CtorArg first = at(0);
    const bool axesValue = first.kind != CtorArg::Num || first.num == 0 || first.num == 1 || first.num == 16 || first.num == 17;
    const bool old = a.size() > 4 || at(2).kind == CtorArg::Bool || at(3).kind == CtorArg::Bool || !axesValue;
    if (old) {
        s.scrollX = float(num(0, 1));
        s.scrollY = float(num(1, 1));
        s.repeatAxes = uint8_t((flag(2) ? 1 : 0) | (flag(3) ? 2 : 0));
        s.spacingX = float(num(4, 0));
        s.spacingY = float(num(5, 0));
    } else {
        s.repeatAxes = axesBits(first);
        s.spacingX = float(num(1, 0));
        s.spacingY = float(num(2, 0));
    }
}

bool Sprite::set(std::string_view f, const Value& v) {
    const double d = toNum(v, 0);
    if (f == "repeatAxes") {
        CtorArg a;
        if (const auto* str = std::get_if<std::string>(&v)) a.kind = CtorArg::Str, a.str = *str;
        else if (const bool* b = std::get_if<bool>(&v)) a.kind = CtorArg::Bool, a.flag = *b;
        else a.kind = CtorArg::Num, a.num = d;
        repeatAxes = axesBits(a);
        return true;
    }
    if (f == "spacing.x") { spacingX = float(d); return true; }
    if (f == "spacing.y") { spacingY = float(d); return true; }
    if (f.size() > 15 && f.substr(0, 15) == "colorTransform.") {
        const std::string_view k = f.substr(15);
        for (int c = 0; c < 4; ++c) {
            if (k == kCtMul[c]) { setCtMultiplier(c, float(d)); return true; }
            if (k == kCtOff[c]) { ctOff[c] = float(d); return true; }
        }
        return false;
    }
    if (f == "x") { x = float(d); return true; }
    if (f == "y") { y = float(d); return true; }
    if (f == "alpha") { alpha = clampv(float(d), 0.0f, 1.0f); return true; }
    if (f == "angle") { angle = float(d); return true; }
    if (f == "visible") { visible = toBool(v, true); return true; }
    if (f == "active") { active = toBool(v, true); return true; }
    if (f == "color") {
        if (std::holds_alternative<std::string>(v)) color = psych::parseColor(toStr(v)) & 0xFFFFFF;
        else color = uint32_t(int64_t(d)) & 0xFFFFFF;
        ctOwn = false;  // FlxSprite.color sets the multipliers again
        return true;
    }
    if (f == "flipX") { flipX = toBool(v); return true; }
    if (f == "flipY") { flipY = toBool(v); return true; }
    if (f == "antialiasing") { antialiasing = toBool(v, true); return true; }
    if (f == "width") { width = float(d); return true; }
    if (f == "height") { height = float(d); return true; }
    if (f == "velocity.x") { velX = float(d); return true; }
    if (f == "velocity.y") { velY = float(d); return true; }
    if (f == "acceleration.x") { accX = float(d); return true; }
    if (f == "acceleration.y") { accY = float(d); return true; }
    if (f == "drag.x") { dragX = float(d); return true; }
    if (f == "drag.y") { dragY = float(d); return true; }
    if (f == "maxVelocity.x") { maxVelX = float(d); return true; }
    if (f == "maxVelocity.y") { maxVelY = float(d); return true; }
    if (f == "angularVelocity") { angVel = float(d); return true; }
    if (f == "angularAcceleration") { angAcc = float(d); return true; }
    if (f == "angularDrag") { angDrag = float(d); return true; }
    if (f == "maxAngular") { maxAngular = float(d); return true; }
    if (f == "moves") { moves = toBool(v, true); return true; }
    if (f == "scale.x") { scaleX = float(d); return true; }
    if (f == "scale.y") { scaleY = float(d); return true; }
    if (f == "scrollFactor.x") { scrollX = float(d); return true; }
    if (f == "scrollFactor.y") { scrollY = float(d); return true; }
    if (f == "offset.x") { offsetX = float(d); hitboxOffset = false; return true; }
    if (f == "offset.y") { offsetY = float(d); hitboxOffset = false; return true; }
    if (f == "origin.x") { originX = float(d); return true; }
    if (f == "origin.y") { originY = float(d); return true; }
    if (f == "animation.curAnim.curFrame") {
        if (const Anim* a = curAnim(); a && !a->frames.empty()) {
            animFrame = clampv(int(d), 0, int(a->frames.size()) - 1);
            frame = a->frames[size_t(animFrame)];
        }
        return true;
    }
    if (f == "animation.curAnim.paused" || f == "animation.paused") { paused = toBool(v); return true; }
    if (f == "animation.curAnim.frameRate") {
        if (cur >= 0) anims[size_t(cur)].fps = d;
        return true;
    }
    if (f == "animation.frameIndex") {
        if (graphic) frame = clampv(int(d), 0, int(graphic->frames.size()) - 1);
        return true;
    }
    if (f == "animation.frameName") {  // Flixel: that frame of the atlas, the animation stopped
        const std::string n = toStr(v);
        if (graphic)
            for (size_t i = 0; i < graphic->frames.size(); ++i)
                if (graphic->frames[i].name == n) {
                    cur = -1;
                    frame = int(i);
                    finished = true;
                    break;
                }
        return true;
    }
    if (f == "text") { text.text = toStr(v); return true; }
    if (f == "size") { text.size = float(d); return true; }
    if (f == "borderSize") { text.borderSize = float(d); return true; }
    if (f == "fieldWidth") { text.fieldWidth = float(d); return true; }
    if (f == "blend") { blend = int(d); return true; }
    return false;
}

// ------------------------------------------------------------ Character --

void Character::recalcDance(bool initial) {
    const bool was = danceIdle;
    danceIdle = hasAnim("danceLeft" + idleSuffix) && hasAnim("danceRight" + idleSuffix);
    if (initial) danceEvery = danceIdle ? 1 : 2;
    else if (was != danceIdle) danceEvery = std::max(1, int(std::lround(danceIdle ? danceEvery / 2.0 : danceEvery * 2.0)));
}

void Character::dance() {
    if (skipDance || specialAnim) return;
    lastDanceAt = now;
    if (builtin) { lastAnim = "idle"; return; }
    if (danceIdle) {
        danced = !danced;
        playAnim((danced ? "danceRight" : "danceLeft") + idleSuffix);
    } else if (hasAnim("idle" + idleSuffix)) {
        playAnim("idle" + idleSuffix);
    }
}

static uint64_t gAnimSerial = 0;
uint64_t animSerial() { return gAnimSerial; }
static double gFrameStamp = 0;
void setFrameStamp(double t) { gFrameStamp = t; }
double frameStamp() { return gFrameStamp; }

void Character::playAnim(const std::string& n, bool force, bool rev, int startFrame) {
    specialAnim = false;
    lastAnim = n;
    lastAnimAt = now;
    lastAnimSerial = ++gAnimSerial;
    if (builtin) return;
    play(n, force, rev, startFrame);
    if (name == "gf" || name.rfind("gf-", 0) == 0) {
        if (n == "singLEFT") danced = true;
        else if (n == "singRIGHT") danced = false;
        if (n == "singUP" || n == "singDOWN") danced = !danced;
    }
}

void Character::sing(const std::string& anim, double noteMs) {
    holdTimer = 0;
    // Every note starts the pose over (issue #92: spam shows as spam), once a
    // frame: the frame's first note's (H-Slice's bfHit, issues #153 and #163).
    // Spam in several directions then changes pose every frame as in
    // H-Slice+JS, instead of the last lane hit taking it every frame.
    if (!builtin && !specialAnim && now == singFrame && gFrameStamp == singStamp && !(noteMs < singNoteMs)) return;
    singFrame = now;
    singStamp = gFrameStamp;
    singNoteMs = noteMs;
    playAnim(anim, true);
}

static int gPoseLength[2] = {0, 0};  // Options: Sing pose length (yours, the others')
static double gPoseRate = 1.0, gPoseMult = 1.0;  // the playback rate, JS Engine's singDurMult
void Character::setPoseLengths(int player, int others) {
    gPoseLength[0] = std::clamp(player, 0, 4);
    gPoseLength[1] = std::clamp(others, 0, 4);
}
void Character::setPoseTiming(double rate, double mult) {
    gPoseRate = rate > 0 ? rate : 1.0;
    gPoseMult = mult > 0 ? mult : 1.0;
}

void Character::updateChar(double dt, double stepMs, bool playerHolding) {
    now += dt;
    const std::string an = builtin ? lastAnim : curAnimName();
    const bool animDone = builtin ? (now - lastAnimAt > 0.4) : finished;
    if (heyTimer > 0) {
        heyTimer -= dt;
        if (heyTimer <= 0) {
            if (specialAnim && (an == "hey" || an == "cheer")) { specialAnim = false; dance(); }
            heyTimer = 0;
        }
    } else if (specialAnim && animDone) {
        specialAnim = false;
        dance();
    } else if (an.size() >= 4 && an.compare(an.size() - 4, 4, "miss") == 0 && animDone) {
        dance();
        finishAnim();
    }
    const bool singing = an.rfind("sing", 0) == 0;
    if (singing) holdTimer += dt;
    else if (isPlayer) holdTimer = 0;
    // Psych's, JS Engine's and Threadripper's stepCrochet * 0.0011 / playback
    // rate * singDuration, at the song's tempo of the moment (its BPM changes
    // too) and as short as that makes it (issue #167: poses were held at least
    // 0.2 s, so from about 330 BPM they no longer followed the song), times JS
    // Engine's singDurMult (the GF speed from 500 BPM). Options: Sing pose
    // length (#104) - Slow, Medium and Fast as at 100, 150 and 250 BPM
    // whatever the song's (Slow is Threadripper's Fixed); Full-Animation to
    // the end of the pose's animation too.
    const int mode = isPlayer ? gPoseLength[0] : gPoseLength[1];
    static constexpr double kFixedStep[5] = {0, 0, 150.0, 100.0, 60.0};
    const double step = mode >= 2 && mode <= 4 ? kFixedStep[mode] : stepMs;
    const double limit = step * 0.0011 / gPoseRate * singDuration * gPoseMult;
    const Anim* ca = builtin ? nullptr : curAnim();
    const bool waitAnim = mode == 1 && ca && !ca->loop && !finished;
    if (singing && holdTimer >= limit && !waitAnim) {
        const bool missAnim = an.size() >= 4 && an.compare(an.size() - 4, 4, "miss") == 0;
        if (!isPlayer || (!playerHolding && !missAnim)) {
            dance();
            holdTimer = 0;
        }
    }
    if (!builtin && finished && hasAnim(an + "-loop")) playAnim(an + "-loop");
}

bool Character::get(std::string_view f, Value& out) const {
    if (f == "holdTimer") { out = holdTimer; return true; }
    if (f == "heyTimer") { out = heyTimer; return true; }
    if (f == "specialAnim") { out = specialAnim; return true; }
    if (f == "stunned") { out = stunned; return true; }
    if (f == "skipDance") { out = skipDance; return true; }
    if (f == "danceIdle") { out = danceIdle; return true; }
    if (f == "danceEveryNumBeats") { out = double(danceEvery); return true; }
    if (f == "idleSuffix") { out = idleSuffix; return true; }
    if (f == "singDuration") { out = singDuration; return true; }
    if (f == "curCharacter") { out = name; return true; }
    if (f == "imageFile") {  // the JSON's image: its atlases, "a,b" for several (issue #74's Toggle Trail loads it)
        std::string s;
        for (const std::string& i : def.images) s += (s.empty() ? "" : ",") + i;
        out = s;
        return true;
    }
    if (f == "healthIcon") { out = icon; return true; }
    if (f == "isPlayer") { out = isPlayer; return true; }
    if (f == "hasMissAnimations") { out = hasMiss; return true; }
    if (f == "cameraPosition[0]") { out = double(camX); return true; }
    if (f == "cameraPosition[1]") { out = double(camY); return true; }
    if (f == "positionArray[0]") { out = double(posX); return true; }
    if (f == "positionArray[1]") { out = double(posY); return true; }
    if (f == "healthColorArray[0]") { out = double((barColor >> 16) & 255); return true; }
    if (f == "healthColorArray[1]") { out = double((barColor >> 8) & 255); return true; }
    if (f == "healthColorArray[2]") { out = double(barColor & 255); return true; }
    if (builtin && (f == "animation.curAnim.name" || f == "animation.name")) { out = lastAnim; return true; }
    return Sprite::get(f, out);
}

bool Character::set(std::string_view f, const Value& v) {
    if (f == "holdTimer") { holdTimer = toNum(v); return true; }
    if (f == "heyTimer") { heyTimer = toNum(v); return true; }
    if (f == "specialAnim") { specialAnim = toBool(v); return true; }
    if (f == "stunned") { stunned = toBool(v); return true; }
    if (f == "skipDance") { skipDance = toBool(v); return true; }
    if (f == "danceEveryNumBeats") { danceEvery = std::max(1, int(toNum(v, 2))); return true; }
    if (f == "idleSuffix") { idleSuffix = toStr(v); recalcDance(false); return true; }
    if (f == "singDuration") { singDuration = toNum(v, 4); return true; }
    if (f == "healthIcon") { icon = toStr(v); return true; }
    if (f == "cameraPosition[0]") { camX = float(toNum(v)); return true; }
    if (f == "cameraPosition[1]") { camY = float(toNum(v)); return true; }
    // Issue #212: what Char-Based notes and reloadHealthBarColors() read.
    for (int k = 0; k < 3; ++k)
        if (f == std::string("healthColorArray[") + char('0' + k) + "]") {
            const int sh = 16 - 8 * k;
            barColor = (barColor & ~(0xFFu << sh)) | (uint32_t(clampv(int(toNum(v)), 0, 255)) << sh);
            return true;
        }
    return Sprite::set(f, v);
}

// --------------------------------------------------------------- Camera --

void Camera::update(double dt, unsigned seed) {
    if (shakeTime > 0) {
        shakeTime -= float(dt);
        unsigned s = seed;
        shakeX = frand(s) * shakeIntensity * kW;
        shakeY = frand(s) * shakeIntensity * kH;
        if (shakeTime <= 0) shakeX = shakeY = 0;
    }
    if (flashTime > 0) flashTime = std::max(0.0f, flashTime - float(dt));
    if (fadeDur > 0 && fadeTime < fadeDur) {
        fadeTime = std::min(fadeDur, fadeTime + float(dt));
        const float k = fadeTime / fadeDur;
        fadeAlpha = fadeIn ? 1.0f - k : k;
        if (fadeClears && fadeTime >= fadeDur) fadeAlpha = 0, fadeDur = 0, fadeClears = false;
    }
}

bool Camera::get(std::string_view f, Value& out) const {
    if (f == "zoom") { out = double(zoom); return true; }
    if (f == "angle") { out = double(angle); return true; }
    if (f == "alpha") { out = double(alpha); return true; }
    if (f == "visible") { out = visible; return true; }
    if (f == "x") { out = double(x); return true; }
    if (f == "y") { out = double(y); return true; }
    if (f == "scroll.x") { out = double(scrollX); return true; }
    if (f == "scroll.y") { out = double(scrollY); return true; }
    if (f == "width") { out = double(kW); return true; }
    if (f == "height") { out = double(kH); return true; }
    if (f == "bgColor") { out = double(bgColor); return true; }
    return false;
}

bool Camera::set(std::string_view f, const Value& v) {
    const float d = float(toNum(v));
    if (f == "zoom") { zoom = d; return true; }
    if (f == "angle") { angle = d; return true; }
    if (f == "alpha") { alpha = clampv(d, 0.0f, 1.0f); return true; }
    if (f == "visible") { visible = toBool(v, true); return true; }
    if (f == "x") { x = d; return true; }
    if (f == "y") { y = d; return true; }
    if (f == "scroll.x") { scrollX = d; return true; }
    if (f == "scroll.y") { scrollY = d; return true; }
    if (f == "bgColor") { bgColor = uint32_t(int64_t(toNum(v))); return true; }
    return false;
}

// ---------------------------------------------------------------- Strum --

bool Strum::get(std::string_view f, Value& out) const {
    if (f == "x") { out = double(x); return true; }
    if (f == "y") { out = double(y); return true; }
    if (f == "alpha") { out = double(alpha); return true; }
    if (f == "angle") { out = double(angle); return true; }
    if (f == "visible") { out = visible; return true; }
    if (f == "scale.x") { out = double(scaleX); return true; }
    if (f == "scale.y") { out = double(scaleY); return true; }
    if (f == "direction") { out = double(direction); return true; }
    if (f == "downScroll") { out = downScroll; return true; }
    if (f == "texture") { out = texture; return true; }
    return false;
}

bool Strum::set(std::string_view f, const Value& v) {
    const float d = float(toNum(v));
    if (f == "x") { x = d; return true; }
    if (f == "y") { y = d; return true; }
    if (f == "alpha") { alpha = clampv(d, 0.0f, 1.0f); return true; }
    if (f == "angle") { angle = d; return true; }
    if (f == "visible") { visible = toBool(v, true); return true; }
    if (f == "scale.x") { scaleX = d; return true; }
    if (f == "scale.y") { scaleY = d; return true; }
    if (f == "direction") { direction = d; return true; }
    if (f == "downScroll") { downScroll = toBool(v); return true; }
    if (f == "texture") { texture = trim(toStr(v)); return true; }
    return false;
}

// ---------------------------------------------------------------- Scene --

Cam Scene::camFromName(std::string_view n) {
    const std::string l = toLower(n);
    if (l == "camhud" || l == "hud") return Cam::Hud;
    if (l == "camother" || l == "other") return Cam::Other;
    return Cam::Game;
}

namespace {
// A script camera's index by its own name or the name a script keeps it
// under (setVar), or -1.
int scriptCamIndex(const Scene& sc, std::string_view name) {
    std::string_view own = name;
    if (auto it = sc.camVars.find(name); it != sc.camVars.end()) own = it->second;
    if (own.rfind("__flxcam", 0) != 0) return -1;
    const std::string_view num = own.substr(8);
    if (num.empty() || num.size() > 4 || num.find_first_not_of("0123456789") != std::string_view::npos) return -1;
    const size_t i = size_t(std::atoi(std::string(num).c_str()));
    return i < sc.scriptCams.size() ? int(i) : -1;
}
}  // namespace

Camera* Scene::camera(std::string_view name) {
    const std::string l = toLower(name);
    if (l == "camgame" || l == "game" || l == "flxg.camera" || l == "camera") return &camGame;
    if (l == "camhud" || l == "hud") return &camHud;
    if (l == "camother" || l == "other") return &camOther;
    if (const int i = scriptCamIndex(*this, name); i >= 0) return &scriptCams[size_t(i)].cam;
    return nullptr;
}

Cam Scene::camByName(std::string_view name) const {
    const std::string l = toLower(name);
    if (l == "camhud" || l == "hud") return Cam::Hud;
    if (l == "camother" || l == "other") return Cam::Other;
    if (l == "camgame" || l == "game") return Cam::Game;
    if (const int i = scriptCamIndex(*this, name); i >= 0) return Cam(kScriptCam0 + i);
    return Cam::Game;
}

Camera& Scene::cam(Cam c) {
    return const_cast<Camera&>(std::as_const(*this).cam(c));
}

const Camera& Scene::cam(Cam c) const {
    switch (c) {
        case Cam::Game: return camGame;
        case Cam::Hud: return camHud;
        case Cam::Other: return camOther;
    }
    const size_t i = size_t(c) - size_t(kScriptCam0);
    return i < scriptCams.size() ? scriptCams[i].cam : camOther;
}

std::string Scene::camName(Cam c) const {
    switch (c) {
        case Cam::Game: return "camGame";
        case Cam::Hud: return "camHUD";
        case Cam::Other: return "camOther";
    }
    const size_t i = size_t(c) - size_t(kScriptCam0);
    return i < scriptCams.size() ? scriptCams[i].name : "camOther";
}

Cam Scene::newCamera(float x, float y, float zoom) {
    if (scriptCams.size() >= kMaxScriptCams) return Cam::Other;  // more than any song makes: the top one
    ScriptCamera c;
    c.name = "__flxcam" + std::to_string(scriptCams.size());
    c.cam.x = x;
    c.cam.y = y;
    c.cam.zoom = zoom > 0 ? zoom : 1;  // FlxCamera's zoom 0 is its default zoom, 1
    scriptCams.push_back(std::move(c));
    return Cam(kScriptCam0 + int(scriptCams.size()) - 1);
}

void Scene::listCamera(Cam c, int pos) {
    unlistCamera(c);  // a camera added again moves (Flixel moves its display object)
    const size_t at = pos < 0 ? camList.size() : std::min(size_t(pos), camList.size());
    camList.insert(camList.begin() + std::ptrdiff_t(at), c);
}

void Scene::unlistCamera(Cam c) { camList.erase(std::remove(camList.begin(), camList.end(), c), camList.end()); }

Character* Scene::character(std::string_view n) const {
    const std::string l = toLower(n);
    if (l == "bf" || l == "boyfriend" || l == "0" || l == "player" || l == "boyfriendgroup") return bf.get();
    if (l == "dad" || l == "opponent" || l == "1" || l == "dadgroup") return dad.get();
    if (l == "gf" || l == "girlfriend" || l == "2" || l == "gfgroup") return gf.get();
    return nullptr;
}

Sprite* Scene::find(std::string_view name) const {
    if (auto it = objects.find(name); it != objects.end()) return it->second.get();
    if (Character* c = character(name)) return c;
    if (auto it = hud.find(name); it != hud.end()) return it->second.get();
    // A name a script kept a sprite under (setVar): one step, never a chain.
    if (auto v = spriteVars.find(name); v != spriteVars.end() && v->second != name) {
        if (auto it = objects.find(v->second); it != objects.end()) return it->second.get();
        if (Character* c = character(v->second)) return c;
        if (auto it = hud.find(v->second); it != hud.end()) return it->second.get();
    }
    return nullptr;
}

void Scene::addBehindCharacters(const SpritePtr& s) {
    remove(s);
    // Psych inserts below the lowest character group.
    size_t pos = order.size();
    for (size_t i = 0; i < order.size(); ++i) {
        const Sprite* o = order[i].get();
        if (o == gfMarker.get() || o == dad.get() || o == bf.get() || o == gf.get()) { pos = i; break; }
    }
    order.insert(order.begin() + std::ptrdiff_t(pos), s);
    s->inScene = true;
}

void Scene::addFront(const SpritePtr& s) {
    remove(s);
    order.push_back(s);
    s->inScene = true;
}

void Scene::remove(const SpritePtr& s) {
    order.erase(std::remove(order.begin(), order.end(), s), order.end());
    s->inScene = false;
    if (s->kind == Kind::Character)  // its ghosts go with it
        ghosts.erase(std::remove_if(ghosts.begin(), ghosts.end(), [&](const Ghost& g) { return g.owner == s.get(); }),
                     ghosts.end());
}

// ---------------------------------------------------------------- ghosts --

namespace {
// What a ghost starts from: the singer's frames, place, flips and scale
// (and the offset and origin that place its frame as the singer's).
void ghostFrom(Sprite& g, const Character& c) {
    g.kind = Kind::Sprite;
    g.graphic = c.graphic;
    g.x = c.x;
    g.y = c.y;
    g.width = c.width;
    g.height = c.height;
    g.frameW = c.frameW;
    g.frameH = c.frameH;
    g.offsetX = c.offsetX;
    g.offsetY = c.offsetY;
    g.originX = c.originX;
    g.originY = c.originY;
    g.scaleX = c.scaleX;
    g.scaleY = c.scaleY;
    g.scrollX = c.scrollX;
    g.scrollY = c.scrollY;
    g.flipX = c.flipX;
    g.flipY = c.flipY;
    g.antialiasing = c.antialiasing;
    g.cam = c.cam;
    g.frame = c.frame;
}

// FlxG.random for the ghosts: xorshift32, 0 <= r < 1.
float ghostRandom() {
    static uint32_t st = 0x9E3779B9u;
    st ^= st << 13;
    st ^= st >> 17;
    st ^= st << 5;
    return float(st >> 8) / float(1u << 24);
}
float ghostRange(float lo, float hi) { return lo + (hi - lo) * ghostRandom(); }
}  // namespace

bool Scene::coin() { return ghostRandom() < 0.5f; }

void Scene::doubleGhost(const Character& c, const std::string& anim, uint32_t tint) {
    if (!c.graphic) return;
    const Anim* a = nullptr;
    for (const Anim& x : c.anims)
        if (x.name == anim) { a = &x; break; }
    if (!a) return;
    Ghost* g = nullptr;
    for (Ghost& x : ghosts)
        if (x.group == kGhostDouble && x.owner == &c) { g = &x; break; }
    if (!g) {
        ghosts.emplace_back();
        g = &ghosts.back();
        g->owner = &c;
        g->group = kGhostDouble;
    }
    ghostFrom(g->spr, c);
    g->spr.anims.assign(1, *a);
    g->spr.cur = -1;
    g->spr.play(a->name, true);
    g->spr.color = tint & 0xFFFFFF;
    g->spr.velX = g->spr.velY = 0;
    g->alpha0 = g->spr.alpha = 0.8f;
    g->life = 0.75;
    g->t = 0;
}

bool Scene::crossFade(const Character& c, uint8_t group, int limit, int mode, bool isDad, uint32_t tint) {
    const Anim* a = c.curAnim();
    if (!c.graphic || !a || a->frames.empty()) return false;
    int n = 0;
    for (const Ghost& x : ghosts) n += x.group == group;
    if (n >= limit) return false;
    Ghost g;
    g.owner = &c;
    g.group = group;
    ghostFrom(g.spr, c);
    // CrossFade.hx: the singer's animation now as "cur", at 24 fps, from the
    // frame it shows, once; the singer's offset as it is.
    Anim cur;
    cur.name = "cur";
    cur.frames = a->frames;
    cur.fps = 24;
    g.spr.anims.push_back(std::move(cur));
    g.spr.play("cur", true, false, c.animFrame);
    g.spr.offsetX = c.offsetX;
    g.spr.offsetY = c.offsetY;
    float dx, dy, velo = 12 * 5;
    switch (mode) {
        case 1:  // Static
            dx = 60;
            dy = -50;
            velo = 0;
            break;
        case 2:  // Eccentric
            dx = ghostRange(-20, 90);
            dy = ghostRange(-80, 80);
            velo = 12 * 8;
            break;
        default:  // Mid-Fight Masses
            dx = ghostRange(0, 60);
            dy = ghostRange(-50, 50);
            break;
    }
    g.spr.x = c.x + dx;
    g.spr.y = c.y + dy;
    const bool most = ghostRandom() < 0.7f;  // FlxG.random.bool(70)
    g.spr.velX = (isDad ? (most ? -velo : velo) : (most ? velo : -velo));
    g.spr.color = tint & 0xFFFFFF;
    g.alpha0 = g.spr.alpha = 0.3f;
    g.life = 0.35;
    ghosts.push_back(std::move(g));
    return true;
}

int Scene::memberCount() const { return memberIndex(order.size()); }

int Scene::span(size_t pos) const {
    if (pos >= order.size()) return 1;
    const Sprite* s = order[pos].get();
    if (s && s == hudMarker.get()) return int(std::size(kHudMembers));
    if (s && s == iconMarker.get()) return int(std::size(kIconMembers));
    return 1;
}

int Scene::memberIndex(size_t pos) const {
    int m = 0;
    for (size_t i = 0; i < pos && i < order.size(); ++i)
        if (!inGfGroup(i)) m += span(i);
    return m;
}

size_t Scene::insertPos(int member) const {
    // The first place with that many members before it that is not inside
    // gfGroup: inserting just past gfGroup goes after gf too.
    int m = 0;
    size_t i = 0;
    for (; i < order.size(); ++i) {
        if (inGfGroup(i)) continue;
        if (m >= member) break;
        const int k = span(i);
        if (k > 1 && member < m + k) {
            // Among a marker's HUD members: before what it draws, or after it
            // from healthBarBG on (the bar is drawn after the notes) and from
            // scoreTxt on (after the icons).
            const int j = member - m;
            return order[i] == hudMarker ? (j >= 6 ? i + 1 : i) : (j >= 2 ? i + 1 : i);
        }
        m += k;
    }
    return i;
}

SpritePtr Scene::member(int index) const {
    if (index < 0) return nullptr;
    int m = 0;
    for (size_t i = 0; i < order.size(); ++i) {
        if (inGfGroup(i)) continue;
        const int k = span(i);
        if (index < m + k) return order[i];
        m += k;
    }
    return nullptr;
}

void Scene::insertMember(int member, const SpritePtr& s) {
    remove(s);
    order.insert(order.begin() + std::ptrdiff_t(insertPos(std::max(0, member))), s);
    s->inScene = true;
}

int Scene::indexOf(std::string_view name) const {
    const Sprite* target = nullptr;
    const std::string l = toLower(name);
    if (l == "gfgroup") target = gfMarker.get();
    else target = find(name);
    for (size_t i = 0; target && i < order.size(); ++i)
        if (order[i].get() == target) return memberIndex(inGfGroup(i) ? i - 1 : i);  // gf: gfGroup's index
    // Psych's HUD objects: their places among the markers' members (issue #196).
    auto among = [&](const SpritePtr& marker, const auto& names) -> int {
        for (size_t j = 0; marker && j < std::size(names); ++j) {
            if (l != toLower(names[j])) continue;
            for (size_t i = 0; i < order.size(); ++i)
                if (order[i] == marker) return memberIndex(i) + int(j);
        }
        return -1;
    };
    if (const int at = among(hudMarker, kHudMembers); at >= 0) return at;
    return among(iconMarker, kIconMembers);
}

void Scene::setOrder(std::string_view name, int pos) {
    // Psych: remove(obj) then insert(position, obj), so a sprite made but
    // never added (makeAnimatedLuaSprite without addLuaSprite, as extra
    // character scripts do) joins the scene there. gfGroup moves with gf.
    const std::string l = toLower(name);
    const Sprite* target = l == "gfgroup" ? gfMarker.get() : find(name);
    std::vector<SpritePtr> moving;
    for (size_t i = 0; target && i < order.size(); ++i) {
        if (order[i].get() != target) continue;
        const bool withGf = order[i] == gfMarker && inGfGroup(i + 1);
        moving.assign(order.begin() + std::ptrdiff_t(i), order.begin() + std::ptrdiff_t(i + (withGf ? 2 : 1)));
        order.erase(order.begin() + std::ptrdiff_t(i), order.begin() + std::ptrdiff_t(i + moving.size()));
        break;
    }
    if (moving.empty()) {
        const auto it = objects.find(name);
        if (it == objects.end() || !it->second) return;
        moving.push_back(it->second);
    }
    const size_t at = insertPos(clampv(pos, 0, memberCount()));
    order.insert(order.begin() + std::ptrdiff_t(at), moving.begin(), moving.end());
    for (const SpritePtr& s : moving) s->inScene = true;
}

Strum* Scene::strumByGroup(std::string_view group, int index) {
    const std::string g = toLower(group);
    int i = index;
    if (g == "playerstrums") i = keys + index;
    else if (g == "opponentstrums") i = index;
    else if (g != "strumlinenotes") return nullptr;
    if (i < 0 || i >= int(strums.size())) return nullptr;
    if ((g == "playerstrums" || g == "opponentstrums") && (index < 0 || index >= keys)) return nullptr;
    return &strums[size_t(i)];
}

bool Scene::getProp(std::string_view path, Value& out) const {
    std::string_view head, rest;
    splitHead(path, head, rest);
    const std::string h = toLower(head);
    Scene* self = const_cast<Scene*>(this);
    if (Camera* c = self->camera(head); c && !rest.empty()) return c->get(rest, out);
    // camFollow is where the camera is heading; camFollowPos (Psych 0.6,
    // JS Engine) is where it is now: the centre of camGame.
    if (h == "camfollow") {
        if (rest == "x") { out = double(followX); return true; }
        if (rest == "y") { out = double(followY); return true; }
        return false;
    }
    if (h == "camfollowpos") {
        if (rest == "x") { out = double(camGame.scrollX + kW * 0.5f); return true; }
        if (rest == "y") { out = double(camGame.scrollY + kH * 0.5f); return true; }
        return false;
    }
    if (const float* off = camOffsetOf(stage, h)) {  // boyfriendCameraOffset[0] and friends
        if (rest != "[0]" && rest != "[1]") return false;
        out = double(off[rest == "[1]" ? 1 : 0]);
        return true;
    }
    if (path == "defaultCamZoom") { out = defaultCamZoom; return true; }
    if (path == "cameraSpeed") { out = cameraSpeed; return true; }
    if (path == "camZooming") { out = camZooming; return true; }
    if (path == "camZoomingMult" || path == "camBopIntensity") { out = camZoomingMult; return true; }
    if (path == "camBopInterval") { out = camBopInterval; return true; }
    if (path == "camZoomingDecay") { out = camZoomingDecay; return true; }
    if (path == "isCameraOnForcedPos") { out = camForced; return true; }
    if (path == "gfSpeed") { out = gfSpeed; return true; }
    if (h == "playerstrums" || h == "opponentstrums" || h == "strumlinenotes") {
        if (rest == "length") {
            out = double(h == "strumlinenotes" ? strums.size() : size_t(keys));
            return true;
        }
        if (rest.rfind("members[", 0) == 0) {
            const size_t e = rest.find(']');
            if (e == std::string_view::npos) return false;
            const int idx = std::atoi(std::string(rest.substr(8, e - 8)).c_str());
            std::string_view f = rest.substr(e + 1);
            if (!f.empty() && f[0] == '.') f.remove_prefix(1);
            if (const Strum* s = self->strumByGroup(head, idx)) return s->get(f, out);
        }
        return false;
    }
    if (h == "boyfriendgroup" || h == "dadgroup" || h == "gfgroup") {
        const Character* c = character(h);
        if (!c) return false;
        if (rest == "x") { out = double(c->groupX); return true; }
        if (rest == "y") { out = double(c->groupY); return true; }
        return c->get(rest, out);
    }
    if (const Sprite* s = find(head)) {
        if (rest.empty()) { out = std::string(head); return true; }
        return s->get(rest, out);
    }
    if (auto it = vars.find(path); it != vars.end()) { out = it->second; return true; }
    return false;
}

bool Scene::setProp(std::string_view path, const Value& v) {
    std::string_view head, rest;
    splitHead(path, head, rest);
    const std::string h = toLower(head);
    if (Camera* c = camera(head); c && !rest.empty()) return c->set(rest, v);
    if (h == "camfollow") {
        if (rest == "x") { followX = float(toNum(v)); return true; }
        if (rest == "y") { followY = float(toNum(v)); return true; }
        return false;
    }
    if (h == "camfollowpos") {  // moves the camera itself
        if (rest == "x") { camGame.scrollX = float(toNum(v)) - kW * 0.5f; return true; }
        if (rest == "y") { camGame.scrollY = float(toNum(v)) - kH * 0.5f; return true; }
        return false;
    }
    if (const float* off = camOffsetOf(stage, h)) {
        if (rest != "[0]" && rest != "[1]") return false;
        const_cast<float*>(off)[rest == "[1]" ? 1 : 0] = float(toNum(v));
        return true;
    }
    if (path == "defaultCamZoom") { defaultCamZoom = toNum(v, defaultCamZoom); return true; }
    if (path == "cameraSpeed") { cameraSpeed = toNum(v, 1); return true; }
    if (path == "camZooming") { camZooming = toBool(v); return true; }
    if (path == "camZoomingMult" || path == "camBopIntensity") { camZoomingMult = toNum(v, 1); return true; }
    if (path == "camBopInterval") {
        const double d = toNum(v, 4);
        camBopInterval = std::isfinite(d) ? std::max(0.0, d) : 4.0;
        return true;
    }
    if (path == "camZoomingDecay") { camZoomingDecay = toNum(v, 1); return true; }
    if (path == "isCameraOnForcedPos") { camForced = toBool(v); return true; }
    if (path == "gfSpeed") { gfSpeed = std::max(1.0, toNum(v, 1)); return true; }
    if (h == "playerstrums" || h == "opponentstrums" || h == "strumlinenotes") {
        if (rest.rfind("members[", 0) != 0) return false;
        const size_t e = rest.find(']');
        if (e == std::string_view::npos) return false;
        const int idx = std::atoi(std::string(rest.substr(8, e - 8)).c_str());
        std::string_view f = rest.substr(e + 1);
        if (!f.empty() && f[0] == '.') f.remove_prefix(1);
        if (Strum* s = strumByGroup(head, idx)) return s->set(f, v);
        return false;
    }
    if (h == "boyfriendgroup" || h == "dadgroup" || h == "gfgroup") {
        Character* c = character(h);
        if (!c) return false;
        if (rest == "x") { const float nx = float(toNum(v)); c->x += nx - c->groupX; c->groupX = nx; return true; }
        if (rest == "y") { const float ny = float(toNum(v)); c->y += ny - c->groupY; c->groupY = ny; return true; }
        return c->set(rest, v);
    }
    if (Sprite* s = find(head)) return !rest.empty() && s->set(rest, v);
    vars[std::string(path)] = v;
    return true;
}

void Scene::tween(Tween tw) {
    if (!tw.tag.empty()) cancelTween(tw.tag);
    tw.dur = std::max(1e-6, tw.dur);
    tweens.push_back(std::move(tw));
}

void Scene::cancelTween(std::string_view tag) {
    tweens.erase(std::remove_if(tweens.begin(), tweens.end(), [&](const Tween& t) { return t.tag == tag; }), tweens.end());
}

void Scene::timer(Timer t) {
    if (!t.tag.empty()) cancelTimer(t.tag);
    t.time = std::max(0.0, t.time);
    timers.push_back(std::move(t));
}

void Scene::cancelTimer(std::string_view tag) {
    timers.erase(std::remove_if(timers.begin(), timers.end(), [&](const Timer& t) { return t.tag == tag; }), timers.end());
}

void Scene::cameraTarget(float& x, float& y, int who) const {
    const Character* c = who == 0 ? bf.get() : who == 1 ? dad.get() : gf.get();
    if (!c) {
        x = followX;
        y = followY;
        return;
    }
    const float mx = c->x + c->width * 0.5f, my = c->y + c->height * 0.5f;
    if (who == 1) {
        x = mx + 150 + c->camX + stage.camDad[0];
        y = my - 100 + c->camY + stage.camDad[1];
    } else if (who == 0) {
        x = mx - 100 - c->camX + stage.camBf[0];
        y = my - 100 + c->camY + stage.camBf[1];
    } else {
        x = mx + c->camX + stage.camGf[0];
        y = my + c->camY + stage.camGf[1];
    }
}

void Scene::focusOn(int who) {
    if (camForced) return;
    cameraTarget(followX, followY, who);
}

void Scene::update(double dt, double stepMs, bool playerHolding) {
    now += dt;
    ++frameSeed;
    // Tweens (a completion may start new tweens, so iterate by index).
    for (size_t i = 0; i < tweens.size();) {
        Tween& tw = tweens[i];
        if (tw.delay > 0) { tw.delay -= dt; ++i; continue; }
        // An empty target tweens a top-level value such as defaultCamZoom.
        auto pathOf = [&](const std::string& field) { return tw.target.empty() ? field : tw.target + "." + field; };
        if (!tw.isColor)
            for (Tween::Field& f : tw.fields)
                if (!f.init) {
                    Value cur;
                    f.from = getAnyProp(pathOf(f.name), cur) ? toNum(cur, f.to) : f.to;
                    f.init = true;
                }
        tw.t += dt;
        const double k = psych::ease(tw.ease, tw.t / tw.dur);
        if (tw.isColor) {
            setAnyProp(pathOf("color"), double(lerpRgb(tw.c0, tw.c1, k)));
        } else {
            for (const Tween::Field& f : tw.fields) setAnyProp(pathOf(f.name), f.from + (f.to - f.from) * k);
        }
        if (tw.t >= tw.dur) {
            Completion c;
            c.script = tw.script;
            c.tag = tw.tag;
            c.fn = tw.onComplete;
            completions.push_back(std::move(c));
            tweens.erase(tweens.begin() + std::ptrdiff_t(i));
            continue;
        }
        ++i;
    }
    for (size_t i = 0; i < timers.size();) {
        Timer& t = timers[i];
        t.t += dt;
        bool removeIt = false;
        int guard = 0;
        while (t.t >= t.time && guard++ < 64) {
            t.t -= t.time;
            ++t.done;
            Completion c;
            c.timer = true;
            c.script = t.script;
            c.tag = t.tag;
            c.loops = t.loops;
            c.left = t.loops > 0 ? std::max(0, t.loops - t.done) : 0;
            completions.push_back(c);
            if (t.loops > 0 && t.done >= t.loops) { removeIt = true; break; }
            if (t.time <= 0) break;
        }
        if (removeIt) timers.erase(timers.begin() + std::ptrdiff_t(i));
        else ++i;
    }
    // Sprites
    for (auto& kv : objects) {
        Sprite& s = *kv.second;
        if (!s.active) continue;
        s.updateAnim(dt);
        if (s.moves) s.updateMotion(dt);
        // Extra characters made by scripts behave like the main three.
        if (s.kind == Kind::Character && &s != bf.get() && &s != dad.get() && &s != gf.get())
            static_cast<Character&>(s).updateChar(dt, stepMs, false);
    }
    for (Character* c : {bf.get(), dad.get(), gf.get()}) {
        if (!c) continue;
        c->updateAnim(dt);
        c->updateChar(dt, stepMs, c == bf.get() && playerHolding);
    }
    // Ghosts (issue #74): they play on, drift and fade, and go when faded.
    for (size_t i = 0; i < ghosts.size();) {
        Ghost& g = ghosts[i];
        g.t += dt;
        if (g.t >= g.life) {
            ghosts.erase(ghosts.begin() + std::ptrdiff_t(i));
            continue;
        }
        g.spr.alpha = g.alpha0 * float(1.0 - g.t / g.life);
        g.spr.updateAnim(dt);
        g.spr.updateMotion(dt);
        ++i;
    }
    camGame.update(dt, frameSeed * 7919u);
    camHud.update(dt, frameSeed * 104729u);
    camOther.update(dt, frameSeed * 1299709u);
    for (size_t i = 0; i < scriptCams.size(); ++i) scriptCams[i].cam.update(dt, frameSeed * unsigned(15485863u + 2u * i));
    // Built-in effects keep their own clock.
    auto tick = [&](const ShaderPtr& sh) {
        if (!sh || sh->timeRate == 0) return;
        std::vector<float>& t = sh->floats[sh->timeName];
        if (t.empty()) t.push_back(0);
        t[0] += float(dt) * sh->timeRate;
    };
    forEachCamera([&](Camera& c) {
        for (const ShaderPtr& sh : c.filters) tick(sh);
    });
    for (auto& kv : objects) {
        tick(kv.second->shader);
        for (ShaderPtr& sh : kv.second->moreShaders) tick(sh);
    }
    for (Character* c : {bf.get(), dad.get(), gf.get()})
        if (c) tick(c->shader);
    // Camera follow and zoom decay (Psych PlayState.update); with H-Slice+JS's
    // camera (issue #241), both faster with a higher BPM.
    const double bpmK = camFollowsBpm ? camBpmFactor(stepMs) : 1.0;
    const float tx = followX - kW * 0.5f, ty = followY - kH * 0.5f;
    const float rate = float(2.4 * cameraSpeed * bpmK);
    camGame.scrollX = approach(camGame.scrollX, tx, rate, float(dt));
    camGame.scrollY = approach(camGame.scrollY, ty, rate, float(dt));
    for (ScriptCamera& c : scriptCams)
        if (c.cam.followsGame) c.cam.scrollX = camGame.scrollX, c.cam.scrollY = camGame.scrollY;
    if (camZooming) {
        // The zoom drifts back to its default, except while a tween (a zoom
        // event, a script) is moving it: the tween wins.
        auto tweened = [&](const Camera& c) {
            for (const Tween& t : tweens) {
                if (t.delay > 0 || camera(t.target) != &c) continue;
                for (const Tween::Field& f : t.fields)
                    if (f.name == "zoom") return true;
            }
            return false;
        };
        const float zr = float(3.125 * camZoomingDecay * bpmK);
        if (!tweened(camGame)) camGame.zoom = approach(camGame.zoom, float(defaultCamZoom), zr, float(dt));
        if (!tweened(camHud)) camHud.zoom = approach(camHud.zoom, 1.0f, zr, float(dt));
    }
}

const char* const kFlixelDefaultFile = "embedded:flixel/images/logo/default.png";

GraphicPtr flixelDefaultGraphic() {
    static const GraphicPtr g = [] {
        auto p = std::make_shared<Graphic>();
        p->files.push_back(kFlixelDefaultFile);
        p->sizes.push_back({16, 16});
        psych::AtlasFrame f;
        f.name = "default";
        f.w = f.fw = 16;
        f.h = f.fh = 16;
        p->frames.push_back(f);
        return p;
    }();
    return g;
}

void checkEmptyFrame(Sprite& s) {
    if (s.kind != Kind::Sprite || (!s.shader && s.moreShaders.empty())) return;
    if (s.graphic) {
        if (!s.graphic->noFrameData) return;
        // Flixel's sprite never had a frame (issue #254): updateHitbox left
        // its offset at 0 however big the picture the game showed.
        if (s.hitboxOffset) s.offsetX = s.offsetY = 0;
    }
    s.setGraphic(flixelDefaultGraphic());
}

bool readFile(const std::string& path, std::string& out) {
    if (path == kFlixelDefaultFile) {
        out.assign(reinterpret_cast<const char*>(kFlixelDefaultPng), kFlixelDefaultPngSize);
        return true;
    }
    return vfs::read(path, out);  // a mod's zip too
}

}  // namespace gh::scene
