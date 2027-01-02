// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.


#include "characters.hpp"

#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <vector>

#include "common.hpp"
#include "gfx.hpp"

namespace gh {

using gfx::fade;
using gfx::mix;

CharId charFromName(const std::string& name) {
    const auto n = toLower(name);
    if (n == "bf") return CharId::Herald;
    if (n == "dad") return CharId::Principality;
    return CharId::Shade;
}

const char* charDisplayName(CharId id) {
    return id == CharId::Herald ? "bf" : id == CharId::Principality ? "dad" : "Missing character";
}

Color charColor(CharId id) {
    return id == CharId::Herald ? Color{49,176,209,255} : Color{175,102,206,255};
}

void CharacterState::sing(int dir, double now, double holdSec, double noteMs) {
    // Every note starts the pose over (issue #92: spam shows as spam), the
    // frame's first note's when several come in one (issues #153 and #163).
    if (now == singStart && missUntil < now && !(noteMs < singNoteMs)) {
        singUntil = std::max(singUntil, now + std::max(0.32, holdSec + 0.18));
        return;
    }
    singNoteMs = noteMs;
    singDir = dir;
    singStart = now;
    singUntil = now + std::max(0.32, holdSec + 0.18);
    missUntil = -10;
}
void CharacterState::miss(int dir, double now) {
    singDir = dir;
    singStart = now;
    singUntil = now + 0.35;
    missUntil = now + 0.35;
}
void CharacterState::beat(double now) {
    if (now > singUntil) beatAt = now;
}

// Installed sprites take precedence. Show a beat indicator for missing art.
static bool surroundings = true;
void setFigureSurroundings(bool on) { surroundings = on; }
FloorShadow figureShadow(CharId) { return {66, 11, 0.3f}; }
void drawFloorShadow(Vector2 feet, const FloorShadow& f) {
    DrawEllipse(int(feet.x), int(feet.y), f.rx, f.ry, gfx::fade(BLACK, f.alpha));
}
void drawIcon(CharId id, Color tint, Vector2 center, float size, bool losing, double, bool) {
    const Color c = id == CharId::Shade ? tint : charColor(id);
    DrawCircleV(center, size * 0.43f, BLACK);
    DrawCircleV(center, size * 0.36f, losing ? gfx::fade(c, 0.5f) : c);
    DrawCircleV(center, size * 0.18f, BLACK);
}
void drawCharacter(const CharacterState& s, Vector2 feet, float scale, double now, bool flip) {
    if (surroundings) drawFloorShadow(feet, {66 * scale, 11 * scale, 0.3f});
    const float pulse = float(std::clamp(1.0 - (now - s.beatAt) * 5, 0.0, 1.0));
    const float size = (s.dead ? 76.f : now < s.singUntil ? 165.f : 135.f + pulse * 18.f) * scale;
    drawIcon(s.id, s.tint, {feet.x, feet.y - 145 * scale}, size, now < s.missUntil, now, flip);
}
}  // namespace gh
