// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

// Charts that count their notes instead of listing every one (issue #36):
// every (time, lane) holds how many notes are stacked there.
//
//   iutk engine's .bin ("FNC1", versions 2, 3 and 4): 8 lanes (0-3 the
//   opponent's, 4-7 the player's), times in whole milliseconds, a 64-bit
//   count a cell. Version 4 packs the three columns as run-length varints
//   with a CRC-32 each.
//
//   R-Slice's .raid ("RAID", versions 1 and 2): microsecond events in
//   deflated chunks of ops - literal runs, and instances of a table of
//   patterns repeated, moved in time, pitch and lane, grouped and clipped -
//   with a 16-bit stack an event; the chart's fields in a JSON section;
//   CRC-32s on the header, the sections and every chunk.
//
//   God's Hand's own .ghn ("GHN1", below): any number of notes.
//
//   The threadripper engine's .thr (thr_chart.hpp), as strand reads it.
//
//   ADR Engine's (adr_chart.hpp): the Rust Editor's FNFEBIN .bin and
//   .bin.zst, .adrc, .adrcbin, .adrcx and .adrcbinf.
//
// They play as the game's own charts: each cell is one note that counts as
// all of its notes (Chart::countOf), so a chart of trillions of notes is a
// chart of as many notes as it has cells.
//
// .ghn, God's Hand Notes (all integers little-endian; varints LEB128):
//   [0]  "GHN1", u32 version (1 or 2), u32 flags (0), u32 blocks,
//   [16] u64 meta offset, u32 meta packed size (0: stored as it is),
//        u32 meta size, u32 meta CRC-32,
//   [36] u64 directory offset, u32 directory size, u32 directory CRC-32,
//   [52] u64 data offset, [60] u32 CRC-32 of bytes 0-59.
//   Meta: JSON - title, characters, stage, keys a side, speed, note types,
//        tempo, camera focus, sections, Psych events, and the notes of each
//        side and of the file as decimal numbers of any length.
//   Directory, a block after another:
//     0 (notes): varint notes, raw size, packed size (0: stored as it is),
//        u32 CRC-32 of the raw bytes, zigzag first time (ns), varint offset
//        in the data.
//     1 (repeat): varint source block, varint copies (up to 2^64 - 1),
//        zigzag shift (ns), zigzag start (ns): copy j of the source's notes
//        moved to start + j * shift.
//   A notes block (deflated), in columns: zigzag time steps (ns), varint
//   lane * 2 + side, varint kind + flags * 128, varint type, varint length
//   (ns), and the counts as varints of any length: version 1 each count
//   minus 1; version 2 each count, or 0 for the count of the note before
//   (the block's first: 1), so notes that all count the same huge number
//   take a byte each. Version 2 is written when a count passes 2^256 - 1
//   (what versions before 2.4.0 read); version 1 otherwise.
// Times in nanoseconds (292 years either way), 2048 lanes, sustains, note
// types and events; blocks decode on every core; copies that fall in the
// same millisecond of a lane fold into one note of all of them (the game
// judges a lane a millisecond at a time), so trillions of notes over a song
// load as at most a note a millisecond a lane.
#pragma once

#include <string>

#include "chart.hpp"
#include "chart_stream.hpp"

