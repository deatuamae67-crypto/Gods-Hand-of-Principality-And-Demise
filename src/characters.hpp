// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

// The built-in cast (Hype, Principal P, DJ Hand, D-Mize and the Shades), drawn
// in code as cartoons with a dark outline.
#pragma once

#include <string>

#include "raylib.h"

namespace gh {

enum class CharId { Herald, Principality, Hand, Demise, Shade };
CharId charFromName(const std::string& name);
const char* charDisplayName(CharId id);
Color charColor(CharId id);

struct CharacterState {
    CharId id = CharId::Herald;
    Color tint = WHITE;    // palette accent for the generic Shade
    int singDir = -1;      // 0 L, 1 D, 2 U, 3 R
    double singStart = -10, singUntil = -10;
    double missUntil = -10;
    double beatAt = -10;   // time of the last idle bop
    bool dead = false;

    // Every note starts the pose over (issue #92), once a frame: the frame's
    // first note's (noteMs, issues #153 and #163, as H-Slice).
    void sing(int dir, double now, double holdSec, double noteMs = -1e300);
    double singNoteMs = 0;
    void miss(int dir, double now);
    void beat(double now);
};

// feet: ground anchor. faceLeft mirrors the body (the player faces left).
void drawCharacter(const CharacterState& s, Vector2 feet, float scale, double now, bool faceLeft);
// Off while the figures are written out as spritesheets (issue #115): no
// shadow on the floor and no bubbles floating round them, the figure alone.
void setFigureSurroundings(bool on);
// The shadow a figure casts on the floor round its feet: its size in the
// figure's own units (times the scale it is drawn at) and how dark it is.
struct FloorShadow {
    float rx = 0, ry = 0, alpha = 0;
};
FloorShadow figureShadow(CharId id);
// That shadow, sized in the units drawn in, round feet (a character from a
// file on the game's own stage, whose picture has none).
void drawFloorShadow(Vector2 feet, const FloorShadow& f);
// The head alone, for the health bar and the song list; faceLeft turns it.
void drawIcon(CharId id, Color tint, Vector2 center, float size, bool losing, double now, bool faceLeft = false);

}  // namespace gh
