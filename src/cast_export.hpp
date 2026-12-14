// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

// The game's own figures (Hype, Principal P, DJ Hand, D-Mize) written out as
// Psych Engine characters (issue #115), so they can be changed in a picture
// editor and in the Character Editor, and chosen in Options > Characters...
// In `dir` (a mod's folder):
//   characters/<name>.json             Psych 0.7.3's character file
//   images/characters/<name>.png, .xml its poses, a Sparrow atlas
//   images/icons/icon-<name>.png       its health bar picture (normal, losing)
//   pack.json                          the mod's name in the Mods menu
// The game's own songs then draw the figures from these files, as changed.
#pragma once

#include <functional>
#include <string>

namespace gh {

// The folder the game writes them to: <game>/mods/Pulseforge Cast/.
constexpr const char* kCastModFolder = "Pulseforge Cast";

// Drawn on the graphics card: only with the window open. progress(what, 0..1)
// as it goes. False when a file could not be written (report says which);
// report also says what was written.
bool exportCast(const std::string& dir, std::string& report,
                const std::function<void(const std::string& what, double done)>& progress = {});

}  // namespace gh
