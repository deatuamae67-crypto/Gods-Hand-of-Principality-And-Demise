// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

// Finding songs on disk: the game's songs/ folder and every mod in mods/, in
// whatever layout it came in. Psych mods, full game builds (charts in
// assets/preload/data or assets/shared/data next to assets/songs, the mods/
// folder of a build), chart libraries, loose charts and loose audio,
// PulseForge charts.
#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace gh {

struct SongDef;

// Of a chart saved in several formats within 2 s of each other, the one
// played (the lowest): the game's formats of before (.ghn, .ghac, .ghc,
// .ghb), then .ghx, a GHXS, .json, threadripper's .thr, ADR Engine's (.adr,
// .tbl, .adrcbinf, .adrcbin, .adrcx, .adrc, FNFEBIN .bin.zst), a .bin
// (iutk's or ADR's FNFEBIN) and R-Slice's .raid; any other name past them all.
constexpr int kLastOldRank = 3, kGhxRank = 4, kGhxsRank = 5, kJsonRank = 6, kRankCount = 17;
int chartFormatRank(const std::string& name);

// A difficulty's own audio (issue #275): Inst-<diff>, Voices-<diff>, ...
struct DiffAudio { std::string inst, voices, voicesP, voicesO; };

struct SongEntry {
    std::string id;        // stable key for scores
    std::string title;
    std::string subtitle;  // blurb or source pack
    bool builtin = false;
    const SongDef* def = nullptr;
    std::vector<std::string> diffs;
    std::vector<std::string> chartPaths;  // parallel to diffs (custom songs)
    std::string metaPath;                 // V-Slice metadata
    std::string inst, voices, voicesP, voicesO;
    std::map<std::string, DiffAudio> diffAudio;  // by diffKey(), only the files a difficulty has of its own
    uint32_t color = 0xB48CDC;
    std::string opponent;  // built-in character id, "" for custom
    // Psych content: the mod folder (or the song folder for songs/), the
    // chart folder and the song's folder name (data/<songKey>/).
    std::string modRoot, dataDir, songKey;
    // Every folder the scene looks in for images, characters, stages and
    // sounds: the content root plus, for full game builds, assets/shared,
    // assets/week1 and so on.
    std::vector<std::string> assetRoots;
    std::string pack;        // folder of the mod in mods/ ("" for songs/)
    bool autoChart = false;  // no chart: generated from the audio
    bool noAudio = false;    // chart found but no audio for it anywhere
};

struct SongScan {
    std::vector<SongEntry> songs;
    // Every folder of every enabled mod that holds assets (images/,
    // characters/, stages/, sounds/, music/, videos/, shaders/, fonts/), in
    // scan order, and the same folders by mod.
    std::vector<std::string> sharedRoots;
    std::map<std::string, std::vector<std::string>> packRoots;
    // Told the mod folder being looked at and how far the scan is (0..1),
    // from the thread that scans: the start's loading screen shows it.
    std::function<void(const std::string& folder, double f)> progress;
};

// The game's songs/ folder: loose audio (AutoChart) and song folders.
void scanSongsDir(const std::string& songsDir, SongScan& out);
// A chart saved for an AutoChart song (loose audio, or a folder of audio
// alone) in `dir`: its audio, `audio`, under the name the scan finds a
// charted song's audio by - <dir>/Inst.<ext>, a hard link where the disk has
// them, else a copy - unless it is in `dir` already by such a name (Inst...,
// or Voices..., which is read as the voices). False when it could not be put there.
// A difficulty's name as a key: lowercase, without spaces, '-' or '_'.
std::string diffKey(std::string_view diff);
// The song with the audio of a difficulty (Inst-<diff> and so on) in place of
// its base audio, where it has any (issue #275).
SongEntry songForDiff(const SongEntry& e, const std::string& diff);

bool keepSongAudio(const std::string& audio, const std::string& dir);
// Every enabled mod folder in modsDir (zips are unpacked before this).
void scanModsDir(const std::string& modsDir, SongScan& out);
// Where a song looks for the assets its own folders lack: the other asset
// folders of its own mod first, then every other mod's (mods reuse each
// other's characters, stages, images and sounds).
std::vector<std::string> sharedRootsFor(const SongScan& scan, const SongEntry& e);
// Freeplay's icon for a mod song (issue #36): the health icon of the
// character its chart names ("player2"), as Psych's Freeplay shows it - that
// character's "healthicon" (characters/<name>.json) and images/icons/
// icon-<icon>.png, from the song's own folders or the shared ones. "" when the
// chart names no character or no folder has an icon for it. Reads only the
// chart's first and last 96 KB, so it is quick for charts of any size.
std::string findSongIcon(const SongEntry& e, const std::vector<std::string>& sharedRoots);
// A character's health icon (the chart editor's Lil' Buddies), looked up the same way.
std::string findCharacterIcon(const SongEntry& e, const std::vector<std::string>& sharedRoots, const std::string& character);

// Length of an audio file from its headers (WAV, Ogg Vorbis/Opus, MP3, FLAC,
// QOA), in seconds; -1 when it cannot tell.
double audioSeconds(const std::string& path);

}  // namespace gh
