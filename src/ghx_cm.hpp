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
// same; the codec codes how many of them there are, as any compressor codes
// a run of the same bytes (Zstandard's RLE blocks, LZMA's matches), so a
// place of 2^80 notes costs about the 80 bits of its length, and a place of
// any size is taken (count.hpp). Unpacked, every note's bit or record is
// there again, in the form GHX notes chooses.

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "count.hpp"

namespace gh::cm {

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
// what it is given does not add up.
class ChartWriter {
public:
    ChartWriter();
    ~ChartWriter();
    ChartWriter(const ChartWriter&) = delete;
    ChartWriter& operator=(const ChartWriter&) = delete;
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
    explicit ChartReader(std::string_view payload);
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
