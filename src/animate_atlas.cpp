#include "animate_atlas.hpp"

#include <algorithm>
#include <cmath>

#include "common.hpp"
#include "json.hpp"

namespace gh::psych {

namespace {

using json::Document;
using json::Type;
using json::Value;

std::string_view withoutBom(std::string_view s) {
    if (s.size() >= 3 && (unsigned char)s[0] == 0xEF && (unsigned char)s[1] == 0xBB && (unsigned char)s[2] == 0xBF)
        s.remove_prefix(3);
    return s;
}

// A field by its optimised name, else its long one.
const Value* field(const Document& d, const Value& o, std::string_view shortName, std::string_view longName) {
    if (o.type != Type::Object) return nullptr;
    if (const Value* v = d.get(o, shortName)) return v;
    return longName.empty() ? nullptr : d.get(o, longName);
}

std::string_view text(const Document& d, const Value* v) { return v && v->type == Type::String ? d.str(*v) : std::string_view(); }

float number(const Value* v, double def) {
    const double x = Document::num(v, def);
    return float(std::isfinite(x) ? x : def);
}

// out = p after c: a point goes through c, then p.
void compose(const float* p, const float* c, float* out) {
    const float a = p[0] * c[0] + p[2] * c[1], b = p[1] * c[0] + p[3] * c[1];
    const float cc = p[0] * c[2] + p[2] * c[3], dd = p[1] * c[2] + p[3] * c[3];
    const float tx = p[0] * c[4] + p[2] * c[5] + p[4], ty = p[1] * c[4] + p[3] * c[5] + p[5];
    out[0] = a, out[1] = b, out[2] = cc, out[3] = dd, out[4] = tx, out[5] = ty;
}

// An instance's matrix: "MX" [a, b, c, d, tx, ty], or "M3D" / "Matrix3D",
// sixteen numbers or {"m00", "m01", ...}, of which a 2D picture uses six.
void readMatrix(const Document& d, const Value& o, float* m) {
    auto at = [&](const Value& arr, size_t i, int k) { m[k] = number(&d.at(arr, i), k == 0 || k == 3 ? 1 : 0); };
    if (const Value* mx = field(d, o, "MX", "Matrix"); mx && mx->type == Type::Array && d.size(*mx) >= 6) {
        for (int k = 0; k < 6; ++k) at(*mx, size_t(k), k);
        return;
    }
    const Value* m3 = field(d, o, "M3D", "Matrix3D");
    if (!m3) return;
    static const size_t kAt[6] = {0, 1, 4, 5, 12, 13};
    static const char* const kNames[6] = {"m00", "m01", "m10", "m11", "m30", "m31"};
    if (m3->type == Type::Array && d.size(*m3) >= 14) {
        for (int k = 0; k < 6; ++k) at(*m3, kAt[k], k);
    } else if (m3->type == Type::Object) {
        for (int k = 0; k < 6; ++k) m[k] = number(d.get(*m3, kNames[k]), k == 0 || k == 3 ? 1 : 0);
    }
}

// A symbol instance's colour effect, as multipliers: its alpha, its
// brightness (darker only), its tint (mixed in as a multiplier) or its
// advanced multipliers. Offsets are left out.
void readColor(const Document& d, const Value& o, float* mul) {
    const Value* c = field(d, o, "C", "color");
    if (!c || c->type != Type::Object) return;
    const std::string mode = toLower(text(d, field(d, *c, "M", "mode")));
    auto n = [&](std::string_view a, std::string_view b, double def) { return number(field(d, *c, a, b), def); };
    if (mode == "ca" || mode == "alpha") {
        mul[3] = n("AM", "alphaMultiplier", 1);
    } else if (mode == "cbrt" || mode == "brightness") {
        const float b = n("BRT", "brightness", 0);
        if (b < 0) mul[0] = mul[1] = mul[2] = std::max(0.0f, 1 + b);
    } else if (mode == "t" || mode == "tint") {
        const float k = clampv(n("TM", "tintMultiplier", 0), 0.0f, 1.0f);
        const uint32_t tc = parseColor(text(d, field(d, *c, "TC", "tintColor")), 0xFFFFFFFFu);
        for (int i = 0; i < 3; ++i) mul[i] = 1 - k + k * float((tc >> (16 - 8 * i)) & 255) / 255.0f;
    } else if (mode == "ad" || mode == "advanced") {
        mul[0] = n("RM", "redMultiplier", 1);
        mul[1] = n("GM", "greenMultiplier", 1);
        mul[2] = n("BM", "blueMultiplier", 1);
        mul[3] = n("AM", "alphaMultiplier", 1);
    }
}

}  // namespace

bool AnimateAtlas::parse(std::string_view animation, const std::vector<std::string>& spritemaps, std::string* err) {
    *this = AnimateAtlas();
    auto fail = [&](const char* why) {
        if (err) *err = why;
        return false;
    };
    std::unordered_map<std::string, int> spriteIds;
    for (size_t si = 0; si < spritemaps.size(); ++si) {
        Document d;
        if (!d.parse(withoutBom(spritemaps[si]))) continue;
        const Value& r = d.root();
        std::string image = "spritemap" + std::to_string(si + 1) + ".png";
        if (const Value* meta = field(d, r, "meta", "META"))
            if (const std::string_view im = text(d, field(d, *meta, "image", "")); !im.empty()) image = std::string(im);
        images.push_back(image);
        const Value* atlas = field(d, r, "ATLAS", "atlas");
        const Value* list = atlas ? field(d, *atlas, "SPRITES", "sprites") : nullptr;
        if (!list || list->type != Type::Array) continue;
        for (size_t i = 0; i < d.size(*list); ++i) {
            const Value& item = d.at(*list, i);
            const Value* sp = field(d, item, "SPRITE", "sprite");
            if (!sp) sp = &item;
            AtlasFrame f;
            f.name = std::string(text(d, field(d, *sp, "name", "")));
            f.x = number(d.get(*sp, "x"), 0);
            f.y = number(d.get(*sp, "y"), 0);
            f.w = number(d.get(*sp, "w"), 0);
            f.h = number(d.get(*sp, "h"), 0);
            f.rotated = Document::boolean(d.get(*sp, "rotated"), false);
            f.fw = f.rotated ? f.h : f.w;
            f.fh = f.rotated ? f.w : f.h;
            f.tex = uint16_t(si);
            if (f.w <= 0 || f.h <= 0) continue;
            spriteIds.emplace(f.name, int(sprites.size()));
            sprites.push_back(std::move(f));
        }
    }
    if (sprites.empty()) return fail("no pieces in its spritemaps");

    Document d;
    std::string perr;
    if (!d.parse(withoutBom(animation), &perr)) {
        if (err) *err = "Animation.json: " + perr;
        return false;
    }
    const Value& r = d.root();
    const Value* an = field(d, r, "AN", "ANIMATION");
    const Value* sd = field(d, r, "SD", "SYMBOL_DICTIONARY");
    if (const Value* md = field(d, r, "MD", "metadata")) {
        const float f = number(field(d, *md, "FRT", "framerate"), 24);
        if (f > 0) fps = f;
    }
    // The symbols' names first: a timeline may place one written after it.
    const Value* syms = sd ? field(d, *sd, "S", "Symbols") : nullptr;
    if (syms && syms->type == Type::Array)
        for (size_t i = 0; i < d.size(*syms); ++i) {
            const std::string name(text(d, field(d, d.at(*syms, i), "SN", "SYMBOL_name")));
            ids_.emplace(name, int(i));
            names_.push_back(name);
        }
    symbols_.resize(names_.size());

    auto readTimeline = [&](const Value* tlv, Timeline& tl, bool isMain) {
        const Value* layers = tlv ? field(d, *tlv, "L", "LAYERS") : nullptr;
        if (!layers || layers->type != Type::Array) return;
        for (size_t li = 0; li < d.size(*layers); ++li) {
            const Value& L = d.at(*layers, li);
            // Masks, folders and guides draw nothing of their own.
            const std::string_view lt = text(d, field(d, L, "LT", "Layer_type"));
            if (lt == "Clp" || lt == "Clipper" || lt == "Fld" || lt == "Folder" || lt == "Gd" || lt == "Guide") continue;
            Layer layer;
            const Value* frs = field(d, L, "FR", "Frames");
            for (size_t fi = 0; frs && frs->type == Type::Array && fi < d.size(*frs); ++fi) {
                const Value& fr = d.at(*frs, fi);
                Keyframe k;
                k.index = std::max(0, int(number(field(d, fr, "I", "index"), 0)));
                k.duration = std::max(1, int(number(field(d, fr, "DU", "duration"), 1)));
                if (isMain)
                    if (const std::string_view label = text(d, field(d, fr, "N", "name")); !label.empty()) {
                        const bool seen = std::any_of(labels_.begin(), labels_.end(), [&](const Label& l) { return l.name == label; });
                        if (!seen) labels_.push_back({std::string(label), k.index, k.duration});
                    }
                k.el0 = uint32_t(elements_.size());
                const Value* es = field(d, fr, "E", "elements");
                for (size_t ei = 0; es && es->type == Type::Array && ei < d.size(*es); ++ei) {
                    const Value& e = d.at(*es, ei);
                    Element el;
                    if (const Value* asi = field(d, e, "ASI", "ATLAS_SPRITE_instance")) {
                        const auto it = spriteIds.find(std::string(text(d, field(d, *asi, "N", "name"))));
                        if (it == spriteIds.end()) continue;
                        el.sprite = it->second;
                        readMatrix(d, *asi, el.m);
                    } else if (const Value* si = field(d, e, "SI", "SYMBOL_Instance")) {
                        const auto it = ids_.find(std::string(text(d, field(d, *si, "SN", "SYMBOL_name"))));
                        if (it == ids_.end()) continue;
                        el.symbol = it->second;
                        readMatrix(d, *si, el.m);
                        readColor(d, *si, el.mul);
                        el.first = std::max(0, int(number(field(d, *si, "FF", "firstFrame"), 0)));
                        const std::string type = toLower(text(d, field(d, *si, "ST", "symbolType")));
                        const std::string loop = toLower(text(d, field(d, *si, "LP", "loop")));
                        if (type == "b" || type == "button" || loop == "sf" || loop == "singleframe") el.loop = 2;
                        else if (loop == "po" || loop == "playonce") el.loop = 1;
                    } else {
                        continue;
                    }
                    elements_.push_back(el);
                }
                k.count = uint32_t(elements_.size()) - k.el0;
                tl.length = std::max(tl.length, k.index + k.duration);
                layer.frames.push_back(k);
            }
            std::stable_sort(layer.frames.begin(), layer.frames.end(), [](const Keyframe& a, const Keyframe& b) { return a.index < b.index; });
            tl.layers.push_back(std::move(layer));
        }
    };
    if (syms && syms->type == Type::Array)
        for (size_t i = 0; i < d.size(*syms); ++i) readTimeline(field(d, d.at(*syms, i), "TL", "TIMELINE"), symbols_[i], false);
    if (an) {
        readTimeline(field(d, *an, "TL", "TIMELINE"), main_, true);
        if (const Value* sti = field(d, *an, "STI", "StageInstance"))
            if (const Value* si = field(d, *sti, "SI", "SYMBOL_Instance")) readMatrix(d, *si, stage_);
    }
    if (main_.length == 0 && std::none_of(symbols_.begin(), symbols_.end(), [](const Timeline& t) { return t.length > 0; }))
        return fail("Animation.json has no frames");
    return true;
}

int AnimateAtlas::length(int symbol) const {
    return symbol < int(symbols_.size()) ? timeline(symbol).length : 0;
}

bool AnimateAtlas::find(std::string_view name, bool labelsFirst, Clip& out) const {
    auto label = [&](bool anyCase) {
        for (const Label& l : labels_)
            if (anyCase ? equalsI(l.name, name) : l.name == name) {
                out = {-1, l.start, l.length};
                return true;
            }
        return false;
    };
    auto symbol = [&](bool anyCase) {
        for (size_t i = 0; i < names_.size(); ++i)
            if ((anyCase ? equalsI(names_[i], name) : names_[i] == name) && symbols_[i].length > 0) {
                out = {int(i), 0, symbols_[i].length};
                return true;
            }
        return false;
    };
    for (const bool anyCase : {false, true})
        if (labelsFirst ? (label(anyCase) || symbol(anyCase)) : (symbol(anyCase) || label(anyCase))) return true;
    return false;
}

void AnimateAtlas::flatten(int symbol, int frame, bool stageMatrix, std::vector<AnimatePiece>& out) const {
    out.clear();
    if (symbol >= int(symbols_.size())) return;
    static const float kIdentity[6] = {1, 0, 0, 1, 0, 0}, kOne[4] = {1, 1, 1, 1};
    flattenInto(timeline(symbol), frame, stageMatrix ? stage_ : kIdentity, kOne, 0, out);
}

void AnimateAtlas::flattenInto(const Timeline& tl, int frame, const float* m, const float* mul, int depth,
                               std::vector<AnimatePiece>& out) const {
    if (depth > 32 || out.size() >= 65536) return;  // a symbol placing itself, or no end of pieces
    // The bottom layer first: Animate lists the top one first.
    for (size_t li = tl.layers.size(); li-- > 0;) {
        const std::vector<Keyframe>& fr = tl.layers[li].frames;
        const auto it = std::upper_bound(fr.begin(), fr.end(), frame, [](int f, const Keyframe& k) { return f < k.index; });
        if (it == fr.begin()) continue;
        const Keyframe& k = *(it - 1);
        if (frame >= k.index + k.duration) continue;
        for (uint32_t e = k.el0; e < k.el0 + k.count; ++e) {
            const Element& el = elements_[e];
            AnimatePiece p;
            compose(m, el.m, p.m);
            for (int i = 0; i < 4; ++i) p.mul[i] = mul[i] * el.mul[i];
            if (el.sprite >= 0) {
                p.sprite = uint32_t(el.sprite);
                out.push_back(p);
                continue;
            }
            const Timeline& child = symbols_[size_t(el.symbol)];
            if (child.length <= 0) continue;
            const int elapsed = frame - k.index;
            int f = el.first;
            if (el.loop == 1) f = std::min(el.first + elapsed, child.length - 1);
            else if (el.loop == 0) f = (el.first + elapsed) % child.length;
            flattenInto(child, clampv(f, 0, child.length - 1), p.m, p.mul, depth + 1, out);
        }
    }
}

bool AnimateAtlas::bounds(const std::vector<AnimatePiece>& pieces, float box[4]) const {
    bool any = false;
    box[0] = box[1] = 1e30f;
    box[2] = box[3] = -1e30f;
    for (const AnimatePiece& p : pieces) {
        if (p.sprite >= sprites.size()) continue;
        const AtlasFrame& s = sprites[p.sprite];
        for (int k = 0; k < 4; ++k) {
            const float x = k == 1 || k == 2 ? s.fw : 0.0f, y = k >= 2 ? s.fh : 0.0f;
            const float wx = p.m[0] * x + p.m[2] * y + p.m[4], wy = p.m[1] * x + p.m[3] * y + p.m[5];
            box[0] = std::min(box[0], wx), box[1] = std::min(box[1], wy);
            box[2] = std::max(box[2], wx), box[3] = std::max(box[3], wy);
            any = true;
        }
    }
    return any;
}

}  // namespace gh::psych
