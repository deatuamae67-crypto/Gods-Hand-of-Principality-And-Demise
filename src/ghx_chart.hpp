// Pulseforge Rewrite. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

// .ghx (issue #114): the engine's own chart format, GHX1 from the GHX
// repository (third_party/ghx, docs in its UPSTREAM.md). A Psych chart's JSON
// without its notes, then every note of the chart as a record of its own -
// one record, one note: no counts, no runs, nothing repeated or multiplied.
//
//   "GHX1", u32 revision; blocks ("BLK1", codec, rows, sizes, SHA-256 of the
//   records); the manifest {"chart": the chart with each sectionNotes [],
//   "blocks": [offsets], "notes": N}; a 52-byte footer ("GHXE" or "GHXZ",
//   manifest offset and size, its SHA-256).
//
// Reading takes every revision (1 to 8) and codec the GHX repository's
// reader takes, checking every hash. Writing makes revision 1 with blocks of
// about 1 MiB on every core: notes listed apart as the smallest of stored,
// zlib and the column transform with zlib (codecs 0, 1 and 4), notes that
// repeat (spam: a stack, a count chart's cell) as GHX's record dictionary
// (codec 35, each different record once - a block of one note repeated is
// a frame of about a hundred bytes, the same frame block after block).
//
// Past a billion notes (issue #124) every note is listed all the same,
// whatever the file's size: revision 3, whose paged directory finds any
// number of blocks ("PGD1" pages of 4096 offsets, each by a 56-byte entry
// with its SHA-256; the root {"chart", "notes", "blocks", "page_rows",
// "block_end", "directory", "directory_sha256", "indexed"} and a "GHP3"
// footer), blocks of 1 MiB - 8 MiB when that would pass 16 GB. Such a file
// is read run by run: each block checked as GHX checks it (a block the same
// as the one before is that block again; one of codec 35 is checked without
// laying its records out), each run of one record one note counting all of
// it, as the .ghc keeps each stack.
#pragma once

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <string>

#include "chart.hpp"
#include "chart_stream.hpp"

