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
// salmon, 128th lilac, 192nd mint...
uint32_t quantColor(int quant);

// The colour (0xRRGGBB) `preset` gives a note of `side` (0 opponent, 1
// player) in `lane`, `beatsSinceChange` beats after the tempo change before
// it (Quant-Based), whose singer's health bar is `singerColor`,
// `rainbowTurns` turns of the rainbow into the song (see rainbowTurns; its
// hue in steps of `hueStep` degrees, 0: any hue); kOwn for Normal.
uint32_t of(int preset, int side, int lane, double beatsSinceChange, uint32_t singerColor, double rainbowTurns, double hueStep = 0);

// How far round the rainbow a note `ms` into the song (`beat` beats) is, in
// turns: one every `cycleSeconds` (Options > Rainbow shift speed, issue #57;
// JS Engine: hue = strumTime / rainbowTime * 360), or - at 0 - one a beat
// (JS Engine's Conductor.crochet).
double rainbowTurns(double ms, double beat, double cycleSeconds);

}  // namespace gh::notecolor
