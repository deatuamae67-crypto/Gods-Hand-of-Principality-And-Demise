// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.
//
// A chart as a MIDI file (issue #233: "JSON to MIDI", 96 to 15630 PPQ).
//
// A Standard MIDI File of format 1: its first track the tempo map (every
// tempo change of the chart, 4/4), then a track for each side and, for four
// lanes, a track of SNIFF's section marks. Every note of the chart is a MIDI
// note of its own - a stack of notes as many MIDI notes at that tick - none
// standing for more. Notes are placed as SNIFF reads them, so the file goes
// back into a chart through SNIFF (the game's or the FL Studio tool's):
//   - four lanes or fewer: SNIFF's keys, the player's lanes C3 to D#3 (MIDI
//     48 to 51), the opponent's C4 to D#4 (60 to 63); each section's camera
//     F3 (the player) or F#3 (the opponent), A3 for its alt animation;
//   - more lanes: a track a side, lane L at C4 + L (past 68 lanes from C-1,
//     lanes past 128 on the next MIDI channels);
//   - a tap a step long (a quarter of a beat), at velocity 100; a hold at
//     velocity 50 (SNIFF: a soft note holds) and a step longer than the hold
//     (SNIFF takes a step off).
// Taps and holds are on MIDI channels of their own (1 and 2), so a reader
// pairing note-offs in order gives each note its own length back.
// Tracks are cut before 4 GiB (a track's length is 32 bits): the notes go on
// in the next track, every note still listed.

#pragma once

#include <cctype>
#include <cstdint>
#include <string>

#include "chart.hpp"

namespace gh {

constexpr int kMidiPpqMin = 96, kMidiPpqMax = 15630, kMidiPpqDefault = 960;

// A MIDI file by its name: .mid or .midi.
inline bool isMidiName(const std::string& p) {
    auto ends = [&](const char* e) {
        const size_t n = std::char_traits<char>::length(e);
        if (p.size() < n) return false;
        for (size_t i = 0; i < n; ++i)
            if (std::tolower((unsigned char)p[p.size() - n + i]) != e[i]) return false;
        return true;
    };
    return ends(".mid") || ends(".midi");
}

// The PPQ (ticks a quarter note) the game's MIDI writes use, kept while the
// game runs: the Chart Converter's and the chart editor's choice, and
// --ppq on the command line. Clamped to 96 .. 15630.
void setMidiPpq(int ppq);
int midiPpq();
// The PPQ after `ppq` going `dir` (+1 or -1): by `by` ticks, or with by 0
// to the next of the usual ones (96, 120, 192 ... 960 ... 15360, 15630).
int midiPpqStep(int ppq, int dir, int by = 0);

struct MidiWriteStats {
    uint64_t notes = 0;   // MIDI notes written (every note of the chart)
    uint64_t tracks = 0;  // tracks in the file
    bool sniffKeys = false;
};

// Writes `c` to `path` (through a .part file, nothing left on failure).
// False with `err` when it cannot: a chart past 2^64 notes, a file larger
// than the disk has room for, a stop asked for (kGhxStopped).
bool writeChartMidi(const std::string& path, const Chart& c, int ppq, std::string& err, MidiWriteStats* st = nullptr);

}  // namespace gh
