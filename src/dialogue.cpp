// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

#include "dialogue.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <set>

#include "common.hpp"
#include "json.hpp"

namespace gh::dialogue {

namespace {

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

constexpr float kScreenW = 1280;  // Psych's FlxG.width

std::string num(double v) {
    if (!std::isfinite(v)) return "0";
    if (v == std::floor(v) && std::fabs(v) < 1e15) return std::to_string((long long)v);
    char b[48];
    std::snprintf(b, sizeof b, "%.6f", v);
    std::string s = b;
    while (s.size() > 1 && s.back() == '0') s.pop_back();
    if (!s.empty() && s.back() == '.') s.pop_back();
    return s;
}

std::string pair(double a, double b) { return "[" + num(a) + ", " + num(b) + "]"; }

void readPair(const json::Document& d, const json::Value* v, float& a, float& b) {
    if (!v || v->type != json::Type::Array) return;
    if (d.size(*v) > 0) a = float(json::Document::num(&d.at(*v, 0), a));
    if (d.size(*v) > 1) b = float(json::Document::num(&d.at(*v, 1), b));
}



}  // namespace

// ------------------------------------------------------------------ files --

bool parse(std::string_view text, File& out) {
    out.lines.clear();
    json::Document d;
    if (!d.parse(text) || d.root().type != json::Type::Object) return false;
    const json::Value* list = d.get(d.root(), "dialogue");
    if (!list || list->type != json::Type::Array) return false;
    for (size_t i = 0; i < d.size(*list); ++i) {
        const json::Value& o = d.at(*list, i);
        if (o.type != json::Type::Object) continue;
        Line l;
        l.portrait = std::string(d.strOr(d.get(o, "portrait"), "bf"));
        l.expression = std::string(d.strOr(d.get(o, "expression"), "talk"));
        l.text = std::string(d.strOr(d.get(o, "text"), ""));
        l.boxState = std::string(d.strOr(d.get(o, "boxState"), "normal"));
        l.sound = std::string(d.strOr(d.get(o, "sound"), ""));
        l.speed = json::Document::num(d.get(o, "speed"), 0.05);
        if (!std::isfinite(l.speed)) l.speed = 0.05;
        out.lines.push_back(std::move(l));
    }
    return true;
}

std::string write(const File& f) {
    std::string o = "{\n\t\"dialogue\": [";
    for (size_t i = 0; i < f.lines.size(); ++i) {
        const Line& l = f.lines[i];
        o += std::string(i ? "," : "") + "\n\t\t{\n";
        o += "\t\t\t\"portrait\": " + jsonStr(l.portrait) + ",\n";
        o += "\t\t\t\"expression\": " + jsonStr(l.expression) + ",\n";
        o += "\t\t\t\"text\": " + jsonStr(l.text) + ",\n";
        o += "\t\t\t\"boxState\": " + jsonStr(l.boxState) + ",\n";
        o += "\t\t\t\"speed\": " + num(l.speed);
        if (!l.sound.empty()) o += ",\n\t\t\t\"sound\": " + jsonStr(l.sound);
        o += "\n\t\t}";
    }
    o += f.lines.empty() ? "]\n}\n" : "\n\t]\n}\n";
    return o;
}

bool parseCharacter(std::string_view text, Character& out) {
    out = Character{};
    json::Document d;
    if (!d.parse(text) || d.root().type != json::Type::Object) return false;
    const json::Value& r = d.root();
    out.image = std::string(d.strOr(d.get(r, "image"), out.image));
    out.pos = std::string(d.strOr(d.get(r, "dialogue_pos"), "left"));
    out.noAntialiasing = json::Document::boolean(d.get(r, "no_antialiasing"), false);
    out.scale = float(json::Document::num(d.get(r, "scale"), 1));
    readPair(d, d.get(r, "position"), out.x, out.y);
    if (const json::Value* a = d.get(r, "animations"); a && a->type == json::Type::Array)
        for (size_t i = 0; i < d.size(*a); ++i) {
            const json::Value& o = d.at(*a, i);
            if (o.type != json::Type::Object) continue;
            Anim an;
            an.anim = std::string(d.strOr(d.get(o, "anim"), ""));
            an.loopName = std::string(d.strOr(d.get(o, "loop_name"), ""));
            an.idleName = std::string(d.strOr(d.get(o, "idle_name"), ""));
            readPair(d, d.get(o, "loop_offsets"), an.loopX, an.loopY);
            readPair(d, d.get(o, "idle_offsets"), an.idleX, an.idleY);
            if (!an.anim.empty()) out.anims.push_back(std::move(an));
        }
    return true;
}

std::string writeCharacter(const Character& c, const std::string& oldText) {
    std::string anims = "[";
    for (size_t i = 0; i < c.anims.size(); ++i) {
        const Anim& a = c.anims[i];
        anims += std::string(i ? "," : "") + "\n\t\t{\n\t\t\t\"anim\": " + jsonStr(a.anim) + ",\n\t\t\t\"loop_name\": " + jsonStr(a.loopName) +
                 ",\n\t\t\t\"loop_offsets\": " + pair(a.loopX, a.loopY) + ",\n\t\t\t\"idle_name\": " + jsonStr(a.idleName) +
                 ",\n\t\t\t\"idle_offsets\": " + pair(a.idleX, a.idleY) + "\n\t\t}";
    }
    anims += c.anims.empty() ? "]" : "\n\t]";
    std::vector<std::pair<std::string, std::string>> fields = {
        {"animations", anims},
        {"no_antialiasing", c.noAntialiasing ? "true" : "false"},
        {"image", jsonStr(c.image)},
        {"position", pair(c.x, c.y)},
        {"dialogue_pos", jsonStr(c.pos)},
        {"scale", num(c.scale)},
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
        }
    }
    std::string o = "{\n";
    for (size_t i = 0; i < fields.size(); ++i) o += "\t" + jsonStr(fields[i].first) + ": " + fields[i].second + (i + 1 < fields.size() ? ",\n" : "\n");
    return o + "}\n";
}

// ----------------------------------------------------------------- letters --

int letterCount(std::string_view s) {
    int n = 0;
    for (size_t i = 0; i < s.size(); ++i) {
        const unsigned char c = (unsigned char)s[i];
        if (c == ' ' || c == '\n' || c == '\r' || c == '\t') continue;
        if ((c & 0xC0) == 0x80) continue;  // a UTF-8 continuation byte: the same letter
        ++n;
    }
    return n;
}

std::vector<std::string> wrapRows(const std::string& text, float scale, const std::function<float(const std::string&)>& width) {
    std::vector<std::string> rows(1);
    float x = 0;
    int spaces = 0;
    std::string word;
    auto flushWord = [&] {
        if (word.empty()) return;
        if (spaces > 0) {
            x += 28.0f * float(spaces) * scale;
            if (x >= kScreenW * 0.65f && !rows.back().empty()) {
                rows.emplace_back();
                x = 0;
            } else {
                rows.back().append(size_t(spaces), ' ');
            }
        }
        spaces = 0;
        rows.back() += word;
        x += width(word);
        word.clear();
    };
    for (char c : text) {
        if (c == '\r') continue;
        if (c == '\n') {
            flushWord();
            rows.emplace_back();
            x = 0;
            spaces = 0;
            continue;
        }
        if (c == ' ' || c == '\t') {
            flushWord();
            ++spaces;
            continue;
        }
        word += c;
    }
    flushWord();
    while (rows.size() > 1 && rows.back().empty()) rows.pop_back();
    return rows;
}

}  // namespace gh::dialogue
