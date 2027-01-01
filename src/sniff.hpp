// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

// SNIFF on the main menu: FL Studio projects (.flp, .fsc) and MIDI files made
// into charts the way SNIFF (SiIva Note Importer For FNF,
// https://github.com/JordanSantiagoYT/SNIFF) reads them, every channel of the
// project with a role of its own - the SNIFF screen's channel rack:
//
//   SNIFF KEYS: SNIFF's own chart - C3-D#3 the player's left, down, up and
//     right, C4-D#4 the opponent's; F3 and F#3 point the camera at the player
//     or the opponent from that section on, A3 and A#3 give that section's
//     opponent or player notes their alt animation; other keys are left out.
//   PLAYER, OPPONENT: every note of the channel is that side's, its lane the
//     key's place in C, C#, D, D# (every octave alike: the pitch modulo 4), as
//     the whole-song conversion reads instruments (flp_song.hpp).
//   OFF: left out.
//   ALT: every note of the channel with its alt animation.
//
// Holds as SNIFF makes them: a note played softly (velocity under 64) or a
// beat long or more holds for its length less a step. Sections of four
// beats; the camera follows the F3 / F#3 marks, or - with none - the side
// with more notes in each section. The tempo is the song's (SNIFF asks for
// it): the project's, or the BPM changes given (at section starts, where a
// Psych chart keeps them).
//
// Several files: overlaid (each the whole song, with some of its notes) or
// one after another (a file starting again from 0 goes where the ones before
// it end), told apart as JSON merging tells parts apart.
//
// Its OPTIONS (M, issue #235 - after MegaOllz's MIDI-to-chart converter),
// each one's first choice SNIFF's own way, as before: the PLAYER and
// OPPONENT channels' lanes by the pitch modulo the lanes or balanced (the
// most used pitches first, each to the side's lane with the fewest notes
// yet), any number of lanes a side, their holds (SNIFF's, each note its
// length, none), notes on one lane at one tick kept a stack or spread
// evenly inside the tick, a velocity cutoff, an offset, an empty section's
// camera (the player's, or where it was), the files' roles (by instrument,
// or a side a file: the first the player's, the next the opponent's), and
// the tempo lane's every BPM halved or doubled. Every note is still
// listed, none standing for more.
#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "chart.hpp"
#include "flp_import.hpp"
#include "flp_song.hpp"

