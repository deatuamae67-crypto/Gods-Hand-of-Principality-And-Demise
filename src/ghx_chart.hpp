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
    bool countedOnce = false;  // notes worth more than one, written once each (see writeGhx)
    bool listed = false;     // past a billion notes, every one listed (revision 3, issue #124)
    bool tooBig = false;     // past a billion: more than the disk holds listed, or 2^64 notes or more
    uint64_t estimate = 0;   // past a billion: about the bytes listing them all takes
    bool asGhc = false;      // more than a .ghx can list here: saved as .ghc instead (writeOwnChart, issue #120)
    std::string whyGhc;      // why (the .ghx's size against the disk's free space)
    Count total;             // what the chart counted before
};

// Every note of the chart counted (each stack, each count chart's cell, by
// what it stands for).
Count streamedTotal(const StreamedNotes& sn);

// Writes a chart read as chart_stream.hpp reads one (any skeleton: a Psych
// one directly, any other through a Chart). Stacked notes are written as the
// notes they are, one record each. Notes worth more than themselves (a count
// chart's cells: compressed spam) are listed the same way while the chart's
// total stays within kGhxMaxNotes; past it, countEachOnce writes each of them
// once (what playing with no multipliers does) and says so in stats, and
// without it the chart is refused.
bool writeGhx(const std::string& path, const std::string& skeleton, const StreamedNotes& sn, std::string& err,
              GhxWriteStats* stats = nullptr, bool countEachOnce = false);
// A chart as .ghx (an AutoChart chart keeps its mark: "autochart": true).
bool writeChartAsGhx(const std::string& path, const Chart& chart, std::string& err, GhxWriteStats* stats = nullptr,
                     bool countEachOnce = false);

// What the game saves as its own chart (issue #120): the .ghx at `path`,
// every note listed - past a billion notes too (issue #124), whatever its
// size, revision 3. Only when that cannot be - more than the disk holds
// (stats->whyGhc says how much), or 2^64 notes or more - the game's old
// .ghc beside it (<name>.ghc), which keeps each stack as one note counting
// all of its notes, any number of them, and plays as it is (issue #118).
// `saved`: the file written; stats->asGhc says which.
bool writeOwnChart(const std::string& path, const std::string& skeleton, const StreamedNotes& sn, std::string& saved,
                   std::string& err, GhxWriteStats* stats = nullptr);
bool writeChartAsOwn(const std::string& path, const Chart& chart, std::string& saved, std::string& err,
                     GhxWriteStats* stats = nullptr);
// The game's old .ghc, asked for (Save as .ghc, issue #122): each stack one
// note counting all of its notes, any number of them - small and quick to
// load at any count. Notes worth more than themselves (compressed spam) only
// past a billion notes (issues #51 and #120). stats: asGhc, total, bytes.
bool writeOwnGhc(const std::string& path, const std::string& skeleton, const StreamedNotes& sn, std::string& err,
                   GhxWriteStats* stats = nullptr);
bool writeChartAsOwnGhc(const std::string& path, const Chart& chart, std::string& err, GhxWriteStats* stats = nullptr);
// What writeOwnChart will make of a chart: its total, whether it counts
// more than a billion notes (every one listed all the same, issue #124),
// and whether the .ghc beside `path` is saved instead (2^64 notes or more,
// or more than the disk holds listed; whyGhc says which) - for a backup
// of the file it replaces, and the .ghx's size (about) when listed.
struct OwnChartPlan {
    Count total;
    bool pastBillion = false;
    bool asGhc = false;
    uint64_t estimate = 0;   // bytes, past a billion
    size_t blockTarget = 0;  // the blocks' size, past a billion
    std::string whyGhc;
};
OwnChartPlan planOwnChart(const std::string& path, const StreamedNotes& sn);
// <name>.ghc for <name>.<any extension>.
std::string ghcBeside(const std::string& path);
// A file's size for a message: "11.0 GB" (powers of 1000).
std::string ghxBytesText(uint64_t bytes);

// God's Hand's old own formats (issue #114: made into .ghx; played as they
// are only when a .ghx cannot list every note of them, issue #118, and .ghc
// written again for those charts alone, issue #120): .ghc, .ghb, .ghn and
// AutoChart's .ghac, by what the file holds.
bool isLegacyOwnChart(const std::string& path);
// One of them as <the same name>.ghx (an AutoChart chart keeps its mark).
// Every note listed: a chart counting more than a .ghx lists is refused
// (stats->total says how many it counts), unless countEachOnce writes each
// of its notes once (GhxWriteStats::countedOnce). ghxPath: where it goes.
bool convertLegacyToGhx(const std::string& path, std::string& ghxPath, std::string& err,
                        GhxWriteStats* stats = nullptr, bool countEachOnce = false);

}  // namespace gh
