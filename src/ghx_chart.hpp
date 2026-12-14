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
// about 1 MiB, each the smallest of stored, zlib and the column transform
// with zlib (codecs 0, 1 and 4), on every core.
#pragma once

#include <cstdint>
#include <string>

#include "chart.hpp"
#include "chart_stream.hpp"

namespace gh {

constexpr const char* kGhxExt = ".ghx";
// The most notes a .ghx is read or written with: a billion, each a record.
constexpr uint64_t kGhxMaxNotes = 1000000000ull;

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
    bool asGhc = false;      // past a billion notes: saved as .ghc instead (writeOwnChart, issue #120)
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

// What the game saves as its own chart (issue #120): the .ghx at `path`
// while the chart counts a billion notes at most. Past that - more than a
// .ghx lists - the game's old .ghc beside it (<name>.ghc), which keeps each
// stack as one note counting all of its notes, any number of them, and plays
// as it is (issue #118). `saved`: the file written; stats->asGhc says which.
bool writeOwnChart(const std::string& path, const std::string& skeleton, const StreamedNotes& sn, std::string& saved,
                   std::string& err, GhxWriteStats* stats = nullptr);
bool writeChartAsOwn(const std::string& path, const Chart& chart, std::string& saved, std::string& err,
                     GhxWriteStats* stats = nullptr);
// <name>.ghc for <name>.<any extension>.
std::string ghcBeside(const std::string& path);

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
