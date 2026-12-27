// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

// ADR Engine's charts (Andre's ADR Engine, a Psych Engine fork), read and
// written by code of the game's own. Told apart by their first bytes:
//   FNFEBIN1 to FNFEBIN5 (.bin, and .bin.zst: the same packed with
//       Zstandard): the Rust Editor's binary chart, big-endian - the song's
//       fields, then its sections (length in steps, mustHitSection, notes
//       as f64 time, i32 lane, f64 hold: lanes 0 to keys - 1 the
//       opponent's, the rest the player's, whatever the section says) and,
//       from FNFEBIN4, compact patterns: a number of notes a lane spread
//       over rows of a section, read as notes counting for more - all of
//       them, as many as the file says (ADR Engine plays at most 100,000 a
//       lane and 50 million in all; the game has no such top).
//   .adrc: a zip of Stuff.json (the song), Sections.json and Notes.json
//       (notes and patterns as JSON, the lanes as FNFEBIN's);
//   .adrcbin: "ADRCBIN1", a JSON header, then an FNFEBIN5 (packed with
//       Zstandard or as it is);
//   .adrcx: "ADRCX001" and a table of chunks (META, SECT, NOTE), each
//       packed with Zstandard, NOTE an FNFEBIN5;
//   .adrcbinf: "ADRCBINF", the ADRC Chart Bin Format - a Psych chart's JSON
//       without its notes, then every note a record of its own (its time
//       and lane as differences from the note before, its hold),
//       arithmetic-coded, then a CRC-32 of it all.
// ADR Engine's packed chart, .adr, is threadripper's .thr layout: thr_chart.
#pragma once

#include <string>
#include <string_view>

#include "chart.hpp"

namespace gh {

constexpr const char* kAdrcBinFExt = ".adrcbinf";

enum class AdrChartKind { None = 0, FnfBin, Adrc, AdrcBin, AdrcX, AdrcBinF };

// A name only these have: .adrc, .adrcbin, .adrcx, .adrcbinf, .bin.zst (any
// case). A plain .bin is a count chart's name too (count_charts).
bool adrChartName(const std::string& name);
// What `head` (a file's first 16 bytes or more) and the file's name say it
// is; a .bin.zst is looked into (what it unpacks to begins so).
AdrChartKind adrChartKindOf(const std::string& path, std::string_view head);
AdrChartKind adrChartKind(const std::string& path);
// Reads one into `out` (finalized). False with `err` set when it is not
// one, is cut short or does not add up (its CRC-32, its note counts).
bool loadAdrChart(const std::string& path, Chart& out, std::string& err);

// The chart as .adrcbinf, as ADR Engine reads it: every note a record of its
// own - a stack, a count chart's cell, as that many records (2.9.0: no file
// the game writes keeps notes counting for more) - up to 2^53 - 1 (ADR
// counts them in 64-bit floating point). Times and holds kept to the ninth
// decimal place of a millisecond (fewer for a chart past 37 minutes).
bool writeAdrcBinF(const std::string& path, const Chart& chart, std::string& err);

// The chart as the Rust Editor's binary chart (issue #238), every note a
// record of its own (a stack, a count chart's cell as that many; no
// patterns): FNFEBIN3 as it is (a .bin), or packed, FNFEBIN4 with no
// patterns packed with Zstandard (a .bin.zst: the engine reads it where it
// is, any zstd reader unpacks it). Lanes 0 to keys - 1 the opponent's, the
// rest the player's; one tempo, the chart's first (each section's length
// in its steps); no note types or events (FNFEBIN has none).
bool writeFnfBin(const std::string& path, const Chart& chart, bool packed, std::string& err);

}  // namespace gh
