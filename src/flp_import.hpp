// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

// FL Studio projects (.flp) and scores (.fsc) as charts, read the way SNIFF
// (SiIva Note Importer For FNF, https://github.com/JordanSantiagoYT/SNIFF)
// reads them: the notes of one pattern of the FPC channel (the first channel
// without one), with C3-D#3 (pitches 48-51) as the player's lanes and C4-D#4
// (60-63) as the opponent's; F3 (53) and F#3 (54) point the camera at the
// player or the opponent from that section on; A3 (57) and A#3 (58) give the
// section's opponent or player notes their alt animation. A note held for a
// beat or more, or played softly (velocity under 64), becomes a hold.
#pragma once

#include <algorithm>
#include <cstdint>
#include <utility>
#include <string>
#include <string_view>
#include <vector>

#include "chart.hpp"

namespace gh {

struct FlpNote {
    uint32_t time = 0, duration = 0, pitch = 0;
    uint16_t channel = 0;
    uint8_t velocity = 100, flags = 0;
};

struct FlpPattern {
    int number = 0;
    std::string name;
    std::vector<FlpNote> notes;
};

// A channel of the rack: its number and the name FL Studio shows.
struct FlpChannel {
    int index = 0;
    std::string name;
};

// A pattern placed in the song (the first arrangement's playlist): from
// `position` (ticks), `length` ticks of the pattern from its tick `start`.
struct FlpClip {
    uint32_t position = 0, length = 0;
    int pattern = 0;
    double start = 0;
    int track = 0;
    bool muted = false;
};

struct FlpProject {
    int ppqn = 96;          // ticks per quarter note (the header's PPQ)
    // FL Studio's "steps per beat" (Project > General settings > Time
    // signature). A step is always a quarter of the PPQ, so a beat - what the
    // tempo counts - is ppqn * stepsPerBeat / 4 ticks: with 16 steps a beat,
    // four times the PPQ (issue #36's song is saved so).
    int stepsPerBeat = 4;
    double ticksPerBeat() const { return double(ppqn) * double(std::max(1, stepsPerBeat)) / 4.0; }
    double bpm = 0;         // 0: not in the file (.fsc scores)
    // A MIDI file's every tempo, (tick, BPM) in order: its tempo map (issue #233).
    std::vector<std::pair<uint64_t, double>> tempoChanges;
    std::string title;
    int chartChannel = 0;   // the FPC channel (SNIFF's choice), else the first
    bool chartChannelFpc = false;  // it is an FPC (not just the first channel)
    std::vector<FlpPattern> patterns;
    std::vector<FlpChannel> channels;  // the rack, in order
    std::vector<FlpClip> playlist;     // the playlist's pattern clips
    bool hasPlaylist = false;          // it has a playlist (of audio clips alone, it plays no notes)
    bool arranged() const { return hasPlaylist || !playlist.empty(); }
};

// Every note of a channel as the song plays it, times in ticks from the
// song's start: the playlist's clips in place, or - with no playlist - the
// patterns' own notes. channel -1: every channel's. flpAccurate: skip muted
// clips and trim overlapping clips of each pattern so a pattern plays once at a time.
std::vector<FlpNote> flpSongNotes(const FlpProject& p, int channel, bool flpAccurate = false);

bool readFlp(std::string_view bytes, FlpProject& out, std::string& err);
// A name as FL Studio saves it (UTF-16 from FL Studio 12, ASCII before), as UTF-8.
std::string flpText(const unsigned char* p, size_t n);
// A MIDI file (SNIFF's own input, and what FL Studio Mobile exports from its
// .flm songs) as a project of one pattern: every track's notes, the first tempo.
// readFlpFile takes either, by what the file holds.
// tracks: each track's MIDI channel apart, a channel of the project named as
// the track (the SNIFF screen's rack), not every note in one channel.
bool readMidi(std::string_view bytes, FlpProject& out, std::string& err, bool tracks = false);
// Where a pattern clip starts in its pattern, in ticks, from its playlist
// record's bytes 24-27 (whole ticks from FL Studio 20, -1 = none; a float before).
double flpClipOffset(const unsigned char* p);
bool readFlpFile(const std::string& path, FlpProject& out, std::string& err, bool midiTracks = false);
// SNIFF's keys: C3-D#3 and C4-D#4 (the lanes), and the marks (F3, F#3, G#3, A3, A#3).
bool flpChartPitch(uint32_t pitch);
bool flpMarkPitch(uint32_t pitch);

// The patterns holding chart notes, by number. Strict: nearly all of the
// pattern's notes (90%) are SNIFF's keys, so a song's melody that happens to
// cross C4 is not taken for a chart.
std::vector<int> flpChartPatterns(const FlpProject& p, bool strict = true);
// A pattern's name for a difficulty list ("Hard", or "Pattern 3").
std::string flpPatternLabel(const FlpProject& p, int number);

// SNIFF's conversion of one pattern (-1: the first with chart notes). The
// project's tempo is used unless `bpm` is given (scores have none: 120).
bool flpToChart(const FlpProject& p, int pattern, Chart& out, std::string& err, double bpm = 0);

// Several FL Studio files as one chart (issue #36: a chart split over 1.flp,
// 2.flp, ... 13.flp, dropped at once): each file's pattern named `diff`, else
// its first with chart notes, the files in their names' order (1, 2, ... 10),
// put together as the JSON merging puts parts - overlaid (every file the
// whole song with some of its notes) or one after another (a file starting
// again from 0 goes where the ones before it end). mode: 0 Auto (told from
// the files), 1 overlaid, 2 one after another; `appended` says which it was.
// `bpm`: for files with no tempo of their own (scores).
bool flpFilesToChart(const std::vector<std::string>& files, const std::string& diff, double bpm, int mode, Chart& out,
                     std::string& err, bool* appended = nullptr);

// "song.flp#3" names pattern 3 of song.flp (the library lists each pattern
// with chart notes as a difficulty). Splits it; pattern -1 when none given.
// "song.flp#playlist": the whole song (flp_song.hpp), pattern kFlpWholeSong.
constexpr int kFlpWholeSong = -2;
bool flpChartPath(const std::string& chartPath, std::string& file, int& pattern);

}  // namespace gh
