// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

#include "weeks.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <set>
#include <system_error>

#include "common.hpp"
#include "json.hpp"
#include "scene.hpp"

namespace gh::weeks {

namespace fs = std::filesystem;

namespace {

fs::path toPath(const std::string& s) { return fs::path(std::u8string(s.begin(), s.end())); }
std::string pathStr(const fs::path& p) {
    auto s = p.u8string();
    return std::string(s.begin(), s.end());
}

std::string jsonStr(const std::string& s) {
    std::string o = "\"";
    for (char c : s) {
        if (c == '"' || c == '\\') o += '\\', o += c;
        else if (c == '\n') o += "\\n";
        else if (c == '\t') o += "\\t";
        else if (c == '\r') o += "\\r";
        else if ((unsigned char)c >= 0x20) o += c;
    }
    return o + "\"";
}

// [r, g, b] -> 0xRRGGBB (missing or bad parts keep `def`'s).
uint32_t readColor(const json::Document& d, const json::Value* v, uint32_t def) {
    if (!v || v->type != json::Type::Array) return def;
    uint32_t c = def;
    for (size_t i = 0; i < 3 && i < d.size(*v); ++i) {
        const double x = json::Document::num(&d.at(*v, i), -1);
        if (!(x >= 0)) continue;
        const uint32_t b = uint32_t(std::min(255.0, std::floor(x)));
        const int sh = int(16 - 8 * i);
        c = (c & ~(0xFFu << sh)) | (b << sh);
    }
    return c;
}

std::string color(uint32_t c) {
    return "[" + std::to_string((c >> 16) & 0xFF) + ", " + std::to_string((c >> 8) & 0xFF) + ", " + std::to_string(c & 0xFF) + "]";
}

std::string str(const json::Document& d, const json::Value& o, const char* key, const std::string& def) {
    const json::Value* v = d.get(o, key);
    return v && v->type == json::Type::String ? std::string(d.str(*v)) : def;
}

}  // namespace

bool parse(std::string_view text, Week& out) {
    Week w;
    w.file = out.file;
    w.root = out.root;
    w.pack = out.pack;
    json::Document d;
    if (!d.parse(text) || d.root().type != json::Type::Object) return false;
    const json::Value& r = d.root();
    if (const json::Value* s = d.get(r, "songs"); s && s->type == json::Type::Array) {
        w.songs.clear();
        for (size_t i = 0; i < d.size(*s); ++i) {
            const json::Value& e = d.at(*s, i);
            Song song;
            if (e.type == json::Type::String) {
                song.name = std::string(d.str(e));
            } else if (e.type == json::Type::Array && d.size(e) > 0 && d.at(e, 0).type == json::Type::String) {
                song.name = std::string(d.str(d.at(e, 0)));
                if (d.size(e) > 1 && d.at(e, 1).type == json::Type::String) song.icon = std::string(d.str(d.at(e, 1)));
                if (d.size(e) > 2) song.color = readColor(d, &d.at(e, 2), song.color);
            } else {
                continue;
            }
            w.songs.push_back(std::move(song));
        }
    } else {
        w.songs = {{"Bopeebo", "dad", 0x9271FD}, {"Fresh", "dad", 0x9271FD}, {"Dad Battle", "dad", 0x9271FD}};
    }
    if (const json::Value* c = d.get(r, "weekCharacters"); c && c->type == json::Type::Array)
        for (size_t i = 0; i < 3; ++i) w.chars[i] = i < d.size(*c) && d.at(*c, i).type == json::Type::String ? std::string(d.str(d.at(*c, i))) : "";
    w.background = str(d, r, "weekBackground", w.background);
    w.before = str(d, r, "weekBefore", w.before);
    w.storyName = str(d, r, "storyName", w.storyName);
    w.weekName = str(d, r, "weekName", w.weekName);
    w.difficulties = str(d, r, "difficulties", w.difficulties);
    w.freeplayColor = readColor(d, d.get(r, "freeplayColor"), w.freeplayColor);
    w.startUnlocked = json::Document::boolean(d.get(r, "startUnlocked"), w.startUnlocked);
    w.hiddenUntilUnlocked = json::Document::boolean(d.get(r, "hiddenUntilUnlocked"), w.hiddenUntilUnlocked);
    w.hideStoryMode = json::Document::boolean(d.get(r, "hideStoryMode"), w.hideStoryMode);
    w.hideFreeplay = json::Document::boolean(d.get(r, "hideFreeplay"), w.hideFreeplay);
    out = std::move(w);
    return true;
}

std::string write(const Week& w, const std::string& oldText) {
    std::string songs = "[";
    for (size_t i = 0; i < w.songs.size(); ++i)
        songs += std::string(i ? "," : "") + "\n\t\t[\n\t\t\t" + jsonStr(w.songs[i].name) + ",\n\t\t\t" + jsonStr(w.songs[i].icon) + ",\n\t\t\t" +
                 color(w.songs[i].color) + "\n\t\t]";
    songs += w.songs.empty() ? "]" : "\n\t]";
    std::string chars = "[\n\t\t" + jsonStr(w.chars[0]) + ",\n\t\t" + jsonStr(w.chars[1]) + ",\n\t\t" + jsonStr(w.chars[2]) + "\n\t]";
    auto boolean = [](bool b) { return std::string(b ? "true" : "false"); };
    std::vector<std::pair<std::string, std::string>> fields = {
        {"songs", songs},
        {"weekCharacters", chars},
        {"weekBackground", jsonStr(w.background)},
        {"weekBefore", jsonStr(w.before)},
        {"storyName", jsonStr(w.storyName)},
        {"weekName", jsonStr(w.weekName)},
        {"freeplayColor", color(w.freeplayColor)},
        {"startUnlocked", boolean(w.startUnlocked)},
        {"hiddenUntilUnlocked", boolean(w.hiddenUntilUnlocked)},
        {"hideStoryMode", boolean(w.hideStoryMode)},
        {"hideFreeplay", boolean(w.hideFreeplay)},
        {"difficulties", jsonStr(w.difficulties)},
    };
    std::set<std::string> have;
    for (const auto& f : fields) have.insert(f.first);
    json::Document d;
    if (!oldText.empty() && d.parse(oldText) && d.root().type == json::Type::Object) {
        const json::Value& r = d.root();
        for (size_t i = 0; i < d.size(r); ++i) {
            const std::string k(d.keyAt(r, i));
            if (have.count(k)) continue;
            std::string v;
            d.dump(d.valAt(r, i), v);
            fields.push_back({k, v});
            have.insert(k);
        }
    }
    std::string o = "{\n";
    for (size_t i = 0; i < fields.size(); ++i) o += "\t" + jsonStr(fields[i].first) + ": " + fields[i].second + (i + 1 < fields.size() ? ",\n" : "\n");
    return o + "}\n";
}

std::vector<std::string> difficultiesOf(const Week& w) {
    std::vector<std::string> out;
    std::string cur;
    auto flush = [&] {
        std::string t = trim(cur);
        if (!t.empty()) out.push_back(std::move(t));
        cur.clear();
    };
    for (char c : w.difficulties) {
        if (c == ',') flush();
        else cur += c;
    }
    flush();
    if (out.empty()) out = {"Easy", "Normal", "Hard"};
    return out;
}

std::string songPath(std::string_view name) {
    std::string o;
    for (char c : name) {
        if (c == '~' || c == '&' || c == ';' || c == ':' || c == '<' || c == '>' || c == '#' || std::isspace((unsigned char)c)) o += '-';
        else if (c == '.' || c == ',' || c == '\'' || c == '"' || c == '%' || c == '?' || c == '!') continue;
        else o += char(std::tolower((unsigned char)c));
    }
    return trim(o);
}

std::string songKey(std::string_view name) {
    std::string o;
    for (char c : name)
        if (std::isalnum((unsigned char)c) || (unsigned char)c >= 0x80) o += char(std::tolower((unsigned char)c));
    return o;
}

bool parseMenuCharacter(std::string_view text, MenuCharacter& out) {
    out = MenuCharacter{};
    json::Document d;
    if (!d.parse(text) || d.root().type != json::Type::Object) return false;
    const json::Value& r = d.root();
    out.image = str(d, r, "image", "");
    out.idleAnim = str(d, r, "idle_anim", out.idleAnim);
    out.confirmAnim = str(d, r, "confirm_anim", "");
    out.scale = float(json::Document::num(d.get(r, "scale"), 1));
    if (!(out.scale > 0) || !std::isfinite(out.scale)) out.scale = 1;
    if (const json::Value* p = d.get(r, "position"); p && p->type == json::Type::Array) {
        if (d.size(*p) > 0) out.x = float(json::Document::num(&d.at(*p, 0), 0));
        if (d.size(*p) > 1) out.y = float(json::Document::num(&d.at(*p, 1), 0));
    }
    out.flipX = json::Document::boolean(d.get(r, "flipX"), false);
    out.antialiasing = json::Document::boolean(d.get(r, "antialiasing"), true);
    return !out.image.empty();
}

std::vector<Week> scan(const std::vector<Root>& roots, std::vector<std::string>* bad) {
    std::vector<Week> out;
    std::set<std::string> seen;  // pack + '\n' + lower-case name
    std::set<std::string> dirsDone;
    for (const Root& root : roots) {
        std::error_code ec;
        fs::path dir = toPath(root.dir) / "weeks";
        if (!fs::is_directory(dir, ec)) continue;
        const std::string key = toLower(pathStr(fs::weakly_canonical(dir, ec)));
        if (!dirsDone.insert(key).second) continue;
        // The folder's .json files by lower-case name (Linux: any case).
        std::vector<std::pair<std::string, fs::path>> files;
        for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
            if (!it->is_regular_file(ec)) continue;
            const std::string n = pathStr(it->path().filename());
            if (endsWithI(n, ".json")) files.push_back({n.substr(0, n.size() - 5), it->path()});
        }
        std::sort(files.begin(), files.end(), [](const auto& a, const auto& b) {
            const std::string la = toLower(a.first), lb = toLower(b.first);
            return la != lb ? la < lb : a.first < b.first;
        });
        std::vector<size_t> order;
        std::set<size_t> used;
        std::string list;
        if (scene::readFile(pathStr(dir / "weekList.txt"), list)) {
            size_t a = 0;
            while (a <= list.size()) {
                size_t b = list.find('\n', a);
                if (b == std::string::npos) b = list.size();
                const std::string name = trim(std::string_view(list).substr(a, b - a));
                a = b + 1;
                if (name.empty()) continue;
                for (size_t i = 0; i < files.size(); ++i)
                    if (!used.count(i) && equalsI(files[i].first, name)) {
                        order.push_back(i);
                        used.insert(i);
                        break;
                    }
            }
        }
        for (size_t i = 0; i < files.size(); ++i)
            if (!used.count(i)) order.push_back(i);
        for (size_t i : order) {
            const std::string& name = files[i].first;
            if (!seen.insert(root.pack + "\n" + toLower(name)).second) continue;
            std::string text;
            Week w;
            w.file = name;
            w.root = root.dir;
            w.pack = root.pack;
            if (!scene::readFile(pathStr(files[i].second), text) || !parse(text, w)) {
                if (bad) bad->push_back(pathStr(files[i].second));
                continue;
            }
            out.push_back(std::move(w));
        }
    }
    return out;
}

}  // namespace gh::weeks
