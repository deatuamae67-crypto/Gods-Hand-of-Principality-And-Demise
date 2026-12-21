// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

// How many notes an FL Studio project plays (issue #97), not only how many its
// patterns hold - the idea of twiddlefinger4734's FLPBM Counter in Rust
// (https://github.com/twiddlefinger4734/FLPBM-Counter-in-RUST), written anew
// for God's Hand. The playlist plays as FL Studio plays it:
//
//   - the arrangement FL Studio has open (the first, when the project does
//     not say);
//   - a muted clip plays nothing;
//   - a pattern plays once at a time: a clip of it that starts while an
//     earlier clip of it still plays sounds only from where that one ends -
//     nothing, when that one lasts past it (the same clip stacked on several
//     tracks plays once);
//   - each clip plays its window of the pattern: from where it starts in the
//     pattern, for its length.
//
// A stacked copy of a note - the same channel, key and length at the same
// tick - sounds as the note it covers: the unique counts take each once.
//
// SNIFF's whole-song conversion (flp_song.hpp) counts the playlist another
// way: every clip whole, muted and stacked ones too, so a chart can count a
// stack of clips as often as it is stacked. The report gives both.
//
// Two readings of the file: the first notes where each pattern's notes are
// and finds the playlist, the second streams each played pattern's notes
// past the windows its clips play. Only the clips are kept, so a project of
// hundreds of gigabytes is counted in the memory its playlist takes.
#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "count.hpp"

namespace gh {

struct FlpPatternCount {
    int number = 0;
    std::string name;
    uint64_t notes = 0;   // its note records
    uint64_t unique = 0;  // of them, without stacked copies (read only when a clip plays it)
    uint64_t clips = 0, muted = 0;
    uint64_t silent = 0;  // clips that play nothing: under an earlier clip of it the whole way, or of no length
    uint64_t cut = 0;     // clips that start under an earlier one and play the rest
    uint64_t longer = 0;  // clips reaching past the pattern's last bar
    Count played, uniquePlayed;  // as FL Studio plays the playlist
    Count everyClip;             // every clip whole (SNIFF's whole-song conversion)
};

struct FlpCountResult {
    std::string version;  // FL Studio's, as saved in the project
    int ppq = 96;
    uint64_t fileBytes = 0;
    uint64_t noteRecords = 0;  // notes in all the patterns
    bool playlist = false;     // no playlist: each pattern counted once, one after another
    bool skipMuted = true;     // as FlpCountOptions::skipMuted
    int arrangements = 0, arrangement = 0;  // the playlists in the project, and the one counted (from 0)
    uint64_t clipRecord = 0;   // the bytes of a playlist record (88 from FL Studio 21, 60 in 20, 32 before)
    uint64_t clips = 0, muted = 0, silent = 0, cut = 0, longer = 0;  // the counted playlist's pattern clips
    uint64_t otherClips = 0;   // its audio and automation clips
    Count played, uniquePlayed, everyClip;
    uint64_t bars = 0;  // to the end of the last clip that plays
    uint64_t ticks = 0, barTicks = 1;  // the same in ticks, and a bar's
    int beatsPerBar = 4;
    double bpm = 0;     // the project's tempo (0: not in it)
    Count timesClips;   // each pattern's notes times its clips (Note Counter TD's "Pattern x Repeats")
    std::vector<FlpPatternCount> patterns;  // the patterns with notes or clips, by number
    std::vector<int> unused;       // patterns with notes that no clip plays
    std::vector<int> emptyPlayed;  // patterns the playlist plays that have no notes
    std::string sha256;            // with FlpCountOptions::sha256
    double seconds = 0;
};

struct FlpCountOptions {
    bool skipMuted = true;  // false: muted clips counted as if they played
    bool sha256 = false;    // the file's SHA-256 too (a third reading)
    const std::atomic<bool>* stop = nullptr;  // set from another thread: stops ("stopped")
};

// progress: 0..1 (may be empty). A file, not a stream: it is read twice.
bool flpCountNotes(const std::string& path, FlpCountResult& out, std::string& err, const FlpCountOptions& opt = {},
                   const std::function<void(double)>& progress = {});

// The order of the report's pattern lines (issue #110, as Note Counter TD
// orders them): by number, name, notes, clips, notes x clips or the notes
// played, each low to high or (the odd ones) high to low.
enum class FlpOrder { Number, Name, NotesUp, NotesDown, ClipsUp, ClipsDown, TimesUp, TimesDown, PlayedUp, PlayedDown, kCount };
const char* flpOrderName(FlpOrder o);
void flpSortPatterns(std::vector<FlpPatternCount>& v, FlpOrder o);

// The report, a line of text each, in the game's language (the command line
// prints it in English, SNIFF shows it); the patterns' lines last, one each.
std::vector<std::string> flpCountReport(const FlpCountResult& r, const std::string& fileName, bool perPattern = true,
                                        FlpOrder order = FlpOrder::Number);

}  // namespace gh