namespace gh {

constexpr const char* kGhxExt = ".ghx";
// The most notes a .ghx is read note by note with (each record a note, as
// reading the chart's JSON reads it): a billion. Past that, written only
// when asked to list them all (writeOwnChart) and read run by run.
constexpr uint64_t kGhxMaxNotes = 1000000000ull;
// For the tests: where "past a billion" starts (0: a billion again).
void setGhxListedPast(uint64_t notes);
uint64_t ghxListedPast();

// How far the .ghx being written on a thread is (issue #124: listing
// trillions of notes takes minutes), for a screen to show while a worker
// thread writes it: the notes written so far of those it will write, and a
// switch that stops the writing (no file is made, the one there stays).
struct GhxProgress {
    std::atomic<uint64_t> written{0};
    std::atomic<uint64_t> total{0};  // 0 until the writing starts
    std::atomic<bool> cancel{false};
    double fraction() const {
        const uint64_t t = total.load();
        return t ? std::min(1.0, double(written.load()) / double(t)) : 0.0;
    }
};
// The .ghx writes of the calling thread report to p from now on (nullptr: to none).
void setGhxProgress(GhxProgress* p);
// The game's other writers report to it as well (2.9.0: .ghc, .ghb, .ghn,
// .thr and iutk .bin list every note, billions of them too): the notes they
// will write, then each part as it is written - false once a stop is asked
// for (the writer then stops, and no file is made).
void ghxProgressStart(uint64_t total);
bool ghxProgressWritten(uint64_t notes);
// Its error when the writing was stopped (GhxProgress::cancel).
constexpr const char* kGhxStopped = "stopped: nothing was saved";

// "GHX1" at the start (any revision the reader takes).
bool isGhxChart(const std::string& path);

// The chart as reading its JSON gives it (chart_stream.hpp): the skeleton
// with a marker for each sectionNotes array, and the notes, stacked as the
// JSON reader stacks them - a .ghx plays exactly as the JSON it came from.
// autoChart: the chart says it was made by AutoChart ("autochart": true).
bool readGhxChart(const std::string& path, std::string& skeleton, StreamedNotes& sn, std::string& err,
                  bool* autoChart = nullptr);
// Its chart JSON alone (the song's fields, no notes): for peeking.
bool readGhxChartJson(const std::string& path, std::string& json);

struct GhxWriteStats {
    uint64_t notes = 0;      // records written: every note of the chart
    uint64_t blocks = 0;
    uint64_t bytes = 0;      // the file's size
    uint64_t leftOut = 0;    // sectionNotes elements that are neither notes nor events (not kept)
    uint64_t eventsMoved = 0;  // legacy sectionNotes events moved to the song's events
    bool listed = false;     // past a billion notes, every one listed (revision 3, issue #124)
    bool tooBig = false;     // past a billion: more than the disk holds listed, or 2^64 notes or more
    uint64_t estimate = 0;   // past a billion: about the bytes listing them all takes
    bool asGhc = false;      // written as .ghc (writeOwnGhc: asked for)
    std::string whyTooBig;   // tooBig: why (2^64 notes, or the .ghx's size against the disk's free space)
    Count total;             // what the chart counted before
};

// Every note of the chart counted (each stack, each count chart's cell, by
// what it stands for).
Count streamedTotal(const StreamedNotes& sn);

// Writes a chart read as chart_stream.hpp reads one (any skeleton: a Psych
// one directly, any other through a Chart). Stacked notes are written as the
// notes they are, one record each; notes worth more than themselves (a count
// chart's cells: compressed spam) are listed the same way. Past
// ghxListedPast() notes it is refused (writeOwnChart lists any number).
bool writeGhx(const std::string& path, const std::string& skeleton, const StreamedNotes& sn, std::string& err,
              GhxWriteStats* stats = nullptr);
// A chart as .ghx (an AutoChart chart keeps its mark: "autochart": true).
bool writeChartAsGhx(const std::string& path, const Chart& chart, std::string& err, GhxWriteStats* stats = nullptr);

// What the game saves as its own chart (issue #120): the .ghx at `path`,
// every note listed - past a billion notes too (issue #124), whatever its
// size, revision 3. When that cannot be - more than the disk holds, or
// 2^64 notes or more (stats->tooBig, whyTooBig) - nothing is written: no
// file the game writes keeps notes counting for more (2.9.0). `saved`: the
// file written (`path`).
bool writeOwnChart(const std::string& path, const std::string& skeleton, const StreamedNotes& sn, std::string& saved,
                   std::string& err, GhxWriteStats* stats = nullptr);
bool writeChartAsOwn(const std::string& path, const Chart& chart, std::string& saved, std::string& err,
                     GhxWriteStats* stats = nullptr);
// The game's old .ghc, asked for (Save as .ghc, issue #122): every note
// listed, as each format the game writes lists them (2.9.0), up to
// kMaxListedNotes - past that, false (.ghx lists any number). stats: asGhc,
// total, bytes.
bool writeOwnGhc(const std::string& path, const std::string& skeleton, const StreamedNotes& sn, std::string& err,
                   GhxWriteStats* stats = nullptr);
bool writeChartAsOwnGhc(const std::string& path, const Chart& chart, std::string& err, GhxWriteStats* stats = nullptr);
// What writeOwnChart will make of a chart: its total, whether it counts
// more than a billion notes (every one listed all the same, issue #124),
// whether it cannot be listed (2^64 notes or more, or more than the disk
// holds listed; whyTooBig says which: nothing is written), and the .ghx's
// size (about) when listed.
struct OwnChartPlan {
    Count total;
    bool pastBillion = false;
    bool tooBig = false;
    uint64_t estimate = 0;   // bytes, past a billion
    size_t blockTarget = 0;  // the blocks' size, past a billion
    std::string whyTooBig;
};
OwnChartPlan planOwnChart(const std::string& path, const StreamedNotes& sn);
// A file's size for a message: "11.0 GB" (powers of 1000).
std::string ghxBytesText(uint64_t bytes);

// God's Hand's formats of before (.ghc, .ghb, .ghn and AutoChart's .ghac),
// by what the file holds: read and played as they are, and written again,
// every note listed (2.9.0).
bool isLegacyOwnChart(const std::string& path);

}  // namespace gh
