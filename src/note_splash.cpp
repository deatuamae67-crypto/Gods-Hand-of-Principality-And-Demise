// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

#include "note_splash.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <filesystem>

#include "common.hpp"
#include "json.hpp"
#include "scene.hpp"

namespace gh {

namespace {

const char* const kColours[4] = {"purple", "blue", "green", "red"};

// The text's lines, trimmed, without the empty ones (Psych 1.0 skips them).
std::vector<std::string> textLines(std::string_view text) {
    std::vector<std::string> out;
    size_t p = 0;
    if (text.size() >= 3 && (unsigned char)text[0] == 0xEF && (unsigned char)text[1] == 0xBB && (unsigned char)text[2] == 0xBF) p = 3;
    while (p <= text.size()) {
        size_t e = text.find('\n', p);
        if (e == std::string_view::npos) e = text.size();
        std::string line = trim(text.substr(p, e - p));
        if (!line.empty()) out.push_back(std::move(line));
        p = e + 1;
    }
    return out;
}

// Haxe's Std.parseInt / parseFloat on a word: its leading number, or `ok` false.
double leadingNumber(std::string_view w, bool& ok) {
    const std::string s(w);
    char* end = nullptr;
    const double v = std::strtod(s.c_str(), &end);
    ok = end != s.c_str() && std::isfinite(v);
    return ok ? v : 0.0;
}

std::vector<std::string_view> words(std::string_view line) {
    std::vector<std::string_view> out;
    size_t p = 0;
    while (p < line.size()) {
        while (p < line.size() && (line[p] == ' ' || line[p] == '\t')) ++p;
        size_t e = p;
        while (e < line.size() && line[e] != ' ' && line[e] != '\t') ++e;
        if (e > p) out.push_back(line.substr(p, e - p));
        p = e;
    }
    return out;
}

void rgbToHsv(uint32_t c, float& h, float& s, float& v) {
    const float r = float((c >> 16) & 255) / 255.0f, g = float((c >> 8) & 255) / 255.0f, b = float(c & 255) / 255.0f;
    const float mx = std::max({r, g, b}), mn = std::min({r, g, b}), d = mx - mn;
    v = mx;
    s = mx > 0 ? d / mx : 0;
    if (d <= 0) {
        h = 0;
        return;
    }
    if (mx == r) h = (g - b) / d / 6.0f;
    else if (mx == g) h = ((b - r) / d + 2.0f) / 6.0f;
    else h = ((r - g) / d + 4.0f) / 6.0f;
    if (h < 0) h += 1.0f;
}

}  // namespace

bool parseSplashTxt(std::string_view text, SplashConfig& out) {
    const std::vector<std::string> lines = textLines(text);
    if (lines.empty()) return false;
    out = SplashConfig{};
    out.txt = true;
    out.anim = lines[0];
    if (lines.size() > 1) {
        const auto w = words(lines[1]);
        bool ok = false;
        if (!w.empty()) {
            const double v = leadingNumber(w[0], ok);
            if (ok) out.fpsMin = int(v);
        }
        if (w.size() > 1) {
            const double v = leadingNumber(w[1], ok);
            if (ok) out.fpsMax = int(v);
        }
    }
    for (size_t i = 2; i < lines.size(); ++i) {
        const auto w = words(lines[i]);
        bool okX = false, okY = false;
        const float x = w.empty() ? 0.0f : float(leadingNumber(w[0], okX));
        const float y = w.size() < 2 ? 0.0f : float(leadingNumber(w[1], okY));
        out.offsets.push_back({okX ? x : 0.0f, okY ? y : 0.0f});
    }
    return true;
}

bool parseSplashJson(std::string_view text, SplashConfig& out) {
    json::Document doc;
    if (!doc.parse(text)) return false;
    const json::Value& root = doc.root();
    if (root.type != json::Type::Object) return false;
    out = SplashConfig{};
    out.json = true;
    out.scale = float(json::Document::num(doc.get(root, "scale"), 1.0));
    if (!(out.scale > 0) || !std::isfinite(out.scale)) out.scale = 1;
    out.allowRGB = json::Document::boolean(doc.get(root, "allowRGB"), true);
    if (const json::Value* rgb = doc.get(root, "rgb"); rgb && rgb->type == json::Type::Array) {
        for (size_t k = 0; k < 3 && k < doc.size(*rgb); ++k) {
            const json::Value& c = doc.at(*rgb, k);
            if (c.type != json::Type::Object) continue;  // null: the note's own colour
            out.rgbSet[k] = true;
            const char* parts[3] = {"r", "g", "b"};
            for (int j = 0; j < 3; ++j) {
                const double v = json::Document::num(doc.get(c, parts[j]), -1);
                out.rgb[k][j] = v < 0 || !std::isfinite(v) ? -1 : int(std::min(255.0, v));
            }
        }
    }
    const json::Value* anims = doc.get(root, "animations");
    if (anims && anims->type == json::Type::Object) {
        for (size_t i = 0; i < doc.size(*anims); ++i) {
            const json::Value& a = doc.valAt(*anims, i);
            if (a.type != json::Type::Object) continue;
            SplashConfig::Anim an;
            an.prefix = std::string(doc.strOr(doc.get(a, "prefix"), ""));
            an.noteData = int(json::Document::num(doc.get(a, "noteData"), 0));
            if (const json::Value* idx = doc.get(a, "indices"); idx && idx->type == json::Type::Array)
                for (size_t k = 0; k < doc.size(*idx); ++k) an.indices.push_back(int(json::Document::num(&doc.at(*idx, k), 0)));
            if (const json::Value* off = doc.get(a, "offsets"); off && off->type == json::Type::Array && doc.size(*off) >= 2) {
                an.offX = float(json::Document::num(&doc.at(*off, 0), 0));
                an.offY = float(json::Document::num(&doc.at(*off, 1), 0));
            }
            if (const json::Value* fps = doc.get(a, "fps"); fps && fps->type == json::Type::Array && doc.size(*fps) >= 2) {
                an.fpsMin = std::max(0, int(json::Document::num(&doc.at(*fps, 0), 22)));
                an.fpsMax = std::max(0, int(json::Document::num(&doc.at(*fps, 1), 26)));
            }
            if (!an.prefix.empty() && an.noteData >= 0) out.anims.push_back(std::move(an));
        }
    }
    return true;
}

SplashSkin buildSplashSkin(const std::vector<psych::AtlasFrame>& frames, const SplashConfig& cfg, SplashRules rules) {
    SplashSkin skin;
    skin.scale = cfg.scale;
    skin.allowRGB = cfg.allowRGB;
    for (int k = 0; k < 3; ++k) {
        skin.rgbSet[k] = cfg.rgbSet[k];
        for (int j = 0; j < 3; ++j) skin.rgb[k][j] = cfg.rgb[k][j];
    }
    if (cfg.json) {
        // Psych 1.0: each animation by its note data (direction + 4 x variant),
        // 0.95 of a note's width left of its receptor's corner and one up, less
        // 10 and its offsets. H-Slice puts it at the corner less its offsets
        // alone (issue #104): the way that centres the pictures on their
        // receptor is the one the offsets were made for.
        constexpr float kSwagW = 160.0f * 0.7f;
        std::vector<std::pair<int, SplashAnim>> byDir[4];
        double offPsych = 0, offSlice = 0;
        int measured = 0;
        for (const SplashConfig::Anim& an : cfg.anims) {
            SplashAnim a;
            a.frames = an.indices.empty() ? psych::framesByPrefix(frames, an.prefix) : psych::framesByIndices(frames, an.prefix, an.indices);
            if (a.frames.empty()) continue;
            a.fpsMin = an.fpsMin;
            a.fpsMax = std::max(an.fpsMin, an.fpsMax);
            a.offX = 10 + an.offX;
            a.offY = 10 + an.offY;
            // The first picture's middle from the receptor's corner, each way,
            // against the receptor's middle.
            const psych::AtlasFrame& f = frames[size_t(a.frames[0])];
            const float cx = -f.fx + (f.rotated ? f.h : f.w) * 0.5f - kSwagW * 0.5f;
            const float cy = -f.fy + (f.rotated ? f.w : f.h) * 0.5f - kSwagW * 0.5f;
            offPsych += std::fabs(cx - kSwagW * 0.95f - a.offX) + std::fabs(cy - kSwagW - a.offY);
            offSlice += std::fabs(cx - an.offX) + std::fabs(cy - an.offY);
            ++measured;
            byDir[an.noteData % 4].push_back({an.noteData / 4, std::move(a)});
        }
        // H-Slice's skins come within a few pixels of the middle that way
        // (Psych 1.0's are some 230 off it): said Psych 1.0's way.
        if (offSlice < offPsych && offSlice < 64.0 * measured)
            for (auto& dir : byDir)
                for (auto& p : dir) {
                    p.second.offX -= 10 + kSwagW * 0.95f;
                    p.second.offY -= 10 + kSwagW;
                }
        for (int d = 0; d < 4; ++d) {
            std::stable_sort(byDir[d].begin(), byDir[d].end(), [](const auto& a, const auto& b) { return a.first < b.first; });
            for (auto& p : byDir[d]) skin.variants[d].push_back(std::move(p.second));
        }
        return skin;
    }
    const std::string& name = cfg.txt ? cfg.anim : std::string("note splash");
    // Psych 0.7.3 moves a splash with no .txt by -58, -55 (its own atlas's
    // first offsets); a .txt with no offsets leaves it where it is.
    auto offsetOf = [&](int id) -> std::pair<float, float> {
        if (!cfg.txt) return {-58.0f, -55.0f};
        if (cfg.offsets.empty()) return {0.0f, 0.0f};
        const int n = int(cfg.offsets.size());
        return cfg.offsets[size_t(((id % n) + n) % n)];
    };
    if (rules == SplashRules::Psych063 && !cfg.txt) {
        // Psych 0.6.3: "note splash <colour> 1" and "... 2", 24 frames a second
        // give or take 2, at the sprite's offset of 10, 10.
        for (int n = 1; n <= 2; ++n)
            for (int d = 0; d < 4; ++d) {
                SplashAnim a;
                a.frames = psych::framesByPrefix(frames, name + " " + kColours[d] + " " + std::to_string(n));
                if (a.frames.empty()) continue;
                a.fpsMin = 22;
                a.fpsMax = 26;
                skin.variants[d].push_back(std::move(a));
            }
        return skin;
    }
    // Psych 0.7.3: as many variants as every direction has ("<anim> <colour>
    // <n>" for n = 1, 2...), each with its offset from the .txt.
    for (int n = 1;; ++n) {
        SplashAnim found[4];
        bool all = true;
        for (int d = 0; d < 4 && all; ++d) {
            found[d].frames = psych::framesByPrefix(frames, name + " " + kColours[d] + " " + std::to_string(n));
            all = !found[d].frames.empty();
        }
        if (!all) break;
        for (int d = 0; d < 4; ++d) {
            const auto off = offsetOf(d + (n - 1) * 4);
            found[d].fpsMin = cfg.fpsMin;
            found[d].fpsMax = std::max(cfg.fpsMin, cfg.fpsMax);
            found[d].offX = 10 + off.first;
            found[d].offY = 10 + off.second;
            skin.variants[d].push_back(std::move(found[d]));
        }
        if (n >= 64) break;  // an atlas of hundreds of variants: enough
    }
    return skin;
}

bool isSplashTemplateKey(std::string_view key) { return toLower(key).find("notesplashes/") != std::string::npos; }

std::string splashSkinPostfix(std::string_view skin, bool psych1) {
    const std::string t = trim(skin);
    if (t.empty() || equalsI(t, "Psych")) return std::string();
    std::string s = "-" + toLower(t);
    for (char& c : s)
        if (c == ' ') c = psych1 ? '-' : '_';
    return s;
}

std::vector<std::string> splashSkinNames(const std::vector<std::string>& roots) {
    namespace fs = std::filesystem;
    std::vector<std::string> out, files;
    auto add = [](std::vector<std::string>& v, const std::string& n) {
        if (n.empty() || equalsI(n, "Psych")) return;
        for (const std::string& o : v)
            if (equalsI(o, n)) return;
        v.push_back(n);
    };
    for (std::string r : roots) {
        if (r.empty()) continue;
        if (r.back() != '/' && r.back() != '\\') r += '/';
        const std::string dir = r + "images/noteSplashes/";
        std::string list;
        if (scene::readFile(dir + "list.txt", list))
            for (const std::string& line : textLines(list)) add(out, line);
        std::error_code ec;
        for (const auto& e : fs::directory_iterator(fs::path(std::u8string(dir.begin(), dir.end())), ec)) {
            const auto u = e.path().filename().u8string();
            const std::string n(u.begin(), u.end());
            const std::string pre = "noteSplashes-";
            if (n.size() > pre.size() + 4 && toLower(n).rfind(toLower(pre), 0) == 0 && endsWithI(n, ".png"))
                add(files, n.substr(pre.size(), n.size() - pre.size() - 4));
        }
    }
    std::sort(files.begin(), files.end());
    // A picture with no line in a list: named as its file says.
    for (const std::string& f : files) {
        bool listed = false;
        for (const std::string& o : out)
            if (equalsI(splashSkinPostfix(o, false), "-" + toLower(f)) || equalsI(splashSkinPostfix(o, true), "-" + toLower(f)))
                listed = true;
        if (!listed) add(out, f);
    }
    return out;
}

void colorSwapBetween(uint32_t from, uint32_t to, float out[3]) {
    float h0, s0, v0, h1, s1, v1;
    rgbToHsv(from, h0, s0, v0);
    rgbToHsv(to, h1, s1, v1);
    out[0] = h1 - h0;
    out[1] = s1 - s0;
    out[2] = v0 > 0 ? v1 / v0 - 1.0f : 0.0f;
}

NoteHeads measureNoteHeads(const uint8_t* rgba, int w, int h, const int rect[4][4]) {
    NoteHeads m;
    if (!rgba || w <= 0 || h <= 0) return m;
    for (int d = 0; d < 4; ++d) {
        const int x0 = std::clamp(rect[d][0], 0, w), y0 = std::clamp(rect[d][1], 0, h);
        const int x1 = std::clamp(rect[d][0] + rect[d][2], 0, w), y1 = std::clamp(rect[d][1] + rect[d][3], 0, h);
        double sum[3] = {0, 0, 0};
        int n = 0, pure = 0;
        for (int y = y0; y < y1; ++y) {
            const uint8_t* p = rgba + (size_t(y) * size_t(w) + size_t(x0)) * 4;
            for (int x = x0; x < x1; ++x, p += 4) {
                if (p[3] <= 128) continue;
                ++n;
                sum[0] += p[0];
                sum[1] += p[1];
                sum[2] += p[2];
                const int mx = std::max({p[0], p[1], p[2]});
                const int mid = int(p[0]) + p[1] + p[2] - mx - std::min({p[0], p[1], p[2]});
                if (mx >= 96 && mid * 4 <= mx) ++pure;
            }
        }
        m.count[d] = n;
        if (n > 0) {
            for (int k = 0; k < 3; ++k) m.mean[d][k] = float(sum[k] / n / 255.0);
            m.purity[d] = float(pure) / float(n);
        }
    }
    return m;
}

namespace {
// The largest gap between two arrows' average colours, in any channel.
float headsSpread(const NoteHeads& m) {
    float gap = 0;
    for (int a = 0; a < 4; ++a)
        for (int b = a + 1; b < 4; ++b)
            for (int k = 0; k < 3; ++k) gap = std::max(gap, std::fabs(m.mean[a][k] - m.mean[b][k]));
    return gap;
}
bool headsSeen(const NoteHeads& m) {
    for (int c : m.count)
        if (c < 16) return false;
    return true;
}
}  // namespace

bool templateHeads(const NoteHeads& m) {
    if (!headsSeen(m)) return false;
    for (float p : m.purity)
        if (p < 0.8f) return false;
    return headsSpread(m) <= 0.12f;
}

bool colouredHeads(const NoteHeads& m) { return headsSeen(m) && headsSpread(m) > 0.25f; }

bool noteSkinIsTemplate(const NoteHeads& m, std::string_view path) {
    if (templateHeads(m)) return true;
    std::string l = toLower(path);
    std::replace(l.begin(), l.end(), '\\', '/');
    return l.find("noteskins/") != std::string::npos && !colouredHeads(m);
}

// ------------------------------------------------- Note skins (#104) --

std::string noteSkinKey(std::string_view name) {
    std::string k = toLower(trim(name));
    std::replace(k.begin(), k.end(), ' ', '_');
    return k;
}

namespace {
constexpr std::string_view kSkinPrefix = "NOTE_assets-";

// A folder's NOTE_assets-<name>.png pictures: <name> in lower case -> the
// picture's path and <name> as it is.
struct SkinDir {
    std::vector<std::pair<std::string, std::pair<std::string, std::string>>> pics;  // sorted by the first
    std::string list;                                                              // its list.txt
    const std::pair<std::string, std::string>* find(const std::string& lower) const {
        auto it = std::lower_bound(pics.begin(), pics.end(), lower, [](const auto& p, const std::string& v) { return p.first < v; });
        return it != pics.end() && it->first == lower ? &it->second : nullptr;
    }
};

// The noteSkins/ (and noteskins/) folders of these roots; one folder is not
// read twice (both spellings are the same folder where case does not count).
std::vector<SkinDir> skinDirs(const std::vector<std::string>& roots) {
    namespace fs = std::filesystem;
    std::vector<SkinDir> out;
    std::vector<fs::path> seen;
    for (std::string root : roots) {
        if (root.empty()) continue;
        if (root.back() != '/' && root.back() != '\\') root += '/';
        for (const char* sub : {"images/noteSkins", "images/noteskins"}) {
            const std::string dir = root + sub;
            const fs::path p(std::u8string(dir.begin(), dir.end()));
            std::error_code ec;
            if (!fs::is_directory(p, ec)) continue;
            const fs::path canon = fs::weakly_canonical(p, ec);
            if (std::find(seen.begin(), seen.end(), canon) != seen.end()) continue;
            seen.push_back(canon);
            SkinDir d;
            for (const auto& e : fs::directory_iterator(p, ec)) {
                const auto u = e.path().filename().u8string();
                const std::string n(u.begin(), u.end());
                if (n.size() <= kSkinPrefix.size() + 4 || n.compare(0, kSkinPrefix.size(), kSkinPrefix) != 0 || !endsWithI(n, ".png"))
                    continue;
                const std::string name = n.substr(kSkinPrefix.size(), n.size() - kSkinPrefix.size() - 4);
                const auto full = e.path().u8string();
                d.pics.push_back({toLower(name), {std::string(full.begin(), full.end()), name}});
            }
            std::sort(d.pics.begin(), d.pics.end());
            scene::readFile(dir + "/list.txt", d.list);
            out.push_back(std::move(d));
        }
    }
    return out;
}
}  // namespace

std::vector<std::string> listNoteSkins(const std::vector<std::string>& roots) {
    std::vector<std::string> out, keys, loose;
    auto add = [&](std::vector<std::string>& to, const std::string& name, const std::string& key) {
        if (std::find(keys.begin(), keys.end(), key) != keys.end()) return;
        keys.push_back(key);
        to.push_back(name);
    };
    const std::vector<SkinDir> dirs = skinDirs(roots);
    for (const SkinDir& d : dirs) {
        std::string_view text = d.list;
        if (text.size() >= 3 && text.substr(0, 3) == "\xEF\xBB\xBF") text.remove_prefix(3);  // a BOM
        while (!text.empty()) {
            const size_t nl = text.find('\n');
            const std::string name = trim(text.substr(0, nl));
            text.remove_prefix(nl == std::string_view::npos ? text.size() : nl + 1);
            if (name.empty()) continue;
            if (d.find(noteSkinKey(name)) || d.find(toLower(name))) add(out, name, noteSkinKey(name));
        }
    }
    for (const SkinDir& d : dirs)
        for (const auto& p : d.pics) add(loose, p.second.second, noteSkinKey(p.second.second));
    std::sort(loose.begin(), loose.end(), [](const std::string& a, const std::string& b) { return toLower(a) < toLower(b); });
    out.insert(out.end(), loose.begin(), loose.end());
    return out;
}

std::string findNoteSkin(const std::vector<std::string>& roots, std::string_view name) {
    if (trim(name).empty()) return {};
    const std::string key = noteSkinKey(name), lower = toLower(name);
    for (const SkinDir& d : skinDirs(roots)) {
        if (const auto* p = d.find(key)) return p->first;
        if (const auto* p = d.find(lower)) return p->first;
    }
    return {};
}

int splashFrameAt(const SplashAnim& a, double fps, double seconds) {
    if (a.frames.empty()) return -1;
    if (!(fps > 0)) fps = 24;
    const double f = std::floor(std::max(0.0, seconds) * fps);
    if (f >= double(a.frames.size())) return -1;
    return int(f);
}

}  // namespace gh
