// Pulseforge Rewrite. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

#include "count_charts.hpp"
#include "vfs.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <deque>
#include <filesystem>
#include <future>
#include <memory>
#include <thread>
#include <vector>

#include "adr_chart.hpp"
#include "bigit_chart.hpp"
#include "chart_binary.hpp"
#include "chart_midi.hpp"
#include "thr_chart.hpp"
#include "zst_file.hpp"
#include "chart_stream.hpp"
#include "common.hpp"
#include "flp_import.hpp"
#include "flp_song.hpp"
#include "ghx_split.hpp"
#include "ghx_chart.hpp"
#include "ghx_physical.hpp"
#include "json.hpp"
#include "json_merge.hpp"
#include "keys.hpp"
#include "miniz.h"

namespace gh {

namespace {

// A file read in order through a buffer, with its size known.
class InFile {
public:
    explicit InFile(const std::string& path) : f_(std::fopen(vfs::openable(path).c_str(), "rb")) {
        if (!f_) return;
        std::fseek(f_, 0, SEEK_END);
        const long long n = tell64(f_);
        size_ = n > 0 ? uint64_t(n) : 0;
        std::fseek(f_, 0, SEEK_SET);
    }
    ~InFile() {
        if (f_) std::fclose(f_);
    }
    InFile(const InFile&) = delete;
    InFile& operator=(const InFile&) = delete;
    bool ok() const { return f_ != nullptr; }
    uint64_t size() const { return size_; }
    bool read(void* dst, size_t n) { return n == 0 || std::fread(dst, 1, n, f_) == n; }
    bool seek(uint64_t off) { return seek64(f_, (long long)off) == 0; }

private:
    static long long tell64(FILE* f) {
#if defined(_WIN32)
        return _ftelli64(f);
#else
        return (long long)ftello(f);
#endif
    }
    static int seek64(FILE* f, long long off) {
#if defined(_WIN32)
        return _fseeki64(f, off, SEEK_SET);
#else
        return fseeko(f, off_t(off), SEEK_SET);
#endif
    }
    FILE* f_ = nullptr;
    uint64_t size_ = 0;
};

uint32_t le32(const unsigned char* p) { return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24; }
uint64_t le64(const unsigned char* p) { return uint64_t(le32(p)) | uint64_t(le32(p + 4)) << 32; }

// ---------------------------------------------------------------- iutk ----
//
// FNC1, the iutk engine's chart (its ChartBinary.hx reads it, convert-chart.c
// writes it):
//   "FNC1", version (u8)
//   v2: u32 notes; i32 time[notes] (ms); u8 lane[notes]            one note each
//   v3: u32 cells, u64 total; i32 time[cells]; u8 lane[cells]; u64 count[cells]
//   v4: varints - cells, groups (distinct times), total, first time
//       (time + 2^31), the byte lengths of streams D, M and C - then their
//       CRC-32s (u32 each), then the streams. A group is one time: D holds
//       the gap to the previous one minus 1, M which of the 8 lanes have
//       notes (a bit each), C each of those lanes' count minus 1. Every
//       stream is a run of items: a varint header n, odd = one value
//       repeated (n >> 1) + 2 times, even = (n >> 1) + 1 values; M's values
//       are bytes, D's and C's varints.
// Lanes 0-3 are the opponent's, 4-7 the player's (left, down, up, right).
constexpr int kIutkLanes = 8;

void addCell(Chart& out, int32_t timeMs, int lane, const Count& count) {
    Note n;
    n.time = double(timeMs);
    n.lane = uint16_t(lane & 3);
    n.side = lane >= 4 ? 1 : 0;
    out.setCount(n, count);
    out.notes.push_back(n);
    if (count > Count(1)) out.compressedSpam = true;  // a cell counting more than itself (issue #51)
}

bool readFnc1V2(InFile& f, Chart& out, std::string& err) {
    unsigned char h[4];
    if (!f.read(h, 4)) { err = "iutk chart: cut short"; return false; }
    const uint32_t notes = le32(h);
    if (notes > 0x7FFFFFFFu || 9 + uint64_t(notes) * 5 > f.size()) { err = "iutk chart: cut short (notes)"; return false; }
    std::vector<unsigned char> times(size_t(notes) * 4), lanes(notes);
    if (!f.read(times.data(), times.size()) || !f.read(lanes.data(), lanes.size())) { err = "iutk chart: cut short"; return false; }
    out.notes.reserve(notes);
    for (uint32_t i = 0; i < notes; ++i) {
        if (lanes[i] >= kIutkLanes) { err = "iutk chart: lane " + std::to_string(lanes[i]) + " out of range"; return false; }
        addCell(out, int32_t(le32(&times[size_t(i) * 4])), lanes[i], Count(1));
    }
    out.rawNoteCount = Count(notes);
    return true;
}

void foldIfLarge(Chart& c, size_t& foldedAt);

bool readFnc1V3(InFile& f, Chart& out, std::string& err, bool v5=false) {
    unsigned char h[12];
    if (!f.read(h, 12)) { err = "iutk chart: cut short"; return false; }
    const uint32_t cells = le32(h);
    const uint64_t declared = le64(h + 4);
    const uint64_t base = v5 ? 29 : 17;
    if (v5) {
        // #294: only the single-page variant verified with the provided V5.bin.
        unsigned char ext[12], tail[16];
        if (!f.read(ext,12) || le64(ext)!=0 || le32(ext+8)!=1 ||
            f.size()!=base+uint64_t(cells)*13+16 || !f.seek(f.size()-16) ||
            !f.read(tail,16) || le64(tail) || le64(tail+8)) {
            err="Unsupported IUTK v5 layout"; return false;
        }
    }
    if (cells > 0x7FFFFFFFu || base + uint64_t(cells) * 13 > f.size()) { err = "iutk chart: cut short (cells)"; return false; }
    // In parts (a chart of a cell a note can be gigabytes): each column's
    // cells of the part; cells of one time and lane in a row are one note
    // counting all of them, as finalize stacks them.
    constexpr uint32_t kPart = 1u << 20;
    std::vector<unsigned char> times, lanes, counts;
    uint64_t sum = 0;
    size_t foldedAt = 0;
    int32_t runT = 0;
    int runLane = -1;
    Count run;
    auto flushRun = [&] {
        if (runLane >= 0 && !run.isZero()) {
            Note n;
            n.time = double(runT);
            n.lane = uint16_t(runLane & 3);
            n.side = runLane >= 4 ? 1 : 0;
            out.setCount(n, run);
            out.notes.push_back(n);
        }
        runLane = -1;
        run = Count();
    };
    for (uint32_t at = 0; at < cells; at += kPart) {
        const uint32_t k = std::min(kPart, cells - at);
        times.resize(size_t(k) * 4);
        lanes.resize(k);
        counts.resize(size_t(k) * 8);
        if (!f.seek(base + uint64_t(at) * 4) || !f.read(times.data(), times.size()) || !f.seek(base + uint64_t(cells) * 4 + at) ||
            !f.read(lanes.data(), lanes.size()) || !f.seek(base + uint64_t(cells) * 5 + uint64_t(at) * 8) ||
            !f.read(counts.data(), counts.size())) {
            err = "iutk chart: cut short";
            return false;
        }
        for (uint32_t i = 0; i < k; ++i) {
            if (lanes[i] >= kIutkLanes) { err = "iutk chart: lane " + std::to_string(lanes[i]) + " out of range"; return false; }
            const uint64_t c = le64(&counts[size_t(i) * 8]);
            if (sum + c < sum) { err = "iutk chart: its notes add up past 64 bits"; return false; }
            sum += c;
            if (!c) continue;
            if (c > 1) out.compressedSpam = true;  // a cell counting more than itself (issue #51)
            const int32_t t = int32_t(le32(&times[size_t(i) * 4]));
            if (lanes[i] == runLane && t == runT) {
                run += Count(c);
            } else {
                flushRun();
                runT = t;
                runLane = lanes[i];
                run = Count(c);
            }
        }
        foldIfLarge(out, foldedAt);
    }
    flushRun();
    if (sum != declared) {
        err = "iutk chart: it says " + std::to_string(declared) + " notes but its cells hold " + std::to_string(sum);
        return false;
    }
    out.rawNoteCount = Count(sum);
    return true;
}

// One of version 4's streams: its bytes (checked against their CRC-32 at the
// end), read as run-length items.
struct V4Stream {
    const unsigned char* p = nullptr;
    const unsigned char* end = nullptr;
    const unsigned char* begin = nullptr;
    bool rawBytes = false;  // M: values are single bytes
    uint64_t remaining = 0, rep = 0;
    bool repeating = false;
    bool bad = false;

