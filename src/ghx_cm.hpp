// Pulseforge Rewrite. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.
#pragma once

// The split .ghx's own codec (3.0.5, Options > GHX compression > Maximum):
// context mixing - for each bit, what each of many contexts saw follow it
// before, mixed by weights it learns as it goes, then coded with an
// arithmetic coder. A whole chart is one stream, one coder and one set of
// models from the first bit to the last: its counts, its JSON files (what a
// chart's JSON is: its keys, each key's value the time before, the numbers
// that count up, primed with how charts are written), its kinds of note,
// then row by row the time (on the grid of the song's BPM, or the gaps the
// rhythm uses again), the section it is in and its notes (what each lane
// had the rows before, where the same rows went before, how many each place
// has).
//
// Nothing but whole numbers when unpacking, so every machine (32-bit
// Windows too) reads the same chart. It packs a split chart without loss
// (ghx_split.hpp), whichever form its notes take: each note a bit of its
// own (version 1, the notes as a matrix of 0s and 1s) or a record of its
// own (version 2), a place's notes 1s or records one after another, the
// same. Unpacked, every note's bit or record is there again, in the form
// GHX notes chooses.
//
// A place's notes (3.0.7, version 4, issue #266) go in blocks of at most
// 2^20 - the notes a 128 KiB Zstandard block holds as bits - as Zstandard
// packs a run of the same byte: how many the first block has (1 to 2^20),
// then each block after it a decision of its own ("one more block of 2^20
// notes"), so the file grows with the notes, as an unpacked chart does, and
// reading it goes through every block. No number past 2^20 is coded for a
// place, and the last place is coded as the others (not what is left of the
// total). Version 3 (3.0.5 and 3.0.6) coded each place's notes as one number
// of any size - a place of 2^80 notes in about 80 bits, how long the run is,
// which works as a count: it is read as it was, and WR mode counts each
// such place past 2^20 as the counts other files save (Chart::fileCounts).

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "count.hpp"

namespace gh::cm {

// The most notes of a block (version 4): a 128 KiB Zstandard block's bits.
constexpr uint64_t kBlockNotes = uint64_t(1) << 20;
// The most notes a version 4 stream holds: 2^70 (1.18 x 10^21). No limit of
// its own - each block costs at least 1/45,426 of a bit (the coder's surest
// odds, 65,535 in 65,536), so a file of 2 GiB, the most there is of one,
// holds at most about 8 x 10^20 notes - but a chart past it is refused at
// once instead of after weeks of coding, and a stream that says it holds
// more is not read. Reading takes about 1.8 ns a block (2^20 notes): 10^18
// notes about half an hour; a stream's bytes bound it (past them nothing is
// coded: every block a place has is in the file).
constexpr unsigned kMostNotesBits = 70;
// How a stream codes its places' notes.
enum class Form : uint8_t {
    counts,  // version 3: each place's notes as one number (read only)
    blocks,  // version 4: in blocks of kBlockNotes, each one coded
};

// The files of a split .ghx, each with its own priming.
enum class Part : uint8_t { other = 0, song, stage, sections, events, chart, types, channels, rows };

// A place of a row: a kind of note (its index in channels.bin) and its notes.
struct Place {
    uint32_t ch = 0;
    Count n;
};

// The kinds of note as the notes' model sees them: each kind's lane (the
// kinds sorted by noteData, then the rest: a lane's kinds side by side).
struct Kinds {
    std::vector<uint32_t> laneOf;     // each kind's lane: 0, 1, 2... in order of noteData
    std::vector<uint32_t> laneStart;  // where each lane's kinds start, then the end
    // From each kind's noteData, in channels.bin's order (sorted).
    static Kinds of(const std::vector<int>& noteData);
};

// A chart packed, in this order: counts, part (song, stage, sections,
// events, chart, types), kinds (channels.bin), rows (rows.bin, the arrays
// sections.json has, and the steps of the song's BPMs: hints of the grid),
// then each row's places, in order of kind. Throws std::runtime_error when
// what it is given does not add up. Always version 4 (Form::blocks).
class ChartWriter {
public:
    ChartWriter();
    ~ChartWriter();
    ChartWriter(const ChartWriter&) = delete;
    ChartWriter& operator=(const ChartWriter&) = delete;
    // Called as a place's blocks are coded, with the notes of 2^16 blocks
    // (2^36): a big place's progress (it may throw to stop).
    void onBlocks(void (*tick)(void*, uint64_t notes), void* ctx);
    void counts(const Count& notes, uint64_t cells);
    void part(Part p, std::string_view raw, bool present = true);  // events, chart: present or not
    void kinds(std::string_view channelsBin);
    void rows(std::string_view rowsBin, uint64_t arrays, const std::vector<double>& steps);
    void row(const Place* places, size_t n);
    std::string finish();

private:
    struct Impl;
    Impl* m_;
};

// And back, in the same order. limit: the most a file may unpack to, or
// how many rows there may be. Throws std::runtime_error when the bytes are
// damaged.
class ChartReader {
public:
    ChartReader(std::string_view payload, Form form);
    void onBlocks(void (*tick)(void*, uint64_t notes), void* ctx);
    ~ChartReader();
    ChartReader(const ChartReader&) = delete;
    ChartReader& operator=(const ChartReader&) = delete;
    void counts(Count& notes, uint64_t& cells);
    bool part(Part p, std::string& out, uint64_t limit);  // false: events or chart not there
    std::string kinds(uint64_t limit);                   // channels.bin
    uint64_t rows(uint64_t arrays, uint64_t limit);      // how many rows there are
    void row(uint64_t& key, uint64_t& array, std::vector<Place>& out);
    void finish() const;  // every row read: checks the notes added up, and nothing follows

private:
    struct Impl;
    Impl* m_;
};

}  // namespace gh::cm
