// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

// A whole FL Studio project as one chart, as SNIFF reads a pattern
// (https://github.com/JordanSantiagoYT/SNIFF) but over the song's playlist -
// SNIFF's own "convert from playlist" to-do (issue #36): every clip of every
// pattern, in its window, with every note of every channel.
//
//   Lanes: SNIFF's keys are C, C#, D and D# for left, down, up and right;
//   the same keys of every octave give the same lanes (the lane is the
//   pitch modulo 4), so no note is left out.
//   Sides: a channel and its "(Alt)" twin are one instrument; the first
//   instrument with notes in the rack is the player's, the next the
//   opponent's (or the channels given).
//   Holds: SNIFF's rule - played softly (velocity under 64) or a beat long
//   or more, the note holds for its length less a step.
//   Alt Animation: notes of an "(Alt)" channel, and portamento notes (as
//   SNIFF's Rust version marks them).
//
// Projects of gigabytes stream through: each pattern keeps its distinct
// notes with how many times each is there, and the playlist's clips add
// their counts, so a chart of trillions of notes is a chart of as many
// notes as it has (time, side, lane) cells. Reads FL Studio 20 to 26.
#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "chart.hpp"

namespace gh {

struct FlpSongOptions {
    std::vector<int> playerChannels, opponentChannels;  // empty: by instrument, as above
    // The SNIFF screen's channel rack: channels left out, channels whose
    // every note takes its alt animation, and channels read with SNIFF's keys
    // (C3-D#3 the player's lanes, C4-D#4 the opponent's; F3 / F#3 point the
    // camera at the player / the opponent from that section on, A3 / A#3 give
    // the section's opponent / player notes their alt animation - as
    // sniffToChart reads them; their other keys left out).
    std::vector<int> offChannels, altChannels, keyChannels;
    bool altByName = true;  // false: only altChannels (and portamento notes) take the alt animation
    // True: skip muted clips (0x2000) and clip overlapping clips of the same
    // pattern so each pattern plays once at a time (as flpCountNotes / FL Studio).
    bool flpAccurate = false;
    // The song's tempo, as SNIFF asks for it: a project often keeps FL Studio's
    // own 120 while its song runs at another (0: the project's tempo).
    double bpm = 0;
    // The song's tempo with its changes (the SNIFF screen's tempo lane: each
    // at its time under the ones before it, as Chart::tempo keeps them); the
    // first BPM given here is the song's (bpm's). Empty: bpm alone.
    std::vector<TempoPoint> tempo;
    // Set from another thread: the conversion stops ("stopped") as soon as it sees it.
    const std::atomic<bool>* stop = nullptr;
};

// Infer side (0: opponent, 1: player, -1: neutral) from explicit channel naming
// tokens like "Opp1"/"Dad" or "Player1"/"BF".
int flpChannelNamedSide(std::string_view name);

// A channel of the rack with notes, as the conversion gave it a side.
struct FlpSongChannel {
    int index = 0;
    std::string name;
    uint8_t side = 1;       // 0 the opponent's, 1 the player's
    bool alt = false;       // an "(Alt)" channel
    uint64_t records = 0;   // its note records in the patterns (saturating)
};

struct FlpSongStats {
    std::string version;        // FL Studio's, as saved in the project
    int ppq = 0;
    int stepsPerBeat = 4;       // FL Studio's time signature: a beat is ppq * stepsPerBeat / 4 ticks
    double bpm = 0;             // the chart's: the one given, else the project's
    double projectBpm = 0;      // the project's own
    uint64_t noteRecords = 0;   // notes in the patterns
    uint64_t clips = 0;         // pattern clips the playlist plays (the same clip stacked: each time)
    uint64_t playlistClips = 0; // the playlist's pattern clips as saved (0: no playlist)
    uint64_t cells = 0;         // (time, side, lane, hold, alt) cells of the chart
    uint64_t cameraMarks = 0, altMarks = 0;  // SNIFF's F3 / F#3 and A3 / A#3 marks, as the playlist plays them
    Count notes, player, opponent;
    std::vector<std::string> channels;  // the rack: "name (player)", ...
    std::vector<FlpSongChannel> rack;   // the same, for the SNIFF screen
};

// progress: 0..1 through the file (may be empty).
bool flpSongToChart(const std::string& path, Chart& out, std::string& err, const FlpSongOptions& opt = {},
                    FlpSongStats* stats = nullptr, const std::function<void(double)>& progress = {});

}  // namespace gh
