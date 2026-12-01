// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

// The PulseForge style's menu music (issue #36: "when in Pulseforge mode,
// make it have the menu music Pulseforge has"). Its tracks are recordings by
// other artists, so the game does not carry them: it plays the ones in the
// player's own PulseForge copy.
#pragma once

#include <string>
#include <vector>

namespace gh {

// The .mp3, .ogg and .wav tracks of a PulseForge copy's assets/menu folder
// (or of a menu/ folder, or of the folder itself), by name. Looked for in
// `chosen` (Options > PulseForge music), then in every folder named
// PulseForge... inside the game's folder or beside it, then in `dataDir`'s
// pulseforge/ (where a phone's files can be copied). Git LFS pointers (a
// copy cloned without its media) are not tracks. `found`: the folder.
std::vector<std::string> findPulseForgeTracks(const std::string& chosen, const std::string& gameDir, const std::string& dataDir,
                                              std::string* found = nullptr);

}  // namespace gh
