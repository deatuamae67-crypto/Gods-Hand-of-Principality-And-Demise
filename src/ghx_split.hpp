// Pulseforge Rewrite. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

// A .ghx in files of its own (3.0.5, the owner's design): one file that holds
// only the notes, and files beside it for everything else - the song, its
// background (stage and characters), its sections, its events. A chart is
// still one .ghx (or .ghx.zst), its files inside it as a zip holds files:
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
//   notes.bin      the notes, each a bit (or a record) of its own
//
// Every note is its own entry in notes.bin, at its own time and lane, as The
// Biggest FNF Charts List's rules want: no count, multiplier or repeat field
// anywhere (a stack of 1,000 notes at one time and lane is 1,000 entries).
// Options > GHX notes chooses the entry:
//
// - Bits (the default; version 1): the notes as a matrix of 0s and 1s.
//   Walking the rows (rows.bin, the times) and in each row the kinds of note
//   (channels.bin), a frame in "bitmap" form gives each place one bit (1, a
//   note; 0, none), one in "unary" form gives a place a 1 for each of its
//   notes and a 0 to end it, and one in "list" form (charts of few notes at
//   many times) names the kind of each note (a byte each). About a bit a
//   note.
// - Records (version 2): each note one record, varint(kind * 2 + next) - its
//   kind of note (channels.bin: its lane, hold, type and alt) and its time,
//   the next time of rows.bin (next = 1) or the same as the note before it
//   (0). About a byte a note.
//
// What makes a chart small is lossless compression of those, as the rules
// allow, and unpacking always gives every note's entry back (Options > GHX
// compression):
//
// - Zstandard (or None: nothing packed, every entry as it is): a 16-byte
//   header, each file in frames (stored, or packed as `zstd -19` packs them;
//   a place of a million notes or more goes on in frames of its notes alone
//   - one byte again and again, eight notes' bits or a note's record -
//   packed as zstd packs a run of one byte), each frame with its own
//   SHA-256, a directory (each file's frames, sizes and the SHA-256 over its
//   frames' hashes; the counts: notes, rows, kinds, section arrays) and a
//   56-byte footer with the directory's SHA-256.
// - Maximum (the default; version 3): the same chart - the same files, the
//   same notes - as one stream of the engine's own context mixing
//   (ghx_cm.hpp), then a CRC-32. Written again with None it gives every
//   note's bit or record (as GHX notes says), and that written back with
//   Maximum gives the same bytes.
//
// Records-layout .ghx files (GHX's own, "GHX1": every note a record) are
// read and written as before: Options > GHX layout chooses what is written.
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

// How a split .ghx is packed (Options > GHX compression); all are read.
// Maximum: version 3, the engine's own context mixing. Zstandard: version
// 1 or 2 (GHX notes), each file's frames packed with Zstandard. None:
// version 1 or 2, nothing packed (every note's bit or record as it is, to
// check a chart by).
enum class GhxSplitCodec : int { Zstd = 0, Max = 1, None = 2 };
void setGhxSplitCodec(GhxSplitCodec);
GhxSplitCodec ghxSplitCodec();

// How a split .ghx keeps its notes (Options > GHX notes); both are read.
// Bits: version 1, each note a bit (the notes as a matrix of 0s and 1s).
// Records: version 2, each note a record of its own. Maximum packs either
// into the same version 3 file; written again unpacked, it gives the form
// chosen here.
enum class GhxSplitNotes : int { Bits = 0, Records = 1 };
void setGhxSplitNotes(GhxSplitNotes);
GhxSplitNotes ghxSplitNotes();

// A .ghx (or .ghx.zst, in a mod's zip or not) of the split layout: its first
// four bytes are "GHXB".
bool isSplitGhxFile(const std::string& path);

// What a split .ghx says it is: its directory and its two small files.
struct SplitGhxInfo {
    Count notes;
    unsigned version = 1;  // 1: bits, 2: records, 3 and 4: one stream (its rows, kinds and arrays not read here: 0); 4: in blocks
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
// at most maxCells such notes. A version 3 place of more than 2^20 notes is
// one note counting them all whatever the chart's size (*listed too): one
// number in the file for them all, so a count the file saves (fileCounts).
bool readSplitGhx(const std::string& path, std::string& skeleton, StreamedNotes& sn, std::string& err, bool* autoChart,
                  bool* listed, uint64_t individual, uint64_t maxCells);
// The chart's JSON without its notes, each sectionNotes array holding only
// what is not a note.
bool readSplitGhxChartJson(const std::string& path, std::string& out, std::string& err);

// Writes the chart (as chart_stream.hpp reads one) to path (.ghx, or
// .ghx.zst packed as it is written), every note a bit or a record of its
// own, read back and compared before it takes the name. Any number of notes
// the disk holds (Maximum: any number at all).
bool writeSplitGhx(const std::string& path, const std::string& skeleton, const StreamedNotes& sn, std::string& err,
                   GhxWriteStats* stats);

}  // namespace gh
