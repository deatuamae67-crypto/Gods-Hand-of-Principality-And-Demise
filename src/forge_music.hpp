// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

// The PulseForge style's menu music (issue #36: "when in Pulseforge mode,
// make it have the menu music Pulseforge has"). Its tracks are recordings by
// other artists, so the game does not carry them: it plays the ones of the
// player's own PulseForge copy, or fetches PulseForge's from its GitHub
// repository into the game's data folder when there is no copy (issue #64).
#pragma once

#include <atomic>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace gh {

// The .mp3, .ogg and .wav tracks of a PulseForge copy's assets/menu folder
// (or of a menu/ folder, or of the folder itself), by name. Looked for in
// `chosen` (Options > PulseForge music), then in every folder named
// PulseForge... inside the game's folder or beside it, then in `dataDir`'s
// pulseforge/ (the player's folder: where a phone's files can be copied, and
// where fetched tracks go), then in the mods list's PulseForge pack when
// MOD PACKS installed it (a folder of `gameDir`'s mods/ named pulseforge...
// menu..., read inside its zip too). Git LFS pointers (a copy cloned without
// its media) are not tracks. `found`: the folder.
std::vector<std::string> findPulseForgeTracks(const std::string& chosen, const std::string& gameDir, const std::string& dataDir,
                                              std::string* found = nullptr);

// Where PulseForge keeps its menu music (issue #64): assets/menu in its public
// repository, as Git LFS files. Each address ends where a file name follows.
struct ForgeSource {
    std::string list;   // GitHub's listing of the folder (JSON)
    std::string raw;    // + name: the file as committed (an LFS pointer, or the track itself)
    std::string media;  // + name: an LFS file's contents
    std::vector<std::string> known;  // the tracks when the listing cannot be had (GitHub's hourly limit)
    // The mods list's PulseForge pack (MOD PACKS: pulseforge-complete-menu-music,
    // put there by PulseForge's owner): a zip of the same tracks, byte for byte,
    // fetched whole when some are missing - PulseForge's repository stopped
    // giving its LFS files (December 2026). `release`: GitHub's listing of the
    // release it is in, for its size (several connections at once, issue #205).
    std::string pack;
    std::string release;
};
ForgeSource pulseForgeSource();

// A name a track can be saved under as it is: no folders, no "." or "..", no
// control characters or ':', an .mp3, .ogg or .wav ending.
bool forgeSafeName(std::string_view name);
// The tracks a GitHub contents listing names (files with safe names), in order.
std::vector<std::string> forgeNamesFromListing(std::string_view json);
// A Git LFS pointer's object: its SHA-256 (lowercase hex) and size in bytes;
// false when `text` is not a pointer.
bool parseLfsPointer(std::string_view text, std::string& sha256, uint64_t& size);
// A file name inside a URL ("Life Letters.mp3" -> "Life%20Letters.mp3").
std::string urlEscapeName(std::string_view name);
// The size GitHub's listing of a release gives its file `name` (0: not listed).
uint64_t forgeReleaseAssetSize(std::string_view releaseJson, std::string_view name);

// The tracks of a zip such as the mods list's PulseForge pack, in any folder
// of it, put into `destDir` by their names (safe names only, none bigger than
// 64 MB), leaving the tracks there already: each written as name.got, checked
// against the zip's CRC-32 and, when `names` has it, against `sha256` (the
// LFS pointer's, lowercase hex, same order as names; "" = not known), then
// renamed. `names` gains the tracks it did not list; `added`: the tracks put
// in. Stops between tracks once `stop` is set. False when the zip cannot be
// read; `err` says what went wrong last.
bool forgeTracksFromZip(const std::string& zipPath, const std::string& destDir, std::vector<std::string>& names,
                        const std::vector<std::string>& sha256, int& added, std::string& err,
                        const std::atomic<bool>* stop = nullptr);

}  // namespace gh
