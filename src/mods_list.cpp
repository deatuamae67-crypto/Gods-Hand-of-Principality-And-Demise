// Pulseforge Rewrite. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

#include "mods_list.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <set>

#include "chart.hpp"
#include "common.hpp"
#include "json.hpp"

namespace gh::modslist {

namespace {

namespace fs = std::filesystem;

fs::path toPath(const std::string& s) { return fs::path(std::u8string(s.begin(), s.end())); }
std::string pathStr(const fs::path& p) {
    const auto s = p.u8string();
    return std::string(s.begin(), s.end());
}

bool writeFile(const std::string& path, const std::string& text) {
    // Beside it first, then over it: a game closed halfway keeps the old list.
    const std::string tmp = path + ".tmp";
    {
        std::ofstream f(toPath(tmp), std::ios::binary);
        if (!f || !f.write(text.data(), std::streamsize(text.size()))) return false;
    }
    std::error_code ec;
    fs::rename(toPath(tmp), toPath(path), ec);
    if (ec) fs::remove(toPath(tmp), ec);
    return !ec;
}

Mod readMod(const fs::path& dir, const std::string& folder, bool on) {
    Mod m;
    m.folder = folder;
    m.name = folder;
    m.enabled = on;
    std::string text;
    json::Document d;
    // The name as Freeplay shows it (mod.json first); the rest is Psych's pack.json.
    if (readTextFile(pathStr(dir / "mod.json"), text) && d.parse(text) && d.root().type == json::Type::Object) {
        const std::string n(d.strOr(d.get(d.root(), "name"), ""));
        if (!n.empty()) m.name = n;
    }
    if (readTextFile(pathStr(dir / "pack.json"), text) && d.parse(text) && d.root().type == json::Type::Object) {
        const json::Value& r = d.root();
        const std::string n(d.strOr(d.get(r, "name"), ""));
        if (!n.empty() && m.name == folder) m.name = n;
        m.desc = std::string(d.strOr(d.get(r, "description"), ""));
        m.restart = json::Document::boolean(d.get(r, "restart"), false);
        m.iconFps = std::clamp(int(json::Document::num(d.get(r, "iconFramerate"), 10)), 1, 240);
        if (const json::Value* c = d.get(r, "color"); c && c->type == json::Type::Array) {
            // Psych: each part missing is 170, 0 or 255 (its default purple).
            const int def[3] = {170, 0, 255};
            uint32_t rgb = 0;
            for (size_t i = 0; i < 3; ++i) {
                const double v = i < d.size(*c) ? json::Document::num(&d.at(*c, i), def[i]) : def[i];
                rgb = rgb << 8 | uint32_t(std::clamp(int(v), 0, 255));
            }
            m.color = rgb;
        }
    }
    std::error_code ec;
    if (fs::is_regular_file(dir / "pack.png", ec)) {
        m.icon = pathStr(dir / "pack.png");
    } else if (fs::is_regular_file(dir / "pack-pixel.png", ec)) {
        m.icon = pathStr(dir / "pack-pixel.png");
        m.pixelIcon = true;
    }
    m.hasSettings = fs::is_regular_file(dir / "data" / "settings.json", ec);
    return m;
}

}  // namespace

bool ignoredFolder(const std::string& name) {
    static const char* const kNames[] = {"characters", "custom_events", "custom_notetypes", "data",    "songs",
                                         "music",      "sounds",        "shaders",          "videos",  "images",
                                         "stages",     "weeks",         "fonts",            "scripts", "achievements"};
    const std::string n = toLower(name);
    for (const char* k : kNames)
        if (n == k) return true;
    return false;
}

std::vector<Entry> parseList(const std::string& text) {
    std::vector<Entry> out;
    size_t p = 0;
    while (p < text.size()) {
        size_t e = text.find('\n', p);
        if (e == std::string::npos) e = text.size();
        const std::string line = trim(std::string_view(text).substr(p, e - p));
        p = e + 1;
        if (line.empty()) continue;
        const size_t bar = line.rfind('|');
        Entry en;
        en.folder = trim(bar == std::string::npos ? line : line.substr(0, bar));
        en.on = bar == std::string::npos || trim(line.substr(bar + 1)) != "0";
        if (!en.folder.empty()) out.push_back(std::move(en));
    }
    return out;
}

std::string listText(const std::vector<Mod>& mods) {
    std::string s;
    for (const Mod& m : mods) {
        if (trim(m.folder).empty()) continue;
        if (!s.empty()) s += '\n';
        s += m.folder + (m.enabled ? "|1" : "|0");
    }
    return s;
}

std::vector<Mod> load(const std::string& modsDir) {
    const fs::path dir = toPath(modsDir);
    std::vector<std::string> present;
    std::error_code ec;
    if (fs::is_directory(dir, ec))
        for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
            std::error_code e2;
            if (!it->is_directory(e2)) continue;
            const std::string f = pathStr(it->path().filename());
            if (f.empty() || f[0] == '.' || ignoredFolder(f)) continue;
            present.push_back(f);
        }
    std::sort(present.begin(), present.end());
    std::vector<Mod> out;
    std::set<std::string> taken;  // lower case: the list's names in any letter case
    std::string text;
    if (readTextFile(pathStr(dir / "modsList.txt"), text))
        for (const Entry& e : parseList(text)) {
            const std::string key = toLower(e.folder);
            if (taken.count(key)) continue;
            for (const std::string& f : present)
                if (toLower(f) == key) {
                    taken.insert(key);
                    out.push_back(readMod(dir / toPath(f), f, e.on));
                    break;
                }
        }
    for (const std::string& f : present)
        if (taken.insert(toLower(f)).second) out.push_back(readMod(dir / toPath(f), f, true));
    return out;
}

