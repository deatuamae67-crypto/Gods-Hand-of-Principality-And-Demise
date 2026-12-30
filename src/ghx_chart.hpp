// Pulseforge Rewrite. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

// .ghx (issue #114): the engine's own chart format, GHX from the GHX
// repository (third_party/ghx, docs in its UPSTREAM.md and docs/wiki/GHX.md).
// A Psych chart's JSON without its notes, then every note of the chart as a
// record of its own - one record, one note: nothing in the file counts for
// more than the one note it is.
//
// Reading: up to 10 million notes, every record one gameplay note (resident,
// every build); a full build plays bigger charts page by page in Freeplay;
// and a chart that lists long runs of the same note (a count chart's cells
// listed note by note, issue #124 - trillions of notes) is read run by run,
// each block checked, each run one note counting all of its records
// (ghx_listed.cpp), in every build.
//
// Writing: a chart whose notes are each one note goes through the full
// build's verified writer (staged, written, read back and compared before it
// replaces anything). A chart with notes counting more (stacks, a count
// chart's cells) is written with each of them listed as a record of its own
// (2.9.0: no file the game writes keeps notes counting for more) - past a
// billion notes as revision 3, whose paged directory finds any number of
// blocks (writeOwnChart).
#pragma once
#include "chart_stream.hpp"
#include <algorithm>
#include <atomic>

