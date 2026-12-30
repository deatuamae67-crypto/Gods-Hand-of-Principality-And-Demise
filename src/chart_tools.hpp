// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

// The chart editor's notes and sections, and its tools (issue #86: those of
// Psych Engine 1.0, JS Engine and Threadripper): functions on the notes
// alone, so they are tested apart from the editor. Notes are kept sorted by
// time, then column; every tool leaves them so.
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "planck_time.hpp"
#include "psych.hpp"

namespace gh {

struct Chart;

// A note of the chart editor, copied as plain memory: charts of many
// millions of notes stay light to keep, draw and undo.
struct EdNote {
    double t = 0;
    double len = 0;
    // The notes stacked here, each one a note (written back that many times):
    // up to 4,294,967,295 in the note itself; 0 for more, the editor's
    // bigStacks_[big] then holding how many (any number: issue #36).
    uint32_t stack = 1;
    uint32_t big = 0;
    uint16_t type = 0;   // the editor's note type list (0: a normal note)
    uint16_t col = 0;    // 0..K-1 opponent, K..2K-1 player
    bool sel = false;
    // Issue #114 (a Planck time's precision): 1 + its entry in the editor's
    // ExactTimes, while `t` is still that time's double; 0: none. In the
    // bytes the note had spare, so it stays 32 bytes.
    uint8_t fineHi = 0;
    uint16_t fineLo = 0;
    uint32_t fine() const { return uint32_t(fineHi) << 16 | fineLo; }
    void setFine(uint32_t i) {
        fineHi = uint8_t(i >> 16);
        fineLo = uint16_t(i);
    }
};
static_assert(sizeof(EdNote) == 32, "the editor keeps millions of notes");

struct EdSection {
    bool mustHit = true, altAnim = false, gf = false;
    double bpm = 120, beats = 4;
    // The section's other keys in its JSON (JS Engine's crossFade...), as
    // they came, written back with it (issue #86).
    std::string extras;
};

namespace edtools {

using Notes = std::vector<EdNote>;

inline bool before(const EdNote& a, const EdNote& b) { return a.t != b.t ? a.t < b.t : a.col < b.col; }
void sortNotes(Notes& notes);

// The editor's sections for a chart: its own (lengths and tempos included),
// with sections of four beats at the tempo in force before them when they
// start after the song does (a SNIFF .ghn, one moved by --offset), each
// ending at a tempo change, so its own keep their times and that tempo is
// not lost (as its .ghx keeps them, issue #52). A chart without sections:
// four beats each at the tempo in force, up to endMs.
std::vector<EdSection> sectionsOf(const Chart& c, double endMs);

// Where the sections are: start[i] where section i starts (ms), start[n]
// where the last one ends; bpm[i] its tempo.
struct Grid {
    std::vector<double> start, bpm;
    int count() const { return int(bpm.size()); }
    int at(double ms) const;  // the section of a time (0 to count - 1)
    double stepMs(int s) const;
    double end() const { return start.empty() ? 0.0 : start.back(); }
};

// The tools act on the notes from time a (included) to b (left out); a side
// is 0 for the opponent's lanes (left), 1 for the player's, 2 for both.
inline bool onSide(const EdNote& n, int keys, int side) { return side == 2 || (n.col >= keys) == (side == 1); }

size_t clearSide(Notes& notes, double a, double b, int keys, int side);
size_t setSideType(Notes& notes, double a, double b, int keys, int side, uint16_t type);
// Psych's Duet: each note gets a copy in the same lane of the other side,
// where there is none yet.
size_t duet(Notes& notes, double a, double b, int keys);
// Threadripper's Flip: the section from its end back to its start (a hold
// ends where it started), on the smallest snap its notes sit on; a and b
// are the section's start and end, beatMs its beat.
size_t flip(Notes& notes, double a, double b, double beatMs);
// Threadripper's Random: new lanes on each side - no lane twice in a row,
// jacks stay jacks, chords keep their size, holds keep their lane busy,
// duets stay duets.
size_t randomLanes(Notes& notes, double a, double b, int keys, uint64_t seed);
// Threadripper's Add Jacks: `amount` more of each note, gapMs apart (a
// step), where the lane is free, up to endMs.
size_t addJacks(Notes& notes, double a, double b, double gapMs, int amount, double endMs);
// Stretched from each note's section start (holds too); shifted by steps of
// each note's section; moved `by` lanes (cap: within its side, else round
// both sides' lanes); copied `copies` times `steps` apart (at most maxAdd
// notes); taps no closer than ms on a lane, stacks made single.
size_t stretch(Notes& notes, double a, double b, double by, const Grid& g);
size_t shiftSteps(Notes& notes, double a, double b, double steps, const Grid& g);
size_t shiftLanes(Notes& notes, double a, double b, int by, int keys, bool cap);
size_t duplicate(Notes& notes, double a, double b, long long copies, double steps, const Grid& g, size_t maxAdd);
// The same for the selected notes alone, wherever they are (issue #144).
size_t duplicateSelected(Notes& notes, long long copies, double steps, const Grid& g, size_t maxAdd);
struct Unstacked {
    size_t removed = 0, flattened = 0;
};
Unstacked removeStacked(Notes& notes, double a, double b, double ms);

// Spam tuning (issue #110, FL Studio's way of hearing spam): a spam's notes
// at `hz` a second sound as that pitch with the hitsounds on (a note of A4
// is 440 notes a second). tuneHz: the frequency of `semitone` (0 C .. 11 B)
// in `octave` (A4 = 440 Hz, equal temperament); tuneName: "C#5".
double tuneHz(int semitone, int octave);
std::string tuneName(int semitone, int octave);
// The notes of lane `col` from t0 for lenMs, 1000/hz ms apart, each a note
// of its own; the ones of a millisecond are one stack (what the editor
// keeps; saving writes each one). Returns the notes made (stacks counted
// whole); at most maxAdd notes of the editor are added.
double tunedSpam(Notes& notes, double t0, double lenMs, double hz, int col, size_t maxAdd);

// Patterns (as in ADR Engine, issue #233): the lanes an EZ Spam's notes go
// to, step by step - L D U R, up to 16 steps, from the lane clicked (the
// pattern turned so that its first step is that lane, on its side) - and a
// density ramp: the gaps shrinking evenly from the first to the last, which
// is endGapPct % of the first, the spam still ending where it would.
struct SpamPattern {
    uint8_t steps[16] = {0, 1, 2, 3, 0, 1, 2, 3, 0, 1, 2, 3, 0, 1, 2, 3};  // 0 left, 1 down, 2 up, 3 right
    int length = 4;         // 1 to 16 steps
    double endGapPct = 0;   // the ramp: the last gap this % of the first (1 to 50); 0: even gaps
};
struct PatternPreset {
    const char* name;
    const char* steps;  // its steps as letters, "LDUR"
};
const std::vector<PatternPreset>& patternPresets();  // the last one is "Custom" (no steps)
bool setPattern(SpamPattern& p, std::string_view letters);  // from "LDUR" (spaces skipped): false when none fit
std::string patternText(const SpamPattern& p);             // "L D U R"
std::string patternLetters(const SpamPattern& p);          // "LDUR"
void reversePattern(SpamPattern& p);
void mirrorPattern(SpamPattern& p);  // left and right swapped, down and up
// The lane (0..2K-1, K keys a side) of note k of a spam from the note at col.
int patternLane(const SpamPattern& p, int col, int keys, double k);
// How long after the spam's first note its note k comes (ms): a spam of
// `intervals` gaps, `gap` ms each when even.
double patternTime(const SpamPattern& p, double intervals, double gap, double k);
// The spam's `intervals` notes after `first`, on the pattern's lanes; a
// lane's notes within a millisecond of each other are one stack, its count
// set by setCount. At most maxAdd notes of the editor (cut: stopped there).
// Returns the notes made, stacks counted whole.
double patternSpam(Notes& notes, const EdNote& first, double intervals, double gap, const SpamPattern& p, int keys, size_t maxAdd,
                   void (*setCount)(EdNote&, double, void*), void* ctx, bool* cut = nullptr);
// Erasing along a pattern: notes[at] and the notes after it on the pattern -
// at each step the note of that step's lane nearest where the spam puts it,
// within half the gap before it - for `cycles` times the pattern's steps.
// The indices, in order (notes[at] first).
std::vector<size_t> patternNotes(const Notes& notes, size_t at, double intervals, double gap, const SpamPattern& p, int keys, int cycles);
// The notes at those indices (in order) erased in one pass.
void eraseNotes(Notes& notes, const std::vector<size_t>& sorted);

// Threadripper's Repeat Sections: each section from `first` to `last` gets
// the notes of the section `back` before it (what was there goes), timed to
// its tempo; with swap the copies change sides. flags < 0 takes the
// source's must hit and gf flags, else bit 1 sets must hit and bit 2 gf;
// alt animation always comes from the source. False when there is no
// section `back` before `first`.
bool repeatSections(Notes& notes, std::vector<EdSection>& sections, const Grid& g, int back, int first, int last, int keys,
                    bool swap, int flags);

// Threadripper's Echo: the source notes [a, b) again `copies` times, each
// copy `ratio` times as long as the one before, `gapSteps` apart.
struct EchoOptions {
    long long copies = 2;
    double ratio = 0.5, gapSteps = 0, lengthSteps = 0;
    int lanes = 0;  // 0 same, 1 mirror, 2 mirror every other copy, 3 shifted
    int shift = 1;  // lanes 3: lanes moved per copy
    int side = 0;   // 0 same, 1 swap, 2 swap every other copy
    int holds = 0;  // 0 scaled with the ratio, 1 kept (cut at the next copy), 2 made taps
    bool cap = false, snap = false, skipTaken = false;
    double snapMs = 0, snapBase = 0;
};
struct EchoResult {
    size_t added = 0, skipped = 0, source = 0;
    bool hitEnd = false, tooMany = false;
    double endMs = 0;  // where the last copy ends
};
// The copies' length: the given steps, else from the first source note to
// the last and one gap more (the smallest between them, or a step).
double echoLength(const Notes& notes, double a, double b, double stepMs, double lengthSteps);
EchoResult echo(Notes& notes, double a, double b, double stepMs, double endMs, int keys, const EchoOptions& o, size_t maxAdd);
// Selected echo (issue #226): the selected notes alone are the source,
// wherever they are, the copies going on after the last of them.
double echoLengthSelected(const Notes& notes, double stepMs, double lengthSteps);
EchoResult echoSelected(Notes& notes, double stepMs, double endMs, int keys, const EchoOptions& o, size_t maxAdd);

// ---------------------------------------------------------------- events --
// What an event's values mean, for editing them field by field (issue #87):
// a value whole, or one of its comma-separated parts.
enum class FieldKind : uint8_t { Text, Number, Seconds, EndStep, Choice, Steps };  // Steps: how many it lasts
struct EventField {
    const char* label;
    uint8_t value;   // 1 or 2
    int8_t part;     // -1: the whole value; 0, 1...: its comma-separated parts
    FieldKind kind;
    const char* choices;  // Choice: the options, '|' between them
    const char* def;      // what an empty value means
    bool duration;        // how long the event lasts (Seconds, or EndStep: the step it ends at)
};
// The built-in event's fields (nullptr for a custom event); n gets their count.
const EventField* eventFields(std::string_view name, size_t& n);
const EventField* durationField(std::string_view name);
bool hasPosition(std::string_view name);  // X and Y in the world (Camera Follow Pos)
std::string valuePart(const std::string& v, int part);
void setValuePart(std::string& v, int part, const std::string& text);
std::string fieldText(const EventField& f, const std::string& v1, const std::string& v2);
void setFieldText(const EventField& f, std::string& v1, std::string& v2, const std::string& text);
// A Choice's options as shown ("Both", "BF"...), the value an option
// writes, and the option a value is (-1: none of them).
std::vector<std::string> fieldChoices(const EventField& f);
std::string choiceValue(const EventField& f, size_t idx);
int choiceIndex(const EventField& f, const std::string& value);
// The easings Psych Engine's tweens take (FlxEase).
const std::vector<std::string>& easeNames();

// ------------------------------------------------------------- song data --
// The song's other keys (Chart::songExtras: each value as JSON text), which
// the Data tab edits (Psych 1.0's game over and note skins, JS Engine's
// credits, window name, key 7...). Setting a value empty, or to its
// default, takes the key out.
using Extras = std::vector<std::pair<std::string, std::string>>;
std::string extraText(const Extras& x, std::string_view key);  // a string's text; anything else as written; "" when absent
bool extraBool(const Extras& x, std::string_view key, bool def = false);
double extraNum(const Extras& x, std::string_view key, double def = 0);
void setExtraJson(Extras& x, std::string_view key, const std::string& json);
void setExtraText(Extras& x, std::string_view key, const std::string& text);
void setExtraBool(Extras& x, std::string_view key, bool v, bool def = false);
void setExtraNum(Extras& x, std::string_view key, double v, double def = 0);
// ----------------------------------------------- lengths and windows --
// Issue #102: a length for the events that have none built in, and the
// song's own scripts on the advanced editor's timeline, each running from a
// time for as long as wanted.
//
// The value a custom event's description (custom_events/<name>.txt) calls
// its length, as a length code: "v2s" for "Value 2: Duration", "v1s" for
// "Value 1: How long it takes to fade" or "Value 1 Seconds", "v2t" for
// "Value 2: Duration in steps"; "" when it names none.
std::string describedLength(std::string_view help);
// The length the chart gives events of a name, God's Hand's "ghEventLengths"
// ({"name": "v1s"}): value 1 or 2, in seconds (s) or steps (t), or "-" for
// none; "" when the chart says nothing (then its description decides).
std::string eventLengthCode(const Extras& x, std::string_view name);
void setEventLengthCode(Extras& x, std::string_view name, const std::string& code);  // "" takes it out
// When the song's own scripts (data/<song>/) run, God's Hand's
// "ghScriptTimes" ({"file.lua": [startMs, endMs]}): one starts at startMs
// (loaded then) and stops at endMs (below 0: with the song).
struct ScriptWindow {
    std::string file;
    double startMs = 0, endMs = -1;
};
std::vector<ScriptWindow> scriptWindows(const Extras& x);
void setScriptWindows(Extras& x, const std::vector<ScriptWindow>& w);  // those running all song long are left out

// A section's other keys, as EdSection::extras holds them ("key": value, ...):
// a true/false one (JS Engine's crossFade).
bool sectionFlag(const std::string& extras, std::string_view key);
void setSectionFlag(std::string& extras, std::string_view key, bool on);

// ----------------------------------------------------------------- views --
// Threadripper's NPS graph: each side's notes a second (stacks count whole)
// over the second up to the end of each `slotMs` slot, from 0 to endMs. A
// stack past 4,294,967,295 notes (EdNote::stack 0) counts as `big` says - the
// editor's bigStacks_ (issue #251: 10^305 BPM, 10^306 notes a second) - or,
// with none, as 2^32.
struct NpsGraph {
    double slotMs = 50;
    std::vector<double> player, opponent;
    double peak = 0;     // both sides together
    double peakMs = 0;
};
NpsGraph npsGraph(const Notes& notes, int keys, double endMs, double slotMs = 50,
                  const std::function<double(const EdNote&)>& big = {});

// The chart editor's grid (issue #113): the note of column `col` drawn under
// a point at time tm, or -1. In Psych's grid (cells) a note is a square
// boxMs tall from its time down and the latest one under the point wins (it
// is drawn over the others); on lines a note's square is centred on its
// time and the nearest one wins. With a cell [cellA, cellB) (exact
// placement) only a note in that very cell counts. `notes` sorted by time.
long noteAt(const Notes& notes, int col, double tm, double boxMs, bool cells, double cellA = -1, double cellB = -1);

// A track's waveform: the lowest and highest sample (-127..127) of each bin
// of `binFrames` frames of 16-bit audio (channels interleaved).
struct Peaks {
    size_t binFrames = 256;
    std::vector<int8_t> lo, hi;
};
Peaks makePeaks(const int16_t* pcm, size_t frames, int channels, size_t binFrames = 256);

// ---------------------------------------------------------------- export --
// One difficulty as V-Slice's two files (Friday Night Funkin' 0.5 and later):
// the chart (notes, events, scroll speed) and its metadata (tempo,
// characters, stage). 4 lanes a side. The sections' camera becomes
// FocusCamera; the Psych events V-Slice has its own of (Play Animation,
// Camera Bopping, Set and Tween Camera Zoom, Change Scroll Speed, Camera
// Follow Pos) become those; the others are left out (`dropped`).
struct VSliceSong {
    std::string title, artist, player, opponent, gf, stage, difficulty, generatedBy;
    double speed = 1;
    int keys = 4;
};
struct VSliceOut {
    std::string chart, metadata, error;
    size_t notes = 0, events = 0, dropped = 0;
};
VSliceOut vslice(const VSliceSong& s, const Notes& notes, const std::vector<std::string>& typeNames,
                 const std::vector<EdSection>& sections, const Grid& g, const std::vector<psych::ChartEvent>& events);

// Issue #114: "Allow a precision of planck time". Notes' times finer than a
// double holds, to 10^-47 ms (a Planck time is 5,391,247 of those): the
// editor keeps them here, writes them beside the chart's notes (the song's
// "exactTimes": the notes themselves have their doubles, to six decimals,
// as before) in its JSON and .ghx, and the game plays the nearest double.
class ExactTimes {
public:
    static constexpr uint32_t kMax = (1u << 24) - 1;  // what EdNote::fine holds
    // The note's time: the exact one set for it while its time is still that
    // one's double, else its double (its shortest digits).
    PreciseTime of(const EdNote& n) const;
    bool has(const EdNote& n) const;
    // `n` at `p`: its time the nearest double, `p` kept when the chart's six
    // decimals would not hold it. False: no room left (the double alone).
    // Entries are never taken away: undo steps keep pointing at theirs.
    bool set(EdNote& n, const PreciseTime& p);
    size_t size() const { return v_.size(); }
    // A double to the six decimals the chart writes, exactly.
    static PreciseTime sixDecimals(double ms);

private:
    struct Entry {
        PreciseTime exact;
        double ms = 0;
    };
    std::vector<Entry> v_;
};

// The song's "exactTimes" for `notes`: [[column, "ms"], ...], or empty when
// none has an exact time.
std::string exactTimesJson(const Notes& notes, const ExactTimes& ex);
// That list put back on `notes` (sorted): each time on the note of its
// column within a microsecond of it (the chart's six decimals). How many.
size_t restoreExactTimes(std::string_view list, Notes& notes, ExactTimes& ex);

// Event spamming (issue #269): places floor(count * mult) copies of an event
// spaced by stepMs / mult from startMs, up to maxAdd, sorted by timeMs.
size_t spamEvents(std::vector<psych::ChartEvent>& events, double startMs, const std::string& name,
                  const std::string& v1, const std::string& v2, double count, double mult,
                  double stepMs, size_t maxAdd);
}  // namespace edtools
}  // namespace gh