namespace gh {

enum class SniffRole : uint8_t { Off = 0, Player, Opponent, Keys };
constexpr int kSniffRoles = 4;
const char* sniffRoleName(SniffRole r);  // "OFF", "PLAYER", "OPPONENT", "SNIFF KEYS"

struct SniffChannel {
    int index = 0;  // the project's channel (FL Studio's rack, or a MIDI track's channel)
    std::string name;
    // As the chosen pattern - or the whole song - plays them, by time (ticks).
    std::shared_ptr<const std::vector<FlpNote>> notes;
    SniffRole role = SniffRole::Off;
    bool alt = false;
    uint64_t records = 0;  // a project too big to keep: its notes in the patterns (notes is empty)
    size_t size() const { return notes ? notes->size() : 0; }
};

struct SniffSource {
    std::string path, name;  // the file and its name
    bool midi = false;
    // Too big to keep in memory (sniffStreamBytes): converted as it is read,
    // the whole song only (flp_song.hpp), its rack from the first reading.
    bool streamed = false;
    std::shared_ptr<const FlpProject> project;  // its patterns (nullptr when streamed)
    int pattern = kFlpWholeSong;  // the pattern read, or the whole song
    std::vector<SniffChannel> channels;  // the channels with notes in it, in the rack's order
    double ticksPerBeat() const { return project ? project->ticksPerBeat() : 96.0; }
    int ppqn() const { return project ? project->ppqn : 96; }
    double bpm() const { return project ? project->bpm : 0.0; }
    double lengthBeats() const;  // to the end of its last note, in whole bars
    // Its tempo: a MIDI file's tempo map (every change, issue #233), else its
    // BPM from 0; empty when it has none.
    std::vector<TempoPoint> tempoMap() const;
};

// A file bigger than this is not kept in memory: it is converted as it is read.
constexpr uint64_t kSniffStreamBytes = uint64_t(512) << 20;

// Reads an FL Studio project or a MIDI file (each track's channels apart) as
// SNIFF would: an FL project with SNIFF charts in its FPC channel reads its
// chart pattern - the one named as `difficulty`, else the first - with that
// channel's SNIFF keys; any other project, the whole song with its
// instruments as players and opponents (sniffDefaultRoles). A file past
// kSniffStreamBytes is marked streamed, with no channels yet.
bool sniffLoad(const std::string& path, SniffSource& out, std::string& err, const std::string& difficulty = "");
// The patterns it can be read from: kFlpWholeSong, then each one with notes.
std::vector<int> sniffPatterns(const SniffSource& s);
std::string sniffPatternLabel(const SniffSource& s, int pattern);  // "Whole song", "Hard", "Pattern 3"
// Reads it from another pattern; the channels keep their roles (new ones are off).
void sniffUsePattern(SniffSource& s, int pattern);
// SNIFF's roles: the FPC channel with SNIFF's keys in nearly all of its notes
// (90%) - every MIDI track, when the whole file is so - read as SNIFF KEYS and
// the rest off; else by instrument as the whole-song conversion: a channel
// and its "(Alt)" twin are one instrument, the first is the player's, the
// second the opponent's, the others the player's, the "(Alt)" ones alt.
void sniffDefaultRoles(SniffSource& s);
// A streamed source's rack, from a first reading of it (flp_song.hpp's).
void sniffStreamedRack(SniffSource& s, const std::vector<FlpSongChannel>& rack);

constexpr int kSniffMaxKeys = 1024;  // lanes a side (the chart editor's own limit)

struct SniffOptions {
    // The song's tempo, its first point at 0 (empty: the first file's, else 120).
    std::vector<TempoPoint> tempo;
    int layout = 0;      // several files: 0 Auto, 1 overlaid, 2 one after another
    double speed = 0;    // the scroll speed; 0: SNIFF's (the BPM / 50, 0.5 to 6)
    std::string title, player = "bf", opponent = "dad", gf = "gf", stage;
    // OPTIONS (issue #235): each first value SNIFF's own way, as before.
    // PLAYER and OPPONENT notes' lanes: 0 the pitch modulo the lanes (C, C#,
    // D, D# ... as SNIFF reads instruments); 1 balanced - each side's pitches
    // by how many notes they have, the most first, each to the side's lane
    // with the fewest notes yet (the lowest on a tie).
    int lanes = 0;
    int keys = 4;        // lanes a side, 1 to kSniffMaxKeys (SNIFF KEYS' four go round fewer)
    // PLAYER and OPPONENT holds: 0 SNIFF's (a note played softly or a beat
    // long holds for its length less a step); 1 every note for its length;
    // 2 none, every note a tap. SNIFF KEYS keep SNIFF's always (their
    // velocity tells holds).
    int holds = 0;
    // Notes on one lane of a side at one tick: 0 kept together (a stack); 1
    // spread evenly inside that tick, the first on it - none reaching the next.
    int stacks = 0;
    // PLAYER and OPPONENT notes played softer than this are left out (0, 1: none).
    int minVelocity = 0;
    // Every note this much later (sooner when negative), none before 0; the
    // camera and alt marks stay on their sections.
    double offsetMs = 0;
    // A section with no notes and no camera marks: 0 the player's; 1 the camera stays where it was.
    int emptyCamera = 0;
    // FL Studio playlist playback: false counts stacked clips as SNIFF does;
    // true skips muted clips and cuts overlaps of the same pattern ("once at a time").
    bool flpAccurate = false;
};
struct SniffInfo {
    bool appended = false;               // the files went one after another
    size_t cameraMarks = 0, altMarks = 0;  // F3 / F#3 and A3 / A#3 marks read
    size_t skipped = 0;                  // SNIFF KEYS notes on no lane (other keys)
    size_t quiet = 0;                    // notes softer than the velocity cutoff, left out
    size_t spread = 0;                   // notes moved inside their tick (spread stacks)
    std::vector<double> startBeat;       // where each file starts, in beats
};
// Roles a side a file (OPTIONS, issue #235): every PLAYER and OPPONENT
// channel of the first file the player's, of the second the opponent's, of
// the others the player's - the files from `from` on; SNIFF KEYS and OFF
// channels stay as they are.
void sniffFileSides(std::vector<SniffSource>& sources, size_t from = 0);
// The sources' channels as one chart, every note listed (none stands for more).
bool sniffToChart(const std::vector<SniffSource>& sources, const SniffOptions& opt, Chart& out, std::string& err,
                  SniffInfo* info = nullptr);

// A chart as Psych Engine's JSON - what SNIFF writes, which every FNF engine
// reads: sections of its own lengths and tempos, each note as many times as
// it counts (2^31 notes at most: past that, the game's .ghx lists any number).
// An optional staging callback may throw to abandon a private export.
bool writeSniffJson(const std::string& path, const Chart& c, std::string& err,
                    const std::function<void(uint64_t)>& progress = {});

}  // namespace gh