namespace gh {
#ifdef GH_ENABLE_GHX
void exportWrSnapshot(const std::string& path, const std::string& lines, size_t expected);
#endif
constexpr const char* kGhxExt=".ghx";
// The most notes a .ghx is written with by writeGhx (each a record): a
// billion. Past that, written only when asked to list them all (writeOwnChart).
constexpr uint64_t kGhxMaxNotes=1000000000ull;
constexpr const char* kGhxStopped="stopped: nothing was saved";
// For the tests: where "past a billion" starts (0: a billion again).
void setGhxListedPast(uint64_t);
uint64_t ghxListedPast();
// The most notes any .ghx lists, each a record (2.9.1: no count of its own
// stops it, past 2^64 too): a file of 8 EiB, the most a file can be, of
// blocks of 8 MiB each holding one short record again and again - about
// 2.8 x 10^22.
const Count& ghxMostListed();
enum class GhxExportPhase { preparing, hashing, writing, verifying, publishing, complete, packing };  // packing: into a .ghx.zst (2.9.1), written/total in bytes
// How far the .ghx (or any chart) being written on a thread is, for a screen
// to show while a worker writes it, and a switch that stops the writing (no
// file is made, the one there stays).
struct GhxProgress {
    std::atomic<uint64_t> written{0},total{0};
    std::atomic<bool> cancel{false};
    std::atomic<GhxExportPhase> phase{GhxExportPhase::preparing};
    uintmax_t minFreeBytes=1u<<20; // Configure before starting the worker.
    double fraction() const {const auto t=total.load();return t?std::min(1.0,double(written.load())/double(t)):0.0;}
};
std::string ghxProgressText(const GhxProgress&);
// The chart writes of the calling thread report to p from now on (nullptr: to none).
void setGhxProgress(GhxProgress*);
// The game's other writers report to it as well (2.9.0: .ghc, .ghb, .ghn,
// .thr and iutk .bin list every note, billions of them too): the notes they
// will write, then each part as it is written - false once a stop is asked
// for (the writer then stops, and no file is made).
void ghxProgressStart(uint64_t total);
bool ghxProgressWritten(uint64_t notes);
// A GHX chart by its name: .ghx (.ghxs in full builds) or <chart>.ghx.zst,
// one packed with Zstandard and read where it is (zst_file.hpp).
bool hasGhxExtension(const std::string&);
// What the game writes a .ghx to: never a .zst (a packed chart is read, not
// written over; saving it makes a .ghx).
bool isWritableGhxName(const std::string&);
bool isGhxChart(const std::string&);
// The loose-audio loader uses resident playback even in full builds.
bool isResidentGhxAutoChart(const std::string&);
// A .ghx of any size marked "autochart" (AutoChart's): written only as a
// .ghx or .ghac, marked as it is.
bool isGhxAutoChart(const std::string&);
// The notes a .ghx says it lists (0 when this build does not read it).
uint64_t ghxDeclaredNotes(const std::string& path);
// A .ghx packed into x.ghx.zst as it is, byte for byte (2.9.1), how far it
// is on the thread's GhxProgress (phase packing; its stop stops it, err
// kGhxStopped, nothing written).
bool packGhxFile(const std::string& in,const std::string& out,std::string& err);
ChartPeek peekGhxChart(const std::string&);
bool loadGhxChart(const std::string&,const std::string&,Chart&,std::string&,bool extraKeys=true);
// The chart as reading its JSON gives it (chart_stream.hpp). Up to 10 million
// notes each record is a note of its own (preserveIndividualNotes); past that
// each run of the same record is one note counting all of it (listed).
// autoChart: the chart says it was made by AutoChart ("autochart": true).
bool readGhxChart(const std::string&,std::string&,StreamedNotes&,std::string&,bool* autoChart=nullptr,bool* listed=nullptr);
bool readGhxChartJson(const std::string&,std::string&);
struct GhxWriteStats {
    uint64_t notes=0,blocks=0,bytes=0,leftOut=0,eventsMoved=0;
    // Notes of the chart's JSON with fields past those GHX's gameplay reads
    // (time, data, length and a type, alt flag or null): written with those
    // alone, as the game plays them - a .ghx's reader takes no other field.
    uint64_t fieldsLeftOut=0;
    bool countedOnce=false;
    bool listed=false;       // past a billion notes, every one listed (revision 3, issue #124)
    bool tooBig=false;       // past a billion: listed, more than the disk holds or a file can be (8 EiB)
    uint64_t estimate=0;     // past a billion: about the bytes listing them all takes
    bool asGhc=false;        // written as .ghc (writeOwnGhc: asked for)
    std::string whyGhc;
    std::string whyTooBig;   // tooBig: why (the .ghx's size against the disk's free space, or past 8 EiB)
    Count total;             // what the chart counted before
};
// Every note of the chart counted (each stack, each count chart's cell, by
// what it stands for).
Count streamedTotal(const StreamedNotes&);
// Exact direct JSON import; unlike the ordinary engine's numeric chart
// representation, this preserves source tokens. No implicit legacy migration.
bool writeExplicitJsonGhx(const std::string&,const std::string&,std::string&,GhxWriteStats* = nullptr);
// A chart read as chart_stream.hpp reads one, every note a record of its own:
// unit notes through the verified writer (full builds), notes counting more
// listed one by one (2.9.0). Past ghxListedPast() notes it is refused
// (writeOwnChart lists any number). countEachOnce (writing each stack once)
// is refused: no file the game writes leaves notes out.
bool writeGhx(const std::string&,const std::string&,const StreamedNotes&,std::string&,GhxWriteStats* = nullptr,bool countEachOnce=false);
bool writeChartAsGhx(const std::string&,const Chart&,std::string&,GhxWriteStats* = nullptr,bool countEachOnce=false);
// What the game saves as its own chart (issue #120): the .ghx at `path`,
// every note listed - past a billion notes too (issue #124), whatever its
// size, revision 3, any number of notes (2.9.1: past 2^64 too). When that
// cannot be - more than the disk holds, or than a file can be (8 EiB)
// (stats->tooBig, whyTooBig) - nothing is written. `saved`: the file written
// (`path`).
bool writeOwnChart(const std::string&,const std::string&,const StreamedNotes&,std::string&,std::string&,GhxWriteStats* = nullptr);
bool writeChartAsOwn(const std::string&,const Chart&,std::string&,std::string&,GhxWriteStats* = nullptr);
// The game's old .ghc, asked for (Save as .ghc, issue #122): every note
// listed, as each format the game writes lists them (2.9.0), up to 2^32 - 1
// of them - past that, false (.ghx lists any number). stats: asGhc, total, bytes.
bool writeOwnGhc(const std::string&,const std::string&,const StreamedNotes&,std::string&,GhxWriteStats* = nullptr);
bool writeChartAsOwnGhc(const std::string&,const Chart&,std::string&,GhxWriteStats* = nullptr);
// What writeOwnChart will make of a chart: its total, whether it counts more
// than a billion notes (every one listed all the same, issue #124), whether
// it cannot be listed (more than the disk holds listed, or than a file can
// be; whyTooBig says which: nothing is written), and the .ghx's size (about)
// when listed.
struct OwnChartPlan {
    Count total;
    bool pastBillion=false,asGhc=false,tooBig=false;
    uint64_t estimate=0;     // bytes, past a billion
    size_t blockTarget=0;    // the blocks' size, past a billion
    std::string whyGhc,whyTooBig;
};
OwnChartPlan planOwnChart(const std::string&,const StreamedNotes&);
std::string ghcBeside(const std::string&);
// A file's size for a message: "11.0 GB" (powers of 1000).
std::string ghxBytesText(uint64_t);
// God's Hand's formats of before (.ghc, .ghb, .ghn and AutoChart's .ghac),
// by what the file holds: read and played as they are, and written again,
// every note listed (2.9.0).
bool isLegacyOwnChart(const std::string&);
// The compatibility entry point: a chart of before as .ghx, every note
// listed (writeOwnChart).
bool convertLegacyToGhx(const std::string&,std::string&,std::string&,GhxWriteStats* = nullptr,bool countEachOnce=false);
}
