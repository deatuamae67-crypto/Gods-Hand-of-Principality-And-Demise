// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

// The PulseForge menu style (issue #36: "You see the style of Pulseforge? ...
// make the engine have its style (when not in psych mode)"), as PulseForge,
// the owner's earlier engine, draws its menus on a 1280 x 720 canvas: a deep
// indigo gradient under a header band with a violet line, motes drifting
// across, rails at the sides naming the screen, a panel holding the list, the
// chosen row lit with a pulsing outline, and every letter 8 x 8 pixels.
// Options > INTERFACE > Menu style chooses it (the default) or God's Hand's
// own look; with Psych menus on, the menus are Psych's.
#pragma once

#include <functional>
#include <string>
#include <string_view>
#include <vector>

#include "gfx.hpp"
#include "raylib.h"

namespace gh::pf {

// The menus in PulseForge's style now: Menu style "PulseForge", Psych menus off.
bool on();

struct Palette {
    Color top, bottom, header, panel, accent, selected, title, text, muted;
};
constexpr Color kAccent{100, 71, 220, 255};          // PulseForge's violet
constexpr Color kFreeplayAccent{78, 190, 230, 255};  // its Freeplay's cyan
constexpr Color kGood{153, 233, 178, 255}, kBad{255, 154, 154, 255};
Palette palette(Color accent = kAccent);

// Text in the 8 x 8 letters, `scale` times their size, as PulseForge sizes it
// (1.45 a list row, 2.1 a title): in the player's language, as gfx::text.
void text(std::string_view s, float x, float y, float scale, Color c, gfx::Align a = gfx::Align::Left);
float width(std::string_view s, float scale);
// Upper case, Latin-1 letters too (PulseForge's titles are capitals).
std::string upper(std::string_view s);
// `s` cut into lines of at most `scale`-sized letters across `maxWidth`.
std::vector<std::string> wrap(std::string_view s, float scale, float maxWidth);

// The side rails' names for each kind of screen (PulseForge's surfaces).
enum class Surface { Generic, Options, Freeplay, Story, Mods, Controls, Credits, Results, Editors };

void background(double now, Color accent = kAccent);                  // gradient, header band, accent line, motes
// The rails left and right (leftShift/rightShift: moved by that much, to a
// wider window's edges - issue #200).
void surface(Surface s, double now, Color accent = kAccent, float leftShift = 0, float rightShift = 0);
void title(std::string_view t, Color accent = kAccent);               // "PULSEFORGE REWRITE  //  <t>" in the header
void hint(std::string_view keys);                                     // the keys, under the title
void volume(Color accent = kAccent);                                  // the volume, top right
void panel(Rectangle r, Color accent = kAccent);                      // a panel with a faint outline
// A list in `area`, rows `rowH` apart from its top: the chosen one lit (its
// outline pulsing, a bar at its left) and kept in view, the others at
// `fadeOthers`; `flash`: the chosen one blinks (it was picked). Rows are
// drawn as given (translate them first) and cut to the panel's width; only
// the rows in view are asked for. Returns the index of the first row shown.
using RowText = std::function<std::string(int)>;
int list(int count, const RowText& row, int chosen, Rectangle area, float rowH, float scale, double now, Color accent = kAccent,
         float fadeOthers = 1.0f, bool flash = false);
// A row with a value at its right (an option's setting), or a section's name.
struct Row {
    std::string text, value;
    bool header = false;
    Color valueColor{0, 0, 0, 0};  // the value's own colour (alpha 0: the row's)
};
using RowFn = std::function<Row(int)>;
int rows(int count, const RowFn& row, int chosen, Rectangle area, float rowH, float scale, double now, Color accent = kAccent,
         float fadeOthers = 1.0f, bool flash = false);
int list(const std::vector<std::string>& rows, int chosen, Rectangle area, float rowH, float scale, double now,
         Color accent = kAccent, float fadeOthers = 1.0f, bool flash = false);
// A screen's frame: background, the rails (none for Surface::Generic), the
// title, the keys (not on a touchscreen) and the volume.
void frame(std::string_view title, Surface s, std::string_view keys, double now, Color accent = kAccent);
// Text that God's Hand's look writes `uiSize` high, in the 8 x 8 letters at
// about the same width.
void sized(std::string_view s, float x, float y, float uiSize, Color c, gfx::Align a = gfx::Align::Left);
// `s` cut to `maxWidth` at `scale` (an ellipsis where it was cut).
std::string fit(std::string_view s, float scale, float maxWidth);
void statusBar(std::string_view s, Color c, Color accent = kAccent);  // the band along the bottom
// A centred panel with a big line, a smaller one and a row of lights moving
// along (PulseForge's loading and return screens).
void bigPanel(Rectangle r, std::string_view head, std::string_view sub, double now, Color accent = kAccent);

}  // namespace gh::pf
