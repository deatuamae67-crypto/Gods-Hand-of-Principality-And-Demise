// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

// Chart files of any size (see chart_stream.cpp).
#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "chart.hpp"
#include "count.hpp"
#include "keys.hpp"

namespace gh {

// noteData values a chart may use: the lanes of both sides, up to 2 x 1024
// keys (and the values past them, which fold back): 0 to 2047.
constexpr int kNoteDataValues = 2 * kMaxKeys;

// 16 bytes a note, as many charts hold tens of millions of them.
struct StreamedNote {
    static constexpr uint16_t kAltBit = 0x8000;
    static constexpr uint16_t kTypeMask = 0x0FFF;  // up to 4095 note types
    static constexpr int kDataHiShift = 12;        // noteData's bits 8-10 in `type`
    double time = 0;
    float length = 0;
    uint8_t data = 0;   // raw noteData's low 8 bits (lane + side half); noteData() is all of it
    uint8_t stack = 1;  // notes of the file merged here (same value within 1 ms)
    // Bits 0-11: 1-based index into StreamedNotes::types (0 = none); bits
    // 12-14: noteData's bits 8 to 10 (charts of more than 128 keys); bit 15
    // (kAltBit): a legacy `true` in slot 3 (an alt animation note).
    uint16_t type = 0;
    int noteData() const { return data | (type >> kDataHiShift & 7) << 8; }
    void setNoteData(int d) {
        data = uint8_t(d);
        type = uint16_t((type & ~(7u << kDataHiShift)) | (unsigned(d) >> 8 & 7u) << kDataHiShift);
    }
    bool alt() const { return (type & kAltBit) != 0; }
    uint16_t typeIdx() const { return uint16_t(type & kTypeMask); }
    void setTypeIdx(uint16_t t) { type = uint16_t((type & ~kTypeMask) | (t & kTypeMask)); }
};

struct StreamedNotes {
    std::vector<StreamedNote> notes;
    // Notes that stand for more notes of the file than their stack byte
    // holds (a count chart's cells: their stack is 0): by index in `notes`,
    // in order, the index in bigValues of how many each counts (any size,
    // each different count kept once). .ghc 4 and .ghb 2 keep them.
    std::vector<std::pair<uint64_t, uint32_t>> big;
    CountTable bigValues;
    void addBig(uint64_t note, const Count& c) { big.push_back({note, bigValues.intern(c)}); }
    Count countAt(size_t i) const;  // the notes of the file note i stands for
    const Count* bigAt(size_t i) const;  // note i's count when it is one of `big`
    std::vector<uint32_t> rangeStart;  // per sectionNotes array, plus a final end marker
    std::vector<std::string> types;
    int maxData = -1;
    std::array<uint64_t, kNoteDataValues> dataCount{};  // notes of the file per noteData value
    uint64_t rawCount = 0;  // notes in the file before stacked notes were merged
    // The counts of `big` are compressed spam (a count chart's cells: a .ghc or
    // .ghb made before 2.5.0 from one), not notes listed apart (Chart::compressedSpam).
    bool compressedSpam = false;
    // The stacks are the file's own counts (Chart::fileCounts): a .ghc or
    // .ghb of 2.5.0 to 2.8.x, not one that lists every note (2.9.0 on).
    bool fileCounts = false;
    bool preserveIndividualNotes = false; // runtime-only, GHX direct import
    uint16_t typeIndex(const std::string& name);
};

// No file the game writes has compressed spam, whatever its notes (2.9.0):
// every format lists every note of the chart as a note of its own - a
// stack of notes as that many notes, a count chart's cell as that many
// notes - never one note counting for more. ListedNotes is that listing of
// a chart read as chart_stream reads one, made a block at a time as it is
// written (a view of `sn`, not a copy): note i of sn is start[i + 1] -
// start[i] notes in a row, each of stack 1.
struct ListedNotes {
    const StreamedNotes* sn = nullptr;
    std::vector<uint64_t> start;  // where note i's notes begin; start.back(): every note
    uint64_t total() const { return start.empty() ? 0 : start.back(); }
    size_t noteAt(uint64_t listed) const;  // the note of sn a note of the listing is
    // The listing's notes [from, from + count) into out, each of stack 1.
    void copy(uint64_t from, size_t count, StreamedNote* out) const;
    // A note of sn when the listing's notes [from, from + count) are all
    // that same note (spam listed: such blocks of notes are the same
    // block), else -1.
    int64_t uniform(uint64_t from, size_t count) const;
    // sn's rangeStart in the listing.
    std::vector<uint64_t> ranges() const;
    // The listing's notes per noteData value (what dataCount holds).
    std::array<uint64_t, kNoteDataValues> dataCount() const;
};
// The most notes a .ghc, .ghb or .ghn lists (a .ghc's and a .ghb's
// sections start at 32-bit indices).
constexpr uint64_t kMaxListedNotes = 0xFFFFFFFFull;
// False (err says why) when the chart has more notes than `max`: no
// format but .ghx lists that many (`format`: the one asked for).
bool listNotes(const StreamedNotes& sn, ListedNotes& out, uint64_t max, const char* format, std::string& err);
// The same note, its stack aside (time, length, noteData, type and alt).
bool sameNote(const StreamedNote& a, const StreamedNote& b);

// The other way: a file's notes as it lists them (one by one since 2.9.0)
// stacked again as reading a chart's JSON stacks them
// (StreamedNotesBuilder::add, step for step), so that a chart of spam takes
// the memory it took before it was listed - the same notes either way. Past
// a billion notes (`runs`), as a .ghx that long is read: each run of the
// same note one note counting all of it (StreamedNotesBuilder::addCount). A
// note the file keeps with a stack of its own (before 2.9.0) is kept as it
// is.
class ListedStacker {
public:
    // ranges: the file's sections in its notes, with the end marker; big:
    // its (note, count) pairs, in its notes, in order. Fills out's notes,
    // rangeStart and big (the rest - types, counts - is the file's).
    ListedStacker(StreamedNotes& out, std::vector<uint64_t> ranges, std::vector<std::pair<uint64_t, uint32_t>> big,
                  bool runs = false);
    // The file's next `count` notes, each the same `n`.
    void add(const StreamedNote& n, uint64_t count);
    // False: more stacked notes than a chart in memory holds.
    bool finish();

private:
    void sections();
    void run(const StreamedNote& n, uint64_t count);  // within one section
    void flush();  // the run being counted, as one note
    StreamedNotes& out_;
    std::vector<uint64_t> ranges_;
    std::vector<std::pair<uint64_t, uint32_t>> big_;
    std::vector<double> lastT_;
    size_t r_ = 0, b_ = 0, from_ = 0;
    uint64_t at_ = 0;
    bool runs_ = false, pending_ = false;
    StreamedNote pend_;
    Count pendCount_;
};

// Reads the file, sending every sectionNotes array to `notes` and the rest of
// the JSON to `skeleton` (with {"__gh_stream": k} where array k was). In a
// PulseForge chart the top-level "notes" list is streamed the same way, each
// note stored as lane + 20 * owner (0 player, 1 opponent, 2 girlfriend).
// threads: worker threads for the sections' notes (-1: one less than the
// processor's cores, at most 8; 0: all on this thread). sectionCap: sections
// bigger than this many bytes are parsed on this thread, piece by piece
// (0: 8 MB). Either way the result is the same.
bool streamChartSkeleton(const std::string& path, std::string& skeleton, StreamedNotes& notes, std::string& err,
                         int threads = -1, size_t sectionCap = 0);

// What streamChartSkeleton reads from a chart's JSON, built from notes that
// are already in memory: the chart editor saves a .ghc this way, without
// writing the JSON first. Each sectionNotes array starts with beginArray(),
// whose marker goes in the skeleton where the array would be; add() takes
// the notes of the array one by one, in the file's order, and stacks them as
// reading does (the same noteData within 1 ms, up to 255 on one note);
// finish() closes the last array.
class StreamedNotesBuilder {
public:
    explicit StreamedNotesBuilder(StreamedNotes& out);
    std::string beginArray();
    // alt: a legacy `true` in slot 3 (the note's own alt animation).
    void add(double time, int noteData, double length, const std::string& type = {}, bool alt = false);
    // One element of the array as JSON text (a .ghx record), judged as reading
    // a chart's JSON judges it: a plain note ([time, noteData, length?, type
    // or true?]) is added as add() does; anything else (a legacy event, an
    // odd shape) is appended to `kept`, comma-separated, for the skeleton
    // after the array's marker. False: not one JSON value.
    bool addElement(std::string_view json, std::string& kept);
    // The same element `copies` times in a row (a run of one record of a
    // .ghx listing more notes than a billion, issue #124): a note is added
    // as one note counting all of them (addCount), anything else is kept
    // that many times. False: not one JSON value, or more kept than a
    // chart's JSON could hold.
    bool addElements(std::string_view json, const Count& copies, std::string& kept);
    // A note that stands for `count` notes of the file (a count chart's
    // cell), kept on its own: not stacked with the notes around it. `alt`:
    // its own alt animation (the note's, not its section's).
    void addCount(double time, int noteData, double length, const std::string& type, const Count& count, bool alt = false);
    void finish();

private:
    StreamedNotes& out_;
    std::vector<double> lastT_;
    size_t arrays_ = 0;
};

// A number of a note array as reading a chart's JSON reads it (the same
// digits and rounding): `p` moves past it. False: not a number there.
bool readNoteNumber(const char*& p, const char* e, double& v);

// Big charts read once are kept in this folder (their notes, compact), and
// the next load reads them back instead of the JSON: a fraction of a second
// for any size. Empty (the default): no cache. The folder is created when
// needed and kept under 4 GB, the oldest files going first.
void setChartCacheDir(const std::string& dir);
std::string chartCacheDir();
// How long reading a .ghx of spam takes before its notes are kept in that
// cache too (issue #120): a tenth of a second (the tests use 0).
void setGhxCacheThreshold(double seconds);

// Loads any chart file: small ones are parsed whole, big ones are streamed.
bool loadChartFile(const std::string& path, const std::string& difficulty, Chart& out, std::string& err,
                   std::string_view vsliceMetadata = {}, size_t streamThreshold = 0, bool extraKeys = true);

// Quick look at a chart's song name, opponent and stage without parsing it
// (reads only the start and end of the file).
struct ChartPeek {
    std::string song, player2, stage;
    std::string difficulty;   // PulseForge charts name theirs
    bool isChart = false;
    bool pulseForge = false;  // "pulseforge-chart" or "pulseforge-editor-chart"
};
ChartPeek peekChart(const std::string& path);

uint64_t fileSize(const std::string& path);
bool fileExistsAt(const std::string& path);

}  // namespace gh