bool save(const std::string& modsDir, const std::vector<Mod>& mods) {
    std::error_code ec;
    fs::create_directories(toPath(modsDir), ec);
    return writeFile(pathStr(toPath(modsDir) / "modsList.txt"), listText(mods));
}

size_t moveTo(std::vector<Mod>& mods, size_t from, long to) {
    const long n = long(mods.size());
    if (n == 0 || from >= mods.size()) return from;
    if (to >= n) to = 0;
    else if (to < 0) to = n - 1;
    if (size_t(to) == from) return from;
    Mod m = std::move(mods[from]);
    mods.erase(mods.begin() + long(from));
    mods.insert(mods.begin() + to, std::move(m));
    return size_t(to);
}

// ------------------------------------------------- a mod's own settings ----

namespace {

// `v` to `decimals` places, written as Haxe writes a Float (no trailing zeros).
std::string number(double v, int decimals) {
    decimals = std::clamp(decimals, 0, 12);
    const double p = std::pow(10.0, decimals);
    v = std::round(v * p) / p;
    if (v == 0) v = 0;  // not "-0"
    char b[512];
    std::snprintf(b, sizeof b, "%.*f", decimals, v);
    std::string s = b;
    if (s.find('.') != std::string::npos) {
        while (s.back() == '0') s.pop_back();
        if (s.back() == '.') s.pop_back();
    }
    return s;
}

std::string replaceAll(std::string s, const std::string& from, const std::string& to) {
    for (size_t p = s.find(from); p != std::string::npos; p = s.find(from, p + to.size())) s.replace(p, from.size(), to);
    return s;
}

}  // namespace

Value Setting::stepped(const Value& v, int dir) const {
    Value o = v;
    switch (type) {
        case Bool:
            o.kind = Value::Bool;
            o.b = !v.b;
            break;
        case Int:
        case Float:
        case Percent: {
            double n = v.n + dir * step;
            n = type == Int ? std::round(n) : std::round(n * std::pow(10.0, decimals)) / std::pow(10.0, decimals);
            if (hasMin) n = std::max(n, min);
            if (hasMax) n = std::min(n, max);
            o.kind = Value::Number;
            o.n = n;
            break;
        }
        case String: {
            if (options.empty()) break;
            const long count = long(options.size());
            long i = long(std::find(options.begin(), options.end(), v.s) - options.begin());
            i = i >= count ? 0 : ((i + dir) % count + count) % count;
            o.kind = Value::Text;
            o.s = options[size_t(i)];
            break;
        }
        case Keybind: break;
    }
    return o;
}