namespace gh {

// What kind of count chart the file is, from its first bytes (none: 0).
enum class CountChartKind { None = 0, Fnc1, Raid, Ghn, Thr, Adr };
constexpr const char* kCountChartExt = ".ghn";
// AutoChart's charts (issue #36): a .ghn marked as made by AutoChart, with
// its own magic ("GHAC"), so nothing but God's Hand reads it - and God's
// Hand plays it with the shame watermark and never converts it to another
// engine's format.
constexpr const char* kAutoChartExt = ".ghac";
CountChartKind countChartKind(const std::string& path);
inline bool isCountChart(const std::string& path) { return countChartKind(path) != CountChartKind::None; }
bool isAutoChartFile(const std::string& path);  // "GHAC": made by AutoChart

// Reads one into `out` (finalized). False with `err` set when the file is
// not one, is cut short or does not add up (counts, checksums).
bool loadCountChart(const std::string& path, Chart& out, std::string& err);

// WR mode (issues #48 and #51): why a chart is not for a world-record run,
// or kWrPlayable. Not: note multipliers ("Change Note Multiplier" events, its
// own or events.json's) and compressed spam (Chart::compressedSpam: a note of
// the file standing for more than itself, one note worth 3 billion - iutk's
// .bin, R-Slice's .raid, or a count file of God's Hand before 2.5.0). Every
// other chart plays: God's Hand's formats, JSON, .thr, FL Studio projects and
// the rest list their notes, each one a note.
enum class WrRefusal { kWrPlayable = 0, kMultipliers, kCompressedSpam };
WrRefusal wrModeRefusal(const Chart& c);

// Options > Counts saved in a file (3.0.5): how WR mode and Note multipliers
// OFF count the runs a file saves as counts (Chart::fileCounts: the .ghc,
// .ghn and .ghb of 2.5.0 to 2.8.x, Fast boot's and Abode of the Dead's light
// charts), which record lists take as compressed spam - not every note of
// them saved one by one.
constexpr int kWrCountsOnce = 0;   // each such note once, as compressed spam
constexpr int kWrCountsEvery = 1;  // every note of its run, as 2.8.0 to 3.0.4 (issue #124)
// Whether WR mode or Note multipliers OFF count each note of the chart once:
// with compressed spam, and with counts the file saves unless wrCounts is
// kWrCountsEvery.
bool countsEachOnce(const Chart& c, int wrCounts);
// Whether WR mode's tags say "WR Mode (counts)": the counts this chart's
// file saves counted as every note of their runs (kWrCountsEvery), which a
// record list would not take.
bool wrCountsTagged(const Chart& c, int wrCounts);

// The iutk engine's FNC1 version 3 (its converter's): for handing a chart
// to iutk. Lanes past 4 a side and lengths are not kept. Every note a cell
// of its own counting one (2.9.0: no file the game writes keeps notes
// counting for more), up to 2^31 - 1 of them (what iutk reads).
bool writeFnc1(const std::string& path, const Chart& chart, std::string& err);

// A chart as .ghn (as .ghac, "GHAC", when chart.autoCharted): version 3,
// every note listed with a count of 1 (2.9.0), up to kMaxListedNotes. What
// the writer did, for the converter's report.
struct GhnStats {
    uint64_t notes = 0;        // notes written (each one)
    uint32_t blocks = 0, repeats = 0;  // notes blocks; repeat entries (none since 2.9.0)
    uint64_t bytes = 0;        // file size
    Count total;               // every note counted
};
bool writeGhn(const std::string& path, const Chart& chart, std::string& err, GhnStats* stats = nullptr);

// A chart as God's Hand's binary chart (.ghc): every note listed (2.9.0).
// notes: how many notes the chart counts (saturating).
bool writeChartAsGhc(const std::string& path, const Chart& chart, std::string& err, uint64_t* notes = nullptr);
// The same notes as a bigit chart (.ghb, bigit_chart.hpp).
bool writeChartAsGhb(const std::string& path, const Chart& chart, std::string& err, uint64_t* notes = nullptr);
// What those two keep - a Psych chart's JSON without its notes, and the notes -
// in memory (as a JSON chart is read: chart_stream.hpp): JSON merging takes a
// chart of any format this way (issue #77). An AutoChart chart is refused
// (it plays only in this game) unless keepAutoChart, for a .ghx: then its
// song says "autochart": true.
bool chartAsStreamed(const Chart& chart, std::string& json, StreamedNotes& sn, std::string& err,
                     bool keepAutoChart = false);

// Issue #36's max-notes charts: `total` notes (ten million unless told
// otherwise - the game's counts have no top, but every file it writes lists
// each note, 2.9.0), all on the player's side,
// spread as evenly as they go - on each of its lanes, every millisecond from
// fromMs to toMs (whole milliseconds), as many notes one after the other as
// its share (the first lane's first millisecond one more for what is left,
// so that they add up exactly). Notes listed, as the chart editor places
// them: each one is a note.
struct MaxNotesSpec {
    std::string title;
    double fromMs = 0, toMs = 0;
    double bpm = 120, speed = 3;
    int lanes = 4;
    Count total = Count(10000000);
};
bool makeMaxNotesChart(const MaxNotesSpec& spec, Chart& out, std::string& err);
// godshand --max-notes <out> <from ms> <to ms> [bpm] [title] [--notes <total>]:
// one saved as .ghx (every note listed: as many as the disk holds, below
// 2^64), Psych's JSON, the game's old .ghc, .ghb or .ghn (4,294,967,295 at
// most), .thr (2^53 at most) or the iutk engine's .bin (2^31 - 1 at most),
// each note a note of its own in every one. 0 when it worked.
int makeMaxNotesChartFile(const std::string& out, const MaxNotesSpec& spec);

// godshand --convert <chart> <out>: any chart the game reads to its .ghx
// (issue #114), its old .ghc, .ghb, .ghn (or AutoChart's .ghac, for its
// charts), the iutk engine's .bin, the threadripper engine's .thr or
// Psych's JSON, by the output's extension - every note listed in each
// (2.9.0: no file the game writes keeps notes counting for more; past what
// a format lists, nothing is written and the message says so).
// Prints what it did; 0 when it worked. `title` (from
// --title) names the song, for a chart with none (an FL Studio project read
// from standard input: "-#playlist", as a decompressor gives it); `offsetMs`
// (--offset) moves the whole chart later (or earlier), to where its audio has it;
// `bpm` (--bpm) is an FL Studio project's song tempo, as SNIFF asks for it,
// when the project keeps another (FL Studio's own 120).
struct FlpSongOptions;
int convertChartFile(const std::string& in, const std::string& out, const std::string& title = "", double offsetMs = 0,
                     double bpm = 0, const FlpSongOptions* flpOpt = nullptr);
// The same, quietly (the chart converter's screen, issue #78), and to Psych's
// JSON as well (.json): what was written, or why not.
struct ChartConvertInfo {
    Count notes;            // the notes the chart holds
    uint64_t outBytes = 0;  // the file written
    double seconds = 0;
    std::string detail;     // how the format kept them
    std::string written;    // that file (`out`)
    bool rustBin = false;   // asked for: a .bin written as the Rust Editor's FNFEBIN3, not iutk's (issue #238)
};
bool convertChart(const std::string& in, const std::string& out, std::string& err, ChartConvertInfo* info = nullptr,
                  const std::string& title = "", double offsetMs = 0, double bpm = 0,
                  const FlpSongOptions* flpOpt = nullptr);

}  // namespace gh
