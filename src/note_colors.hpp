// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

// Note colour presets (issue #50): Options > INTERFACE > Note color preset
// colours every note of a song one way - Normal (each direction's colours,
// Note Colors), Char-Based (the singer's health bar colour), Quant-Based
// (by the beat division a note falls on, in JS Engine's colours), Grayscale,
// or Rainbow (a hue that turns with the song's time, once every Rainbow
// shift speed seconds, as JS Engine's).
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace gh::notecolor {

enum Preset { kNormal = 0, kCharacter, kQuant, kGrayscale, kRainbow, kPresetCount };

// What the presets give a note when it keeps its own colours (Normal).
constexpr uint32_t kOwn = 0xFF000000u;

// The beat division (JS Engine's quants, issue #75) of a note
// `beatsSinceChange` beats after the tempo change before it: the beat in
// 1536ths of a beat, the first of 4 (on the beat), 8, 12, 16, 24, 32, 48,
// 64, 96, 128, 192, 256, 384, 512, 768, 1024, 1536, 2048, 3072 and 6144 it
// falls on (every note falls on a 6144th).
int quantOf(double beatsSinceChange);
// JS Engine's colour for that division (0xRRGGBB): 4th red, 8th blue, 12th
// purple, 16th yellow, 24th pink, 32nd orange, 48th cyan, 64th green, 96th
// salmon, 128th lilac, 192nd mint... - or the player's own (setQuantColors).
uint32_t quantColor(int quant);

// The divisions, coarsest first (4th ... 6144th), each with three colours as
// a note of a colour template shows them: the main one, the highlight and
// the outline (JS Engine's ClientPrefs.quantRGB, issue #104).
constexpr int kQuantCount = 20;
extern const int kQuantDivisions[kQuantCount];
extern const uint32_t kDefaultQuantColors[kQuantCount][3];
// "4th", "8th", "12th" ... "3072nd", "6144th" (index 0 to 19).
const char* quantName(int index);
// Where a division is in the list (-1: none of them).
int quantIndex(int quant);
// The colours quantColor() gives from now on (Options > Note colors...).
void setQuantColors(const uint32_t colors[kQuantCount][3]);
// The three colours of the division whose main colour is `main` (the first
// such one); false when it is no division's.
bool quantPalette(uint32_t main, uint32_t out[3]);

// Note colors' copy and paste (issue #104): colours as text, "RRGGBB"
// each, comma-separated; and back - "#RRGGBB", "0xRRGGBB", "RRGGBB" or
// JS Engine's "0xFFRRGGBB", separated by commas, spaces or semicolons. false
// (out untouched) when any of them is not a colour.
std::string hexText(const uint32_t* colors, int count);
bool parseHexColors(std::string_view text, std::vector<uint32_t>& out);

// A saved colour preset (Note colors' Save/Load): the arrows' 4 x 3 colours
// or the quants' 20 x 3, under a name the player gave.
struct SavedPreset {
    std::string name;
    bool quants = false;
    std::vector<uint32_t> colors;  // 12 or 60, main/highlight/outline of each
};
// The name as kept: no control characters or "|", at most 40 bytes (whole
// letters), "Preset" when nothing is left.
std::string cleanPresetName(std::string_view name);
// One line of settings.cfg ("A|name|RRGGBB,..." or "Q|..."), and back
// (false: not a preset, or the wrong number of colours).
std::string presetText(const SavedPreset& p);
bool parsePreset(std::string_view text, SavedPreset& out);

// Paint.NET's palette, as JS Engine's Note Colors shows it to pick from
// (noteColorMenu/palette.png): 16 columns, 4 rows.
constexpr int kPaletteColumns = 16, kPaletteRows = 4;
extern const uint32_t kPalette[kPaletteRows][kPaletteColumns];

// The colour (0xRRGGBB) `preset` gives a note of `side` (0 opponent, 1
// player) in `lane`, `beatsSinceChange` beats after the tempo change before
// it (Quant-Based), whose singer's health bar is `singerColor`,
// `rainbowTurns` turns of the rainbow into the song (see rainbowTurns; its
// hue in steps of `hueStep` degrees, 0: any hue); kOwn for Normal.
// redArrow: for a skin with colours of its own (Psych 0.6.3's), whose notes
// the presets draw from the red arrow (issue #174): the colours JS Engine's
// 0.6.3 versions give it - Quant-Based's colour swaps (kQuantSwap063, a
// division whose colour the player changed: that colour), Rainbow's the red
// arrow's hue turned, Grayscale GRAY_NOTE_assets' grey.
uint32_t of(int preset, int side, int lane, double beatsSinceChange, uint32_t singerColor, double rainbowTurns, double hueStep = 0,
            bool redArrow = false);

// Psych 0.6.3's arrows (issue #174). The red (right) arrow's colour, what
// JS Engine's 0.6.3 presets turn every note from.
constexpr uint32_t kRedArrow = 0xF9393F;
// JS Engine 0.6.3's Quant-Based (CoolUtil.checkNoteQuant): each division's
// colour swap of the red arrow - hue (turns), saturation, brightness.
extern const float kQuantSwap063[kQuantCount][3];
// Psych 0.6.3's colour swap of one colour: the hue turned by hsb[0] turns,
// hsb[1] added to the saturation (held at 0..1), the brightness times
// 1 + hsb[2] - as its shader does a picture's.
uint32_t colorSwap(uint32_t rgb, const float hsb[3]);

// How far round the rainbow a note `ms` into the song (`beat` beats) is, in
// turns: one every `cycleSeconds` (Options > Rainbow shift speed, issue #57;
// JS Engine: hue = strumTime / rainbowTime * 360), or - at 0 - one a beat
// (JS Engine's Conductor.crochet).
double rainbowTurns(double ms, double beat, double cycleSeconds);

}  // namespace gh::notecolor