    uint64_t varint() {
        uint64_t v = 0;
        for (int s = 0;; s += 7) {
            if (p >= end || s > 63) { bad = true; return 0; }
            const unsigned char b = *p++;
            if (s == 63 && b > 1) { bad = true; return 0; }
            v |= uint64_t(b & 0x7F) << s;
            if (!(b & 0x80)) return v;
        }
    }
    uint64_t value() {
        if (!rawBytes) return varint();
        if (p >= end) { bad = true; return 0; }
        return *p++;
    }
    uint64_t item() {
        if (remaining == 0) {
            const uint64_t h = varint();
            if (bad || h > 0x7FFFFFFFu) { bad = true; return 0; }
            if (h & 1) {
                remaining = (h >> 1) + 2;
                repeating = true;
                rep = value();
            } else {
                remaining = (h >> 1) + 1;
                repeating = false;
            }
        }
        --remaining;
        return repeating ? rep : value();
    }
    bool finished(uint32_t crc) const {
        return !bad && p == end && remaining == 0 && uint32_t(mz_crc32(MZ_CRC32_INIT, begin, size_t(end - begin))) == crc;
    }
};

void emitFnc1(PhysicalGhx& sink, int32_t time, int lane) {
    if (sink.seen) sink.out << ',';
    sink.note();
    sink.out << '[' << time << ',' << lane << ",0]";
}

bool readFnc1V4(InFile& f, Chart& out, std::string& err, PhysicalGhx* sink = nullptr) {
    // The header's varints: read from the start of the file's rest.
    const uint64_t rest = f.size() - 5;
    std::vector<unsigned char> data(size_t(std::min<uint64_t>(rest, 128)));
    if (!f.read(data.data(), data.size())) { err = "iutk chart: cut short"; return false; }
    V4Stream h;
    h.p = h.begin = data.data();
    h.end = data.data() + data.size();
    const uint64_t cells = h.varint(), groups = h.varint(), declared = h.varint(), first = h.varint();
    const uint64_t lenD = h.varint(), lenM = h.varint(), lenC = h.varint();
    if (h.bad || h.end - h.p < 12) { err = "iutk chart: bad header"; return false; }
    const uint32_t crcD = le32(h.p), crcM = le32(h.p + 4), crcC = le32(h.p + 8);
    const uint64_t bodyStart = 5 + uint64_t(h.p - data.data()) + 12;
    if (cells > 0x7FFFFFFFu || groups > 0x7FFFFFFFu || first > 0xFFFFFFFFu || lenD > 0x7FFFFFFFu || lenM > 0x7FFFFFFFu ||
        lenC > 0x7FFFFFFFu) {
        err = "iutk chart: header out of range";
        return false;
    }
    if (bodyStart + lenD + lenM + lenC != f.size()) { err = "iutk chart: its streams and its size do not match"; return false; }
    if (groups > cells || (groups == 0) != (cells == 0) || cells > groups * kIutkLanes) {
        err = "iutk chart: cell and group counts do not agree";
        return false;
    }
    if (sink) {
        if (declared != cells) { err = "FNC1 v4 has counted cells"; return false; }
        sink->begin(cells);
    }
    if (lenD + lenM + lenC > SIZE_MAX) { err = "FNC1 body exceeds address space"; return false; }
    std::vector<unsigned char> body(size_t(lenD + lenM + lenC));
    if (!f.seek(bodyStart) || !f.read(body.data(), body.size())) { err = "iutk chart: cut short"; return false; }
    V4Stream d, m, c;
    d.p = d.begin = body.data();
    d.end = m.p = m.begin = d.p + lenD;
    m.end = c.p = c.begin = m.p + lenM;
    c.end = c.p + lenC;
    m.rawBytes = true;
    if (!sink) out.notes.reserve(size_t(cells));
    uint64_t time = first, sum = 0, made = 0;
    for (uint64_t g = 0; g < groups; ++g) {
        if (g > 0) {
            const uint64_t gap = d.item();
            if (d.bad || gap > 0xFFFFFFFFu || (time += gap + 1) > 0xFFFFFFFFu) { err = "iutk chart: bad time"; return false; }
        }
        const uint64_t mask = m.item();
        if (m.bad || mask < 1 || mask > 255) { err = "iutk chart: bad lane mask"; return false; }
        const int32_t pos = int32_t(int64_t(time) - 2147483648LL);
        for (int lane = 0; lane < kIutkLanes; ++lane) {
            if (!((mask >> lane) & 1)) continue;
            if (made >= cells) { err = "iutk chart: more cells than it says"; return false; }
            const uint64_t k = c.item();
            if (c.bad || k == UINT64_MAX || sum + (k + 1) < sum) { err = "iutk chart: its notes add up past 64 bits"; return false; }
            sum += k + 1;
            if (sink) {
                if (k) { err = "FNC1 v4 requires one note per cell"; return false; }
                emitFnc1(*sink, pos, lane);
            } else addCell(out, pos, lane, Count(k + 1));
            ++made;
        }
    }
    if (made != cells) { err = "iutk chart: fewer cells than it says"; return false; }
    if (sum != declared) {
        err = "iutk chart: it says " + std::to_string(declared) + " notes but its cells hold " + std::to_string(sum);
        return false;
    }
    if (!d.finished(crcD) || !m.finished(crcM) || !c.finished(crcC)) { err = "iutk chart: damaged (checksums)"; return false; }
    out.rawNoteCount = Count(sum);
    return true;
}

#ifdef GH_ENABLE_GHX
// Read parallel columns in small windows. No resident chart, sorting, or
// coalescing of equal time/lane pairs. V4 reuses the CRC-checked stream parser.
bool stageFnc1Notes(const std::string& path, PhysicalGhx& sink, std::string& err) {
    InFile f(path);
    unsigned char head[5];
    if (!f.ok() || !f.read(head, 5) || std::memcmp(head,"FNC1",4) || head[4] < 2 || head[4] > 4) {
        err = "invalid FNC1 header"; return false;
    }
    sink.out << R"({"song":{"song":"","bpm":120,"keyCount":4,"notes":[{"mustHitSection":false,"sectionNotes":[)";
    if (head[4] == 4) {
        Chart unused;
        if (!readFnc1V4(f, unused, err, &sink)) return false;
    } else {
        const bool counts = head[4] == 3;
        const uint64_t header = counts ? 17 : 9;
        unsigned char h[12];
        if (!f.read(h, size_t(header-5))) { err = "short FNC1 header"; return false; }
        const uint64_t cells = le32(h);
        if (header + cells * (counts ? 13 : 5) != f.size() || (counts && le64(h+4) != cells)) {
            err = "FNC1 extent or individual note count mismatch"; return false;
        }
        sink.begin(cells);
        constexpr size_t batch = 8192;
        std::vector<unsigned char> times(4*batch), lanes(batch), values(counts ? 8*batch : 0);
        for (uint64_t first = 0; first < cells; first += batch) {
            const size_t n = size_t(std::min<uint64_t>(batch, cells-first));
            if (!f.seek(header+first*4) || !f.read(times.data(),4*n) ||
                !f.seek(header+4*cells+first) || !f.read(lanes.data(),n) ||
                (counts && (!f.seek(header+5*cells+first*8) || !f.read(values.data(),8*n)))) {
                err = "short FNC1 column"; return false;
            }
            for (size_t i = 0; i < n; ++i) {
                if (lanes[i] >= kIutkLanes || (counts && le64(values.data()+8*i) != 1)) {
                    err = "FNC1 requires a valid lane and one note per cell"; return false;
                }
                emitFnc1(sink, int32_t(le32(times.data()+4*i)), lanes[i]);
            }
        }
    }
    sink.out << "]}]}}";
    return true;
}

// Whether an FNC1's header says its cells count more notes than there are
// cells (versions 3 and 4): such a chart is listed note by note, not
// imported cell by cell.
bool fnc1CountedCells(const std::string& path) {
    InFile f(path);
    unsigned char h[17];
    if (!f.ok() || !f.read(h, 5) || std::memcmp(h, "FNC1", 4)) return false;
    if (h[4] == 3) return f.read(h + 5, 12) && le64(h + 9) != le32(h + 5);
    if (h[4] != 4) return false;
    unsigned char v[40];
    const size_t n = size_t(std::min<uint64_t>(f.size() - 5, sizeof v));
    if (!f.read(v, n)) return false;
    V4Stream s;
    s.p = s.begin = v;
    s.end = v + n;
    const uint64_t cells = s.varint();
    s.varint();
    const uint64_t declared = s.varint();
    return !s.bad && declared != cells;
}
#endif

bool loadFnc1(const std::string& path, Chart& out, std::string& err) {
    InFile f(path);
    unsigned char head[5];
    if (!f.ok() || !f.read(head, 5)) { err = "cannot read " + path; return false; }
    out = Chart();
    out.keys = 4;
    out.title = "";
    bool ok = false;
    switch (head[4]) {
        case 2: ok = readFnc1V2(f, out, err); break;
        case 5: ok = readFnc1V3(f, out, err, true); break;
        case 3: ok = readFnc1V3(f, out, err); break;
        case 4: ok = readFnc1V4(f, out, err); break;
        default: err = "iutk chart version " + std::to_string(head[4]) + " is not known"; return false;
    }
    if (!ok) return false;
    out.finalize(120);  // the iutk engine plays every chart at 120 BPM
    return true;
}

// ------------------------------------------------------------- shared ----

// A cursor over bytes in memory (the sections and chunks, once read).
struct Cur {
    const unsigned char* p = nullptr;
    const unsigned char* end = nullptr;
    bool ok = true;
    uint8_t u8() {
        if (p >= end) { ok = false; return 0; }
        return *p++;
    }
    uint32_t u32() {
        if (end - p < 4) { ok = false; p = end; return 0; }
        const uint32_t v = le32(p);
        p += 4;
        return v;
    }
    uint64_t u64() {
        const uint64_t lo = u32();
        return lo | uint64_t(u32()) << 32;
    }
    uint64_t var() {
        uint64_t v = 0;
        for (int s = 0;; s += 7) {
            if (p >= end || s > 63) { ok = false; return 0; }
            const unsigned char b = *p++;
            v |= uint64_t(b & 0x7F) << s;
            if (!(b & 0x80)) return v;
        }
    }
    int64_t zig() {
        const uint64_t v = var();
        return int64_t(v >> 1) ^ -int64_t(v & 1);
    }
};

void putVar(std::string& o, uint64_t v) {
    while (v >= 0x80) {
        o += char(v | 0x80);
        v >>= 7;
    }
    o += char(v);
}
void putZig(std::string& o, int64_t v) { putVar(o, (uint64_t(v) << 1) ^ uint64_t(v >> 63)); }
void put32(std::string& o, uint32_t v) {
    for (int i = 0; i < 4; ++i) o += char(v >> (8 * i));
}
void put64(std::string& o, uint64_t v) {
    put32(o, uint32_t(v));
    put32(o, uint32_t(v >> 32));
}
uint32_t crc32Of(const void* p, size_t n) { return uint32_t(mz_crc32(MZ_CRC32_INIT, static_cast<const unsigned char*>(p), n)); }

bool inflateTo(const unsigned char* src, size_t n, size_t rawSize, std::vector<unsigned char>& out) {
    out.resize(rawSize);
    mz_ulong m = mz_ulong(rawSize);
    return mz_uncompress(out.data(), &m, src, mz_ulong(n)) == MZ_OK && size_t(m) == rawSize;
}
std::string deflateOf(const std::string& raw, int level) {
    mz_ulong n = mz_compressBound(mz_ulong(raw.size()));
    std::string out(n, '\0');
    if (mz_compress2(reinterpret_cast<unsigned char*>(out.data()), &n, reinterpret_cast<const unsigned char*>(raw.data()),
                     mz_ulong(raw.size()), level) != MZ_OK)
        return std::string();
    out.resize(n);
    return out;
}

// Notes of the same lane within a millisecond become one note of all of them
// (Chart::finalize), so a chart expanding to more than this is folded as it
// goes: memory stays with the chart's cells, never with its note count.
constexpr size_t kFoldEvery = size_t(8) << 20;
void foldIfLarge(Chart& c, size_t& foldedAt) {
    if (c.notes.size() < kFoldEvery || c.notes.size() < 2 * foldedAt) return;
    const bool hadFocus = !c.focus.empty();  // the camera follows the whole chart, worked out at the end
    c.finalize(c.tempo.empty() ? 120 : c.tempo.front().bpm);
    if (!hadFocus) c.focus.clear();
    foldedAt = c.notes.size();
}

// A chart's notes listed (2.9.0: no file the game writes keeps notes
// counting for more): note i of the chart is start[i + 1] - start[i] notes
// in a row - a stack, a count chart's cell, as that many notes - each a
// note of its own.
struct ChartListing {
    const Chart* c = nullptr;
    std::vector<uint64_t> start;
    uint64_t total() const { return start.empty() ? 0 : start.back(); }
    size_t noteAt(uint64_t k) const {
        const size_t i = size_t(std::upper_bound(start.begin(), start.end(), k) - start.begin());
        return std::min(i ? i - 1 : 0, c->notes.size() - 1);
    }
    // The listing's notes [from, from + count), each counting one.
    void copy(uint64_t from, size_t count, Note* out) const {
        if (!count || c->notes.empty()) return;
        size_t i = noteAt(from);
        uint64_t left = start[i + 1] - from;
        for (size_t k = 0; k < count; ++k) {
            while (left == 0 && i + 1 < c->notes.size()) {
                ++i;
                left = start[i + 1] - start[i];
            }
            out[k] = c->notes[i];
            out[k].flags = uint8_t(out[k].flags & ~kFlagBigCount);
            out[k].setCount32(1);
            if (left) --left;
        }
    }
    static bool same(const Note& a, const Note& b) {
        return std::memcmp(&a.time, &b.time, sizeof a.time) == 0 && std::memcmp(&a.length, &b.length, sizeof a.length) == 0 &&
               a.lane == b.lane && a.side == b.side && a.kind == b.kind && (a.flags & ~kFlagBigCount) == (b.flags & ~kFlagBigCount) &&
               a.type == b.type;
    }
    // A note of the chart when the listing's notes [from, from + count) are
    // all that same note (spam listed: such blocks are the same block), else -1.
    int64_t uniform(uint64_t from, size_t count) const {
        if (!count || c->notes.empty()) return -1;
        const size_t i = noteAt(from), j = noteAt(from + count - 1);
        for (size_t k = i + 1; k <= j; ++k)
            if (!same(c->notes[k], c->notes[i])) return -1;
        return int64_t(i);
    }
};

// False (err says why) when the chart has more notes than `max`: `format`
// lists no more (.ghx lists any number). `keep`: the notes listed (all when null).
bool listChart(const Chart& c, ChartListing& out, uint64_t max, const char* format, std::string& err,
               bool (*keep)(const Note&) = nullptr) {
    out.c = &c;
    out.start.assign(c.notes.size() + 1, 0);
    uint64_t at = 0;
    for (size_t i = 0; i < c.notes.size(); ++i) {
        out.start[i] = at;
        const Note& n = c.notes[i];
        if (keep && !keep(n)) continue;
        uint64_t k = 0;
        bool fits = true;
        if (n.flags & kFlagBigCount) {
            const Count* big = n.count32() < c.bigCounts.size() ? &c.bigCounts[n.count32()] : nullptr;
            fits = !big || big->fits64();
            k = big ? (fits ? big->w[0] : 0) : 1;
        } else {
            k = std::max<uint32_t>(1, n.count32());
        }
        if (!fits || k > max - at) {  // at <= max all along
            err = std::string("this chart has ") + (c.playerNotes + c.opponentNotes).shown() + " notes: " + format + " lists at most " +
                  Count(max).grouped() + ", each a note of its own (no file is written with notes counting for more; .ghx lists any number)";
            out.start.clear();
            return false;
        }
        at += k;
    }
    out.start.back() = at;
    return true;
}

// Whether a file of about `bytes` fits beside `path` (with 1 GiB to spare);
// else err says so.
bool fitsOnDisk(const std::string& path, double bytes, const char* format, std::string& err) {
    std::error_code ec;
    const std::filesystem::path p(std::u8string(path.begin(), path.end()));
    const std::filesystem::path dir = p.parent_path();
    const std::filesystem::space_info sp = std::filesystem::space(dir.empty() ? std::filesystem::path(".") : dir, ec);
    if (ec || bytes + double(1u << 30) <= double(sp.available)) return true;
    err = std::string("listing every note, the ") + format + " would take about " + ghxBytesText(uint64_t(std::min(bytes, 1.8e19))) +
          " (" + ghxBytesText(sp.available) + " free)";
    return false;
}

// The cores packing a file's blocks at once.
size_t packWorkers() { return std::max(1u, std::min(std::thread::hardware_concurrency(), 16u)); }

// A file position past 2 GB as well.
bool seekTo(FILE* f, uint64_t off) {
#ifdef _WIN32
    return _fseeki64(f, (long long)off, SEEK_SET) == 0;
#else
    return fseeko(f, off_t(off), SEEK_SET) == 0;
#endif
}

// A file that could not be written: why, when it is the disk being full.
std::string writeFailText(const std::string& path) {
    std::error_code ec;
    const std::filesystem::path dir = std::filesystem::path(std::u8string(path.begin(), path.end())).parent_path();
    const std::filesystem::space_info sp = std::filesystem::space(dir.empty() ? std::filesystem::path(".") : dir, ec);
    if (!ec && sp.available < (uint64_t(64) << 20)) return "cannot write " + path + ": the disk is full";
    return "cannot write " + path;
}

void metaChart(const json::Document& d, const json::Value& r, Chart& out) {
    out.title = std::string(d.strOr(d.get(r, "title"), ""));
    out.difficulty = std::string(d.strOr(d.get(r, "difficulty"), ""));
    out.opponent = std::string(d.strOr(d.get(r, "opponent"), ""));
    out.player = std::string(d.strOr(d.get(r, "player"), ""));
    out.gf = std::string(d.strOr(d.get(r, "gf"), ""));
    out.stage = std::string(d.strOr(d.get(r, "stage"), ""));
    out.keys = std::clamp(int(json::Document::num(d.get(r, "keys"), 4)), 1, kMaxKeys);
    out.speed = json::Document::num(d.get(r, "speed"), 2.0);
    out.noteTypes.clear();
    if (const json::Value* nt = d.get(r, "noteTypes"))
        for (size_t i = 0; i < d.size(*nt); ++i) out.noteTypes.push_back(std::string(d.str(d.at(*nt, i))));
    if (out.noteTypes.empty()) out.noteTypes.push_back("");
    if (const json::Value* tp = d.get(r, "tempo"))
        for (size_t i = 0; i < d.size(*tp); ++i) {
            const json::Value& t = d.at(*tp, i);
            out.tempo.push_back({json::Document::num(d.get(t, "timeMs"), 0), json::Document::num(d.get(t, "bpm"), 120),
                                 json::Document::num(d.get(t, "beat"), 0)});
        }
    if (const json::Value* fo = d.get(r, "focus"))
        for (size_t i = 0; i < d.size(*fo); ++i) {
            const json::Value& t = d.at(*fo, i);
            out.focus.push_back({json::Document::num(d.get(t, "timeMs"), 0), uint8_t(json::Document::num(d.get(t, "side"), 0))});
        }
    if (const json::Value* se = d.get(r, "sections"))
        for (size_t i = 0; i < d.size(*se); ++i) {
            const json::Value& s = d.at(*se, i);
            out.sections.push_back({json::Document::num(d.get(s, "timeMs"), 0), json::Document::boolean(d.get(s, "mustHit"), true),
                                    json::Document::boolean(d.get(s, "gf"), false), json::Document::boolean(d.get(s, "alt"), false),
                                    json::Document::num(d.get(s, "beats"), 4), json::Document::num(d.get(s, "bpm"), 0), {}});
        }
}

// A .ghn's song keys (metaOf): the audio offset, the note skins and the
// song's other keys, each as the JSON text it was. (R-Slice's .raid meta has
// keys of its own, so only .ghn reads these.)
void metaSong(const json::Document& d, const json::Value& r, Chart& out) {
    const double off = json::Document::num(d.get(r, "offset"), 0.0);
    out.songOffsetMs = std::isfinite(off) ? std::clamp(off, -600000.0, 600000.0) : 0.0;
    out.arrowSkin = std::string(d.strOr(d.get(r, "arrowSkin"), ""));
    out.splashSkin = std::string(d.strOr(d.get(r, "splashSkin"), ""));
    out.disableNoteRGB = json::Document::boolean(d.get(r, "disableNoteRGB"), false);
    out.songExtras.clear();
    if (const json::Value* x = d.get(r, "songExtras"))
        for (size_t i = 0; i < d.size(*x); ++i) {
            const json::Value& kv = d.at(*x, i);
            if (d.size(kv) < 2) continue;
            std::string k(d.str(d.at(kv, 0))), v(d.str(d.at(kv, 1)));
            if (!k.empty() && !v.empty()) out.songExtras.emplace_back(std::move(k), std::move(v));
        }
}

// --------------------------------------------------------------- RAID ----
//
// R-Slice's .raid, read from what its files hold (raid.hpp tells the
// layout; the meaning of each op is worked out here):
//   header (128 bytes): "RAID", u32 version, u32 flags, u32 x2 reserved,
//     u64 events, u64 chunks, u64 patterns, u64 index offset, u64 index
//     size, u64 meta offset, u64 meta packed (0: as it is), u64 meta size,
//     u64 patterns offset/packed/size, u32 CRC-32 (of the header with these
//     four bytes 0) at 108.
//   index, 56 bytes a chunk: u64 first event, i64 first and last time (us),
//     u64 offset, u32 packed, u32 size, u32 events, u32 ops, u32 CRC-32 of
//     the raw payload, u32 flags (1: deflated).
//   meta: JSON + u32 CRC-32.  patterns: u32 count, per pattern u64 span
//     (us), u8 has-pitch, u32 length + that many bytes of ops; u32 CRC-32.
//   a chunk: u32 op count, the ops, u64 events.
//   ops: 0 notes at their own times (u32 n; zigzag first time, varint
//     steps; varint lengths; zigzag pitch + 1; varint lanes; varint side +
//     kind * 2 + flags * 4; varint types; varint stacks), 1 the same inside
//     a pattern, its times, pitches and lanes from where the pattern is put,
//     2 a pattern repeated (u32 id, u32 times, zigzag time, pitch and lane
//     moves) a span apart, 3 several patterns at once, each clipped to a
//     time range, 4 a pattern repeated a given stride apart.
namespace raidfmt {
constexpr size_t kHeader = 128, kIndexEntry = 56;
constexpr int kMaxDepth = 8;
constexpr uint64_t kMaxChunkEvents = uint64_t(1) << 22;
constexpr uint64_t kMaxEvents = uint64_t(400) << 20;  // what fits in memory as notes
constexpr int64_t kBound = int64_t(1) << 40;

struct Pattern {
    uint64_t spanUs = 0;
    bool hasPitch = false;
    size_t off = 0, len = 0;
};
struct Ctx {
    int64_t time = 0, pitch = 0, lane = 0;
    int64_t lo = INT64_MIN, hi = INT64_MAX;  // events outside are dropped (op 3)
};
struct Run {
    const std::vector<unsigned char>* blob = nullptr;
    const std::vector<Pattern>* pats = nullptr;
    Chart* out = nullptr;
    uint64_t produced = 0, limit = 0;
    int keys = 4;
};

bool ops(Cur& c, Run& run, const Pattern* pat, const Ctx& ctx, int depth, std::string& err);

bool literal(Cur& c, Run& run, bool relative, const Pattern* pat, const Ctx& ctx, std::string& err) {
    const uint32_t n = c.u32();
    if (!c.ok || n == 0 || n > (1u << 24)) { err = "bad literal"; return false; }
    std::vector<int64_t> t(n);
    int64_t at = relative ? ctx.time + int64_t(c.var()) : c.zig();
    t[0] = at;
    for (uint32_t k = 1; k < n; ++k) {
        const uint64_t d = c.var();
        if (d > uint64_t(kBound) * 1024) { err = "time out of range"; return false; }
        t[k] = (at += int64_t(d));
    }
    if (!c.ok || t[0] < 0) { err = "bad event time"; return false; }
    std::vector<uint32_t> len(n);
    for (auto& v : len) {
        const uint64_t x = c.var();
        if (x > 0xFFFFFFFFu) { err = "bad length"; return false; }
        v = uint32_t(x);
    }
    for (uint32_t k = 0; k < n; ++k) c.zig();  // pitch: notes have none in this game
    std::vector<int64_t> lane(n);
    for (auto& v : lane) {
        v = relative ? ctx.lane + c.zig() : int64_t(c.var());
        if (v < 0 || v > 255) { err = "lane out of range"; return false; }
    }
    std::vector<uint32_t> attr(n), type(n), stack(n);
    for (auto& v : attr) {
        const uint64_t x = c.var();
        if (x > 0x3FF) { err = "bad note attributes"; return false; }
        v = uint32_t(x);
    }
    for (auto& v : type) {
        const uint64_t x = c.var();
        if (x > 0xFFFF) { err = "bad note type"; return false; }
        v = uint32_t(x);
    }
    for (auto& v : stack) {
        const uint64_t x = c.var();
        if (x > 0xFFFF) { err = "bad stack"; return false; }
        v = uint32_t(x ? x : 1);
    }
    if (!c.ok) { err = "cut short"; return false; }
    (void)pat;
    for (uint32_t k = 0; k < n; ++k) {
        if (t[k] < ctx.lo || t[k] >= ctx.hi) continue;
        if (++run.produced > run.limit) { err = "a chunk holds more events than it says"; return false; }
        Note note;
        note.time = double(t[k]) / 1000.0;
        note.length = float(double(len[k]) / 1000.0);
        note.lane = uint16_t(lane[k]);
        note.side = uint8_t(attr[k] & 1);
        note.kind = (attr[k] >> 1 & 1) ? kMine : kNormal;
        note.flags = uint8_t((attr[k] >> 2) & 0xFF & ~kFlagBigCount);
        note.type = uint16_t(type[k]);
        note.setCount32(stack[k]);
        if (stack[k] > 1) run.out->compressedSpam = true;  // an event stacking more than itself (issue #51)
        run.keys = std::max(run.keys, int(lane[k]) + 1);
        run.out->notes.push_back(note);
    }
    return true;
}

bool instances(Cur& c, Run& run, const Ctx& ctx, int depth, bool burst, std::string& err) {
    const uint32_t id = c.u32(), reps = c.u32();
    const int64_t anchor = c.zig();
    c.zig();  // pitch move
    const int64_t laneMove = c.zig();
    const int64_t stride = burst ? c.zig() : 0;
    if (!c.ok || id >= run.pats->size()) { err = "bad pattern"; return false; }
    const Pattern& p = (*run.pats)[id];
    const int64_t unit = burst ? stride : int64_t(p.spanUs);
    if (unit < 0 || unit > kBound || anchor < -(int64_t(1) << 50) || anchor > (int64_t(1) << 50) || laneMove < -kBound ||
        laneMove > kBound || (unit && uint64_t(reps) > (uint64_t(1) << 50) / uint64_t(unit)) || reps > run.limit) {
        err = "pattern moved out of range";
        return false;
    }
    for (uint32_t r = 0; r < reps; ++r) {
        Ctx sub{ctx.time + anchor + int64_t(r) * unit, 0, ctx.lane + laneMove, ctx.lo, ctx.hi};
        Cur pc{run.blob->data() + p.off, run.blob->data() + p.off + p.len};
        if (!ops(pc, run, &p, sub, depth + 1, err)) return false;
    }
    return true;
}

bool ops(Cur& c, Run& run, const Pattern* pat, const Ctx& ctx, int depth, std::string& err) {
    if (depth > kMaxDepth) { err = "patterns nested too deep"; return false; }
    const uint32_t count = c.u32();
    if (!c.ok || count > (1u << 22)) { err = "bad op count"; return false; }
    for (uint32_t o = 0; o < count; ++o) {
        const uint8_t kind = c.u8();
        if (!c.ok) { err = "cut short"; return false; }
        bool ok = true;
        if (kind == 0 || kind == 1) {
            if (kind == 1 && !pat) { err = "a pattern's notes outside a pattern"; return false; }
            ok = literal(c, run, kind == 1, pat, ctx, err);
        } else if (kind == 2 || kind == 4) {
            ok = instances(c, run, ctx, depth, kind == 4, err);
        } else if (kind == 3) {
            const uint32_t n = c.u32();
            if (!c.ok || n == 0 || n > 4096) { err = "bad pattern group"; return false; }
            for (uint32_t i = 0; i < n && ok; ++i) {
                const uint32_t id = c.u32(), reps = c.u32();
                const int64_t anchor = c.zig();
                c.zig();
                const int64_t laneMove = c.zig(), lo = c.zig(), hi = c.zig();
                if (!c.ok || id >= run.pats->size() || lo > hi || laneMove < -kBound || laneMove > kBound) {
                    err = "bad pattern group";
                    return false;
                }
                const Pattern& p = (*run.pats)[id];
                if (p.spanUs > (uint64_t(1) << 50) || (p.spanUs && uint64_t(reps) > (uint64_t(1) << 50) / p.spanUs) ||
                    reps > run.limit) {
                    err = "pattern moved out of range";
                    return false;
                }
                for (uint32_t r = 0; r < reps && ok; ++r) {
                    Ctx sub{ctx.time + anchor + int64_t(r) * int64_t(p.spanUs), 0, ctx.lane + laneMove, lo, hi};
                    Cur pc{run.blob->data() + p.off, run.blob->data() + p.off + p.len};
                    ok = ops(pc, run, &p, sub, depth + 1, err);
                }
            }
        } else {
            err = "unknown op " + std::to_string(kind);
            return false;
        }
        if (!ok) return false;
    }
    return c.ok;
}

bool readSection(InFile& f, uint64_t off, uint64_t packed, uint64_t raw, std::vector<unsigned char>& out, std::string& err) {
    if (raw > (uint64_t(512) << 20) || packed > (uint64_t(512) << 20) || off > f.size() || (packed ? packed : raw) > f.size() - off) {
        err = "a section is out of the file";
        return false;
    }
    std::vector<unsigned char> stored(size_t(packed ? packed : raw));
    if (!f.seek(off) || !f.read(stored.data(), stored.size())) { err = "cut short"; return false; }
    if (!packed) {
        out.swap(stored);
        return true;
    }
    if (!inflateTo(stored.data(), stored.size(), size_t(raw), out)) { err = "a section does not unpack"; return false; }
    return true;
}
}  // namespace raidfmt

bool loadRaid(const std::string& path, Chart& out, std::string& err) {
    using namespace raidfmt;
    InFile f(path);
    unsigned char h[kHeader];
    if (!f.ok() || f.size() < kHeader || !f.read(h, kHeader)) { err = "cannot read " + path; return false; }
    Cur c{h + 4, h + kHeader};
    const uint32_t version = c.u32();
    c.u32();
    c.u32();
    c.u32();
    const uint64_t events = c.u64(), chunks = c.u64();
    c.u64();  // patterns: the section says
    const uint64_t indexOff = c.u64(), indexSize = c.u64();
    const uint64_t metaOff = c.u64(), metaPacked = c.u64(), metaRaw = c.u64();
    const uint64_t patOff = c.u64(), patPacked = c.u64(), patRaw = c.u64();
    const uint32_t crc = c.u32();
    unsigned char hz[kHeader];
    std::memcpy(hz, h, kHeader);
    std::memset(hz + 108, 0, 4);
    if (version < 1 || version > 2) { err = ".raid version " + std::to_string(version) + " is not known"; return false; }
    if (crc32Of(hz, kHeader) != crc) { err = ".raid: damaged header"; return false; }
    if (events > kMaxEvents) {
        err = ".raid: " + Count(events).grouped() + " events, more than this game holds as notes (" + Count(kMaxEvents).grouped() + ")";
        return false;
    }
    if (chunks > (uint64_t(1) << 32) || indexSize != chunks * kIndexEntry || indexOff > f.size() || indexSize > f.size() - indexOff) {
        err = ".raid: bad chunk index";
        return false;
    }
    out = Chart();
    // Meta: the chart's fields.
    std::vector<unsigned char> meta;
    if (metaRaw) {
        if (!readSection(f, metaOff, metaPacked, metaRaw, meta, err)) return false;
        if (meta.size() < 4 || crc32Of(meta.data(), meta.size() - 4) != le32(&meta[meta.size() - 4])) {
            err = ".raid: damaged meta";
            return false;
        }
        json::Document d;
        if (d.parse(std::string_view(reinterpret_cast<const char*>(meta.data()), meta.size() - 4))) metaChart(d, d.root(), out);
    }
    // Patterns.
    std::vector<unsigned char> blob;
    std::vector<Pattern> pats;
    if (patRaw) {
        if (!readSection(f, patOff, patPacked, patRaw, blob, err)) return false;
        if (blob.size() < 8 || crc32Of(blob.data(), blob.size() - 4) != le32(&blob[blob.size() - 4])) {
            err = ".raid: damaged patterns";
            return false;
        }
        Cur pc{blob.data(), blob.data() + blob.size() - 4};
        const uint32_t n = pc.u32();
        for (uint32_t i = 0; i < n && pc.ok; ++i) {
            Pattern p;
            p.spanUs = pc.u64();
            p.hasPitch = pc.u8() & 1;
            const uint32_t len = pc.u32();
            if (!pc.ok || len < 4 || len > size_t(pc.end - pc.p)) { err = ".raid: bad pattern"; return false; }
            p.off = size_t(pc.p - blob.data());
            p.len = len;
            pc.p += len;
            pats.push_back(p);
        }
        if (!pc.ok || pc.p != pc.end) { err = ".raid: bad patterns"; return false; }
    }
    // Chunks.
    std::vector<unsigned char> index;
    index.resize(size_t(indexSize));
    if (!f.seek(indexOff) || !f.read(index.data(), index.size())) { err = ".raid: cut short"; return false; }
    Run run;
    run.blob = &blob;
    run.pats = &pats;
    run.out = &out;
    run.keys = out.keys;
    uint64_t produced = 0;
    size_t foldedAt = 0;
    for (uint64_t i = 0; i < chunks; ++i) {
        Cur ic{&index[size_t(i * kIndexEntry)], &index[size_t(i * kIndexEntry)] + kIndexEntry};
        ic.u64();
        ic.u64();
        ic.u64();
        const uint64_t off = ic.u64();
        const uint32_t packed = ic.u32(), raw = ic.u32(), expanded = ic.u32();
        ic.u32();
        const uint32_t ccrc = ic.u32(), flags = ic.u32();
        if (expanded == 0 || expanded > kMaxChunkEvents) { err = ".raid: bad chunk"; return false; }
        std::vector<unsigned char> payload;
        if (!readSection(f, off, (flags & 1) ? packed : 0, raw, payload, err)) return false;
        if (payload.size() < 12 || crc32Of(payload.data(), payload.size()) != ccrc) { err = ".raid: damaged chunk"; return false; }
        Cur cc{payload.data(), payload.data() + payload.size()};
        run.produced = 0;
        run.limit = expanded;
        if (!ops(cc, run, nullptr, Ctx{}, 0, err)) { err = ".raid: " + err; return false; }
        if (cc.u64() != run.produced || !cc.ok || cc.p != cc.end || run.produced != expanded) {
            err = ".raid: a chunk's events do not add up";
            return false;
        }
        produced += run.produced;
        if (out.keys < run.keys) out.keys = std::min(run.keys, kMaxKeys);
        foldIfLarge(out, foldedAt);
    }
    if (produced != events) { err = ".raid: its events do not add up"; return false; }
    out.finalize(out.tempo.empty() ? 120 : out.tempo.front().bpm);
    out.rawNoteCount = out.playerNotes + out.opponentNotes;
    return true;
}

// ---------------------------------------------------------------- GHN ----
namespace ghnfmt {
constexpr size_t kHeader = 64;
constexpr size_t kBlockNotes = 65536;
constexpr uint64_t kMaxCells = uint64_t(400) << 20;  // notes held at once
constexpr int64_t kNsPerMs = 1000000;

int64_t toNs(double ms) { return int64_t(std::llround(ms * 1e6)); }

std::string esc(const std::string& s) {
    std::string o = "\"";
    for (char ch : s) {
        const unsigned char u = static_cast<unsigned char>(ch);
        if (ch == '"' || ch == '\\') o += '\\', o += ch;
        else if (ch == '\n') o += "\\n";
        else if (u < 0x20) {
            char b[8];
            std::snprintf(b, sizeof b, "\\u%04x", u);
            o += b;
        } else o += ch;
    }
    return o + "\"";
}
std::string num(double v) {
    char b[40];
    std::snprintf(b, sizeof b, "%.17g", v);
    return b;
}

std::string metaOf(const Chart& c, const Count* rawNotes = nullptr) {
    std::string j = "{\"ghn\":1,\"title\":" + esc(c.title) + ",\"difficulty\":" + esc(c.difficulty) + ",\"opponent\":" + esc(c.opponent) +
                    ",\"player\":" + esc(c.player) + ",\"gf\":" + esc(c.gf) + ",\"stage\":" + esc(c.stage) +
                    ",\"keys\":" + std::to_string(c.keys) + ",\"sideKeys\":[" + std::to_string(c.sideKeys[0]) + "," +
                    std::to_string(c.sideKeys[1]) + "],\"speed\":" + num(c.speed) + ",\"noteTypes\":[";
    for (size_t i = 0; i < c.noteTypes.size(); ++i) j += (i ? "," : "") + esc(c.noteTypes[i]);
    j += "],\"tempo\":[";
    for (size_t i = 0; i < c.tempo.size(); ++i)
        j += std::string(i ? "," : "") + "{\"timeMs\":" + num(c.tempo[i].timeMs) + ",\"bpm\":" + num(c.tempo[i].bpm) + "}";
    j += "],\"focus\":[";
    for (size_t i = 0; i < c.focus.size(); ++i)
        j += std::string(i ? "," : "") + "{\"timeMs\":" + num(c.focus[i].timeMs) + ",\"side\":" + std::to_string(c.focus[i].side) + "}";
    j += "],\"sections\":[";
    for (size_t i = 0; i < c.sections.size(); ++i) {
        const SectionInfo& s = c.sections[i];
        j += std::string(i ? "," : "") + "{\"timeMs\":" + num(s.timeMs) + ",\"mustHit\":" + (s.mustHit ? "true" : "false") +
             ",\"gf\":" + (s.gf ? "true" : "false") + ",\"alt\":" + (s.alt ? "true" : "false") + ",\"beats\":" + num(s.beats) +
             ",\"bpm\":" + num(s.bpm) + "}";
    }
    j += "],\"events\":[";
    for (size_t i = 0; i < c.events.size(); ++i) {
        const psych::ChartEvent& e = c.events[i];
        j += std::string(i ? "," : "") + "[" + num(e.timeMs) + "," + esc(e.name) + "," + esc(e.v1) + "," + esc(e.v2) + "]";
    }
    j += std::string("],\"autochart\":") + (c.autoCharted ? "true" : "false");
    // The song's audio offset, note skins and other keys (Psych 1.0's game
    // over, JS Engine's credits, God's Hand's script times...): each key's
    // JSON as text, so no value can spoil the rest of this.
    if (c.songOffsetMs != 0) j += ",\"offset\":" + num(c.songOffsetMs);
    if (!c.arrowSkin.empty()) j += ",\"arrowSkin\":" + esc(c.arrowSkin);
    if (!c.splashSkin.empty()) j += ",\"splashSkin\":" + esc(c.splashSkin);
    if (c.disableNoteRGB) j += ",\"disableNoteRGB\":true";
    if (!c.songExtras.empty()) {
        j += ",\"songExtras\":[";
        for (size_t i = 0; i < c.songExtras.size(); ++i)
            j += std::string(i ? "," : "") + "[" + esc(c.songExtras[i].first) + "," + esc(c.songExtras[i].second) + "]";
        j += "]";
    }
    j += ",\"playerNotes\":\"" + c.playerNotes.str() + "\",\"opponentNotes\":\"" + c.opponentNotes.str() + "\",\"rawNotes\":\"" +
         (rawNotes ? rawNotes->str() : c.rawNoteCount.isZero() ? (c.playerNotes + c.opponentNotes).str() : c.rawNoteCount.str()) + "\"}";
    return j;
}

// A note's columns, all but its time: two notes alike in these are the same
// note moved (what a repeat is made of).
// A note's count as the chart keeps it: in the note, or the index of a count
// the chart's table keeps once - so equal counts are equal here, with no copy.
struct Shape {
    uint64_t laneSide = 0, kindFlags = 0, type = 0, length = 0;
    uint32_t count = 1;
    bool big = false;
    bool operator==(const Shape& o) const {
        return laneSide == o.laneSide && kindFlags == o.kindFlags && type == o.type && length == o.length && count == o.count &&
               big == o.big;
    }
};
Shape shapeOf(const Chart& c, const Note& n) {
    (void)c;
    Shape s;
    s.laneSide = uint64_t(n.lane) << 1 | n.side;
    s.kindFlags = uint64_t(n.kind) | uint64_t(n.flags & ~kFlagBigCount) << 7;
    s.type = n.type;
    s.length = uint64_t(std::max<int64_t>(0, toNs(double(n.length))));
    s.big = (n.flags & kFlagBigCount) != 0;
    s.count = s.big ? n.count32() : std::max<uint32_t>(1, n.count32());
    return s;
}

// Version 3 (2.5.0): a note's count is notes listed one by one - the same
// note again, each one a note of the chart (issue #51) - laid out as version 2
// (a count of 0: the one before's). Versions 1 and 2 held count charts' cells
// (notes worth more than one: compressed spam) and are read as such. Since
// 2.9.0 every count written is 1: each note of the chart a note of its own.
std::string encodeBlock(const Chart& c, const Note* n, size_t cnt, int64_t first, uint32_t version) {
    std::string t, ls, kf, ty, ln, ct;
    int64_t prev = first;
    Shape before;  // version 2: the count of the note before (the first: 1)
    for (size_t i = 0; i < cnt; ++i) {
        const int64_t at = toNs(n[i].time);
        putZig(t, at - prev);
        prev = at;
        const Shape s = shapeOf(c, n[i]);
        putVar(ls, s.laneSide);
        putVar(kf, s.kindFlags);
        putVar(ty, s.type);
        putVar(ln, s.length);
        if (version >= 2) {
            if (s.count == before.count && s.big == before.big) ct += '\0';
            else if (s.big) c.bigCounts[s.count].appendVarint(ct);
            else putVar(ct, s.count);
            before = s;
        } else if (s.big) {
            (c.bigCounts[s.count] - Count(1)).appendVarint(ct);
        } else {
            putVar(ct, uint64_t(s.count) - 1);
        }
    }
    return t + ls + kf + ty + ln + ct;
}

struct Decoded {
    std::vector<Note> notes;
    CountTable big;  // counts too large for a note, by the notes' indexes (each different one once)
    bool counted = false;  // a note counting more than one (in versions 1 and 2: compressed spam)
};

bool decodeBlock(const unsigned char* p, const unsigned char* end, size_t cnt, int64_t first, uint32_t version, Decoded& out,
                 std::string& err) {
    out.notes.assign(cnt, Note{});
    Cur c{p, end};
    int64_t at = first;
    for (Note& n : out.notes) {
        at += c.zig();
        n.time = double(at) / 1e6;
    }
    for (Note& n : out.notes) {
        const uint64_t v = c.var();
        if (v >= uint64_t(2 * kMaxKeys)) { err = "lane out of range"; return false; }
        n.lane = uint16_t(v >> 1);
        n.side = uint8_t(v & 1);
    }
    for (Note& n : out.notes) {
        const uint64_t v = c.var();
        if (v >= (uint64_t(256) << 7)) { err = "bad note kind"; return false; }
        n.kind = uint8_t(v & 0x7F) == kMine ? kMine : kNormal;
        n.flags = uint8_t((v >> 7) & ~uint64_t(kFlagBigCount));
    }
    for (Note& n : out.notes) {
        const uint64_t v = c.var();
        if (v > 0xFFFF) { err = "bad note type"; return false; }
        n.type = uint16_t(v);
    }
    for (Note& n : out.notes) n.length = float(double(c.var()) / 1e6);
    if (!c.ok) { err = "cut short"; return false; }
    uint32_t beforeCount = 1;  // version 2: the note before's count (the first: 1)
    bool beforeBig = false;
    for (Note& n : out.notes) {
        Count k;
        switch (Count::readVarint(c.p, c.end, k)) {
            case Count::Read::Truncated: err = "cut short"; return false;
            case Count::Read::Ok: break;
        }
        if (version >= 2 && k.isZero()) {  // the count of the note before
            if (beforeBig) n.flags = uint8_t(n.flags | kFlagBigCount);
            n.setCount32(beforeCount);
            continue;
        }
        if (version < 2) k += Count(1);
        if (k.fits64() && k.w[0] <= kMaxStack) {
            n.setCount32(uint32_t(k.w[0]));
        } else {
            n.flags = uint8_t(n.flags | kFlagBigCount);
            n.setCount32(out.big.intern(k));
        }
        if (k > Count(1)) out.counted = true;
        beforeBig = (n.flags & kFlagBigCount) != 0;
        beforeCount = n.count32();
    }
    if (c.p != end) { err = "a block holds more than it says"; return false; }
    return true;
}

// A block's notes in runs of the same note (spam listed: one run), each
// run one note counting all of it - what finalize makes of them anyway, so
// that a chart of spam listed takes the memory it took as stacks.
void compactRuns(Decoded& d) {
    std::vector<Note>& v = d.notes;
    size_t k = 0;
    for (size_t i = 0; i < v.size(); ++i) {
        const Note& n = v[i];
        if (k && !(n.flags & kFlagBigCount) && !(v[k - 1].flags & kFlagBigCount) && ChartListing::same(v[k - 1], n) &&
            uint64_t(std::max<uint32_t>(1, v[k - 1].count32())) + std::max<uint32_t>(1, n.count32()) <= kMaxStack) {
            v[k - 1].setCount32(std::max<uint32_t>(1, v[k - 1].count32()) + std::max<uint32_t>(1, n.count32()));
            continue;
        }
        v[k++] = n;
    }
    v.resize(k);
}

struct Entry {
    uint8_t kind = 0;
    uint64_t notes = 0, rawSize = 0, packed = 0, offset = 0;
    uint32_t crc = 0;
    int64_t first = 0;
    uint64_t source = 0, copies = 0;
    int64_t shift = 0, start = 0;
};

// Copies of a block's notes, start + j * shift for j < copies, added to the
// chart: every copy as a note when they are few; else those falling in the
// same millisecond of a lane become one note counting for all of them.
bool addCopies(Chart& out, const Decoded& src, int64_t srcFirst, const Entry& e, size_t& foldedAt, std::string& err) {
    // A count's place in the chart (in the note, or its index in bigCounts),
    // found once for the copies that share it: a max-notes chart's 356,004
    // cells are copies of four notes, each counting 8 KB (issue #123).
    struct Place {
        bool big = false;
        uint32_t v = 1;
    };
    auto placeOf = [&](const Count& c) {
        Place p;
        if (c.fits64() && c.w[0] <= kMaxStack) p.v = uint32_t(c.w[0] ? c.w[0] : 1);
        else p = {true, out.bigCounts.intern(c)};
        return p;
    };
    auto addNote = [&](const Note& n, double timeMs, const Place& p) {
        Note x = n;
        x.time = timeMs;
        x.flags = uint8_t(p.big ? (x.flags | kFlagBigCount) : (x.flags & ~kFlagBigCount));
        x.setCount32(p.v);
        out.notes.push_back(x);
    };
    auto countOf = [&](const Note& n) {
        if (!(n.flags & kFlagBigCount)) return Count(n.count32());
        return n.count32() < src.big.size() ? src.big[n.count32()] : Count(1);
    };
    const uint64_t perCopy = src.notes.size();
    if (e.copies == 0 || perCopy == 0) return true;
    const bool few = e.copies <= kMaxCells && perCopy * e.copies <= kMaxCells / 4;
    if (e.shift != 0 && (e.copies - 1) > uint64_t(INT64_MAX / std::llabs(e.shift))) { err = "a repeat runs past 292 years"; return false; }
    for (const Note& n : src.notes) {
        const int64_t t0 = toNs(n.time) - srcFirst + e.start;
        const Count k = countOf(n);
        if (few || e.shift == 0) {
            if (e.shift == 0) {
                addNote(n, double(t0) / 1e6, placeOf(k.times(e.copies)));
            } else {
                const Place p = placeOf(k);
                for (uint64_t j = 0; j < e.copies; ++j) addNote(n, double(t0 + int64_t(j) * e.shift) / 1e6, p);
                foldIfLarge(out, foldedAt);
            }
            continue;
        }
        // Many copies: a millisecond at a time. Copies j with t0 + j*shift in
        // [b, b + 1 ms) for each millisecond b the copies cross.
        const int64_t step = std::llabs(e.shift);
        const int64_t last = t0 + int64_t(e.copies - 1) * e.shift;
        const int64_t lo = std::min(t0, last), hi = std::max(t0, last);
        auto floorDiv = [](int64_t a, int64_t b) { return a / b - ((a % b) != 0 && ((a < 0) != (b < 0))); };
        const int64_t b0 = floorDiv(lo, kNsPerMs), b1 = floorDiv(hi, kNsPerMs);
        if (uint64_t(b1 - b0) + out.notes.size() > kMaxCells) {
            err = "the chart has more notes apart than this game holds at once";
            return false;
        }
        // In the order of time: j counted from the earliest copy.
        const int64_t base = e.shift > 0 ? t0 : last;
        uint64_t lastTimes = 0;  // the copies a millisecond holds: mostly the same each time
        Place lastPlace;
        for (int64_t b = b0; b <= b1; ++b) {
            const int64_t from = b * kNsPerMs - base, to = (b + 1) * kNsPerMs - base;  // relative to the earliest copy
            const int64_t j0 = std::max<int64_t>(0, from <= 0 ? 0 : (from + step - 1) / step);
            const int64_t j1 = std::min<int64_t>(int64_t(e.copies), to <= 0 ? 0 : (to + step - 1) / step);
            if (j1 <= j0) continue;
            if (uint64_t(j1 - j0) != lastTimes) {
                lastTimes = uint64_t(j1 - j0);
                lastPlace = placeOf(k.times(lastTimes));
            }
            addNote(n, double(base + j0 * step) / 1e6, lastPlace);
        }
        foldIfLarge(out, foldedAt);
    }
    return true;
}
}  // namespace ghnfmt

bool loadGhn(const std::string& path, Chart& out, std::string& err) {
    using namespace ghnfmt;
    InFile f(path);
    unsigned char h[kHeader];
    if (!f.ok() || f.size() < kHeader || !f.read(h, kHeader)) { err = "cannot read " + path; return false; }
    if (crc32Of(h, 60) != le32(h + 60)) { err = ".ghn: damaged header"; return false; }
    Cur c{h + 4, h + kHeader};
    const uint32_t version = c.u32();
    c.u32();
    const uint32_t blocks = c.u32();
    const uint64_t metaOff = c.u64();
    const uint32_t metaPacked = c.u32(), metaRaw = c.u32(), metaCrc = c.u32();
    const uint64_t dirOff = c.u64();
    const uint32_t dirSize = c.u32(), dirCrc = c.u32();
    const uint64_t dataOff = c.u64();
    if (version < 1 || version > 3) { err = ".ghn version " + std::to_string(version) + " is newer than this game"; return false; }
    // Meta.
    std::vector<unsigned char> meta;
    if (!raidfmt::readSection(f, metaOff, metaPacked, metaRaw, meta, err)) return false;
    if (crc32Of(meta.data(), meta.size()) != metaCrc) { err = ".ghn: damaged meta"; return false; }
    json::Document d;
    if (!d.parse(std::string_view(reinterpret_cast<const char*>(meta.data()), meta.size()))) { err = ".ghn: bad meta"; return false; }
    const json::Value& r = d.root();
    out = Chart();
    metaChart(d, r, out);
    metaSong(d, r, out);
    out.autoCharted = std::memcmp(h, "GHAC", 4) == 0 || json::Document::boolean(d.get(r, "autochart"), false);
    if (const json::Value* sk = d.get(r, "sideKeys"); sk && d.size(*sk) == 2)
        for (int s = 0; s < 2; ++s) out.sideKeys[s] = std::clamp(int(json::Document::num(&d.at(*sk, size_t(s)), 0)), 0, kMaxKeys);
    if (const json::Value* ev = d.get(r, "events"))
        for (size_t i = 0; i < d.size(*ev); ++i) {
            const json::Value& e = d.at(*ev, i);
            if (d.size(e) < 4) continue;
            out.events.push_back({json::Document::num(&d.at(e, 0), 0), std::string(d.str(d.at(e, 1))), std::string(d.str(d.at(e, 2))),
                                  std::string(d.str(d.at(e, 3)))});
        }
    Count wantP, wantO, wantRaw;
    const bool totals = Count::parse(d.strOr(d.get(r, "playerNotes"), ""), wantP) &&
                        Count::parse(d.strOr(d.get(r, "opponentNotes"), ""), wantO) &&
                        Count::parse(d.strOr(d.get(r, "rawNotes"), ""), wantRaw);
    // Directory.
    std::vector<unsigned char> dir;
    if (!raidfmt::readSection(f, dirOff, 0, dirSize, dir, err)) return false;
    if (crc32Of(dir.data(), dir.size()) != dirCrc) { err = ".ghn: damaged directory"; return false; }
    std::vector<Entry> entries(blocks);
    Cur dc{dir.data(), dir.data() + dir.size()};
    for (uint32_t i = 0; i < blocks; ++i) {
        Entry& e = entries[i];
        e.kind = dc.u8();
        if (e.kind == 0) {
            e.notes = dc.var();
            e.rawSize = dc.var();
            e.packed = dc.var();
            e.crc = dc.u32();
            e.first = dc.zig();
            e.offset = dc.var();
            if (e.notes == 0 || e.notes > (uint64_t(1) << 24) || e.rawSize > (uint64_t(1) << 30) || e.packed > (uint64_t(1) << 30)) {
                err = ".ghn: bad block";
                return false;
            }
        } else if (e.kind == 1) {
            e.source = dc.var();
            e.copies = dc.var();
            e.shift = dc.zig();
            e.start = dc.zig();
            if (e.source >= i || entries[size_t(e.source)].kind != 0) { err = ".ghn: a repeat of no block"; return false; }
        } else {
            err = ".ghn: unknown block kind";
            return false;
        }
        if (!dc.ok) { err = ".ghn: cut short"; return false; }
    }
    // Which blocks repeats copy (kept decoded to the end; the others go once added).
    std::vector<char> copied(blocks, 0);
    for (const Entry& e : entries)
        if (e.kind == 1) copied[size_t(e.source)] = 1;
    // The notes blocks in order, a window of them read and decoded on every
    // core at once. The same block again in a row (spam listed, as every
    // .ghn since 2.9.0 holds it: a block of one note's notes over and over)
    // is read and decoded once; a block's notes in runs of the same note are
    // one note counting the run, as finalize would stack them.
    std::vector<std::shared_ptr<const Decoded>> dec(blocks);
    std::shared_ptr<const Decoded> lastDec;
    std::vector<unsigned char> lastStored;
    int64_t prevLit = -1;
    size_t foldedAt = 0;
    const unsigned workers = std::max(1u, std::min(std::thread::hardware_concurrency(), 16u));
    const uint32_t window = workers * 4;
    for (uint32_t w0 = 0; w0 < blocks; w0 += window) {
        const uint32_t w1 = std::min(blocks, w0 + window);
        std::vector<std::vector<unsigned char>> stored(w1 - w0);
        std::vector<char> fresh(w1 - w0, 0);
        for (uint32_t i = w0; i < w1; ++i) {
            const Entry& e = entries[i];
            if (e.kind != 0) continue;
            const uint64_t size = e.packed ? e.packed : e.rawSize;
            if (e.rawSize > (uint64_t(512) << 20) || size > f.size() || dataOff > f.size() - size || e.offset > f.size() - size - dataOff) {
                err = ".ghn: block " + std::to_string(i) + " is out of the file";
                return false;
            }
            std::vector<unsigned char>& st = stored[i - w0];
            st.resize(size_t(size));
            if (!f.seek(dataOff + e.offset) || !f.read(st.data(), st.size())) { err = ".ghn: cut short"; return false; }
            bool same = false;
            if (prevLit >= 0) {
                const Entry& p = entries[size_t(prevLit)];
                const std::vector<unsigned char>& ps = uint32_t(prevLit) >= w0 ? stored[size_t(prevLit) - w0] : lastStored;
                same = p.notes == e.notes && p.rawSize == e.rawSize && p.packed == e.packed && p.crc == e.crc && p.first == e.first && ps == st;
            }
            fresh[i - w0] = !same;
            prevLit = int64_t(i);
        }
        std::vector<std::shared_ptr<Decoded>> made(w1 - w0);
        std::vector<std::string> errs(w1 - w0);
        {
            std::atomic<uint32_t> next{w0};
            std::vector<std::thread> pool;
            for (unsigned w = 0; w < std::min<unsigned>(workers, w1 - w0); ++w)
                pool.emplace_back([&] {
                    for (uint32_t i; (i = next++) < w1;) {
                        if (!fresh[i - w0]) continue;
                        const Entry& e = entries[i];
                        const std::vector<unsigned char>& st = stored[i - w0];
                        std::vector<unsigned char> raw;
                        if (e.packed) {
                            if (!inflateTo(st.data(), st.size(), size_t(e.rawSize), raw)) {
                                errs[i - w0] = "does not unpack";
                                continue;
                            }
                        } else {
                            raw = st;
                        }
                        if (crc32Of(raw.data(), raw.size()) != e.crc) {
                            errs[i - w0] = "damaged";
                            continue;
                        }
                        auto d = std::make_shared<Decoded>();
                        if (decodeBlock(raw.data(), raw.data() + raw.size(), size_t(e.notes), e.first, version, *d, errs[i - w0]))
                            compactRuns(*d);
                        made[i - w0] = std::move(d);
                    }
                });
            for (std::thread& t : pool) t.join();
        }
        for (uint32_t i = w0; i < w1; ++i) {
            if (!errs[i - w0].empty()) { err = ".ghn: block " + std::to_string(i) + ": " + errs[i - w0]; return false; }
            const Entry& e = entries[i];
            if (e.kind == 0) {
                const std::shared_ptr<const Decoded> d = fresh[i - w0] ? std::shared_ptr<const Decoded>(made[i - w0]) : lastDec;
                if (!d) { err = ".ghn: block " + std::to_string(i) + " was not read"; return false; }
                lastDec = d;
                if (copied[i]) dec[i] = d;
                if (version < 3 && d->counted) out.compressedSpam = true;  // a count chart's cells (issue #51)
                if (d->counted) out.fileCounts = true;  // runs saved as counts, not every note apart (any version)
                std::vector<uint32_t> remap(d->big.size(), UINT32_MAX);  // the block's counts in the chart's table
                for (Note n : d->notes) {
                    if ((n.flags & kFlagBigCount) && n.count32() < d->big.size()) {
                        uint32_t& r = remap[n.count32()];
                        if (r == UINT32_MAX) r = out.bigCounts.intern(d->big[n.count32()]);
                        out.notes.push_back(n);
                        out.setBigCount(out.notes.back(), r);
                    } else {
                        n.flags = uint8_t(n.flags & ~kFlagBigCount);
                        out.notes.push_back(n);
                    }
                }
                foldIfLarge(out, foldedAt);
            } else if (!addCopies(out, *dec[size_t(e.source)], entries[size_t(e.source)].first, e, foldedAt, err)) {
                err = ".ghn: " + err;
                return false;
            }
        }
        if (prevLit >= int64_t(w0)) lastStored = std::move(stored[size_t(prevLit) - w0]);
    }
    for (const Note& n : out.notes) out.keys = std::max(out.keys, int(n.lane) + 1);
    out.keys = std::min(out.keys, kMaxKeys);
    out.finalize(out.tempo.empty() ? 120 : out.tempo.front().bpm);
    if (totals) {
        if (out.playerNotes != wantP || out.opponentNotes != wantO) {
            err = ".ghn: its notes do not add up (" + (out.playerNotes + out.opponentNotes).shown() + " instead of " +
                  (wantP + wantO).shown() + ")";
            return false;
        }
        out.rawNoteCount = wantRaw;
    }
    return true;
}


}  // namespace

bool writeGhn(const std::string& path, const Chart& chart, std::string& err, GhnStats* stats) {
    using namespace ghnfmt;
    const char* format = chart.autoCharted ? ".ghac" : ".ghn";
    // Every note a note of its own (2.9.0): a stack, a count chart's cell,
    // as that many notes, each counting one - never one counting for more.
    ChartListing list;
    if (!listChart(chart, list, kMaxListedNotes, format, err)) return false;
    const uint64_t n = list.total();
    const Count all(n);
    const std::string meta = metaOf(chart, &all);
    std::string metaStored = deflateOf(meta, 9);
    const bool metaPacked = !metaStored.empty() && metaStored.size() < meta.size();
    if (!metaPacked) metaStored = meta;
    const uint64_t metaOff = kHeader, dataOff = metaOff + metaStored.size();
    // Written beside it and moved in place: a reader never sees half a file.
    // The header goes in last, once the rest is known; the notes' blocks
    // follow the meta, and the directory them (a reader goes by the
    // header's offsets): no block is kept in memory once written.
    const std::string tmp = path + ".part";
    FILE* f = std::fopen(tmp.c_str(), "wb");
    if (!f) {
        err = "cannot write " + path;
        return false;
    }
    const std::string zeros(kHeader, '\0');
    bool ok = std::fwrite(zeros.data(), 1, zeros.size(), f) == zeros.size() &&
              std::fwrite(metaStored.data(), 1, metaStored.size(), f) == metaStored.size();
    // Packed on every core and written in order as they come, a few blocks
    // in flight at once. A block of one note's notes (spam listed) the same
    // as the block before it is that block again: packed once, its bytes
    // written each time.
    struct Packed {
        Entry e;
        std::string payload;
    };
    using Job = std::shared_future<std::shared_ptr<const Packed>>;
    std::deque<std::pair<Job, size_t>> flight;  // each block and its notes
    Job last;
    int64_t lastNote = -1;
    size_t lastCnt = 0;
    std::string dir;
    uint64_t dataSize = 0;
    uint32_t blocks = 0;
    const size_t window = packWorkers() * 2;
    ghxProgressStart(n);  // a screen showing how far (a save past a billion notes), which can stop it
    auto settle = [&](size_t keep) {
        while (flight.size() > keep) {
            const std::shared_ptr<const Packed> p = flight.front().first.get();
            const size_t cnt = flight.front().second;
            flight.pop_front();
            if (!ok) continue;
            const Entry& e = p->e;
            dir += char(e.kind);
            putVar(dir, e.notes);
            putVar(dir, e.rawSize);
            putVar(dir, e.packed);
            put32(dir, e.crc);
            putZig(dir, e.first);
            putVar(dir, dataSize);  // the block's offset in the data
            dataSize += p->payload.size();
            ++blocks;
            ok = p->payload.empty() || std::fwrite(p->payload.data(), 1, p->payload.size(), f) == p->payload.size();
            if (ok && !ghxProgressWritten(cnt)) {
                err = kGhxStopped;
                ok = false;
            }
        }
    };
    for (uint64_t from = 0; ok && from < n; from += kBlockNotes) {
        const size_t cnt = size_t(std::min<uint64_t>(kBlockNotes, n - from));
        const int64_t one = list.uniform(from, cnt);
        if (!(one >= 0 && lastNote >= 0 && cnt == lastCnt && ChartListing::same(chart.notes[size_t(one)], chart.notes[size_t(lastNote)])))
            last = std::async(std::launch::async, [&list, &chart, from, cnt] {
                       auto p = std::make_shared<Packed>();
                       std::vector<Note> buf(cnt);
                       list.copy(from, cnt, buf.data());
                       p->e.kind = 0;
                       p->e.notes = cnt;
                       p->e.first = toNs(buf[0].time);
                       const std::string raw = encodeBlock(chart, buf.data(), cnt, p->e.first, 3);
                       p->e.rawSize = raw.size();
                       p->e.crc = crc32Of(raw.data(), raw.size());
                       std::string packed = deflateOf(raw, 6);
                       if (!packed.empty() && packed.size() < raw.size()) {
                           p->e.packed = packed.size();
                           p->payload = std::move(packed);
                       } else {
                           p->e.packed = 0;
                           p->payload = raw;
                       }
                       return std::shared_ptr<const Packed>(std::move(p));
                   }).share();
        lastNote = one;
        lastCnt = cnt;
        flight.emplace_back(last, cnt);
        settle(window - 1);
    }
    settle(0);
    if (ok && dir.size() > 0xFFFFFFFFull) {
        err = std::string("a ") + format + "'s directory holds 4 GB at most";
        ok = false;
    }
    const uint64_t dirOff = dataOff + dataSize;
    if (ok) ok = std::fwrite(dir.data(), 1, dir.size(), f) == dir.size();
    if (ok) {
        std::string head = chart.autoCharted ? "GHAC" : "GHN1";
        put32(head, 3);  // version 3: what a note's count says is notes listed (each 1 here)
        put32(head, 0);
        put32(head, blocks);
        put64(head, metaOff);
        put32(head, metaPacked ? uint32_t(metaStored.size()) : 0);
        put32(head, uint32_t(meta.size()));
        put32(head, crc32Of(meta.data(), meta.size()));
        put64(head, dirOff);
        put32(head, uint32_t(dir.size()));
        put32(head, crc32Of(dir.data(), dir.size()));
        put64(head, dataOff);
        put32(head, crc32Of(head.data(), 60));
        ok = seekTo(f, 0) && std::fwrite(head.data(), 1, head.size(), f) == head.size();
    }
    ok = std::fclose(f) == 0 && ok;
    std::error_code ec;
    auto u8 = [](const std::string& s) { return std::filesystem::path(std::u8string(s.begin(), s.end())); };
    if (ok) {
        std::filesystem::rename(u8(tmp), u8(path), ec);
        if (ec) {  // Windows does not rename over a file: the old chart goes first
            std::error_code rm;
            std::filesystem::remove(u8(path), rm);
            ec.clear();
            std::filesystem::rename(u8(tmp), u8(path), ec);
        }
    }
    if (!ok || ec) {
        std::error_code rm;
        std::filesystem::remove(u8(tmp), rm);
        if (err.empty()) err = writeFailText(path);
        return false;
    }
    if (stats) {
        stats->notes = n;
        stats->blocks = blocks;
        stats->repeats = 0;
        stats->bytes = dirOff + dir.size();
        stats->total = chart.playerNotes + chart.opponentNotes;
    }
    return true;
}

CountChartKind countChartKind(const std::string& path) {
    if (isThrChart(path)) return CountChartKind::Thr;
    std::string head;  // a mod's file read inside its zip too
    if (!vfs::readHead(path, head, 16)) return CountChartKind::None;
    if (adrChartKindOf(path, head) != AdrChartKind::None) return CountChartKind::Adr;  // ADR Engine's
    unsigned char m[5] = {};
    const size_t n = std::min<size_t>(head.size(), 5);
    std::memcpy(m, head.data(), n);
    if (n == 5 && std::memcmp(m, "FNC1", 4) == 0 && m[4] >= 2 && m[4] <= 5) return CountChartKind::Fnc1;
    if (n >= 4 && std::memcmp(m, "RAID", 4) == 0) return CountChartKind::Raid;
    if (n >= 4 && (std::memcmp(m, "GHN1", 4) == 0 || std::memcmp(m, "GHAC", 4) == 0)) return CountChartKind::Ghn;
    return CountChartKind::None;
}

bool isAutoChartFile(const std::string& path) {
    std::string m;  // a mod's file read inside its zip too
    return vfs::readHead(path, m, 4) && m == "GHAC";
}

bool loadCountChart(const std::string& path, Chart& out, std::string& err) {
    switch (countChartKind(path)) {
        case CountChartKind::Fnc1: return loadFnc1(path, out, err);
        case CountChartKind::Raid: return loadRaid(path, out, err);
        case CountChartKind::Ghn: return loadGhn(path, out, err);
        case CountChartKind::Thr: return loadThrChart(path, out, err);
        case CountChartKind::Adr: return loadAdrChart(path, out, err);
        default: err = path + " is not a chart this game counts"; return false;
    }
}

bool writeFnc1(const std::string& path, const Chart& chart, std::string& err) {
    if (chart.autoCharted) {
        err = "an AutoChart chart plays only in Pulseforge Rewrite: it stays .ghac";
        return false;
    }
    // Every note a cell of its own counting one (2.9.0: no file the game
    // writes keeps notes counting for more) - a stack, a count chart's cell,
    // as that many cells - up to what the iutk engine reads (2^31 - 1).
    for (const Note& n : chart.notes)
        if (n.kind == kNormal && (n.time < -2147483648.0 || n.time > 2147483647.0)) {
            err = "an iutk chart holds times of 32 bits";
            return false;
        }
    ChartListing list;
    if (!listChart(chart, list, 0x7FFFFFFFull, "an iutk .bin", err, [](const Note& n) { return n.kind == kNormal; })) return false;
    const uint64_t cells = list.total();
    if (!fitsOnDisk(path, 17.0 + 13.0 * double(cells), "iutk .bin", err)) return false;
    // Cells by time, then lane (as the converter sorts them): the chart keeps
    // its notes by time, side and lane, so only notes of one millisecond
    // (lanes past 4 a side fold onto the first four) are put in order.
    auto cellLane = [](const Note& n) { return uint8_t((n.lane & 3) + (n.side ? 4 : 0)); };
    std::vector<uint32_t> order;
    order.reserve(chart.notes.size());
    for (size_t i = 0; i < chart.notes.size(); ++i)
        if (list.start[i + 1] > list.start[i]) order.push_back(uint32_t(i));
    for (size_t i = 0, j; i < order.size(); i = j) {
        const int32_t t = int32_t(chart.notes[order[i]].time);
        for (j = i + 1; j < order.size() && int32_t(chart.notes[order[j]].time) == t;) ++j;
        if (j - i > 1)
            std::stable_sort(order.begin() + std::ptrdiff_t(i), order.begin() + std::ptrdiff_t(j),
                             [&](uint32_t a, uint32_t b) { return cellLane(chart.notes[a]) < cellLane(chart.notes[b]); });
    }
    // Not sorted by time (a chart not finalized): all of them, by time then lane.
    bool inTime = true;
    for (size_t i = 1; i < order.size() && inTime; ++i) inTime = int32_t(chart.notes[order[i - 1]].time) <= int32_t(chart.notes[order[i]].time);
    if (!inTime)
        std::stable_sort(order.begin(), order.end(), [&](uint32_t a, uint32_t b) {
            const int32_t ta = int32_t(chart.notes[a].time), tb = int32_t(chart.notes[b].time);
            return ta != tb ? ta < tb : cellLane(chart.notes[a]) < cellLane(chart.notes[b]);
        });
    const std::string tmp = path + ".part";
    FILE* f = std::fopen(tmp.c_str(), "wb");
    if (!f) { err = "cannot write " + path; return false; }
    auto put32 = [](std::string& o, uint32_t v) { for (int i = 0; i < 4; ++i) o += char(v >> (8 * i)); };
    std::string head = "FNC1";
    head += char(3);
    put32(head, uint32_t(cells));
    put32(head, uint32_t(cells));  // the notes: one a cell
    put32(head, uint32_t(cells >> 32));
    bool ok = std::fwrite(head.data(), 1, head.size(), f) == head.size();
    // The three columns - times, lanes, counts (each 1) - each at its place
    // in the file, filled in one pass over the cells, a run of a note's
    // cells at once.
    std::string col[3];
    uint64_t at[3] = {17, 17 + 4 * cells, 17 + 5 * cells};
    uint64_t pending = 0;  // cells put in since the last report
    constexpr size_t kChunk = size_t(8) << 20;  // the counts' column (8 bytes a cell) written at this
    auto flush = [&](bool force) {
        if (!ok || (!force && col[2].size() < kChunk)) return;
        for (int c = 0; c < 3 && ok; ++c) {
            if (col[c].empty()) continue;
            ok = seekTo(f, at[c]) && std::fwrite(col[c].data(), 1, col[c].size(), f) == col[c].size();
            at[c] += col[c].size();
            col[c].clear();
        }
        if (ok && !ghxProgressWritten(pending)) {
            err = kGhxStopped;
            ok = false;
        }
        pending = 0;
    };
    auto repeat = [](std::string& o, const char* bytes, size_t len, size_t times) {
        const size_t from = o.size();
        o.resize(from + len * times);
        for (size_t k = 0; k < times; ++k) std::memcpy(o.data() + from + k * len, bytes, len);
    };
    static const char kOne[8] = {1, 0, 0, 0, 0, 0, 0, 0};
    ghxProgressStart(cells);  // a screen showing how far, which can stop it
    for (const uint32_t i : order) {
        if (!ok) break;
        const Note& n = chart.notes[i];
        const uint32_t t = uint32_t(int32_t(n.time));
        const char time[4] = {char(t), char(t >> 8), char(t >> 16), char(t >> 24)};
        const char lane = char(cellLane(n));
        for (uint64_t k = list.start[i + 1] - list.start[i]; k && ok;) {
            const size_t m = size_t(std::min<uint64_t>(k, std::max<size_t>(1, (kChunk - std::min(kChunk, col[2].size())) / 8)));
            repeat(col[0], time, 4, m);
            col[1].append(m, lane);
            repeat(col[2], kOne, 8, m);
            k -= m;
            pending += m;
            flush(false);
        }
    }
    flush(true);
    ok = std::fclose(f) == 0 && ok;
    std::error_code ec;
    auto u8 = [](const std::string& s) { return std::filesystem::path(std::u8string(s.begin(), s.end())); };
    if (ok) {
        std::filesystem::rename(u8(tmp), u8(path), ec);
        if (ec) {  // Windows does not rename over a file: the old chart goes first
            std::error_code rm;
            std::filesystem::remove(u8(path), rm);
            ec.clear();
            std::filesystem::rename(u8(tmp), u8(path), ec);
        }
    }
    if (!ok || ec) {
        std::error_code rm;
        std::filesystem::remove(u8(tmp), rm);
        if (err.empty()) err = writeFailText(path);
        return false;
    }
    return true;
}

// A chart as God's Hand's binary chart (.ghc) or bigit chart (.ghb): a
// Psych chart's JSON without its notes, and the notes - each note of the
// chart once, with how many notes of the file it stands for (a byte up to
// 255, the counts of any size beside: .ghc 4, .ghb 2).
namespace {
// A chart as the JSON part and the listed notes a .ghc or .ghb keeps.
bool chartToStreamed(const Chart& c, std::string& j, StreamedNotes& sn, std::string& err, uint64_t* notesOut,
                     bool keepAutoChart = false) {
    using ghnfmt::esc;
    using ghnfmt::num;
    if (c.autoCharted && !keepAutoChart) {
        err = "an AutoChart chart plays only in Pulseforge Rewrite: it stays .ghac";
        return false;
    }
    sn = StreamedNotes{};
    sn.compressedSpam = c.compressedSpam;  // what it came as (issue #51): the writers list every note all the same (2.9.0)
    StreamedNotesBuilder b(sn);
    const double bpm0 = c.tempo.empty() ? 120.0 : c.tempo.front().bpm;
    j = "{\"song\":{\"song\":" + esc(c.title) + ",\"bpm\":" + num(bpm0) + ",\"speed\":" + num(c.speed) +
                    ",\"player1\":" + esc(c.player.empty() ? "bf" : c.player) + ",\"player2\":" + esc(c.opponent.empty() ? "dad" : c.opponent) +
                    ",\"gfVersion\":" + esc(c.gf) + ",\"stage\":" + esc(c.stage) + ",\"needsVoices\":true";
    if (c.autoCharted) j += ",\"autochart\":true";  // a .ghx made by AutoChart (keepAutoChart)
    // Holds shorter than a step stay holds when the chart has them (2.7.0's
    // count charts, made from SNIFF's FL Studio notes: issue #124); without
    // the mark every reader makes them taps, as Psych does.
    for (const Note& n : c.notes)
        if (n.length > 0 && n.length < c.stepMs(n.time) * 0.999) {
            j += ",\"shortHolds\":true";
            break;
        }
    // One keyCount: the opponent's beside the player's (Leather) when the
    // sides differ, else the one both use (JSON keeps the first of two).
    // By the keys each side plays: a side without its own count plays the
    // chart's, and the other side's own count still makes them differ.
    const int keys0 = c.keysOf(0), keys1 = c.keysOf(1);
    const bool leather = keys0 != keys1;
    if (leather)
        j += ",\"keyCount\":" + std::to_string(keys0) + ",\"playerKeyCount\":" + std::to_string(keys1);
    else if (keys0 != 4)
        j += ",\"keyCount\":" + std::to_string(keys0);
    // The song's audio offset (Psych 1.0's "offset": the notes keep their
    // times against the audio) and its other keys as they came (note skins,
    // credits, God's Hand's script times...), not those written here.
    if (c.songOffsetMs != 0) j += ",\"offset\":" + num(c.songOffsetMs);
    for (const auto& [k, v] : c.songExtras) {
        static const char* const kWritten[] = {"song",     "bpm",   "speed", "needsVoices", "player1", "player2", "player3", "gfVersion",
                                               "stage",    "keyCount", "playerKeyCount", "mania", "notes", "events", "format", "offset",
                                               "autochart", "shortHolds"};
        bool own = false;
        for (const char* w : kWritten) own = own || k == w;
        if (!own) j += "," + esc(k) + ":" + v;
    }
    j += ",\"notes\":[";
    // Sections: the chart's own, else four beats each over the whole chart.
    struct Sec {
        double t0, t1, beats, bpm;
        bool mustHit, gf, alt, change;
    };
    std::vector<Sec> secs;
    const double endMs = c.lengthMs + 1.0;
    if (!c.sections.empty()) {
        // A chart whose sections start after the song does (one moved by
        // --offset): a section of its own before them, as long as that time
        // is in beats, so the sections after it - and the tempo changes they
        // carry - keep their times (issue #52).
        if (const double first = c.sections.front().timeMs; first > 0.5) {
            const double beats = c.beatAt(first) - c.beatAt(0);
            if (beats > 1e-6) secs.push_back({0, first, beats, c.bpmAt(0.01), c.focusAt(1) == 1, false, false, false});
        }
        for (size_t i = 0; i < c.sections.size(); ++i) {
            const SectionInfo& si = c.sections[i];
            const double bpm = si.bpm > 0 ? si.bpm : c.bpmAt(si.timeMs + 0.01);
            const double t1 = i + 1 < c.sections.size() ? c.sections[i + 1].timeMs : std::max(endMs, si.timeMs + si.beats * 60000.0 / bpm);
            secs.push_back({si.timeMs, t1, si.beats > 0 ? si.beats : 4, bpm, si.mustHit, si.gf, si.alt, false});
        }
        if (!secs.empty()) secs.front().t0 = std::min(secs.front().t0, 0.0);
    } else {
        double t = 0;
        while (t < endMs) {
            const double bpm = c.bpmAt(t + 0.01), len = 4 * 60000.0 / bpm;
            secs.push_back({t, t + len, 4, bpm, c.focusAt(t + 1) == 1, false, false, false});
            t += len;
        }
    }
    double prevBpm = bpm0;
    for (Sec& sc : secs) {
        sc.change = std::fabs(sc.bpm - prevBpm) > 1e-9;
        prevBpm = sc.bpm;
    }
    auto at = [&](double ms) {
        return std::lower_bound(c.notes.begin(), c.notes.end(), ms, [](const Note& n, double t) { return n.time < t; });
    };
    uint64_t listed = 0;
    for (size_t i = 0; i < secs.size(); ++i) {
        const Sec& sc = secs[i];
        j += std::string(i ? "," : "") + "{\"sectionNotes\":" + b.beginArray() + ",\"mustHitSection\":" + (sc.mustHit ? "true" : "false") +
             ",\"gfSection\":" + (sc.gf ? "true" : "false") + ",\"altAnim\":" + (sc.alt ? "true" : "false") +
             ",\"changeBPM\":" + (sc.change ? "true" : "false") + ",\"bpm\":" + num(sc.bpm) + ",\"sectionBeats\":" + num(sc.beats) + "}";
        const auto from = i == 0 ? c.notes.begin() : at(sc.t0);
        const auto to = i + 1 == secs.size() ? c.notes.end() : at(sc.t1);
        for (auto it = from; it < to; ++it) {
            const Note& n = *it;
            const int k = c.keysOf(n.side);
            int data = n.lane;
            if ((n.side == 1) != sc.mustHit) {
                if (leather) {
                    // Leather reads the values under the focused side's key
                    // count as that side's, and a note's lane as the value
                    // modulo its own side's: the least value past the
                    // focused side's keys that leaves this lane.
                    const int kf = c.keysOf(sc.mustHit ? 1 : 0);
                    data = kf + ((int(n.lane) - kf) % k + k) % k;
                } else {
                    data = n.lane + k;
                }
            }
            const std::string type = n.type < c.noteTypes.size() ? c.noteTypes[n.type] : std::string();
            const Count count = c.countOf(n);
            b.addCount(n.time, data, n.length, type, count, (n.flags & kFlagAlt) != 0);
            const uint64_t many = count.sat64();
            listed = UINT64_MAX - listed < many ? UINT64_MAX : listed + many;
        }
    }
    b.finish();
    j += "],\"events\":[";
    for (size_t i = 0; i < c.events.size(); ++i) {
        const psych::ChartEvent& e = c.events[i];
        j += std::string(i ? "," : "") + "[" + num(e.timeMs) + ",[[" + esc(e.name) + "," + esc(e.v1) + "," + esc(e.v2) + "]]]";
    }
    j += "]}}";
    if (notesOut) *notesOut = listed;
    return true;
}
}  // namespace

bool chartAsStreamed(const Chart& c, std::string& json, StreamedNotes& sn, std::string& err, bool keepAutoChart) {
    return chartToStreamed(c, json, sn, err, nullptr, keepAutoChart);
}

bool writeChartAsGhc(const std::string& path, const Chart& c, std::string& err, uint64_t* notesOut) {
    std::string j;
    StreamedNotes sn;
    return chartToStreamed(c, j, sn, err, notesOut) && writeBinaryChart(path, j, sn, 3, err);
}

bool writeChartAsGhb(const std::string& path, const Chart& c, std::string& err, uint64_t* notesOut) {
    std::string j;
    StreamedNotes sn;
    return chartToStreamed(c, j, sn, err, notesOut) && writeBigitChart(path, j, sn, err);
}

bool makeMaxNotesChart(const MaxNotesSpec& spec, Chart& out, std::string& err) {
    const double from = std::ceil(spec.fromMs), to = std::floor(spec.toMs);
    if (!std::isfinite(from) || !std::isfinite(to) || from < 0 || to < from || spec.lanes < 1 || spec.lanes > kMaxKeys ||
        !(spec.bpm > 0) || !(spec.speed > 0)) {
        err = "a max-notes chart needs 0 <= from <= to (ms), 1 to " + std::to_string(kMaxKeys) + " lanes and a tempo";
        return false;
    }
    const uint64_t ms = uint64_t(to - from) + 1;
    if (ms > UINT32_MAX / uint64_t(spec.lanes)) {
        err = "a max-notes chart of more than 2^32 notes in the file";
        return false;
    }
    const uint32_t cells = uint32_t(ms * uint64_t(spec.lanes));
    if (spec.total < Count(cells)) {
        err = "a max-notes chart needs at least a note a millisecond on each lane (" + Count(cells).grouped() + ")";
        return false;
    }
    // An equal share each; the first cell also counts what is left over.
    Count share = spec.total;
    const uint32_t rem = share.divSmall(cells);
    const Count first = share + Count(rem);
    uint32_t shareIdx = UINT32_MAX, firstIdx = UINT32_MAX;
    auto put = [&](Note& n, const Count& c, uint32_t& idx) {
        if (c.fits64() && c.w[0] <= kMaxStack) return out.setCount(n, c);
        if (idx == UINT32_MAX) idx = out.bigCounts.intern(c);
        out.setBigCount(n, idx);
    };
    out = Chart();
    out.title = spec.title;
    out.keys = spec.lanes;
    out.speed = spec.speed;
    out.player = "bf";
    out.opponent = "dad";
    out.gf = "gf";
    out.stage = "stage";
    out.tempo.push_back({0, spec.bpm, 0});
    out.notes.reserve(cells);
    uint32_t k = 0;
    for (uint64_t m = 0; m < ms; ++m)
        for (int l = 0; l < spec.lanes; ++l, ++k) {
            Note n;
            n.time = from + double(m);
            n.lane = uint16_t(l);
            n.side = 1;
            out.notes.push_back(n);
            if (k == 0) put(out.notes.back(), first, firstIdx);
            else put(out.notes.back(), share, shareIdx);
        }
    // Bars of four beats, every one the player's.
    const double bar = 4 * 60000.0 / spec.bpm;
    for (double t = 0; t <= to; t += bar) out.sections.push_back({t, true, false, false, 4, spec.bpm, {}});
    out.focus.push_back({0, 1});
    out.rawNoteCount = cells;
    out.finalize(spec.bpm);
    if (out.notes.size() != cells || out.playerNotes != spec.total || !out.opponentNotes.isZero()) {
        err = "the notes did not add up to " + spec.total.shown();  // never: each millisecond is a note of its own
        return false;
    }
    return true;
}

int makeMaxNotesChartFile(const std::string& out, const MaxNotesSpec& spec) {
    const auto t0 = std::chrono::steady_clock::now();
    std::string err;
    Chart c;
    if (!makeMaxNotesChart(spec, c, err)) {
        std::fprintf(stderr, "%s\n", err.c_str());
        return 1;
    }
    bool ok;
    std::string saved = out;
    // Every note listed in any of them (2.9.0): .ghx any number the disk
    // holds, .thr, ADR Engine's .adr and .adrcbinf 2^53, .ghc, .ghb and .ghn
    // 4,294,967,295, iutk .bin 2^31 - 1.
    if (endsWithI(out, kGhxExt) || zst::isPackedChart(out)) {  // (x.ghx.zst: packed as it is written, 2.9.1)
        ok = writeChartAsOwn(out, c, saved, err);
    } else if (endsWithI(out, kBinaryChartExt) || endsWithI(out, kBigitChartExt)) {
        std::string j;
        StreamedNotes sn;
        ok = chartAsStreamed(c, j, sn, err) &&
             (endsWithI(out, kBinaryChartExt) ? writeBinaryChart(out, j, sn, 3, err) : writeBigitChart(out, j, sn, err));
    } else if (endsWithI(out, kCountChartExt)) {
        ok = writeGhn(out, c, err);
    } else if (endsWithI(out, kThrExt) || endsWithI(out, kAdrExt) || thrPackedName(out)) {  // (x.thr.zst: packed, issue #246)
        ok = writeThrChart(out, c, err);
    } else if (endsWithI(out, kAdrcBinFExt)) {
        ok = writeAdrcBinF(out, c, err);
    } else if (endsWithI(out, ".bin.zst")) {  // the Rust Editor's FNFEBIN4, packed (issue #238)
        ok = writeFnfBin(out, c, true, err);
    } else if (endsWithI(out, ".bin")) {
        ok = writeFnc1(out, c, err);
    } else if (endsWithI(out, ".json")) {
        ok = writeChartAsJson(out, c, err);
    } else {
        err = "a max-notes chart is saved as .ghx, .ghx.zst, .json, .ghc, .ghb, .ghn, .thr, .thr.zst, .adr, .adrcbinf, .bin or .bin.zst";
        ok = false;
    }
    if (!ok) {
        std::fprintf(stderr, "%s: %s\n", out.c_str(), err.c_str());
        return 1;
    }
    std::printf("%s: %s notes in %s, %s bytes, %.2f s\n", saved.c_str(), c.playerNotes.shown().c_str(), Count(c.notes.size()).grouped().c_str(),
                Count(fileSize(saved)).grouped().c_str(), std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count());
    return 0;
}

namespace {

// An FL Studio project's whole song (SNIFF over the playlist), with what it
// holds on the way: how far it is (projects of hundreds of gigabytes take a
// while), then its tempo, notes, clips and the side of each channel.
bool loadFlpSongReporting(const std::string& file, Chart& c, std::string& err, double bpm, const FlpSongOptions* flpOpt = nullptr) {
    const auto t0 = std::chrono::steady_clock::now();
    auto lastShown = t0;
    FlpSongStats st;
    auto progress = [&](double p) {
        const auto now = std::chrono::steady_clock::now();
        if (now - lastShown < std::chrono::seconds(10) && p != 1.0) return;
        lastShown = now;
        const double secs = std::chrono::duration<double>(now - t0).count();
        if (p >= 0) std::fprintf(stderr, "  reading the project: %.0f%% (%.0f s)\n", p * 100, secs);
        else std::fprintf(stderr, "  reading the project: %s bytes (%.0f s)\n", Count(uint64_t(-p)).grouped().c_str(), secs);
    };
    FlpSongOptions opt = flpOpt ? *flpOpt : FlpSongOptions{};
    if (bpm > 0) opt.bpm = bpm;
    if (!flpSongToChart(file, c, err, opt, &st, progress)) return false;
    std::printf("FL Studio %s, PPQ %d, %d steps a beat, %.6g BPM", st.version.c_str(), st.ppq, st.stepsPerBeat, st.bpm);
    if (st.bpm != st.projectBpm) std::printf(" (given; the project's is %.6g)", st.projectBpm);
    std::printf("\n");
    std::printf("  %s note records in the patterns, %s pattern clips, %s cells\n", Count(st.noteRecords).grouped().c_str(),
                Count(st.clips).grouped().c_str(), Count(st.cells).grouped().c_str());
    std::printf("  %s notes: %s the player's, %s the opponent's\n", st.notes.shown().c_str(), st.player.shown().c_str(),
                st.opponent.shown().c_str());
    for (const std::string& ch : st.channels) std::printf("  channel %s\n", ch.c_str());
    return true;
}

// Everything of a chart later by `ms` (earlier when negative): its notes,
// events, sections, camera and tempo changes - a chart made apart from its
// audio, placed where the audio has it (issue #36's FL Studio projects hold
// no audio: the song comes from the chart's video).
void shiftChart(Chart& c, double ms) {
    if (ms == 0) return;
    for (Note& n : c.notes) n.time += ms;
    for (psych::ChartEvent& e : c.events) e.timeMs += ms;
    for (SectionInfo& s : c.sections) s.timeMs += ms;
    for (size_t i = 0; i < c.focus.size(); ++i)
        if (i || c.focus[i].timeMs > 0) c.focus[i].timeMs += ms;  // the side at the start stays the start's
    for (size_t i = 1; i < c.tempo.size(); ++i) c.tempo[i].timeMs += ms;  // the first is the song's start
    // The beats move with the notes (issue #52): moved later, the time before
    // the chart's start gets a tempo making a whole number of beats, and the
    // chart's own tempo goes on from there - its notes stay on their beats
    // (Quant-Based colours, the camera's beat zoom, steps and sections).
    if (ms > 0 && !c.tempo.empty() && c.tempo.front().bpm > 0) {
        const double bpm = c.tempo.front().bpm;
        const double beats = std::round(ms * bpm / 60000.0);
        if (beats >= 1) {
            c.tempo.insert(c.tempo.begin() + 1, TempoPoint{ms, bpm, beats});
            c.tempo.front().bpm = beats * 60000.0 / ms;
        }
    }
    for (size_t i = 1; i < c.tempo.size(); ++i)  // beats again from the moved changes
        c.tempo[i].beat = c.tempo[i - 1].beat + beatsIn(c.tempo[i].timeMs - c.tempo[i - 1].timeMs, c.tempo[i - 1].bpm);
    c.lengthMs += ms;
}

}  // namespace

WrRefusal wrModeRefusal(const Chart& c) {
    for (const psych::ChartEvent& e : c.events)
        if (toLower(e.name) == "change note multiplier") return WrRefusal::kMultipliers;
    return c.compressedSpam ? WrRefusal::kCompressedSpam : WrRefusal::kWrPlayable;
}

bool countsEachOnce(const Chart& c, int wrCounts) {
    return c.compressedSpam || (c.fileCounts && wrCounts != kWrCountsEvery);
}

bool wrCountsTagged(const Chart& c, int wrCounts) {
    return c.fileCounts && !c.compressedSpam && wrCounts == kWrCountsEvery;
}

// A split .ghx is copied as it is (packed into a .ghx.zst, or unpacked
// from one) only when it is what Options > GHX compression and GHX notes
// write (version 3 for Maximum; for Zstandard or None, 1 with Bits and 2
// with Records): otherwise written again so.
static bool splitGhxToRewrite(const std::string& path) {
    if (!isSplitGhxFile(path)) return false;
    SplitGhxInfo info;
    std::string why;
    const unsigned want = ghxSplitCodec() == GhxSplitCodec::Max ? 3u : ghxSplitNotes() == GhxSplitNotes::Bits ? 1u : 2u;
    return readSplitGhxInfo(path, info, why) && info.version != want;
}

bool convertChart(const std::string& in, const std::string& out, std::string& err, ChartConvertInfo* info, const std::string& title,
                  double offsetMs, double bpm, const FlpSongOptions* flpOpt) {
    const auto t0 = std::chrono::steady_clock::now();
    std::string written = out;
    auto done = [&](const Count& notes, std::string detail) {
        if (info) {
            info->notes = notes;
            info->outBytes = fileSize(written);
            info->seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
            info->detail = std::move(detail);
            info->written = written;
        }
        return true;
    };
    const bool hasFlpOpt = flpOpt && (flpOpt->flpAccurate || !flpOpt->playerChannels.empty() ||
                                      !flpOpt->opponentChannels.empty() || !flpOpt->offChannels.empty() ||
                                      !flpOpt->keyChannels.empty() || !flpOpt->altChannels.empty());
    // Every format the game has read and written (2.9.0), every note listed
    // in each: no file the game writes keeps notes counting for more.
    // (A .ghx packed with Zstandard, x.ghx.zst, is a .ghx written so: 2.9.1.)
    const bool toGhx = endsWithI(out, kGhxExt) || zst::isPackedChart(out), toGhc = endsWithI(out, kBinaryChartExt),
               toGhb = endsWithI(out, kBigitChartExt);
    const bool toGhac = endsWithI(out, kAutoChartExt);
    // A .ghx into x.ghx.zst, the chart unchanged: its bytes packed as they are.
    if (zst::isPackedChart(out) && endsWithI(in, kGhxExt) && title.empty() && offsetMs == 0 && bpm <= 0 && !hasFlpOpt &&
        !splitGhxToRewrite(in)) {
        if (!packGhxFile(in, out, err)) return false;
        Count notes(ghxDeclaredNotes(in));
        if (SplitGhxInfo si; isSplitGhxFile(in) && readSplitGhxInfo(in, si, err)) notes = si.notes;  // past 2^64 too
        return done(notes, "(.ghx.zst: the .ghx packed as it is, seekable)");
    }
    // A .thr into x.thr.zst (issue #246) likewise: the archive packed as it is,
    // every chart of a bundle (a song's difficulties) and every record kept.
    if (thrPackedName(out) && thrBundleName(in) && !thrPackedName(in) && in.find('#') == std::string::npos &&
        endsWithI(in, zst::unpackedName(out).substr(zst::unpackedName(out).size() - 4)) && title.empty() && offsetMs == 0 && bpm <= 0 &&
        !hasFlpOpt) {
        Chart c;  // its notes, for the count shown
        if (!loadThrChart(in, c, err)) return false;
        if (!packGhxFile(in, out, err)) return false;
        return done(c.playerNotes + c.opponentNotes, "(.thr.zst: the .thr packed as it is, seekable)");
    }
    const bool autoIn = isAutoChartFile(in) || isGhxAutoChart(in);
    if (autoIn && !toGhx && !toGhac) {
        err = "an AutoChart chart plays only in Pulseforge Rewrite; it can only be saved as .ghx or .ghac";
        return false;
    }
    if (toGhac && !autoIn) {
        err = ".ghac is AutoChart's own: write .ghn";
        return false;
    }
    std::string flpFile;
    int flpPattern = -1;
    const bool fromFlp = flpChartPath(in, flpFile, flpPattern);
    if (bpm > 0 && !(fromFlp && flpPattern == kFlpWholeSong)) {
        err = "--bpm is the tempo of an FL Studio project's song (song.flp#playlist)";
        return false;
    }
    if (hasFlpOpt && !(fromFlp && flpPattern == kFlpWholeSong)) {
        err = "--flp-accurate and --*-channels apply to an FL Studio project's song (song.flp#playlist)";
        return false;
    }
    const bool edit = !title.empty() || offsetMs != 0;  // the chart is changed on the way: read whole
    auto load = [&](Chart& c) {
        if (!(fromFlp && flpPattern == kFlpWholeSong ? loadFlpSongReporting(flpFile, c, err, bpm, flpOpt)
                                                     : loadChartFile(in, "Normal", c, err)))
            return false;
        if (!title.empty()) c.title = title;
        shiftChart(c, offsetMs);
        return true;
    };
#ifdef GH_ENABLE_GHX
    // Straight from the file's own records, each note a record as the file
    // lists it, verified against the source before it is published: a .thr
    // or an iutk FNC1 whose every cell is one note, and a Psych JSON as it
    // is (its numbers' digits kept). An FNC1 of cells counting more, and a
    // JSON this importer turns away (a Haxe extra, another layout), are
    // listed below, note by note; a .thr or an FNC1 of single notes it turns
    // away is damaged: refused, nothing written. (With Options > GHX layout
    // on Split, 3.0.5, the notes are read and written split, below.)
    if (toGhx && !fromFlp && !edit && ghxLayout() == GhxLayout::Records) {
        const auto kind = countChartKind(in);
        GhxWriteStats st;
        std::string why;
        bool ok = false;
        if (kind == CountChartKind::Thr || (kind == CountChartKind::Fnc1 && !fnc1CountedCells(in))) {
            ok = writePhysicalGhx(in, out, kind == CountChartKind::Thr ? stageThrNotes : stageFnc1Notes, why, &st);
            if (!ok) {
                err = why;
                return false;
            }
        } else if (endsWithI(in, ".json")) {
            ok = writeExplicitJsonGhx(in, out, why, &st);
            if (!ok && why == kGhxStopped) {
                err = why;
                return false;
            }
        }
        if (ok) return done(st.total, "(.ghx, every record verified against the source)");
    }
#endif
    if (toGhx || toGhc || toGhb) {  // the game's own: .ghx (issue #114), and its old .ghc and .ghb (issues #120 and #122)
        std::string skeleton;
        StreamedNotes sn;
        if (!fromFlp && !edit && !isCountChart(in) && !isThrChart(in) && !isAutoChartFile(in)) {
            // A JSON or a .ghx (or an old .ghc, .ghb): its notes as they are, never all in a Chart.
            const bool read = isGhxChart(in)      ? readGhxChart(in, skeleton, sn, err)
                              : isBinaryChart(in) ? readBinaryChart(in, skeleton, sn, err)
                              : isBigitChart(in)  ? readBigitChart(in, skeleton, sn, err)
                                                  : streamChartSkeleton(in, skeleton, sn, err);
            if (!read) return false;
        } else {
            // A count chart (the iutk engine's .bin, .raid, an old .ghn or
            // .ghac), a .thr or an FL Studio project (a pattern, or
            // song.flp#playlist): read, then its notes as the game's.
            Chart c;
            if (!load(c)) return false;
            if (!chartAsStreamed(c, skeleton, sn, err, true)) return false;
        }
        GhxWriteStats st;
        if (toGhc || toGhb) {  // every note listed, up to 4,294,967,295
            st.total = streamedTotal(sn);
            if (toGhc ? !writeBinaryChart(out, skeleton, sn, 3, err) : !writeBigitChart(out, skeleton, sn, err)) return false;
            return done(st.total, toGhc ? "(.ghc, every note listed)" : "(.ghb, every note listed)");
        }
        // Every note listed, past a billion too (issue #124), any number of
        // them (2.9.1); what the disk cannot hold listed (or a file could
        // not, past 8 EiB) is not written.
        if (!writeOwnChart(out, skeleton, sn, written, err, &st)) return false;
        if (isSplitGhxFile(written)) {  // Options > GHX layout: Split, and GHX compression (3.0.5)
            const GhxSplitCodec c = ghxSplitCodec();
            return done(st.total, std::string("(.ghx split, ") +
                                      (c == GhxSplitCodec::Max    ? "Maximum: the engine's own context mixing"
                                       : c == GhxSplitCodec::Zstd ? "Zstandard: " + std::to_string(st.blocks) + " frames"
                                                                  : "None: " + std::to_string(st.blocks) + " frames, nothing packed") +
                                      (c == GhxSplitCodec::Max                     ? ", every note one of its own)"
                                       : ghxSplitNotes() == GhxSplitNotes::Bits ? ", each note a bit of its own)"
                                                                                : ", each note a record of its own)"));
        }
        return done(st.total, "(.ghx: " + std::to_string(st.blocks) + (st.blocks == 1 ? " block" : " blocks") +
                                  (st.listed ? ", every note listed (revision 3)" : std::string()) +
                                  (st.eventsMoved ? ", " + std::to_string(st.eventsMoved) + " events moved to the song's" : std::string()) +
                                  (st.fieldsLeftOut ? ", " + std::to_string(st.fieldsLeftOut) +
                                                          " notes written with the fields the game plays alone"
                                                    : std::string()) +
                                  ")");
    }
    Chart c;
    if (!load(c)) return false;
    if (endsWithI(out, kCountChartExt) || toGhac) {  // the game's old count file: every note listed (count 1)
        GhnStats gs;
        if (!writeGhn(out, c, err, &gs)) return false;
        return done(c.playerNotes + c.opponentNotes, std::string(toGhac ? "(AutoChart .ghac" : "(.ghn") + ", every note listed)");
    }
    if (c.autoCharted) {
        err = "an AutoChart chart plays only in Pulseforge Rewrite; it can only be saved as .ghx or .ghac";
        return false;
    }
    if (endsWithI(out, kThrExt) || endsWithI(out, kAdrExt) || thrPackedName(out)) {  // threadripper's: every note a record (made again from 2.5.0)
        if (!writeThrChart(out, c, err)) return false;  // ADR Engine's .adr: the same, with its own marks
        return done(c.playerNotes + c.opponentNotes, thrPackedName(out)         ? "(threadripper .thr, every note a record, packed with Zstandard)"
                                                     : endsWithI(out, kAdrExt) ? "(ADR Engine .adr)"
                                                                               : "(threadripper .thr)");
    }
    if (endsWithI(out, kAdrcBinFExt)) {  // ADR Engine's ADRC Chart Bin Format: every note a record
        if (!writeAdrcBinF(out, c, err)) return false;
        return done(c.playerNotes + c.opponentNotes, "(ADR Engine .adrcbinf, every note a record)");
    }
    // The Rust Editor's (issue #238): a .bin.zst is its FNFEBIN4 packed, a
    // .bin its FNFEBIN3 when asked (info->rustBin), else iutk's.
    if (const bool packed = endsWithI(out, ".bin.zst"); packed || (endsWithI(out, ".bin") && info && info->rustBin)) {
        if (!writeFnfBin(out, c, packed, err)) return false;
        return done(c.playerNotes + c.opponentNotes,
                    packed ? "(Rust Editor .bin.zst: FNFEBIN4, every note a record)" : "(Rust Editor .bin: FNFEBIN3, every note a record)");
    }
    if (endsWithI(out, ".bin")) {
        if (!writeFnc1(out, c, err)) return false;
        return done(c.playerNotes + c.opponentNotes, "(iutk FNC1, a cell a note)");
    }
    if (endsWithI(out, ".json")) {  // Psych's JSON, which every FNF engine reads (issue #78)
        if (!writeChartAsJson(out, c, err)) return false;
        return done(c.playerNotes + c.opponentNotes, "(Psych JSON)");
    }
    if (isMidiName(out)) {  // a MIDI file, every note a MIDI note of its own, at the PPQ chosen (issue #233)
        MidiWriteStats ms;
        const int ppq = midiPpq();
        if (!writeChartMidi(out, c, ppq, err, &ms)) return false;
        return done(c.playerNotes + c.opponentNotes, "(MIDI, " + std::to_string(ppq) + " PPQ, " + std::to_string(ms.tracks) +
                                                         " tracks" + (ms.sniffKeys ? ", SNIFF's keys" : "") + ")");
    }
    err = "write .ghx, .json, .ghc, .ghb, .ghn, .thr, .thr.zst, .adr, .adrcbinf, .bin, .bin.zst or .mid";
    return false;
}

// A chart packed with Zstandard (<chart>.ghx.zst, 2.9.1; zst_file.hpp):
// unpacked as it is into the file it holds, when the disk has room for it
// (with 1 GiB to spare, as a listed .ghx asks).
static int unpackChartFile(const std::string& in, const std::string& out) {
    namespace fs = std::filesystem;
    auto u8p = [](const std::string& s) { return fs::path(std::u8string(s.begin(), s.end())); };
    const std::string inner = zst::unpackedName(in);
    const size_t dot = inner.find_last_of("./\\");
    const std::string ext = dot != std::string::npos && inner[dot] == '.' ? inner.substr(dot) : "";
    if (ext.empty() || !endsWithI(out, ext)) {
        std::fprintf(stderr, "%s -> %s: a .zst unpacks to what it holds (%s): give a %s to write\n", in.c_str(), out.c_str(),
                     inner.c_str(), ext.empty() ? "file" : ext.c_str());
        return 1;
    }
    uint64_t size = 0;
    std::string why;
    const bool known = zst::seekableSize(in, size, why);
    if (known) {
        std::error_code ec;
        const fs::path dir = u8p(out).parent_path();
        const fs::space_info sp = fs::space(dir.empty() ? fs::path(".") : dir, ec);
        if (!ec && double(size) + double(1u << 30) > double(sp.available)) {
            std::fprintf(stderr, "%s -> %s: unpacked it takes %s bytes and the disk has %s free\n", in.c_str(), out.c_str(),
                         Count(size).grouped().c_str(), Count(uint64_t(sp.available)).grouped().c_str());
            return 1;
        }
    }
    const auto t0 = std::chrono::steady_clock::now();
    int shown = -1;
    std::string err;
    const bool ok = zst::unpack(in, out, err, [&](uint64_t done, uint64_t total) {
        const int pct = total ? int(double(done) * 100.0 / double(total)) : -1;
        if (pct >= 0 && pct != shown) {
            shown = pct;
            std::fprintf(stderr, "\r%s: %d%%", out.c_str(), pct);
            std::fflush(stderr);
        }
        return true;
    });
    if (shown >= 0) std::fprintf(stderr, "\n");
    if (!ok) {
        std::fprintf(stderr, "%s -> %s: %s\n", in.c_str(), out.c_str(), err.c_str());
        return 1;
    }
    std::error_code ec;
    const uint64_t bytes = uint64_t(fs::file_size(u8p(out), ec));
    std::printf("%s -> %s: unpacked (zstd), %s bytes, %.2f s\n", in.c_str(), out.c_str(), Count(bytes).grouped().c_str(),
                std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count());
    return 0;
}

int convertChartFile(const std::string& in, const std::string& out, const std::string& title, double offsetMs, double bpm,
                     const FlpSongOptions* flpOpt) {
    const bool hasFlpOpt = flpOpt && (flpOpt->flpAccurate || !flpOpt->playerChannels.empty() ||
                                      !flpOpt->opponentChannels.empty() || !flpOpt->offChannels.empty() ||
                                      !flpOpt->keyChannels.empty() || !flpOpt->altChannels.empty());
    if (hasFlpOpt) {
        std::string flpFile;
        int flpPat = -1;
        if (!(flpChartPath(in, flpFile, flpPat) && flpPat == kFlpWholeSong)) {
            std::fprintf(stderr, "%s -> %s: --flp-accurate and --*-channels apply to an FL Studio project's song (song.flp#playlist)\n",
                         in.c_str(), out.c_str());
            return 1;
        }
    }
    // A .zst to what it holds (x.ghx.zst to a .ghx): unpacked, byte for
    // byte. A .ghx packed so to any other format: read where it is, every
    // note, nothing unpacked to the disk (zst_file.hpp).
    // ADR Engine's FNFEBIN packed (x.bin.zst) is a chart: read as one, unpacked only into its .bin.
    const bool adrPacked = endsWithI(in, ".bin.zst") && adrChartKind(in) == AdrChartKind::FnfBin;
    // A .thr.zst (issue #246) likewise: unpacked only into the archive it holds (x.thr).
    const std::string thrInner = thrPackedName(in) ? zst::unpackedName(in) : std::string();
    const bool thrPacked = !thrInner.empty() && !endsWithI(out, thrInner.substr(thrInner.size() - 4));
    const bool oldSplit = splitGhxToRewrite(in);
    if (endsWithI(in, ".zst") && !(zst::isPackedChart(in) && !endsWithI(out, ".ghx")) && !(adrPacked && !endsWithI(out, ".bin")) &&
        !thrPacked && !oldSplit)
        return unpackChartFile(in, out);
    // A .thr into x.thr.zst, or a .ghx into x.ghx.zst, the chart unchanged: packed byte for byte.
    const bool thrToPacked = thrPackedName(out) && thrBundleName(in) && !thrPackedName(in) && in.find('#') == std::string::npos &&
                             endsWithI(in, zst::unpackedName(out).substr(zst::unpackedName(out).size() - 4));
    if (((zst::isPackedChart(out) && endsWithI(in, kGhxExt)) || thrToPacked) && title.empty() && offsetMs == 0 && bpm <= 0 &&
        !hasFlpOpt && !oldSplit) {
        // A .ghx into x.ghx.zst (2.9.1): packed byte for byte, as it is.
        namespace fs = std::filesystem;
        auto u8p = [](const std::string& s) { return fs::path(std::u8string(s.begin(), s.end())); };
        const auto t0 = std::chrono::steady_clock::now();
        int shown = -1;
        std::string err;
        const bool ok = zst::packFile(in, out, err, [&](uint64_t done, uint64_t total) {
            const int pct = total ? int(double(done) * 100.0 / double(total)) : -1;
            if (pct >= 0 && pct != shown) {
                shown = pct;
                std::fprintf(stderr, "\r%s: %d%%", out.c_str(), pct);
                std::fflush(stderr);
            }
            return true;
        });
        if (shown >= 0) std::fprintf(stderr, "\n");
        if (!ok) {
            std::fprintf(stderr, "%s -> %s: %s\n", in.c_str(), out.c_str(), err.c_str());
            return 1;
        }
        std::error_code ec;
        const uint64_t bytes = uint64_t(fs::file_size(u8p(out), ec));
        std::printf("%s -> %s: packed (zstd, seekable), %s bytes, %.2f s\n", in.c_str(), out.c_str(), Count(bytes).grouped().c_str(),
                    std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count());
        return 0;
    }
    std::string err;
    ChartConvertInfo info;
    if (!convertChart(in, out, err, &info, title, offsetMs, bpm, flpOpt)) {
        std::fprintf(stderr, "%s -> %s: %s\n", in.c_str(), out.c_str(), err.c_str());
        return 1;
    }
    std::printf("%s -> %s: %s notes%s%s, %s bytes, %.2f s\n", in.c_str(), info.written.c_str(), info.notes.shown().c_str(),
                info.detail.empty() ? "" : " ", info.detail.c_str(), Count(info.outBytes).grouped().c_str(), info.seconds);
    return 0;
}

}  // namespace gh
