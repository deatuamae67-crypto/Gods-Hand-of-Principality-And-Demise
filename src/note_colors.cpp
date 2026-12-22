// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

#include "note_colors.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstring>

namespace gh::notecolor {

namespace {

// One colour from a hue (degrees), full saturation and brightness.
uint32_t hueColor(double hue) {
    if (!(hue >= 0.0 && hue < 360.0)) {  // of() gives 0..360 already: no fmod per note
        hue = std::fmod(hue, 360.0);
        if (hue < 0) hue += 360.0;
    }
    const double h = hue / 60.0;
    const double x = 1.0 - std::fabs(h - 2.0 * std::floor(h * 0.5) - 1.0);  // fmod(h, 2), exactly
    double r = 0, g = 0, b = 0;
    switch (int(h)) {
        case 0: r = 1, g = x; break;
        case 1: r = x, g = 1; break;
        case 2: g = 1, b = x; break;
        case 3: g = x, b = 1; break;
        case 4: r = x, b = 1; break;
        default: r = 1, b = x; break;
    }
    auto byte = [](double v) { return uint32_t(std::lround(v * 255.0)); };
    return byte(r) << 16 | byte(g) << 8 | byte(b);
}


// Each division's colours in use (setQuantColors), as quantColor() and
// quantPalette() give them; JS Engine's until set.
uint32_t gQuant[kQuantCount][3] = {
    {0xF9393F, 0xFFFFFF, 0x651038}, {0x3A48F5, 0xFFFFFF, 0x0C3D60}, {0xB200FF, 0xFFFFFF, 0x57007F}, {0xFFD800, 0xFFFFFF, 0x4D4100},
    {0xFF00DC, 0xFFFFFF, 0x740066}, {0xFF6A00, 0xFFFFFF, 0x652800}, {0x00FFFF, 0xFFFFFF, 0x004B5E}, {0x12FA05, 0xFFFFFF, 0x0A4447},
    {0xFF7F7F, 0xFFFFFF, 0x592C2C}, {0xD67FFF, 0xFFFFFF, 0x5F3870}, {0x00FF90, 0xFFFFFF, 0x003921}, {0x7F3300, 0xFFFFFF, 0x401800},
    {0x007F0E, 0xFFFFFF, 0x003404}, {0x230093, 0xFFFFFF, 0x0F0043}, {0xE7E7E7, 0xFFFFFF, 0x2A2A2A}, {0x00AB64, 0xFFFFFF, 0x00321E},
    {0x000000, 0xFFFFFF, 0x000000}, {0xA69C52, 0xFFFFFF, 0x2F2D17}, {0xFFF9AB, 0xFFFFFF, 0x45442F}, {0xFF6A00, 0xFFFFFF, 0x652800}};

int hexDigit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

}  // namespace

// JS Engine's divisions (CoolUtil.checkNoteQuant), coarsest first, and its
// colours for them (ClientPrefs.quantRGB).
const int kQuantDivisions[kQuantCount] = {4, 8, 12, 16, 24, 32, 48, 64, 96, 128, 192, 256, 384, 512, 768, 1024, 1536, 2048, 3072, 6144};
const uint32_t kDefaultQuantColors[kQuantCount][3] = {
    {0xF9393F, 0xFFFFFF, 0x651038}, {0x3A48F5, 0xFFFFFF, 0x0C3D60}, {0xB200FF, 0xFFFFFF, 0x57007F}, {0xFFD800, 0xFFFFFF, 0x4D4100},
    {0xFF00DC, 0xFFFFFF, 0x740066}, {0xFF6A00, 0xFFFFFF, 0x652800}, {0x00FFFF, 0xFFFFFF, 0x004B5E}, {0x12FA05, 0xFFFFFF, 0x0A4447},
    {0xFF7F7F, 0xFFFFFF, 0x592C2C}, {0xD67FFF, 0xFFFFFF, 0x5F3870}, {0x00FF90, 0xFFFFFF, 0x003921}, {0x7F3300, 0xFFFFFF, 0x401800},
    {0x007F0E, 0xFFFFFF, 0x003404}, {0x230093, 0xFFFFFF, 0x0F0043}, {0xE7E7E7, 0xFFFFFF, 0x2A2A2A}, {0x00AB64, 0xFFFFFF, 0x00321E},
    {0x000000, 0xFFFFFF, 0x000000}, {0xA69C52, 0xFFFFFF, 0x2F2D17}, {0xFFF9AB, 0xFFFFFF, 0x45442F}, {0xFF6A00, 0xFFFFFF, 0x652800}};

const uint32_t kPalette[kPaletteRows][kPaletteColumns] = {
    {0x000000, 0x404040, 0xFF0000, 0xFF6A00, 0xFFD800, 0xB6FF00, 0x4CFF00, 0x00FF21, 0x00FF90, 0x00FFFF, 0x0094FF, 0x0026FF, 0x4800FF,
     0xB200FF, 0xFF00DC, 0xFF006E},
    {0xFFFFFF, 0x808080, 0x7F0000, 0x7F3300, 0x7F6A00, 0x5B7F00, 0x157F07, 0x157F07, 0x007F46, 0x007F7F, 0x004A7F, 0x00137F, 0x21007F,
     0x57007F, 0x7F006E, 0x7F0037},
    {0xA0A0A0, 0x303030, 0xFF7F7F, 0xFFB27F, 0xFFE97F, 0xDAFF7F, 0xA5FF7F, 0x7FFF8E, 0x7FFFC5, 0x7FFFFF, 0x7FC9FF, 0x7F92FF, 0xA17FFF,
     0xD67FFF, 0xFF7FED, 0xFF7FB6},
    {0xC0C0C0, 0x606060, 0x7F3F4D, 0x7F593F, 0x767A3F, 0x767A3F, 0x527F3F, 0x3F7F55, 0x3F7F55, 0x3F7F7F, 0x3F647F, 0x47447F, 0x47447F,
     0x6B3F7F, 0x7F3F76, 0x7F3F4D}};

const char* quantName(int index) {
    static const char* const names[kQuantCount] = {"4th",   "8th",   "12th",  "16th",  "24th",   "32nd",   "48th",
                                                    "64th",  "96th",  "128th", "192nd", "256th",  "384th",  "512th",
                                                    "768th", "1024th", "1536th", "2048th", "3072nd", "6144th"};
    return index >= 0 && index < kQuantCount ? names[index] : "";
}

int quantIndex(int quant) {
    for (int i = 0; i < kQuantCount; ++i)
        if (kQuantDivisions[i] == quant) return i;
    return -1;
}

void setQuantColors(const uint32_t colors[kQuantCount][3]) {
    for (int i = 0; i < kQuantCount; ++i)
        for (int k = 0; k < 3; ++k) gQuant[i][k] = colors[i][k] & 0xFFFFFFu;
}

bool quantPalette(uint32_t main, uint32_t out[3]) {
    for (int i = 0; i < kQuantCount; ++i)
        if (gQuant[i][0] == (main & 0xFFFFFFu)) {
            for (int k = 0; k < 3; ++k) out[k] = gQuant[i][k];
            return true;
        }
    return false;
}

std::string hexText(const uint32_t* colors, int count) {
    std::string out;
    char b[8];
    for (int i = 0; i < count; ++i) {
        std::snprintf(b, sizeof b, "%06X", unsigned(colors[i] & 0xFFFFFFu));
        if (i) out += ',';
        out += b;
    }
    return out;
}

bool parseHexColors(std::string_view text, std::vector<uint32_t>& out) {
    auto sep = [](char c) { return c == ',' || c == ';' || c == ' ' || c == '\t' || c == '\r' || c == '\n'; };
    std::vector<uint32_t> got;
    size_t i = 0;
    while (i < text.size()) {
        if (sep(text[i])) {
            ++i;
            continue;
        }
        size_t j = i;
        while (j < text.size() && !sep(text[j])) ++j;
        std::string_view w = text.substr(i, j - i);
        i = j;
        if (!w.empty() && w[0] == '#') w.remove_prefix(1);
        else if (w.size() > 2 && w[0] == '0' && (w[1] == 'x' || w[1] == 'X')) w.remove_prefix(2);
        if (w.size() == 8) w.remove_prefix(2);  // AARRGGBB (FlxColor's 0xFFRRGGBB): the colour alone
        if (w.size() != 6) return false;
        uint32_t v = 0;
        for (const char d : w) {
            const int h = hexDigit(d);
            if (h < 0) return false;
            v = v << 4 | uint32_t(h);
        }
        got.push_back(v);
    }
    if (got.empty()) return false;
    out = std::move(got);
    return true;
}

std::string cleanPresetName(std::string_view name) {
    std::string s;
    for (const char c : name)
        if (static_cast<unsigned char>(c) >= 0x20 && c != 0x7F && c != '|') s += c;
    while (!s.empty() && s.front() == ' ') s.erase(s.begin());
    while (!s.empty() && s.back() == ' ') s.pop_back();
    if (s.size() > 40) {
        size_t cut = 40;
        // Back to the start of the letter the 40th byte is in, unless the
        // letter ends right there.
        size_t lead = cut;
        while (lead > 0 && (static_cast<unsigned char>(s[lead - 1]) & 0xC0) == 0x80) --lead;
        if (lead > 0) {
            const unsigned char b = static_cast<unsigned char>(s[lead - 1]);
            const size_t need = b >= 0xF0 ? 4 : b >= 0xE0 ? 3 : b >= 0xC0 ? 2 : 1;
            if (lead - 1 + need > cut) cut = lead - 1;
        }
        s.resize(cut);
        while (!s.empty() && s.back() == ' ') s.pop_back();
    }
    return s.empty() ? std::string("Preset") : s;
}

std::string presetText(const SavedPreset& p) {
    return std::string(p.quants ? "Q|" : "A|") + cleanPresetName(p.name) + "|" + hexText(p.colors.data(), int(p.colors.size()));
}

bool parsePreset(std::string_view text, SavedPreset& out) {
    if (text.size() < 3 || (text[0] != 'A' && text[0] != 'Q') || text[1] != '|') return false;
    const size_t bar = text.find('|', 2);
    if (bar == std::string_view::npos) return false;
    SavedPreset p;
    p.quants = text[0] == 'Q';
    p.name = cleanPresetName(text.substr(2, bar - 2));
    if (!parseHexColors(text.substr(bar + 1), p.colors)) return false;
    if (p.colors.size() != (p.quants ? size_t(kQuantCount * 3) : size_t(12))) return false;
    out = std::move(p);
    return true;
}

int quantOf(double beatsSinceChange) {
    if (!std::isfinite(beatsSinceChange) || std::fabs(beatsSinceChange) > 1e12) return 4;
    // The beat in 1536ths (JS Engine: "really stupid but allows the game to
    // register every single quant"): a d-th note is 6144 / d of them.
    const long long k = std::llround(beatsSinceChange * 1536.0);
    for (const int d : kQuantDivisions)
        if (k % (6144 / d) == 0) return d;
    return 6144;
}

uint32_t quantColor(int quant) {
    const int i = quantIndex(quant);
    return gQuant[i < 0 ? 0 : i][0];
}

const float kQuantSwap063[kQuantCount][3] = {
    {0, 0, 0},           {-0.34f, 0, 0},          {0.8f, 0, 0},           {0.16f, 0, 0},          {0.91f, 0, 0},
    {0.06f, 0, 0},       {-0.53f, 0, 0},          {-0.7f, 0, 0},          {0, -0.33f, 0},         {-0.24f, -0.33f, 0},
    {0.44f, 0.31f, 0},   {0.03f, 0, -0.63f},      {0.29f, 1, -0.89f},     {-0.33f, 0.29f, -0.7f}, {0.04f, -0.86f, -0.23f},
    {0.46f, 0, -0.46f},  {0, 0, -1},              {0.2f, -0.36f, -0.74f}, {0.17f, -0.57f, -0.27f}, {0.23f, 0.76f, -0.83f}};

namespace {

// rgb2hsv and hsv2rgb as the colour-swap shader has them (hue in turns).
struct Hsv {
    double h, s, v;
};

Hsv toHsv(uint32_t rgb) {
    const double r = double((rgb >> 16) & 255) / 255.0, g = double((rgb >> 8) & 255) / 255.0, b = double(rgb & 255) / 255.0;
    const double mx = std::max({r, g, b}), mn = std::min({r, g, b}), d = mx - mn;
    double h = 0;
    if (d > 0) {
        if (mx == r) h = (g - b) / d / 6.0;
        else if (mx == g) h = ((b - r) / d + 2.0) / 6.0;
        else h = ((r - g) / d + 4.0) / 6.0;
    }
    return {h, mx > 0 ? d / mx : 0.0, mx};
}

uint32_t fromHsv(double h, double s, double v) {
    auto channel = [&](double k) {
        double f = h + k;
        f -= std::floor(f);
        const double c = std::clamp(std::fabs(f * 6.0 - 3.0) - 1.0, 0.0, 1.0);
        return uint32_t(std::lround(std::clamp(v * (1.0 + (c - 1.0) * s), 0.0, 1.0) * 255.0));
    };
    return channel(1.0) << 16 | channel(2.0 / 3.0) << 8 | channel(1.0 / 3.0);
}

// The red arrow as it is, and each division's 0.6.3 colour from it, worked
// out once rather than for every note drawn.
const Hsv& redArrowHsv() {
    static const Hsv red = toHsv(kRedArrow);
    return red;
}

uint32_t quantRed(int i) {
    static const auto table = [] {
        std::array<uint32_t, kQuantCount> t{};
        for (int k = 0; k < kQuantCount; ++k) t[size_t(k)] = colorSwap(kRedArrow, kQuantSwap063[k]);
        return t;
    }();
    return table[size_t(i)];
}

}  // namespace

uint32_t colorSwap(uint32_t rgb, const float hsb[3]) {
    const Hsv c = toHsv(rgb);
    return fromHsv(c.h + double(hsb[0]), std::clamp(c.s + double(hsb[1]), 0.0, 1.0), c.v * (1.0 + double(hsb[2])));
}

double rainbowTurns(double ms, double beat, double cycleSeconds) {
    return cycleSeconds > 0 ? ms / (cycleSeconds * 1000.0) : beat;
}

uint32_t of(int preset, int side, int lane, double beatsSinceChange, uint32_t singerColor, double rainbowTurns, double hueStep,
            bool redArrow) {
    switch (preset) {
        case kCharacter: return singerColor & 0xFFFFFFu;
        case kQuant: {
            const int i = quantIndex(quantOf(beatsSinceChange));
            const int at = i < 0 ? 0 : i;
            // JS Engine 0.6.3's swap of the red arrow, unless the player has
            // changed this division's colour (Options > Note colors).
            if (redArrow && gQuant[at][0] == kDefaultQuantColors[at][0]) return quantRed(at);
            return gQuant[at][0];
        }
        case kGrayscale: return redArrow ? 0x737373 : 0xA0A0A0;  // JS Engine's greys: GRAY_NOTE_assets', 0.7.3+'s
        case kRainbow: {
            // As JS Engine: every note at one time has one hue, red at the
            // song's start and round once a turn (hue = time / rainbowTime x
            // 360). hueStep: in steps (the CPU note renderer keeps a picture a colour).
            (void)side;
            (void)lane;
            double hue = (rainbowTurns - std::floor(rainbowTurns)) * 360.0;
            if (hueStep > 0) hue = std::floor(hue / hueStep + 1e-9) * hueStep;
            if (redArrow) {  // 0.6.3's: the red arrow's own hue turned (colorSwap.hue = time / 5000)
                const Hsv& red = redArrowHsv();
                return fromHsv(red.h + double(float(hue / 360.0)), red.s, red.v);
            }
            return hueColor(hue);
        }
        default: return kOwn;
    }
}

}  // namespace gh::notecolor
