// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

#include "pulseforge_ui.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>

#include "app.hpp"
#include "i18n.hpp"
#include "psych_menus.hpp"
#include "rlgl.h"

namespace gh::pf {

bool on() { return !pm::on(); }  // the engine's own look (issue #114), unless the menus are Psych's

Palette palette(Color accent) {
    // PulseForge's own theme ("PulseForge"): its menus' colours, the accent
    // chosen by the screen (Freeplay's cyan).
    return {Color{8, 7, 24, 255},    Color{21, 13, 49, 255},   Color{31, 16, 67, 255},
            Color{17, 12, 38, 255},  accent,                   Color{55, 34, 116, 255},
            Color{118, 241, 255, 255}, Color{224, 216, 239, 255}, Color{190, 182, 224, 255}};
}

void text(std::string_view s, float x, float y, float scale, Color c, gfx::Align a) {
    gfx::text(gfx::FontId::Pixel, s, std::round(x), std::round(y), 8.0f * scale, c, a);
}

float width(std::string_view s, float scale) { return gfx::measure(gfx::FontId::Pixel, s, 8.0f * scale).x; }

std::string upper(std::string_view s) {
    std::string o(s);
    for (size_t i = 0; i < o.size(); ++i) {
        const unsigned char c = (unsigned char)o[i];
        if (c >= 'a' && c <= 'z') o[i] = char(c - 32);
        else if (c == 0xC3 && i + 1 < o.size()) {  // U+00E0-U+00FE: Latin-1's small letters, ÷ aside
            const unsigned char d = (unsigned char)o[i + 1];
            if (d >= 0xA0 && d <= 0xBE && d != 0xB7) o[i + 1] = char(d - 0x20);
            ++i;
        }
    }
    return o;
}

std::vector<std::string> wrap(std::string_view s, float scale, float maxWidth) {
    std::vector<std::string> lines;
    const std::string all(i18n::trText(s));
    std::string line, word;
    auto flush = [&] {
        if (!line.empty()) lines.push_back(line);
        line.clear();
    };
    i18n::Untranslated already;  // measured as it is: translated above
    for (size_t i = 0; i <= all.size(); ++i) {
        const char ch = i < all.size() ? all[i] : ' ';
        if (ch != ' ' && ch != '\n') {
            word += ch;
            continue;
        }
        if (!word.empty()) {
            const std::string tryLine = line.empty() ? word : line + " " + word;
            if (!line.empty() && width(tryLine, scale) > maxWidth) {
                flush();
                line = word;
            } else {
                line = tryLine;
            }
            word.clear();
        }
        if (ch == '\n') flush();
    }
    flush();
    return lines;
}

void background(double now, Color accent) {
    const Palette p = palette(accent);
    // The gradient in 36 bands, as PulseForge paints it.
    // As wide as the window when it is wider (issue #200: past the canvas'
    // sides, where a screen shows there).
    constexpr int kBands = 36;
    const float x0 = std::min(0.0f, gfx::visibleLeft()), xw = std::max(gfx::W, gfx::visibleRight()) - x0;
    for (int i = 0; i < kBands; ++i) {
        const float t = float(i) / float(kBands - 1);
        const float y0 = std::floor(float(i) * gfx::H / kBands), y1 = std::floor(float(i + 1) * gfx::H / kBands);
        DrawRectangleRec({x0, y0, xw, y1 - y0}, gfx::mix(p.top, p.bottom, t));
    }
    DrawRectangleRec({x0, 0, xw, 108}, p.header);
    DrawRectangleRec({x0, 106, xw, 2}, p.accent);
    // Motes drifting to the right, each where its seed puts it.
    const uint64_t ticks = uint64_t(std::max(0.0, now) * 1000.0);
    for (int i = 0; i < 18; ++i) {
        const uint64_t seed = uint64_t(i) * 7919u;
        const float x = float((seed + ticks / 19u) % 1340u) - 30.0f;
        const float y = 118.0f + float((seed * 13u) % 560u);
        const float sz = 2.0f + float(i % 3);
        DrawRectangleRec({x, y, sz, sz}, Color{130, 108, 230, 70});
    }
}

const char* surfaceLabel(Surface s) {
    switch (s) {
        case Surface::Options: return "CONFIGURATION";
        case Surface::Freeplay: return "SONG NETWORK";
        case Surface::Story: return "CAMPAIGN GRID";
        case Surface::Mods: return "CONTENT VAULT";
        case Surface::Controls: return "INPUT MATRIX";
        case Surface::Credits: return "CREDIT ROLL";
        case Surface::Results: return "SCORE LEDGER";
        case Surface::Editors: return "FORGE TOOLS";
        case Surface::Generic: break;
    }
    return "SYSTEM MENU";
}

void surface(Surface s, double now, Color accent, float leftShift, float rightShift) {
    if (s == Surface::Generic) return;
    const Palette p = palette(accent);
    const Color soft{p.accent.r, p.accent.g, p.accent.b, 165};
    // Left: the screen's name over bars that breathe one after another.
    rlPushMatrix();
    rlTranslatef(leftShift, 0, 0);
    DrawRectangleRec({20, 132, 108, 532}, Color{24, 13, 53, 220});
    DrawRectangleLinesEx({20, 132, 108, 532}, 1, p.accent);
    DrawRectangleRec({31, 151, 86, 5}, p.accent);
    text("PR//CORE", 31, 177, 1.0f, p.title);
    text(surfaceLabel(s), 31, 207, 0.78f, p.muted);
    for (int i = 0; i < 12; ++i) {
        const float wave = 0.5f + 0.5f * float(std::sin(now * 3.0 + double(i) * 0.72));
        DrawRectangleRec({31, 265.0f + float(i) * 29.0f, 22.0f + 52.0f * wave, 3}, soft);
    }
    rlPopMatrix();
    // Right: the forge, squares inside squares.
    rlPushMatrix();
    rlTranslatef(rightShift, 0, 0);
    DrawRectangleRec({1154, 132, 106, 532}, Color{18, 10, 43, 185});
    DrawRectangleLinesEx({1154, 132, 106, 532}, 1, Color{p.accent.r, p.accent.g, p.accent.b, 130});
    text("FORGE", 1171, 157, 0.95f, p.title);
    for (int i = 0; i < 9; ++i) {
        const float in = float(i) * 5.0f;
        DrawRectangleLinesEx({1174 + in, 236 + in, 66 - in * 2, 66 - in * 2}, 1,
                             Color{p.accent.r, p.accent.g, p.accent.b, (unsigned char)(150 - i * 12)});
    }
    text("READY", 1171, 626, 0.9f, p.accent);
    rlPopMatrix();
}

void title(std::string_view t, Color accent) {
    const Palette p = palette(accent);
    const std::string shown = "PULSEFORGE REWRITE  //  " + upper(i18n::trText(t));
    i18n::Untranslated already;
    text(shown, 44, 30, 2.1f, p.title);
}

void hint(std::string_view keys) {
    // Shrunk to stay clear of the volume when a language makes it longer.
    const std::string shown(i18n::trText(keys));
    i18n::Untranslated already;
    const float w = width(shown, 1.15f);
    text(shown, 44, 73, w > 1060 ? std::max(0.8f, 1.15f * 1060 / w) : 1.15f, palette().muted);
}

void volume(Color accent) {
    const Settings& s = app().settings;
    const std::string v = s.muted ? std::string(i18n::tr("MUTED")) : TextFormat("VOL %d%%", int(std::lround(s.masterVol * 100.0f)));
    i18n::Untranslated already;
    text(v, gfx::W - 44, 73, 1.15f, palette(accent).accent, gfx::Align::Right);
}

void frame(std::string_view t, Surface s, std::string_view keys, double now, Color accent) {
    background(now, accent);
    surface(s, now, accent);
    title(t, accent);
    if (!app().touchMode && !keys.empty()) hint(keys);
    volume(accent);
}

void sized(std::string_view s, float x, float y, float uiSize, Color c, gfx::Align a) {
    text(s, x, y + uiSize * 0.12f, uiSize / 13.0f, c, a);
}

void panel(Rectangle r, Color accent) {
    const Palette p = palette(accent);
    DrawRectangleRec(r, p.panel);
    DrawRectangleLinesEx(r, 1, Color{p.accent.r, p.accent.g, p.accent.b, 90});
}

std::string fit(std::string_view s, float scale, float maxWidth) {
    // The letters are all 8 wide: count characters, not bytes.
    const size_t most = size_t(std::max(1.0f, maxWidth / (8.0f * scale)));
    size_t chars = 0, cut = std::string_view::npos;
    for (size_t i = 0; i < s.size(); ++i) {
        if ((static_cast<unsigned char>(s[i]) & 0xC0) == 0x80) continue;  // inside a character
        if (chars == (most > 3 ? most - 3 : most)) cut = i;
        ++chars;
    }
    if (chars <= most || cut == std::string_view::npos) return std::string(s);
    return std::string(s.substr(0, cut)) + "...";
}

int rows(int count, const RowFn& row, int chosen, Rectangle area, float rowH, float scale, double now, Color accent,
         float fadeOthers, bool flash) {
    const Palette p = palette(accent);
    const int fitRows = std::max(1, int((area.height - 8) / rowH));
    // The chosen row stays in view, about the middle once the list is long.
    int first = 0;
    if (count > fitRows) first = std::clamp(chosen - fitRows / 2, 0, count - fitRows);
    const float pulse = 0.5f + 0.5f * float(std::sin(now * 4.0));
    const float textH = 8.0f * scale;
    // The rows asked for first: their texts come in the player's language
    // (Options translates its names and values there), and are drawn as given.
    std::vector<Row> shown;
    for (int i = first; i < std::min(count, first + fitRows); ++i) shown.push_back(row(i));
    i18n::Untranslated asGiven;
    float y = area.y + 4 + (rowH - textH) * 0.5f;
    for (int i = first; i < std::min(count, first + fitRows); ++i, y += rowH) {
        const Row& r = shown[size_t(i - first)];
        const bool on = i == chosen && !r.header;
        if (r.header) {  // a section: its name in the accent, a line under it
            text(fit("// " + r.text, scale, area.width - 100), area.x + 40, y, scale, gfx::fade(p.accent, std::max(fadeOthers, 0.6f)));
            DrawRectangleRec({area.x + 40, y + textH + 4, area.width - 80, 1}, Color{p.accent.r, p.accent.g, p.accent.b, 70});
            continue;
        }
        if (on && !(flash && std::fmod(now * 10.0, 2.0) < 1.0)) {
            const Rectangle hl{area.x + 20, y - (rowH - textH) * 0.5f + 2, area.width - 40, rowH - 4};
            DrawRectangleRec(hl, p.selected);
            DrawRectangleLinesEx(hl, 1, Color{p.accent.r, p.accent.g, p.accent.b, (unsigned char)(190 + pulse * 65)});
            DrawRectangleRec({hl.x, hl.y, 4, hl.height}, p.accent);
        }
        const Color c = on ? p.title : gfx::fade(p.text, fadeOthers);
        if (c.a == 0) continue;
        const float valueW = r.value.empty() ? 0.0f : width(r.value, scale);
        text(fit((on ? "> " : "  ") + r.text, scale, area.width - 100 - (valueW > 0 ? valueW + 30 : 0.0f)), area.x + 60, y, scale, c);
        if (!r.value.empty())
            text(r.value, area.x + area.width - 50, y, scale, r.valueColor.a ? gfx::fade(r.valueColor, on ? 1.0f : fadeOthers) : on ? p.accent : c,
                 gfx::Align::Right);
    }
    return first;
}

int list(int count, const RowText& row, int chosen, Rectangle area, float rowH, float scale, double now, Color accent,
         float fadeOthers, bool flash) {
    return rows(count, [&](int i) { return Row{row(i), {}, false, {}}; }, chosen, area, rowH, scale, now, accent, fadeOthers, flash);
}

int list(const std::vector<std::string>& rows, int chosen, Rectangle area, float rowH, float scale, double now, Color accent,
         float fadeOthers, bool flash) {
    return list(int(rows.size()), [&](int i) { return rows[size_t(i)]; }, chosen, area, rowH, scale, now, accent, fadeOthers, flash);
}

void statusBar(std::string_view s, Color c, Color accent) {
    DrawRectangleRec({0, 672, gfx::W, 48}, palette(accent).header);
    text(s, 42, 689, 1.45f, c);
}

void bigPanel(Rectangle r, std::string_view head, std::string_view sub, double now, Color accent) {
    const Palette p = palette(accent);
    DrawRectangleRec(r, p.panel);
    DrawRectangleLinesEx(r, 1, p.accent);
    text(head, r.x + 55, r.y + 50, 2.6f, p.title);
    text(sub, r.x + 55, r.y + 110, 1.25f, p.muted);
    const int lit = int(std::fmod(std::max(0.0, now) / 0.09, 12.0));
    const float seg = (r.width - 110) / 12.0f;
    for (int i = 0; i < 12; ++i)
        DrawRectangleRec({r.x + 55 + float(i) * seg, r.y + r.height - 40, seg - 18, 8}, i == lit ? p.accent : p.header);
}

}  // namespace gh::pf