std::string Setting::shown(const Value& v) const {
    auto text = [&](const Value& x) -> std::string {
        switch (type) {
            case Bool: return x.b ? "ON" : "OFF";
            case Int: return number(x.n, 0);
            case Float: return number(x.n, decimals);
            case Percent: return number(x.n * 100, std::max(0, decimals - 2));
            case String: return x.s;
            case Keybind: return x.s.empty() ? "NONE" : x.s;
        }
        return {};
    };
    if (type == Bool || type == Keybind) return text(v);
    return replaceAll(replaceAll(format, "%v", text(v)), "%d", text(def));
}

std::vector<Setting> readSettings(const std::string& jsonText) {
    std::vector<Setting> out;
    json::Document d;
    if (!d.parse(jsonText) || d.root().type != json::Type::Array) return out;
    for (size_t i = 0; i < d.size(d.root()); ++i) {
        const json::Value& e = d.at(d.root(), i);
        if (e.type != json::Type::Object) continue;
        Setting s;
        s.save = std::string(d.strOr(d.get(e, "save"), ""));
        if (s.save.empty()) continue;
        s.name = std::string(d.strOr(d.get(e, "name"), s.save));
        s.desc = std::string(d.strOr(d.get(e, "description"), ""));  // "": Psych's "No description provided."
        const std::string t = toLower(trim(d.strOr(d.get(e, "type"), "bool")));
        s.type = t == "int" || t == "integer" ? Setting::Int
                 : t == "float" || t == "fl"  ? Setting::Float
                 : t == "percent"             ? Setting::Percent
                 : t == "string" || t == "str" ? Setting::String
                 : t == "keybind" || t == "key" ? Setting::Keybind
                                                 : Setting::Bool;
        if (const json::Value* o = d.get(e, "options"); o && o->type == json::Type::Array)
            for (size_t k = 0; k < d.size(*o); ++k)
                if (d.at(*o, k).type == json::Type::String) s.options.emplace_back(d.str(d.at(*o, k)));
        // Psych's Option: a Percent is 0 to 1 in hundredths, shown as "%v%".
        if (s.type == Setting::Percent) {
            s.format = "%v%";
            s.step = 0.01;
            s.min = 0, s.max = 1, s.hasMin = s.hasMax = true;
            s.decimals = 2;
        }
        if (const json::Value* v = d.get(e, "format"); v && v->type == json::Type::String) s.format = std::string(d.str(*v));
        if (const json::Value* v = d.get(e, "min"); v && v->type == json::Type::Number) s.min = v->num, s.hasMin = true;
        if (const json::Value* v = d.get(e, "max"); v && v->type == json::Type::Number) s.max = v->num, s.hasMax = true;
        if (const json::Value* v = d.get(e, "step"); v && v->type == json::Type::Number) s.step = v->num;
        if (const json::Value* v = d.get(e, "decimals"); v && v->type == json::Type::Number) s.decimals = int(v->num);
        const json::Value* v = d.get(e, "value");
        switch (s.type) {
            case Setting::Bool:
                s.def.kind = Value::Bool;
                s.def.b = json::Document::boolean(v, false);
                break;
            case Setting::Int:
            case Setting::Float:
                s.def.kind = Value::Number;
                s.def.n = json::Document::num(v, 0);
                break;
            case Setting::Percent:
                s.def.kind = Value::Number;
                s.def.n = json::Document::num(v, 1);
                break;
            case Setting::String:
                s.def.kind = Value::Text;
                s.def.s = v && v->type == json::Type::String ? std::string(d.str(*v)) : s.options.empty() ? "" : s.options[0];
                break;
            case Setting::Keybind:
                s.def.kind = Value::Keys;
                s.def.s = std::string(d.strOr(d.get(e, "keyboard"), "NONE"));
                s.def.pad = std::string(d.strOr(d.get(e, "gamepad"), "NONE"));
                break;
        }
        out.push_back(std::move(s));
    }
    return out;
}

std::string settingsFile(const std::string& modsDir, const std::string& folder) {
    return pathStr(toPath(modsDir) / toPath(folder) / "data" / "settings.json");
}

std::string folderOf(const std::string& file) { return pathStr(toPath(file).parent_path().parent_path().filename()); }

namespace {

struct Chosen {
    std::mutex m;
    std::string file, modsDir;
    std::map<std::string, std::map<std::string, Value>> byMod;  // the mod's folder in lower case
};
Chosen& chosenStore() {
    static Chosen c;
    return c;
}

}  // namespace

