// Pulseforge Rewrite. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

// A .ghx in files of its own (3.0.5, the owner's design): one file that holds
// only the notes, one bit a note, and files beside it for everything else -
// the song, its background (stage and characters), its sections, its events.
// A chart is still one .ghx (or .ghx.zst), its files inside it as a zip holds
// files:
//
//   song.json      the song: name, BPM, speed, voices, keys...
//   stage.json     the background: stage, player1, player2, player3, gfVersion
//   sections.json  the sections (camera, BPM changes, alt animation...), each
//                  sectionNotes array as its place in the notes
//   events.json    the events
//   chart.json     anything else at the chart's top
//   types.json     the note types' names
//   channels.bin   the kinds of note: lane (noteData), hold, type and alt
//   rows.bin       the times where notes are, in each section's notes
//   notes.bin      the notes, each one bit
//
// Every note is a bit of its own in notes.bin: a stack of 1,000 notes at one
// time and lane is 1,000 bits, so nothing counts for more than the one note
// it is (no multiplier, no compressed spam). Walking the rows (rows.bin) and,
// in each row, the kinds of note (channels.bin): a frame in "bitmap" form
// gives each place one bit (1, a note; 0, none), one in "unary" form gives a
// place a 1 for each of its notes and a 0 to end it, and one in "list" form
// (charts of few notes at many times) names the kind of each note (a byte
// each). What makes it small is regular compression of each file on its own
// - Zstandard, as `zstd -19` packs it; a place of more than a million notes
// in frames of its ones alone, packed as zstd packs a run of one byte (a
// block of 0xFF repeated for each 128 KiB: 2^20 notes in 4 bytes, each note
// still a bit of what the frame unpacks to) - and each frame carries its own
// SHA-256. The notes of a sectionNotes array are kept by time, then kind.
//
// The layout ("GHXB"): a 16-byte header, the files' frames, a directory
// (each file's frames, sizes and the SHA-256 over its frames' hashes; the
// counts: notes, rows, kinds, section arrays) and a 56-byte footer with the
// directory's SHA-256. Records-layout .ghx files (GHX's own, "GHX1") are read
// and written as before: Options > GHX layout chooses what is written.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "chart_stream.hpp"
#include "count.hpp"

namespace gh {

struct GhxWriteStats;

enum class GhxLayout : int { Records = 0, Split = 1 };
void setGhxLayout(GhxLayout);
GhxLayout ghxLayout();

// A .ghx (or .ghx.zst, in a mod's zip or not) of the split layout: its first
// four bytes are "GHXB".
bool isSplitGhxFile(const std::string& path);

// What a split .ghx says it is: its directory and its two small files.
struct SplitGhxInfo {
    Count notes;
    uint64_t rows = 0, cells = 0, channels = 0, arrays = 0;
    std::string song, stage;  // song.json, stage.json
    struct Part {
        std::string name;
        uint64_t bytes = 0, raw = 0, frames = 0;  // bytes in the file; raw: unpacked
    };
    std::vector<Part> parts;
};
bool readSplitGhxInfo(const std::string& path, SplitGhxInfo& out, std::string& err);

// The chart as reading its JSON gives it (chart_stream.hpp). Up to
// `individual` notes each note is one of its own (preserveIndividualNotes);
// past that each place's notes are one note counting all of them (*listed),
// at most maxCells such notes.
bool readSplitGhx(const std::string& path, std::string& skeleton, StreamedNotes& sn, std::string& err, bool* autoChart,
                  bool* listed, uint64_t individual, uint64_t maxCells);
// The chart's JSON without its notes, each sectionNotes array holding only
// what is not a note.
bool readSplitGhxChartJson(const std::string& path, std::string& out, std::string& err);

// Writes the chart (as chart_stream.hpp reads one) to path (.ghx, or
// .ghx.zst packed as it is written), every note a bit of its own, read back
// and compared before it takes the name. Any number of notes the disk holds.
bool writeSplitGhx(const std::string& path, const std::string& skeleton, const StreamedNotes& sn, std::string& err,
                   GhxWriteStats* stats);

}  // namespace gh
