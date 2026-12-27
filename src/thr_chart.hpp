// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

// The threadripper engine's charts (.thr), as threadripper writes them now
// (issue #36; God's Hand's earlier .thr, strand's layout, still read). A zip
// archive (zip64 too), its entries stored, deflated, or packed with
// Zstandard or LZMA, holding:
//   <song>-metadata.json  the song's fields ("song": song, bpm, speed,
//       format...) and "tbl" (format 1): "parts", each with its prefix,
//       keyCount, note types (null for the plain note), notesPerFile,
//       noteFiles, noteCount, extras, exactLengths - a bundle's later charts
//       ("x.thr#2") with their own "song" and "events";
//   <song>-events.json    the first chart's events ({"song": {"events": [...]}});
//   notes/<prefix>sections.bin, notes/<prefix>notes-00000.bin, -00001...,
//   and when needed notes/<prefix>lengths.bin and notes/<prefix>extras.bin.
// Each .bin: a 32-byte header - u32 magic ("TBLS" sections, "TBLN" notes,
// "TBLL" lengths, "TBLX" extras), u16 version, u16 record size, f64 records,
// f64 the first record's number, u32 flags (1: filtered, 2: in time order).
// A section is 40 bytes: f64 the number of its first note; u32 at 8 and at
// 32, its notes' low and high 32 bits; u32 at 12, flags - Psych's
// mustHitSection (1), changeBPM (2), altAnim (4), gfSection (8), each with
// a bit saying the section has it (16, 32, 64, 128), and 256 / 512 when it
// has sectionBeats (f64 at 16) / bpm (f64 at 24). The tempo is worked out
// from them as Psych does. (strand's layout: f64 at 0 the section's time,
// the BPM at 16.) A note is 16 bytes: f64 time (ms), f32 sustain length, u16
// noteData, u16 type (an index into the part's types). lengths.bin: holds a
// float cannot keep, as f64 note number and f64 length; extras.bin: notes
// too big for a record, Haxe-serialized [[section, [time, lane, length,
// type...]], ...].
// Filtered: by blocks of 65536 records, byte k of every record together (byte
// planes), the records' first 8 bytes as 64-bit differences from the one
// before - what makes a long run of notes pack small.
// noteData as Psych: under keyCount is the side of the section's mustHit,
// or - "psych_v1" charts - the player's.
#pragma once

#include <string>
#include <vector>

#include "chart.hpp"

namespace gh {

constexpr const char* kThrExt = ".thr";
// ADR Engine's packed chart (.adr): the same layout, its files' magics
// "ADRN", "ADRS", "ADRL" for "TBLN"..., its metadata under "adr" (with
// "sectionDefaults" and "sectionExtras" for the sections' other fields).
// Read with the .thr and Table Engine's .tbl, and written as threadripper's
// .thr is (every note a record).
constexpr const char* kAdrExt = ".adr";

// A name a .thr-layout bundle has: .thr, .adr or .tbl (any case), or one of
// them packed whole with Zstandard (x.thr.zst, issue #246: read where it is,
// as a .ghx.zst; written as the .thr, then packed).
bool thrBundleName(const std::string& name);
bool thrPackedName(const std::string& name);  // x.thr.zst, x.adr.zst, x.tbl.zst
constexpr const char* kThrZstExt = ".thr.zst";
bool isThrChart(const std::string& path);  // a zip archive named so (or x.thr#2: a bundle's second chart)
// "x.thr#2" (x.adr#2...): the second chart of a bundle (part 1); a plain x.thr is part 0.
bool thrChartPath(const std::string& path, std::string& file, int& part);
bool loadThrChart(const std::string& path, Chart& out, std::string& err);
// The names of the charts a .thr holds (a bundle holds several; "" when
// unnamed); empty when it is not one.
std::vector<std::string> thrPartNames(const std::string& path);
// The chart as .thr (deflated, filtered), as threadripper reads it: every
// note a record of its own - a stack, a count chart's cell, as that many
// records (2.9.0: no file the game writes keeps notes counting for more) -
// up to 2^53 (its files number them in 64-bit floating point). Reading one,
// records of the same note in a row are one note counting all of them.
bool writeThrChart(const std::string& path, const Chart& chart, std::string& err);
// zlib's crc32_combine: the CRC-32 of A then B from A's, B's and B's length.
uint32_t crc32Combine(uint32_t crc1, uint32_t crc2, uint64_t len2);

}  // namespace gh
