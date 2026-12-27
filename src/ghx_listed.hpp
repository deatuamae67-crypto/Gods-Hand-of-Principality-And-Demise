// Pulseforge Rewrite. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

// Charts listed note by note (2.9.0, issues #122 and #124), inside the .ghx
// format of the GHX repository (third_party/ghx):
//
// Writing (writeListedGhx): every note of a chart as a record of its own, a
// note counting more (a stack, a count chart's cell) as that many records -
// no record counts for more than the one note it is. Revision 1 with blocks
// of about 1 MiB on every core: notes listed apart as the smallest of stored,
// zlib and the column transform with zlib (codecs 0, 1 and 4); records that
// repeat as GHX's record dictionary (codec 35: each different record once and
// each row as an id of a few bits - a block of one note repeated is a frame
// of about a hundred bytes, packed once and written again block after
// block, every block there with its own SHA-256). Past a billion notes
// (issue #124) revision 3, whose paged directory finds any number of blocks
// ("PGD1" pages of 4096 offsets, each by a 56-byte entry with its SHA-256;
// a "GHP3" footer), blocks of 8 MiB (GHX's largest: fewer headers, hashes
// and directory entries; 1 MiB below a billion notes).
//
// Reading (readListedGhx): run by run - each block checked as GHX checks it
// (a block the same, byte for byte, as the one before is that block again;
// one of codec 35 is checked without laying its records out), each run of
// one record one note counting all of it, as the .ghc keeps each stack.
#pragma once

#include <cstdint>
#include <string>

#include "chart_stream.hpp"
#include "ghx_chart.hpp"

namespace gh {

// The progress of the calling thread's chart write (setGhxProgress), or nullptr.
GhxProgress* ghxActiveProgress();

// readListedGhx's error when the chart has more runs than maxRuns.
constexpr const char* kGhxTooManyRuns = "more different notes than this reader holds";

bool readListedGhx(const std::string& path, std::string& skeleton, StreamedNotes& sn, std::string& err, bool* autoChart,
                   uint64_t maxRuns);
// listAll: past ghxListedPast() notes, every note listed all the same
// (revision 3); else refused.
bool writeListedGhx(const std::string& path, const std::string& skeleton, const StreamedNotes& sn, std::string& err,
                    GhxWriteStats* stats, bool listAll);
bool writeChartAsListedGhx(const std::string& path, const Chart& chart, std::string& err, GhxWriteStats* stats,
                           bool listAll);
// Past a billion: the blocks' size and about the bytes a .ghx listing every
// note takes, false (why) when that cannot be (more than the disk holds, or
// than a file can be: 8 EiB). Any number of notes (2.9.1: past 2^64 too).
bool planListedGhx(const std::string& path, const StreamedNotes& sn, const Count& total, size_t& target, double& need,
                   std::string& why);
// "11.0 GB" (powers of 1000).
std::string ghxSizeText(double bytes);

// Options > GHX notes check (issue #228): the SHA-256 of each copy of each
// note of a chart read run by run, 0 the first time a file is read (then it
// is known by its own bytes, in the chart cache's ghx-checked.txt), 1 every
// time, 2 never (every other check still made).
void setGhxCheckMode(int mode);
// While a chart is read run by run (on any thread): how far, and whether its
// notes' hashes are checked. False when none is being read.
bool ghxListedProgress(double& fraction, bool& checking);

}  // namespace gh