void useFiles(const std::string& chosenFile, const std::string& modsDir) {
    Chosen& c = chosenStore();
    std::lock_guard<std::mutex> lk(c.m);
    c.file = chosenFile;
    c.modsDir = modsDir;
    c.byMod.clear();
    std::string text;
    json::Document d;
    if (!readTextFile(chosenFile, text) || !d.parse(text) || d.root().type != json::Type::Object) return;
    for (size_t i = 0; i < d.size(d.root()); ++i) {
        const json::Value& mod = d.valAt(d.root(), i);
        if (mod.type != json::Type::Object) continue;
        auto& vals = c.byMod[toLower(d.keyAt(d.root(), i))];
        for (size_t k = 0; k < d.size(mod); ++k) {
            const json::Value& x = d.valAt(mod, k);
            Value v;
            if (x.type == json::Type::Bool) v.kind = Value::Bool, v.b = x.b;
            else if (x.type == json::Type::Number) v.kind = Value::Number, v.n = x.num;
            else if (x.type == json::Type::String) v.kind = Value::Text, v.s = std::string(d.str(x));
            else if (x.type == json::Type::Object) {
                v.kind = Value::Keys;
                v.s = std::string(d.strOr(d.get(x, "keyboard"), "NONE"));
                v.pad = std::string(d.strOr(d.get(x, "gamepad"), "NONE"));
            } else continue;
            vals[std::string(d.keyAt(mod, k))] = std::move(v);
        }
    }
}

Value chosen(const std::string& folder, const Setting& s) {
    Chosen& c = chosenStore();
    std::lock_guard<std::mutex> lk(c.m);
    const auto mod = c.byMod.find(toLower(folder));
    if (mod != c.byMod.end())
        if (const auto it = mod->second.find(s.save); it != mod->second.end()) {
            // A value of the option's kind (a mod update may have changed its type).
            const Value::Kind want = s.def.kind;
            if (it->second.kind == want) return it->second;
        }
    return s.def;
}

void choose(const std::string& folder, const std::string& save, const Value& v) {
    Chosen& c = chosenStore();
    std::lock_guard<std::mutex> lk(c.m);
    auto& vals = c.byMod[toLower(folder)];
    if (v.kind == Value::None) vals.erase(save);
    else vals[save] = v;
}

bool saveChosen() {
    Chosen& c = chosenStore();
    std::lock_guard<std::mutex> lk(c.m);
    if (c.file.empty()) return false;
    std::string o = "{";
    bool firstMod = true;
    for (const auto& [mod, vals] : c.byMod) {
        if (vals.empty()) continue;
        o += firstMod ? "\n  " : ",\n  ";
        firstMod = false;
        json::Document::dumpString(mod, o);
        o += ": {";
        bool first = true;
        for (const auto& [k, v] : vals) {
            o += first ? "" : ", ";
            first = false;
            json::Document::dumpString(k, o);
            o += ": ";
            switch (v.kind) {
                case Value::Bool: o += v.b ? "true" : "false"; break;
                case Value::Number: json::Document::dumpNumber(v.n, o); break;
                case Value::Text: json::Document::dumpString(v.s, o); break;
                case Value::Keys:
                    o += "{\"keyboard\": ";
                    json::Document::dumpString(v.s, o);
                    o += ", \"gamepad\": ";
                    json::Document::dumpString(v.pad, o);
                    o += "}";
                    break;
                case Value::None: o += "null"; break;
            }
        }
        o += "}";
    }
    o += firstMod ? "}\n" : "\n}\n";
    return writeFile(c.file, o);
}

bool lookup(std::string file, const std::string& folder, const std::string& save, Value& out) {
    if (file.empty()) {
        Chosen& c = chosenStore();
        std::lock_guard<std::mutex> lk(c.m);
        if (c.modsDir.empty() || folder.empty()) return false;
        file = settingsFile(c.modsDir, folder);
    }
    std::string text;
    if (!readTextFile(file, text)) return false;
    for (const Setting& s : readSettings(text))
        if (s.save == save) {
            out = chosen(folder.empty() ? folderOf(file) : folder, s);
            return true;
        }
    return false;
}

}  // namespace gh::modslist
