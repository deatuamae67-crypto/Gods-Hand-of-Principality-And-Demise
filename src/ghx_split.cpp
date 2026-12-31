// Pulseforge Rewrite. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

// A .ghx in files of its own, every note a bit (or a record) of its own (3.0.5): see ghx_split.hpp.

#include "ghx_split.hpp"

#include <algorithm>
#include <ostream>
#include <deque>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string_view>
#include <thread>
#include <unordered_map>

#include "chart.hpp"
#include "common.hpp"
#include "count_charts.hpp"
#include "ghx_chart.hpp"
#include "ghx_cm.hpp"
#include "ghx_listed.hpp"
#include "json.hpp"
#include "miniz.h"
#include "sha256.hpp"
#include "vfs.hpp"
#include "zst_file.hpp"
#include "zstd.h"

namespace gh {

namespace {

namespace fs = std::filesystem;

std::atomic<int> gLayout{int(GhxLayout::Split)};
std::atomic<int> gCodec{int(GhxSplitCodec::Max)};
std::atomic<int> gNotes{int(GhxSplitNotes::Bits)};

[[noreturn]] void bad(const std::string& why) { throw std::runtime_error(why); }

fs::path u8path(const std::string& s) { return fs::path(std::u8string(s.begin(), s.end())); }

FILE* openFile(const std::string& path, const char* mode) {
#if defined(_WIN32)
    const std::wstring m(mode, mode + std::strlen(mode));
    return _wfopen(u8path(path).wstring().c_str(), m.c_str());
#else
    return std::fopen(path.c_str(), mode);
#endif
}

// ------------------------------------------------------------- layout ----

constexpr char kMagic[4] = {'G', 'H', 'X', 'B'};
constexpr char kFooterTag[4] = {'B', 'X', 'H', 'G'};
constexpr char kFrameTag[4] = {'G', 'X', 'F', '1'};
constexpr char kDirTag[4] = {'D', 'I', 'R', '1'};
constexpr uint8_t kVersion = 1;         // each note a bit (GHX notes > Bits); the files in frames, stored or Zstandard
constexpr uint8_t kVersionRecords = 2;  // each note a record of its own (GHX notes > Records); the same frames
constexpr uint8_t kVersionCm = 3;       // the chart as one stream of the engine's own context mixing (ghx_cm.hpp), each place's notes one number (read only)
constexpr uint8_t kVersionBlocks = 4;   // the same, each place's notes in blocks of 2^20 at most, each block coded (3.0.7, issue #266)
bool isCmVersion(unsigned v) { return v == kVersionCm || v == kVersionBlocks; }
constexpr size_t kCmHead = 5, kCmTail = 4;            // "GHXB" and the version; the CRC-32 of all before it
constexpr uint64_t kCmMaxBytes = uint64_t(1) << 31;  // a version 3 or 4 file at most
constexpr size_t kHeaderBytes = 16, kFooterBytes = 56;
constexpr size_t kDataHead = 24, kNotesHead = 64;  // a frame's header (with its tag), then its payload, then its SHA-256

enum Codec : uint8_t { kStored = 0, kZstd = 2 };
enum Kind : uint8_t { kData = 0, kBitmap = 1, kUnary = 2, kList = 3, kRecords = 4 };
constexpr uint16_t kRunFlag = 1;  // a frame of one place's notes alone, going on with the place before it

constexpr size_t kDataFrameRaw = 8u << 20;          // a data file's frames, unpacked
constexpr uint64_t kMixedBits = uint64_t(1) << 26;  // a version 1 notes frame's bits (8 MiB), runs aside
constexpr uint64_t kRunMin = uint64_t(1) << 20;     // notes in one place past which they go in frames of their own
constexpr uint64_t kRawCap = uint64_t(1) << 30;     // the most a data file, or a notes frame not a run, unpacks to
constexpr uint32_t kRleBlock = 128u << 10;          // Zstandard's largest block
constexpr uint64_t kRunBlocks = uint64_t(1) << 20;  // blocks in a run frame at most (2^40 notes)
constexpr uint64_t kRunRawCap = kRunBlocks * kRleBlock;
constexpr size_t kMaxTypes = 4095;                    // a note's type index has 12 bits
constexpr uint64_t kMaxChannels = uint64_t(1) << 24;  // kinds of note in one chart

// The files every split .ghx has, in the order they are written.
constexpr const char* kSong = "song.json";
constexpr const char* kStage = "stage.json";
constexpr const char* kSections = "sections.json";
constexpr const char* kEvents = "events.json";
constexpr const char* kChartPart = "chart.json";
constexpr const char* kTypes = "types.json";
constexpr const char* kChannels = "channels.bin";
constexpr const char* kRows = "rows.bin";
constexpr const char* kNotes = "notes.bin";

// The song's keys that are its background: stage.json.
bool stageKey(std::string_view k) {
    return k == "stage" || k == "player1" || k == "player2" || k == "player3" || k == "gfVersion";
}

// -------------------------------------------------------------- bytes ----

void put8(std::string& s, unsigned v) { s += char(v & 0xFF); }
void put16(std::string& s, unsigned v) {
    for (int i = 0; i < 2; ++i) s += char((v >> (8 * i)) & 0xFF);
}
void put32(std::string& s, uint32_t v) {
    for (int i = 0; i < 4; ++i) s += char((v >> (8 * i)) & 0xFF);
}
void put64(std::string& s, uint64_t v) {
    for (int i = 0; i < 8; ++i) s += char((v >> (8 * i)) & 0xFF);
}
void putVar(std::string& s, uint64_t v) {
    while (v >= 0x80) {
        s += char(v | 0x80);
        v >>= 7;
    }
    s += char(v);
}
uint64_t varLen(uint64_t v) {
    uint64_t n = 1;
    while (v >= 0x80) {
        v >>= 7;
        ++n;
    }
    return n;
}
uint64_t zigzag(int64_t v) { return (uint64_t(v) << 1) ^ uint64_t(v >> 63); }
int64_t unzigzag(uint64_t v) { return int64_t(v >> 1) ^ -int64_t(v & 1); }
uint64_t get64(const unsigned char* p) {
    uint64_t v = 0;
    for (int i = 7; i >= 0; --i) v = v << 8 | p[i];
    return v;
}
uint32_t get32(const unsigned char* p) { return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24; }
unsigned get16(const unsigned char* p) { return unsigned(p[0]) | unsigned(p[1]) << 8; }

// Bytes read in order; past their end, or a number past 64 bits, is an error.
struct In {
    const unsigned char* p = nullptr;
    const unsigned char* e = nullptr;
    explicit In(std::string_view s)
        : p(reinterpret_cast<const unsigned char*>(s.data())), e(reinterpret_cast<const unsigned char*>(s.data()) + s.size()) {}
    bool done() const { return p == e; }
    uint64_t var() {
        uint64_t v = 0;
        for (int sh = 0; sh < 64; sh += 7) {
            if (p == e) bad("cut short");
            const unsigned b = *p++;
            if (sh == 63 && b > 1) bad("a number past 64 bits");
            v |= uint64_t(b & 0x7F) << sh;
            if (!(b & 0x80)) return v;
        }
        bad("a number past 64 bits");
    }
    uint32_t u32() {
        if (e - p < 4) bad("cut short");
        const uint32_t v = get32(p);
        p += 4;
        return v;
    }
    unsigned u8() {
        if (p == e) bad("cut short");
        return *p++;
    }
};

// A time as a number that orders as the times do (and tells -0 from 0): the
// rows' times kept to the bit.
uint64_t keyOf(double t) {
    uint64_t b;
    std::memcpy(&b, &t, 8);
    return (b >> 63) ? ~b : (b | (uint64_t(1) << 63));
}
double timeOf(uint64_t k) {
    const uint64_t b = (k >> 63) ? (k & ~(uint64_t(1) << 63)) : ~k;
    double t;
    std::memcpy(&t, &b, 8);
    return t;
}

uint32_t floatBits(float f) {
    uint32_t b;
    std::memcpy(&b, &f, 4);
    return b;
}
float bitsFloat(uint32_t b) {
    float f;
    std::memcpy(&f, &b, 4);
    return f;
}

std::string_view sv(const std::array<uint8_t, 32>& h) { return {reinterpret_cast<const char*>(h.data()), h.size()}; }

// --------------------------------------------------------- Zstandard ----

// These bytes as a Zstandard frame (level 19, as `zstd -19` packs them), or
// as they are (stored: a few bytes, what packing does not make smaller, or
// everything when the chart is written unpacked).
void pack(std::string_view raw, unsigned& codec, std::string& out, bool stored) {
    codec = kStored;
    out.assign(raw.data(), raw.size());
    if (raw.size() < 64 || stored) return;
    struct Ctx {
        ZSTD_CCtx* c = ZSTD_createCCtx();
        ~Ctx() { ZSTD_freeCCtx(c); }
    };
    thread_local Ctx ctx;
    if (!ctx.c) return;
    std::string z(ZSTD_compressBound(raw.size()), '\0');
    const size_t n = ZSTD_compressCCtx(ctx.c, z.data(), z.size(), raw.data(), raw.size(), 19);
    if (!ZSTD_isError(n) && n < out.size()) {
        codec = kZstd;
        out.assign(z.data(), n);
    }
}

// A Zstandard frame of `bytes` bytes of one value (0xFF, eight notes a
// byte, or a note's record again and again), as zstd itself packs such
// bytes: a block of one byte repeated (RLE) for each 128 KiB, the frame's
// size in it, no checksum of its own (the frame's SHA-256 checks it).
struct RleFrame {
    uint64_t bytes = 0;
    uint8_t byte = 0xFF;
    static constexpr uint64_t kHead = 14;
    uint64_t blocks() const { return (bytes + kRleBlock - 1) / kRleBlock; }
    uint64_t size() const { return kHead + 4 * blocks(); }
    std::string head() const {
        std::string h;
        put32(h, 0xFD2FB528u);
        put8(h, 0xC0);  // its size in 8 bytes, a window, no checksum, no dictionary
        put8(h, 0x38);  // a window of 2^17
        put64(h, bytes);
        return h;
    }
    // Blocks [from, from + n) into out.
    void blocksInto(uint64_t from, uint64_t n, std::string& out) const {
        const uint64_t all = blocks();
        for (uint64_t b = from; b < from + n; ++b) {
            const uint32_t len = b + 1 < all ? kRleBlock : uint32_t(bytes - (all - 1) * kRleBlock);
            const uint32_t h = (len << 3) | (1u << 1) | (b + 1 == all ? 1u : 0u);
            out += char(h & 0xFF);
            out += char((h >> 8) & 0xFF);
            out += char((h >> 16) & 0xFF);
            out += char(byte);
        }
    }
};

// Whether a Zstandard frame is only blocks of the byte `byte` repeated (RLE),
// `raw` bytes in all, as a run of notes packs: the bytes it unpacks to are
// known without unpacking them then. False for anything else (unpacked, as
// any frame is).
bool rleRun(const unsigned char* p, uint64_t n, uint64_t raw, unsigned byte) {
    if (n < 6 || get32(p) != 0xFD2FB528u) return false;
    const unsigned fhd = p[4];
    const unsigned fcsFlag = fhd >> 6, single = (fhd >> 5) & 1, checksum = (fhd >> 2) & 1, dict = fhd & 3;
    if ((fhd >> 3) & 1) return false;  // reserved
    uint64_t at = 5;
    if (!single) ++at;  // the window
    const unsigned dictBytes = dict == 0 ? 0 : dict == 1 ? 1 : dict == 2 ? 2 : 4;
    if (at + dictBytes > n) return false;
    for (unsigned i = 0; i < dictBytes; ++i)
        if (p[at + i]) return false;  // a dictionary: not a frame this knows
    at += dictBytes;
    const unsigned fcsBytes = fcsFlag == 0 ? (single ? 1 : 0) : fcsFlag == 1 ? 2 : fcsFlag == 2 ? 4 : 8;
    if (at + fcsBytes > n) return false;
    if (fcsBytes) {
        uint64_t fcs = 0;
        for (unsigned i = 0; i < fcsBytes; ++i) fcs |= uint64_t(p[at + i]) << (8 * i);
        if (fcsBytes == 2) fcs += 256;
        if (fcs != raw) return false;
    }
    at += fcsBytes;
    uint64_t got = 0;
    for (;;) {
        if (at + 4 > n) return false;
        const uint32_t h = uint32_t(p[at]) | uint32_t(p[at + 1]) << 8 | uint32_t(p[at + 2]) << 16;
        const uint32_t len = h >> 3;
        if (((h >> 1) & 3) != 1 || len > kRleBlock || p[at + 3] != byte) return false;  // not that byte repeated
        at += 4;
        got += len;
        if (got > raw) return false;
        if (h & 1) break;  // the last block
    }
    if (checksum) at += 4;
    return at == n && got == raw;
}

// The bytes a Zstandard frame unpacks to, a piece at a time.
void unpackZstd(std::string_view payload, uint64_t raw, const std::function<void(const unsigned char*, size_t)>& take) {
    std::unique_ptr<ZSTD_DStream, size_t (*)(ZSTD_DStream*)> ds(ZSTD_createDStream(), ZSTD_freeDStream);
    if (!ds) bad("out of memory");
    ZSTD_initDStream(ds.get());
    std::string buf(size_t(std::min<uint64_t>(std::max<uint64_t>(raw, 1), 1u << 20)), '\0');
    ZSTD_inBuffer in{payload.data(), payload.size(), 0};
    uint64_t got = 0;
    for (;;) {
        ZSTD_outBuffer out{buf.data(), buf.size(), 0};
        const size_t r = ZSTD_decompressStream(ds.get(), &out, &in);
        if (ZSTD_isError(r)) bad(std::string("a damaged frame (") + ZSTD_getErrorName(r) + ")");
        got += out.pos;
        if (got > raw) bad("a frame longer than it says");
        if (out.pos) take(reinterpret_cast<const unsigned char*>(buf.data()), out.pos);
        if (r == 0 && in.pos == in.size) break;
        if (out.pos == 0 && in.pos == in.size) bad("a frame cut short");
    }
    if (got != raw) bad("a frame shorter than it says");
}

// ------------------------------------------------------------ writing ----

// The file being written, through a FILE (a .ghx, or the pipe that packs a
// .ghx.zst): its bytes, each file's frames and their hashes.
struct Sink {
    FILE* f = nullptr;
    uint64_t at = 0;
    bool stored = false;  // nothing packed (Options > GHX compression > None)
    struct Part {
        std::string name;
        uint64_t offset = 0, bytes = 0, frames = 0, raw = 0;
        Sha256 chain;  // over its frames' hashes
        std::array<uint8_t, 32> chainHash{};
    };
    std::vector<Part> parts;
    Sha256* frameHash = nullptr;
    void write(const void* p, size_t n) {
        if (n && std::fwrite(p, 1, n, f) != n) bad("cannot write it (is the disk full?)");
        at += n;
        if (frameHash) frameHash->update(p, n);
    }
    void write(std::string_view s) { write(s.data(), s.size()); }
    void begin(const char* name) {
        Part p;
        p.name = name;
        p.offset = at;
        parts.push_back(std::move(p));
    }
    void end() {
        Part& p = parts.back();
        p.bytes = at - p.offset;
        p.chainHash = p.chain.finish();
    }
    void endFrame(Sha256& h, uint64_t raw) {
        frameHash = nullptr;
        const auto sha = h.finish();
        write(sha.data(), sha.size());
        Part& p = parts.back();
        p.chain.update(sha.data(), sha.size());
        ++p.frames;
        p.raw += raw;
    }
    // A frame: its tag, header and payload, then their SHA-256.
    void frame(std::string_view head, std::string_view payload, uint64_t raw) {
        Sha256 h;
        frameHash = &h;
        write(kFrameTag, 4);
        write(head);
        write(payload);
        endFrame(h, raw);
    }
    // A run frame: its payload made as it is written (a Zstandard frame of RLE blocks).
    void runFrame(std::string_view head, const RleFrame& rf) {
        Sha256 h;
        frameHash = &h;
        write(kFrameTag, 4);
        write(head);
        write(rf.head());
        std::string chunk;
        const uint64_t all = rf.blocks();
        for (uint64_t b = 0; b < all;) {
            const uint64_t n = std::min<uint64_t>(all - b, 1u << 16);
            chunk.clear();
            rf.blocksInto(b, n, chunk);
            write(chunk);
            b += n;
        }
        endFrame(h, rf.bytes);
    }
};

std::string dataHead(unsigned codec, uint64_t payload, uint64_t raw) {
    std::string h;
    put8(h, codec);
    put8(h, kData);
    put16(h, 0);
    put64(h, payload);
    put64(h, raw);
    return h;  // 20 bytes after the tag
}

// A data file: its bytes in frames of up to 8 MiB, each packed.
void writeData(Sink& s, const char* name, std::string_view raw) {
    s.begin(name);
    size_t at = 0;
    do {
        const std::string_view piece = raw.substr(at, kDataFrameRaw);
        unsigned codec = 0;
        std::string payload;
        pack(piece, codec, payload, s.stored);
        s.frame(dataHead(codec, payload.size(), piece.size()), payload, piece.size());
        at += piece.size();
    } while (at < raw.size());
    s.end();
}

// Where the notes are: the row, the place in it (in the frame's list of
// kinds of note), and whether that place has notes already.
struct State {
    uint64_t row = 0;
    uint32_t slot = 0;
    bool open = false;
};

std::string notesHead(unsigned codec, Kind kind, uint16_t flags, uint64_t payload, uint64_t raw, uint64_t bits, uint64_t ones,
                      const State& st, uint32_t activeBytes) {
    std::string h;
    put8(h, codec);
    put8(h, kind);
    put16(h, flags);
    put64(h, payload);
    put64(h, raw);
    put64(h, bits);
    put64(h, ones);
    put64(h, st.row);
    put32(h, st.slot);
    put32(h, activeBytes);
    put8(h, st.open ? 1 : 0);
    h.append(7, '\0');
    return h;  // 60 bytes after the tag
}

// A place: one time of one section's notes (a row), one kind of note, and
// its notes - each a bit of notes.bin.
struct Cell {
    uint64_t key;  // the row's time (keyOf)
    uint64_t n;    // its notes
    uint32_t ch;   // its kind (channels.bin)
};

// The notes, each a bit of their own (version 1), frame by frame, each frame
// packed and hashed on its own: the notes as a matrix of 0s and 1s, the
// rows (times) by the kinds of note a frame walks in each - a bitmap frame
// gives each place one bit (1, a note; 0, none), a unary frame gives a place
// a 1 for each of its notes and a 0 to end it, and a list frame names each
// note's kind (a byte each). A place of a million notes or more goes on in
// frames of its ones alone: 0xFF again and again, packed as Zstandard packs
// such bytes (or, nothing packed, frames of them written again).
class NotesWriter {
public:
    NotesWriter(Sink& s, GhxProgress* prog) : s_(s), prog_(prog) {}

    // A frame of rows begins (active: the kinds a bitmap or unary frame
    // walks in each row, in order).
    void begin(Kind kind, const std::vector<uint32_t>& active) {
        kind_ = kind;
        active_ = active;
        activeBytes_.clear();
        if (kind != kList) {
            putVar(activeBytes_, active_.size());
            for (size_t i = 0; i < active_.size(); ++i) putVar(activeBytes_, i ? active_[i] - active_[i - 1] : active_[i]);
        }
        startFrame();
    }
    // One row's places, by kind.
    void row(const Cell* cells, size_t n) {
        if (kind_ == kList) {
            uint32_t prev = 0;
            for (size_t i = 0; i < n; ++i) {
                putVar(list_, uint64_t(cells[i].ch - prev) + 1);
                list_.append(size_t(cells[i].n - 1), char(1));  // the same kind again: each note its own
                prev = cells[i].ch;
                ones_ += cells[i].n;
                note(cells[i].n);
            }
            list_ += char(0);
            ++st_.row;
            return;
        }
        size_t i = 0;
        for (uint32_t slot = 0; slot < active_.size(); ++slot) {
            uint64_t k = 0;
            if (i < n && cells[i].ch == active_[slot]) k = cells[i++].n;
            if (kind_ == kBitmap) {
                appendBits(k != 0, 1);
                if (k) {
                    ++ones_;
                    note(1);
                }
            } else {
                ones(k);
                zero();
            }
        }
        if (i != n) bad("a row of kinds of note its frame does not have");
        if (kind_ == kBitmap) ++st_.row;
    }
    void end() { flush(); }

private:
    void startFrame() {
        start_ = st_;
        bits_.clear();
        nbits_ = 0;
        list_.clear();
        ones_ = 0;
    }
    void note(uint64_t k) {
        pending_ += k;
        if (prog_ && pending_ >= (uint64_t(1) << 20)) {
            if (!ghxProgressWritten(pending_)) bad(kGhxStopped);
            pending_ = 0;
        }
    }
    void appendBits(bool one, uint64_t k) {
        while (k) {
            if (nbits_ % 8 == 0) {
                if (one && k >= 8) {  // whole bytes at once
                    const uint64_t bytes = k / 8;
                    bits_.append(size_t(bytes), char(0xFF));
                    nbits_ += bytes * 8;
                    k -= bytes * 8;
                    continue;
                }
                bits_ += char(0);
            }
            const unsigned at = unsigned(nbits_ % 8);
            const unsigned take = unsigned(std::min<uint64_t>(k, 8 - at));
            if (one) bits_.back() = char(static_cast<unsigned char>(bits_.back()) | (((1u << take) - 1) << at));
            nbits_ += take;
            k -= take;
        }
    }
    void zero() {
        if (nbits_ >= kMixedBits) flush();
        appendBits(false, 1);
        st_.open = false;
        if (++st_.slot == active_.size()) {
            st_.slot = 0;
            ++st_.row;
        }
    }
    void ones(uint64_t k) {
        while (k) {
            if (k >= kRunMin && st_.open) {
                // Notes past a million in one place: frames of ones of their
                // own, packed as zstd packs them (a block of 0xFF repeated for
                // each 128 KiB: a million notes in 4 bytes), or - nothing
                // packed - 8 MiB of 0xFF written again and again.
                flush();
                if (s_.stored) {
                    const uint64_t per = kDataFrameRaw;  // bytes a frame
                    const std::string raw(size_t(std::min<uint64_t>(k / 8, per)), char(0xFF));
                    while (k / 8 >= raw.size()) {
                        const uint64_t bits = uint64_t(raw.size()) * 8;
                        s_.frame(notesHead(kStored, kUnary, kRunFlag, raw.size(), raw.size(), bits, bits, st_, 0), raw, raw.size());
                        k -= bits;
                        note(bits);
                    }
                } else {
                    while (k >= 8) {
                        RleFrame rf;
                        rf.bytes = std::min<uint64_t>(k / 8, kRunRawCap);
                        const uint64_t bits = rf.bytes * 8;
                        s_.runFrame(notesHead(kZstd, kUnary, kRunFlag, rf.size(), rf.bytes, bits, bits, st_, 0), rf);
                        k -= bits;
                        note(bits);
                    }
                }
                startFrame();
                continue;
            }
            if (nbits_ >= kMixedBits) flush();
            // A place of many notes opens with one here (a run frame goes on with an open place).
            const uint64_t take = k >= kRunMin ? 1 : std::min<uint64_t>(k, kMixedBits - nbits_);
            appendBits(true, take);
            ones_ += take;
            st_.open = true;
            k -= take;
            note(take);
        }
    }
    void flush() {
        if (kind_ == kList) {
            if (list_.empty()) return;
            unsigned codec = 0;
            std::string payload;
            pack(list_, codec, payload, s_.stored);
            s_.frame(notesHead(codec, kList, 0, payload.size(), list_.size(), 0, ones_, start_, 0), payload, list_.size());
            startFrame();
            return;
        }
        if (nbits_ == 0) return;
        std::string raw = activeBytes_;
        raw += bits_;
        unsigned codec = 0;
        std::string payload;
        pack(raw, codec, payload, s_.stored);
        s_.frame(notesHead(codec, kind_, 0, payload.size(), raw.size(), nbits_, ones_, start_, uint32_t(activeBytes_.size())),
                 payload, raw.size());
        startFrame();
    }

    Sink& s_;
    GhxProgress* prog_ = nullptr;
    uint64_t pending_ = 0;
    Kind kind_ = kList;
    std::vector<uint32_t> active_;
    std::string activeBytes_, bits_, list_;
    uint64_t nbits_ = 0, ones_ = 0;
    State st_, start_;
};

// The notes, each a record of its own (version 2): varint(kind * 2 + next),
// kind its place in channels.bin (lane, hold, type, alt) and next 1 when the
// note is at the next time of rows.bin (the chart's first note too), 0 when
// at the same time as the note before it; a time's notes by kind, a kind's
// notes together. No record stands for more than the one note it is. In
// frames of up to 8 MiB of records, each packed and hashed on its own; a
// place of a million notes or more goes on in frames of its records alone:
// one byte again and again, packed as Zstandard packs such bytes (a block
// of the byte for each 128 KiB), or a record of more bytes in frames packed
// once and written again.
class RecordsWriter {
public:
    RecordsWriter(Sink& s, GhxProgress* prog) : s_(s), prog_(prog) {}

    // A place: n notes (one or more) of kind ch, at the next time or the same.
    void place(uint32_t ch, uint64_t n, bool next) {
        if (n == 0) bad("a place without notes");
        if (buf_.size() + 10 > kDataFrameRaw) flush();
        putVar(buf_, uint64_t(ch) * 2 + (next ? 1 : 0));
        ++notes_;
        note(1);
        if (next) ++st_.row;
        st_.slot = ch;
        st_.open = true;
        std::string same;  // each of its other notes' record: the same kind, at the same time
        putVar(same, uint64_t(ch) * 2);
        for (--n; n;) {
            if (n >= kRunMin && same.size() == 1 && !s_.stored) {
                flush();
                while (n >= kRunMin) {
                    RleFrame rf;
                    rf.byte = uint8_t(same[0]);
                    rf.bytes = std::min<uint64_t>(n, kRunRawCap);
                    s_.runFrame(notesHead(kZstd, kRecords, kRunFlag, rf.size(), rf.bytes, 0, rf.bytes, st_, 0), rf);
                    n -= rf.bytes;
                    note(rf.bytes);
                }
                startFrame();
                continue;
            }
            const uint64_t per = kDataFrameRaw / same.size();
            if (n >= per && (same.size() > 1 || s_.stored)) {
                flush();
                std::string raw;
                raw.reserve(size_t(per * same.size()));
                for (uint64_t i = 0; i < per; ++i) raw += same;
                unsigned codec = 0;
                std::string payload;
                pack(raw, codec, payload, s_.stored);
                const std::string head = notesHead(codec, kRecords, 0, payload.size(), raw.size(), 0, per, st_, 0);
                for (; n >= per; n -= per) {
                    s_.frame(head, payload, raw.size());
                    note(per);
                }
                startFrame();
                continue;
            }
            if (buf_.size() + same.size() > kDataFrameRaw) flush();
            const uint64_t take = std::min<uint64_t>(n, (kDataFrameRaw - buf_.size()) / same.size());
            if (same.size() == 1) {
                buf_.append(size_t(take), same[0]);
            } else {
                for (uint64_t i = 0; i < take; ++i) buf_ += same;
            }
            notes_ += take;
            n -= take;
            note(take);
        }
    }
    void end() { flush(); }

private:
    void startFrame() {
        start_ = st_;
        buf_.clear();
        notes_ = 0;
    }
    void note(uint64_t k) {
        pending_ += k;
        if (prog_ && pending_ >= (uint64_t(1) << 20)) {
            if (!ghxProgressWritten(pending_)) bad(kGhxStopped);
            pending_ = 0;
        }
    }
    void flush() {
        if (!buf_.empty()) {
            unsigned codec = 0;
            std::string payload;
            pack(buf_, codec, payload, s_.stored);
            s_.frame(notesHead(codec, kRecords, 0, payload.size(), buf_.size(), 0, notes_, start_, 0), payload, buf_.size());
        }
        startFrame();
    }

    Sink& s_;
    GhxProgress* prog_ = nullptr;
    uint64_t pending_ = 0, notes_ = 0;
    std::string buf_;
    State st_, start_;  // st_: rows begun, the last note's kind, whether a note came before
};

// The chart's JSON in its files.
struct Parts {
    std::string song = "{}", stage = "{}", sections = "[]", events, chart;  // events, chart: "" when the chart has none
    size_t arrays = 0;  // sectionNotes arrays with their place in the notes
};

// A sectionNotes array's place in the notes: its first element, alone in
// an object (as reading a chart's JSON leaves it, the elements kept after it).
const json::Value* markerOf(const json::Document& d, const json::Value& section) {
    if (section.type != json::Type::Object) return nullptr;
    const json::Value* arr = d.get(section, "sectionNotes");
    if (!arr || arr->type != json::Type::Array || !d.size(*arr)) return nullptr;
    const json::Value& m = d.at(*arr, 0);
    return m.type == json::Type::Object && d.size(m) == 1 ? d.get(m, "__gh_stream") : nullptr;
}

// The song's files. False with err empty: not Psych's layout (song.notes
// sections, or Psych 1.0's at the top, each array of notes in its place in
// order) - written from the chart as the game reads it then.
bool splitSkeleton(const std::string& skeleton, size_t arrays, Parts& out, std::string& err) {
    json::Document d;
    std::string perr;
    if (!d.parse(skeleton, &perr)) {
        err = "the chart's JSON: " + perr;
        return false;
    }
    const json::Value& root = d.root();
    if (root.type != json::Type::Object) return false;
    const json::Value* songObj = d.get(root, "song");
    bool wrapped = true;
    if (!songObj || songObj->type != json::Type::Object) {
        songObj = &root;  // Psych 1.0: the song's fields at the top (GHX keeps them inside "song")
        wrapped = false;
    }
    const json::Value* notes = d.get(*songObj, "notes");
    if (!notes || notes->type != json::Type::Array) return false;
    out.arrays = 0;
    for (size_t i = 0; i < d.size(*notes); ++i) {
        const json::Value* k = markerOf(d, d.at(*notes, i));
        if (!k) continue;
        if (k->type != json::Type::Number || k->num != double(out.arrays)) return false;
        ++out.arrays;
    }
    if (out.arrays != arrays) return false;
    std::string song = "{", stage = "{";
    bool events = false, sections = false;
    for (size_t i = 0; i < d.size(*songObj); ++i) {
        const std::string_view k = d.keyAt(*songObj, i);
        const json::Value& v = d.valAt(*songObj, i);
        if (k == "notes" || k == "events") {
            bool& seen = k == "notes" ? sections : events;
            if (seen) continue;  // the first, as the game reads it
            seen = true;
            std::string& to = k == "notes" ? out.sections : out.events;
            to.clear();
            d.dump(v, to);
            continue;
        }
        std::string& to = stageKey(k) ? stage : song;
        if (to.size() > 1) to += ',';
        json::Document::dumpString(k, to);
        to += ':';
        d.dump(v, to);
    }
    out.song = song + "}";
    out.stage = stage + "}";
    if (wrapped) {
        std::string chart = "{";
        for (size_t i = 0; i < d.size(root); ++i) {
            const std::string_view k = d.keyAt(root, i);
            if (k == "song") continue;
            if (chart.size() > 1) chart += ',';
            json::Document::dumpString(k, chart);
            chart += ':';
            d.dump(d.valAt(root, i), chart);
        }
        if (chart.size() > 1) out.chart = chart + "}";
    }
    return true;
}

// What the notes are made of: the kinds of note, and the notes in the order
// they are written (array by array, row by row, kind by kind).
struct NotesPlan {
    const StreamedNotes* sn = nullptr;
    std::vector<std::array<uint64_t, 4>> channels;  // noteData, its hold's length (bits), type, alt; in order
    std::vector<uint32_t> order;                    // the notes (their index in sn), as written
    std::vector<uint32_t> chan;                     // each note's kind, by its index in sn
    std::vector<size_t> arrayAt;                    // where each array starts in order, then the end
    std::vector<uint64_t> rowsInArray;
    uint64_t rows = 0, cells = 0;
    Count total;
};

// The row at order[at] (it ends where its time does, or the array): its
// places, the notes of each kind together. Returns where the next row starts.
size_t rowAt(const NotesPlan& p, size_t at, size_t end, std::vector<Cell>& out) {
    out.clear();
    const auto& notes = p.sn->notes;
    const uint64_t key = keyOf(notes[p.order[at]].time);
    for (; at < end; ++at) {
        const uint32_t i = p.order[at];
        if (keyOf(notes[i].time) != key) break;
        const Count c = p.sn->countAt(i);
        if (!c.fits64()) bad("more than 2^64 notes in one place");
        const uint32_t ch = p.chan[i];
        if (!out.empty() && out.back().ch == ch) {
            if (UINT64_MAX - out.back().n < c.w[0]) bad("more than 2^64 notes in one place");
            out.back().n += c.w[0];
        } else {
            out.push_back({key, c.w[0], ch});
        }
    }
    return at;
}

// The row at order[at] as the codec of version 3 takes it: its places,
// each place's notes a Count of any size (past 2^64 too). Returns where the
// next row starts.
size_t placesAt(const NotesPlan& p, size_t at, size_t end, uint64_t& key, std::vector<cm::Place>& out) {
    out.clear();
    const auto& notes = p.sn->notes;
    key = keyOf(notes[p.order[at]].time);
    for (; at < end; ++at) {
        const uint32_t i = p.order[at];
        if (keyOf(notes[i].time) != key) break;
        const uint32_t ch = p.chan[i];
        if (!out.empty() && out.back().ch == ch) out.back().n += p.sn->countAt(i);
        else out.push_back({ch, p.sn->countAt(i)});
    }
    return at;
}

// big: places of any size (version 3), not at most 2^64 notes (version 2).
void planNotes(const StreamedNotes& sn, size_t arrays, NotesPlan& p, bool big) {
    if (sn.rangeStart.size() != arrays + 1 || sn.rangeStart.front() != 0 || sn.rangeStart.back() != sn.notes.size())
        bad("notes outside the song's sections");
    for (size_t a = 0; a < arrays; ++a)
        if (sn.rangeStart[a] > sn.rangeStart[a + 1]) bad("notes outside the song's sections");
    if (sn.types.size() > kMaxTypes) bad("more note types than a chart holds");
    p.sn = &sn;
    // The kinds of note, in order.
    struct KeyHash {
        size_t operator()(const std::pair<uint64_t, uint64_t>& k) const {
            return std::hash<uint64_t>()(k.first * 0x9E3779B97F4A7C15ull ^ k.second);
        }
    };
    std::unordered_map<std::pair<uint64_t, uint64_t>, uint32_t, KeyHash> ids;
    std::vector<std::array<uint64_t, 4>> kinds;
    p.chan.resize(sn.notes.size());
    for (size_t i = 0; i < sn.notes.size(); ++i) {
        const StreamedNote& n = sn.notes[i];
        if (!std::isfinite(n.time)) bad("a note at no time");
        if (std::isnan(n.length)) bad("a hold of a length that is no number");
        if (n.typeIdx() > sn.types.size()) bad("a note of a type the chart does not name");
        const float length = n.length == 0 ? 0.0f : n.length;  // -0 as 0
        const std::array<uint64_t, 4> k{uint64_t(n.noteData()), floatBits(length), n.typeIdx(), n.alt() ? 1u : 0u};
        const auto [it, fresh] = ids.emplace(std::make_pair(k[0] << 32 | k[1], k[2] << 1 | k[3]), uint32_t(kinds.size()));
        if (fresh) {
            if (kinds.size() >= kMaxChannels) bad("more kinds of note than a split .ghx holds");
            kinds.push_back(k);
        }
        p.chan[i] = it->second;
    }
    std::vector<uint32_t> byKind(kinds.size());
    for (uint32_t i = 0; i < byKind.size(); ++i) byKind[i] = i;
    std::sort(byKind.begin(), byKind.end(), [&](uint32_t a, uint32_t b) { return kinds[a] < kinds[b]; });
    std::vector<uint32_t> rank(kinds.size());
    p.channels.resize(kinds.size());
    for (uint32_t r = 0; r < byKind.size(); ++r) {
        rank[byKind[r]] = r;
        p.channels[r] = kinds[byKind[r]];
    }
    for (uint32_t& c : p.chan) c = rank[c];
    // Each array's notes by time, then kind.
    p.order.clear();
    p.order.reserve(sn.notes.size());
    p.arrayAt.assign(1, 0);
    const auto before = [&](uint32_t x, uint32_t y) {
        const uint64_t kx = keyOf(sn.notes[x].time), ky = keyOf(sn.notes[y].time);
        return kx != ky ? kx < ky : p.chan[x] < p.chan[y];
    };
    for (size_t a = 0; a < arrays; ++a) {
        const size_t from = p.order.size();
        for (uint32_t i = sn.rangeStart[a]; i < sn.rangeStart[a + 1]; ++i)
            if (!sn.countAt(i).isZero()) p.order.push_back(i);
        if (!std::is_sorted(p.order.begin() + std::ptrdiff_t(from), p.order.end(), before))
            std::sort(p.order.begin() + std::ptrdiff_t(from), p.order.end(), before);
        p.arrayAt.push_back(p.order.size());
    }
    // The rows, places and notes.
    p.rowsInArray.assign(arrays, 0);
    p.rows = p.cells = 0;
    p.total = Count();
    uint64_t small = 0;
    if (big) {
        std::vector<cm::Place> places;
        uint64_t key = 0;
        for (size_t a = 0; a < arrays; ++a)
            for (size_t at = p.arrayAt[a]; at < p.arrayAt[a + 1];) {
                at = placesAt(p, at, p.arrayAt[a + 1], key, places);
                ++p.rowsInArray[a];
                ++p.rows;
                p.cells += places.size();
                for (const cm::Place& c : places) {
                    if (!c.n.fits64() || UINT64_MAX - small < c.n.w[0]) {
                        p.total += Count(small);
                        small = 0;
                        if (!c.n.fits64()) {
                            p.total += c.n;
                            continue;
                        }
                    }
                    small += c.n.w[0];
                }
            }
        p.total += Count(small);
        return;
    }
    std::vector<Cell> cells;
    for (size_t a = 0; a < arrays; ++a)
        for (size_t at = p.arrayAt[a]; at < p.arrayAt[a + 1];) {
            at = rowAt(p, at, p.arrayAt[a + 1], cells);
            ++p.rowsInArray[a];
            ++p.rows;
            p.cells += cells.size();
            for (const Cell& c : cells) {
                if (UINT64_MAX - small < c.n) {
                    p.total += Count(small);
                    small = 0;
                }
                small += c.n;
            }
        }
    p.total += Count(small);
}

// notes.bin as version 1 holds it: the rows in frames, grouped, each group
// in the form that takes the fewest bits (a bitmap when no place has more
// than one note), about 8 MiB a frame, and places of more than a million
// notes in frames of their own.
void writeNotes(Sink& s, const NotesPlan& p, GhxProgress* prog) {
    s.begin(kNotes);
    NotesWriter w(s, prog);
    struct Cursor {
        size_t a = 0, at = 0;
    };
    // The next row; false: none left.
    const auto next = [&](Cursor& c, std::vector<Cell>& out) {
        while (c.a + 1 < p.arrayAt.size() && c.at >= p.arrayAt[c.a + 1]) ++c.a;
        if (c.a + 1 >= p.arrayAt.size()) return false;
        c.at = rowAt(p, c.at, p.arrayAt[c.a + 1], out);
        return true;
    };
    constexpr uint64_t kNever = UINT64_MAX;
    std::vector<Cell> row;
    std::vector<uint32_t> active, merged;
    Cursor cur;
    for (;;) {
        const Cursor start = cur;
        active.clear();
        uint64_t rows = 0, notes = 0, listBytes = 0;
        bool stacked = false, giant = false, wide = false;  // wide: no bitmap or unary frame fits these rows
        Kind kind = kUnary;
        for (;;) {
            Cursor after = cur;
            if (!next(after, row)) break;
            uint64_t rowNotes = 0, rowList = 1;
            bool rowStacked = false, rowGiant = false;
            uint32_t prev = 0;
            for (const Cell& c : row) {
                rowNotes += std::min<uint64_t>(c.n, kRunMin);
                rowStacked = rowStacked || c.n > 1;
                rowGiant = rowGiant || c.n >= kRunMin;
                rowList += varLen(uint64_t(c.ch - prev) + 1) + std::min<uint64_t>(c.n - 1, kRunMin);
                prev = c.ch;
            }
            uint64_t costBitmap = kNever, costUnary = kNever;
            if (!wide) {
                merged.clear();
                size_t i = 0, j = 0;
                while (i < active.size() || j < row.size()) {
                    if (j == row.size() || (i < active.size() && active[i] < row[j].ch)) {
                        merged.push_back(active[i++]);
                    } else if (i == active.size() || row[j].ch < active[i]) {
                        merged.push_back(row[j++].ch);
                    } else {
                        merged.push_back(active[i++]);
                        ++j;
                    }
                }
                const uint64_t grid = (rows + 1) * uint64_t(merged.size());
                costUnary = grid + notes + rowNotes;
                costBitmap = (stacked || rowStacked) ? kNever : grid;
            }
            const uint64_t costList = (giant || rowGiant) ? kNever : (listBytes + rowList) * 8;
            const uint64_t best = std::min({costBitmap, costUnary, costList});
            if (rows > 0 && best > kMixedBits) break;
            // The row joins the frame.
            if (!wide) active.swap(merged);
            ++rows;
            notes += rowNotes;
            listBytes += rowList;
            stacked = stacked || rowStacked;
            giant = giant || rowGiant;
            kind = best == costBitmap ? kBitmap : best == costUnary ? kUnary : kList;
            cur = after;
            if (best > kMixedBits) break;  // one row past a frame: frames of its own
            if (!wide && std::min(costBitmap, costUnary) > kMixedBits) wide = true;
        }
        if (rows == 0) break;
        w.begin(kind, active);
        Cursor c = start;
        for (uint64_t k = 0; k < rows; ++k) {
            next(c, row);
            w.row(row.data(), row.size());
        }
        w.end();
    }
    s.end();
}

// notes.bin: each place's notes, a record each, row by row.
void writeRecords(Sink& s, const NotesPlan& p, GhxProgress* prog) {
    s.begin(kNotes);
    RecordsWriter w(s, prog);
    std::vector<Cell> cells;
    for (size_t a = 0; a + 1 < p.arrayAt.size(); ++a)
        for (size_t at = p.arrayAt[a]; at < p.arrayAt[a + 1];) {
            at = rowAt(p, at, p.arrayAt[a + 1], cells);
            for (size_t i = 0; i < cells.size(); ++i) w.place(cells[i].ch, cells[i].n, i == 0);
        }
    w.end();
    s.end();
}

std::string channelsBin(const NotesPlan& p) {
    std::string b;
    putVar(b, p.channels.size());
    for (const auto& c : p.channels) {
        putVar(b, c[0]);
        put32(b, uint32_t(c[1]));
        putVar(b, c[2]);
        put8(b, unsigned(c[3]));
    }
    return b;
}

// Each array's rows, then each row's time: the second difference of the
// times' keys (notes on a grid: zeros).
std::string rowsBin(const NotesPlan& p, bool big) {
    std::string b;
    putVar(b, p.rowsInArray.size());
    for (const uint64_t r : p.rowsInArray) putVar(b, r);
    uint64_t prevKey = 0, prevDelta = 0;
    std::vector<Cell> cells;
    std::vector<cm::Place> places;
    for (size_t a = 0; a + 1 < p.arrayAt.size(); ++a)
        for (size_t at = p.arrayAt[a]; at < p.arrayAt[a + 1];) {
            uint64_t key = 0;
            if (big) {
                at = placesAt(p, at, p.arrayAt[a + 1], key, places);
            } else {
                at = rowAt(p, at, p.arrayAt[a + 1], cells);
                key = cells.front().key;
            }
            const uint64_t delta = key - prevKey;
            putVar(b, zigzag(int64_t(delta - prevDelta)));
            prevKey = key;
            prevDelta = delta;
        }
    return b;
}

std::string typesJson(const StreamedNotes& sn) {
    std::string t = "[";
    for (size_t i = 0; i < sn.types.size(); ++i) {
        if (i) t += ',';
        json::Document::dumpString(sn.types[i], t);
    }
    return t + "]";
}

// What the notes are, to check the file written against what was meant:
// the kinds, then each array's rows and its places (row, time, kind, notes).
struct Digest {
    Sha256 h;
    void u64(uint64_t v) {
        unsigned char b[8];
        for (int i = 0; i < 8; ++i) b[i] = static_cast<unsigned char>(v >> (8 * i));
        h.update(b, 8);
    }
    void count(const Count& c) {
        if (c.fits64()) return u64(c.w[0]);
        const size_t words = (c.bits() + 63) / 64;
        u64(UINT64_MAX);
        u64(words);
        for (size_t i = 0; i < words; ++i) u64(c.word(i));
    }
    // A place: its row, the array the row is in, its time, kind and notes.
    void place(uint64_t row, uint64_t array, uint64_t key, uint32_t ch, const Count& n) {
        u64(row);
        u64(array);
        u64(key);
        u64(ch);
        count(n);
    }
};

void digestPlan(const NotesPlan& p, Digest& d, bool big) {
    for (const auto& c : p.channels)
        for (const uint64_t v : c) d.u64(v);
    std::vector<Cell> cells;
    std::vector<cm::Place> places;
    uint64_t row = 0;
    for (size_t a = 0; a + 1 < p.arrayAt.size(); ++a)
        for (size_t at = p.arrayAt[a]; at < p.arrayAt[a + 1]; ++row) {
            if (big) {
                uint64_t key = 0;
                at = placesAt(p, at, p.arrayAt[a + 1], key, places);
                for (const cm::Place& c : places) d.place(row, a, key, c.ch, c.n);
                continue;
            }
            at = rowAt(p, at, p.arrayAt[a + 1], cells);
            for (const Cell& c : cells) d.place(row, a, c.key, c.ch, Count(c.n));
        }
    for (const uint64_t r : p.rowsInArray) d.u64(r);
}

// ------------------------------------------------------------ reading ----

struct DirPart {
    std::string name;
    uint64_t offset = 0, bytes = 0, frames = 0, raw = 0;
    std::array<uint8_t, 32> chain{};
};

struct Directory {
    std::vector<DirPart> parts;
    unsigned version = kVersionRecords;
    uint64_t arrays = 0, rows = 0, channels = 0, cells = 0;
    Count notes;
    const DirPart* find(std::string_view n) const {
        for (const DirPart& p : parts)
            if (p.name == n) return &p;
        return nullptr;
    }
};

// The bytes of a chart: a .ghx's, a .ghx.zst's unpacked (frame by frame, as
// they are asked for), in a mod's zip or not.
class Source {
public:
    explicit Source(const std::string& path) {
        std::string err;
        const bool sized = endsWithI(path, ".zst") ? zst::seekableSize(path, size_, err) : vfs::fileSize(path, size_);
        if (!sized || !b_.open(path, err)) bad(err.empty() ? "cannot read it" : err);
    }
    uint64_t size() const { return size_; }
    void read(uint64_t at, void* dst, size_t n) {
        if (at > size_ || n > size_ - at) bad("cut short");
        if (!n) return;
        if ((at != pos_ && !b_.seek(at)) || !b_.read(dst, n)) bad(b_.err().empty() ? "cannot read it" : b_.err());
        pos_ = at + n;
    }
    std::string read(uint64_t at, size_t n) {
        std::string s(n, '\0');
        read(at, s.data(), n);
        return s;
    }

private:
    zst::ChartBytes b_;
    uint64_t size_ = 0, pos_ = UINT64_MAX;
};

Directory readDirectory(Source& src) {
    if (src.size() < kHeaderBytes + kFooterBytes) bad("too short to be one");
    const std::string head = src.read(0, kHeaderBytes);
    if (std::memcmp(head.data(), kMagic, 4) != 0) bad("not a split .ghx");
    const unsigned version = static_cast<unsigned char>(head[4]);
    if (version != kVersion && version != kVersionRecords) bad("a split .ghx of a later version");
    for (size_t i = 5; i < kHeaderBytes; ++i)
        if (head[i]) bad("a split .ghx of a later version");
    const std::string foot = src.read(src.size() - kFooterBytes, kFooterBytes);
    const auto* f = reinterpret_cast<const unsigned char*>(foot.data());
    if (std::memcmp(f + 48, kFooterTag, 4) != 0 || f[52] != version || f[53] || f[54] || f[55]) bad("its end is damaged");
    const uint64_t dirAt = get64(f), dirSize = get64(f + 8);
    if (dirAt < kHeaderBytes || dirAt > src.size() - kFooterBytes || dirSize != src.size() - kFooterBytes - dirAt ||
        dirSize > (uint64_t(1) << 20))
        bad("its directory is out of place");
    const std::string dir = src.read(dirAt, size_t(dirSize));
    Sha256 h;
    h.update(dir.data(), dir.size());
    if (std::memcmp(h.finish().data(), f + 16, 32) != 0) bad("its directory is damaged");
    if (dir.size() < 4 || std::memcmp(dir.data(), kDirTag, 4) != 0) bad("its directory is damaged");
    In in(std::string_view(dir).substr(4));
    Directory d;
    d.version = version;
    const uint64_t n = in.var();
    if (n > 64) bad("its directory is damaged");
    uint64_t end = kHeaderBytes;
    for (uint64_t i = 0; i < n; ++i) {
        DirPart p;
        const uint64_t len = in.var();
        if (len == 0 || len > 64 || uint64_t(in.e - in.p) < len) bad("its directory is damaged");
        p.name.assign(reinterpret_cast<const char*>(in.p), size_t(len));
        in.p += len;
        if (in.e - in.p < 16) bad("its directory is damaged");
        p.offset = get64(in.p);
        p.bytes = get64(in.p + 8);
        in.p += 16;
        p.frames = in.var();
        p.raw = in.var();
        if (in.e - in.p < 32) bad("its directory is damaged");
        std::memcpy(p.chain.data(), in.p, 32);
        in.p += 32;
        // The files one after another, from the header to the directory.
        if (p.offset != end || p.bytes > dirAt - p.offset || (!p.frames) != (!p.bytes) || d.find(p.name))
            bad("its directory is damaged");
        end = p.offset + p.bytes;
        d.parts.push_back(std::move(p));
    }
    if (end != dirAt) bad("its directory is damaged");
    d.arrays = in.var();
    d.rows = in.var();
    d.channels = in.var();
    d.cells = in.var();
    const uint64_t tl = in.var();
    if (tl == 0 || tl > 4096 || uint64_t(in.e - in.p) < tl) bad("its directory is damaged");
    if (!Count::parse(std::string_view(reinterpret_cast<const char*>(in.p), size_t(tl)), d.notes)) bad("its directory is damaged");
    in.p += tl;
    if (!in.done()) bad("its directory is damaged");
    for (const char* need : {kSong, kStage, kSections, kTypes, kChannels, kRows, kNotes})
        if (!d.find(need)) bad(std::string("it has no ") + need);
    for (const DirPart& p : d.parts)
        if (p.name != kNotes && !p.frames) bad("its directory is damaged");
    if (d.cells < d.rows || Count(d.cells) > d.notes || d.channels > kMaxChannels || (d.rows && !d.channels))
        bad("its directory is damaged");
    return d;
}

// A frame as the file has it, its hash checked.
struct Frame {
    unsigned codec = 0, kind = 0, flags = 0;
    uint64_t payloadBytes = 0, raw = 0, bits = 0, ones = 0;
    State st;
    uint32_t activeBytes = 0;
    std::string payload;
};

// Frame by frame through a file, each frame's SHA-256 checked and chained.
class PartReader {
public:
    PartReader(Source& src, const DirPart& p, bool notes) : src_(src), p_(p), notes_(notes), at_(p.offset) {}
    bool next(Frame& f) {
        if (seen_ == p_.frames) {
            if (at_ != p_.offset + p_.bytes || chain_.finish() != p_.chain || raw_ != p_.raw) bad(p_.name + " is damaged");
            return false;
        }
        const size_t headBytes = notes_ ? kNotesHead : kDataHead;
        if (p_.offset + p_.bytes - at_ < headBytes + 32) bad(p_.name + " is cut short");
        const std::string head = src_.read(at_, headBytes);
        const auto* h = reinterpret_cast<const unsigned char*>(head.data());
        if (std::memcmp(h, kFrameTag, 4) != 0) bad(p_.name + " is damaged");
        f.codec = h[4];
        f.kind = h[5];
        f.flags = get16(h + 6);
        f.payloadBytes = get64(h + 8);
        f.raw = get64(h + 16);
        if ((f.kind == kData) == notes_ || f.kind > kRecords || (f.codec != kStored && f.codec != kZstd)) bad(p_.name + " is damaged");
        if (notes_) {
            f.bits = get64(h + 24);
            f.ones = get64(h + 32);
            f.st.row = get64(h + 40);
            f.st.slot = get32(h + 48);
            f.activeBytes = get32(h + 52);
            if (h[56] > 1) bad(p_.name + " is damaged");
            f.st.open = h[56] == 1;
            for (size_t i = 57; i < kNotesHead; ++i)
                if (h[i]) bad(p_.name + " is damaged");
        } else if (f.flags) {
            bad(p_.name + " is damaged");
        }
        const bool run = notes_ && (f.flags & kRunFlag);
        if (f.raw > (run ? kRunRawCap : kRawCap)) bad(p_.name + " has a frame too big");
        const uint64_t left = p_.offset + p_.bytes - at_ - headBytes - 32;
        if (f.payloadBytes > left || f.payloadBytes > kRawCap) bad(p_.name + " is cut short");
        f.payload.resize(size_t(f.payloadBytes));
        src_.read(at_ + headBytes, f.payload.data(), f.payload.size());
        std::array<uint8_t, 32> sha{};
        src_.read(at_ + headBytes + f.payloadBytes, sha.data(), 32);
        Sha256 sh;
        sh.update(head.data(), head.size());
        sh.update(f.payload.data(), f.payload.size());
        if (sh.finish() != sha) bad(p_.name + " is damaged (its SHA-256)");
        chain_.update(sha.data(), 32);
        raw_ += f.raw;
        at_ += headBytes + f.payloadBytes + 32;
        ++seen_;
        return true;
    }

private:
    Source& src_;
    const DirPart& p_;
    bool notes_;
    uint64_t at_, seen_ = 0, raw_ = 0;
    Sha256 chain_;
};

// A frame's bytes unpacked, a piece at a time.
void unpackFrame(const Frame& f, const std::function<void(const unsigned char*, size_t)>& take) {
    if (f.codec == kStored) {
        if (f.payload.size() != f.raw) bad("a frame of the wrong size");
        if (!f.payload.empty()) take(reinterpret_cast<const unsigned char*>(f.payload.data()), f.payload.size());
        return;
    }
    unpackZstd(f.payload, f.raw, take);
}

std::string unpackWhole(const Frame& f) {
    if (f.codec == kStored) {
        if (f.payload.size() != f.raw) bad("a frame of the wrong size");
        return f.payload;
    }
    std::string out;
    out.reserve(size_t(f.raw));
    unpackZstd(f.payload, f.raw, [&](const unsigned char* b, size_t n) { out.append(reinterpret_cast<const char*>(b), n); });
    return out;
}

std::string readData(Source& src, const DirPart& p) {
    if (p.raw > kRawCap) bad(p.name + " is too big");
    std::string out;
    out.reserve(size_t(p.raw));
    PartReader r(src, p, false);
    Frame f;
    while (r.next(f)) {
        if (f.raw > p.raw - out.size()) bad(p.name + " is damaged");
        unpackFrame(f, [&](const unsigned char* b, size_t n) { out.append(reinterpret_cast<const char*>(b), n); });
    }
    if (out.size() != p.raw) bad(p.name + " is damaged");
    return out;
}

// A kind of note.
struct Channel {
    int data = 0;
    uint32_t lengthBits = 0;
    uint32_t type = 0;
    bool alt = false;
    std::array<uint64_t, 4> key() const { return {uint64_t(data), lengthBits, type, alt ? 1u : 0u}; }
};

std::vector<Channel> readChannels(const std::string& raw, size_t types, uint64_t declared) {
    In in(raw);
    const uint64_t n = in.var();
    if (n != declared) bad("channels.bin is damaged");
    std::vector<Channel> out(static_cast<size_t>(n));
    for (uint64_t i = 0; i < n; ++i) {
        Channel& c = out[size_t(i)];
        const uint64_t data = in.var();
        if (data >= uint64_t(kNoteDataValues)) bad("channels.bin has a lane past the game's");
        c.data = int(data);
        c.lengthBits = in.u32();
        if (std::isnan(bitsFloat(c.lengthBits))) bad("channels.bin has a hold of a length that is no number");
        const uint64_t type = in.var();
        if (type > types) bad("channels.bin has a type types.json does not");
        c.type = uint32_t(type);
        const unsigned alt = in.u8();
        if (alt > 1) bad("channels.bin is damaged");
        c.alt = alt == 1;
        if (i && !(out[size_t(i - 1)].key() < c.key())) bad("channels.bin is out of order");
    }
    if (!in.done()) bad("channels.bin is damaged");
    return out;
}

struct Rows {
    std::vector<uint64_t> inArray;
    std::vector<uint64_t> key;
};

Rows readRows(const std::string& raw, const Directory& d) {
    In in(raw);
    Rows r;
    const uint64_t arrays = in.var();
    if (arrays != d.arrays || arrays > raw.size()) bad("rows.bin is damaged");
    r.inArray.resize(size_t(arrays));
    uint64_t rows = 0;
    for (auto& n : r.inArray) {
        n = in.var();
        if (n > d.rows - rows) bad("rows.bin is damaged");
        rows += n;
    }
    if (rows != d.rows || rows > raw.size()) bad("rows.bin is damaged");
    r.key.resize(size_t(rows));
    uint64_t prevKey = 0, prevDelta = 0, at = 0;
    for (uint64_t a = 0; a < arrays; ++a)
        for (uint64_t i = 0; i < r.inArray[size_t(a)]; ++i, ++at) {
            const uint64_t delta = prevDelta + uint64_t(unzigzag(in.var()));
            const uint64_t key = prevKey + delta;
            if (i && key <= r.key[size_t(at - 1)]) bad("rows.bin is out of order");
            if (!std::isfinite(timeOf(key))) bad("rows.bin has a time that is no number");
            r.key[size_t(at)] = key;
            prevKey = key;
            prevDelta = delta;
        }
    if (!in.done()) bad("rows.bin is damaged");
    return r;
}

// The notes, place by place, each frame checked as it is read: every bit a note.
using CellSink = std::function<void(uint64_t row, uint32_t ch, uint64_t n)>;

// A place as reading gives it: its row (0, 1, 2... over the chart), the
// sectionNotes array the row is in, its time (keyOf), its kind and notes.
struct PlaceRead {
    uint64_t row = 0, array = 0, key = 0;
    uint32_t ch = 0;
    Count n;
};
using PlaceSink = std::function<void(const PlaceRead&)>;

class NotesReader {
public:
    NotesReader(const Directory& d, size_t channels, const CellSink& sink) : d_(d), channels_(channels), sink_(sink) {}

    // The notes of the frame (what it says it has, checked).
    uint64_t frame(const Frame& f) {
        if (f.kind > kList) bad("notes.bin is damaged");
        // It starts where the last one ended.
        if (f.st.row != st_.row || f.st.slot != st_.slot || f.st.open != (count_ > 0)) bad("notes.bin is out of order");
        const bool midRow = st_.slot != 0 || count_ > 0;
        ones_ = 0;
        if (f.flags & ~unsigned(kRunFlag)) bad("notes.bin is damaged");
        if (f.kind == kList) {
            if (midRow || f.flags || f.bits || f.activeBytes) bad("notes.bin is damaged");
            list(unpackWhole(f));
        } else if (f.flags & kRunFlag) {
            // Ones alone, going on with an open place.
            if (f.kind != kUnary || !count_ || f.activeBytes || f.bits == 0 || f.bits % 8 || f.raw != f.bits / 8 || f.ones != f.bits)
                bad("notes.bin is damaged");
            if (!(f.codec == kZstd && rleRun(reinterpret_cast<const unsigned char*>(f.payload.data()), f.payload.size(), f.raw, 0xFF))) {
                unpackFrame(f, [&](const unsigned char* b, size_t n) {
                    for (size_t i = 0; i < n; ++i)
                        if (b[i] != 0xFF) bad("notes.bin is damaged");
                });
            }
            if (UINT64_MAX - count_ < f.bits) bad("more than 2^64 notes in one place");
            count_ += f.bits;
            ones_ = f.bits;
        } else {
            if (f.activeBytes == 0 || f.bits == 0 || f.raw != uint64_t(f.activeBytes) + (f.bits + 7) / 8 ||
                (f.kind == kBitmap && midRow))
                bad("notes.bin is damaged");
            const std::string raw = unpackWhole(f);
            startBits(std::string_view(raw).substr(0, f.activeBytes), midRow);
            kind_ = Kind(f.kind);
            bits(reinterpret_cast<const unsigned char*>(raw.data()) + f.activeBytes, f.bits);
            if (kind_ == kBitmap && st_.slot) bad("notes.bin is damaged");
        }
        if (ones_ != f.ones) bad("notes.bin is damaged (a frame's notes)");
        total_ += Count(ones_);
        return ones_;
    }
    void finish() {
        if (st_.row != d_.rows || st_.slot || count_) bad("notes.bin is cut short");
        if (total_ != d_.notes || cells_ != d_.cells) bad("notes.bin does not hold the notes it says");
    }

private:
    void startBits(std::string_view act, bool midRow) {
        In in(act);
        const uint64_t n = in.var();
        if (n == 0 || n > channels_) bad("notes.bin is damaged");
        std::vector<uint32_t> list(static_cast<size_t>(n));
        for (uint64_t i = 0; i < n; ++i) {
            const uint64_t v = in.var();
            if (i && v == 0) bad("notes.bin is damaged");
            const uint64_t c = i ? list[size_t(i - 1)] + v : v;
            if (c >= channels_) bad("notes.bin is damaged");
            list[size_t(i)] = uint32_t(c);
        }
        if (!in.done()) bad("notes.bin is damaged");
        if (midRow && list != active_) bad("notes.bin is damaged");
        active_.swap(list);
    }
    void place(uint32_t ch, uint64_t n) {
        if (st_.row >= d_.rows) bad("notes.bin has more rows than rows.bin");
        if (rowHas_ && ch <= lastCh_) bad("notes.bin is out of order");
        rowHas_ = true;
        lastCh_ = ch;
        ++cells_;
        sink_(st_.row, ch, n);
    }
    void endRow() {
        if (!rowHas_) bad("notes.bin has a time without notes");
        rowHas_ = false;
        ++st_.row;
    }
    void bits(const unsigned char* b, uint64_t nbits) {
        const uint64_t whole = nbits / 8;
        for (uint64_t i = 0; i <= whole; ++i) {
            const unsigned take = i < whole ? 8 : unsigned(nbits % 8);
            if (take == 0) break;
            const unsigned v = b[i];
            if (take < 8 && (v >> take)) bad("notes.bin is damaged");  // its last byte's spare bits are 0
            if (kind_ == kUnary && take == 8 && v == 0xFF) {             // eight notes in one place
                if (UINT64_MAX - count_ < 8) bad("more than 2^64 notes in one place");
                count_ += 8;
                ones_ += 8;
                continue;
            }
            for (unsigned k = 0; k < take; ++k) {
                const bool one = (v >> k) & 1;
                if (kind_ == kBitmap) {
                    if (one) {
                        ++ones_;
                        place(active_[st_.slot], 1);
                    }
                    if (++st_.slot == active_.size()) {
                        st_.slot = 0;
                        endRow();
                    }
                } else if (one) {
                    if (count_ == UINT64_MAX) bad("more than 2^64 notes in one place");
                    ++count_;
                    ++ones_;
                } else {
                    if (count_) place(active_[st_.slot], count_);
                    count_ = 0;
                    if (++st_.slot == active_.size()) {
                        st_.slot = 0;
                        endRow();
                    }
                }
            }
        }
    }
    void list(const std::string& raw) {
        In in(raw);
        uint64_t prev = 0, run = 0;
        uint32_t ch = 0;
        while (!in.done()) {
            const uint64_t v = in.var();
            if (v == 0) {
                if (!run) bad("notes.bin has a time without notes");
                place(ch, run);
                run = 0;
                prev = 0;
                endRow();
                continue;
            }
            const uint64_t c = prev + (v - 1);
            if (c >= channels_ || c < prev) bad("notes.bin is damaged");
            if (run && c == ch) {
                if (run == UINT64_MAX) bad("more than 2^64 notes in one place");
                ++run;
            } else {
                if (run) place(ch, run);
                ch = uint32_t(c);
                run = 1;
            }
            ++ones_;
            prev = c;
        }
        if (run) bad("notes.bin is cut short");
    }

    const Directory& d_;
    size_t channels_;
    const CellSink& sink_;
    State st_;
    uint64_t count_ = 0, ones_ = 0, cells_ = 0;
    Count total_;
    Kind kind_ = kUnary;
    std::vector<uint32_t> active_;
    bool rowHas_ = false;
    uint32_t lastCh_ = 0;
};

// Version 2's notes.bin, record by record: each record one note, at the next
// time or the same, of its kind - each place (a time's notes of one kind)
// to the sink, once its records end.
class RecordsReader {
public:
    RecordsReader(const Directory& d, size_t channels, const CellSink& sink) : d_(d), channels_(channels), sink_(sink) {}

    // The notes of the frame (what it says it has, checked).
    uint64_t frame(const Frame& f) {
        if (f.kind != kRecords || f.bits || f.activeBytes || (f.flags & ~unsigned(kRunFlag))) bad("notes.bin is damaged");
        // It starts where the last one ended.
        if (f.st.row != rows_ || f.st.slot != (open_ ? kind_ : 0) || f.st.open != open_) bad("notes.bin is out of order");
        uint64_t notes = 0;
        if (!(f.flags & kRunFlag) && again_ && open_ && kind_ == againKind_ && f.codec == againCodec_ && f.raw == againRaw_ &&
            f.ones == againNotes_ && f.payload == againPayload_) {
            // The frame before it again (a place's notes in frames of their
            // own): more notes of the open place, the same records.
            if (UINT64_MAX - count_ < f.ones) bad("more than 2^64 notes in one place");
            count_ += f.ones;
            notes = f.ones;
        } else if (f.flags & kRunFlag) {
            // One record again and again: more notes of the open place.
            if (!open_ || kind_ >= 64 || f.codec != kZstd || f.raw == 0 || f.ones != f.raw) bad("notes.bin is damaged");
            const unsigned byte = kind_ * 2;
            if (!rleRun(reinterpret_cast<const unsigned char*>(f.payload.data()), f.payload.size(), f.raw, byte)) {
                unpackFrame(f, [&](const unsigned char* b, size_t n) {
                    for (size_t i = 0; i < n; ++i)
                        if (b[i] != byte) bad("notes.bin is damaged");
                });
            }
            if (UINT64_MAX - count_ < f.raw) bad("more than 2^64 notes in one place");
            count_ += f.raw;
            notes = f.raw;
        } else {
            const std::string raw = unpackWhole(f);
            const uint64_t rows = rows_, cells = cells_;
            const uint32_t kind = kind_;
            const bool open = open_;
            In in(raw);
            while (!in.done()) {
                const unsigned char* at = in.p;
                const uint64_t v = in.var();
                if (uint64_t(in.p - at) != varLen(v)) bad("notes.bin is damaged");  // each record as short as it can be
                record(v >> 1, (v & 1) != 0);
                ++notes;
            }
            // Only more notes of the place open before it: its bytes kept, to
            // know the frame if it comes again.
            again_ = open && rows_ == rows && cells_ == cells && kind_ == kind;
            if (again_) {
                againKind_ = kind_;
                againCodec_ = f.codec;
                againRaw_ = f.raw;
                againNotes_ = notes;
                againPayload_ = f.payload;
            }
        }
        if (notes == 0 || notes != f.ones) bad("notes.bin is damaged (a frame's notes)");
        total_ += Count(notes);
        return notes;
    }
    void finish() {
        if (open_) place();
        if (rows_ != d_.rows) bad("notes.bin is cut short");
        if (total_ != d_.notes || cells_ != d_.cells) bad("notes.bin does not hold the notes it says");
    }

private:
    void record(uint64_t kind, bool next) {
        if (kind >= channels_) bad("notes.bin is damaged");
        if (next) {
            if (open_) place();
            if (rows_ >= d_.rows) bad("notes.bin has more rows than rows.bin");
            ++rows_;
            open_ = true;
            kind_ = uint32_t(kind);
            count_ = 1;
            return;
        }
        if (!open_) bad("notes.bin is damaged");  // the first note is at the first time
        if (kind == kind_) {
            if (count_ == UINT64_MAX) bad("more than 2^64 notes in one place");
            ++count_;
            return;
        }
        if (kind < kind_) bad("notes.bin is out of order");
        place();
        kind_ = uint32_t(kind);
        count_ = 1;
    }
    void place() {
        ++cells_;
        sink_(rows_ - 1, kind_, count_);
    }

    const Directory& d_;
    size_t channels_;
    const CellSink& sink_;
    uint64_t rows_ = 0, count_ = 0, cells_ = 0;
    uint32_t kind_ = 0;
    bool open_ = false;
    Count total_;
    bool again_ = false;  // the last frame of records was only more notes of the open place
    uint32_t againKind_ = 0;
    unsigned againCodec_ = 0;
    uint64_t againRaw_ = 0, againNotes_ = 0;
    std::string againPayload_;
};

// Everything of a split .ghx, checked: its JSON files, kinds, rows and
// every note (each place in order to the sink). Version 3 fills rows.inArray
// as its rows are read (rows.key stays empty: each place has its time).
struct Whole {
    Directory dir;
    unsigned version = kVersionRecords;
    std::string song, stage, sections, events, chart, types;
    std::vector<std::string> typeNames;
    std::vector<Channel> channels;
    Rows rows;
};

void readJsonParts(Source& src, Whole& w) {
    const Directory& d = w.dir;
    w.song = readData(src, *d.find(kSong));
    w.stage = readData(src, *d.find(kStage));
    w.sections = readData(src, *d.find(kSections));
    if (const DirPart* p = d.find(kEvents)) w.events = readData(src, *p);
    if (const DirPart* p = d.find(kChartPart)) w.chart = readData(src, *p);
}

struct ReadHooks {
    std::function<void(const Directory&)> directory;  // before anything big is read: may refuse it (version 3: its counts)
    std::function<void(const Whole&)> ready;          // the files read, before the notes
    std::function<void(uint64_t)> frameNotes;         // each notes frame's notes, after it
};

// The version a split .ghx is of (its fifth byte).
unsigned versionOf(Source& src) {
    if (src.size() < kCmHead) bad("too short to be one");
    unsigned char h[kCmHead];
    src.read(0, h, kCmHead);
    if (std::memcmp(h, kMagic, 4) != 0) bad("not a split .ghx");
    if (h[4] != kVersion && h[4] != kVersionRecords && !isCmVersion(h[4])) bad("a split .ghx of a later version");
    return h[4];
}

json::Document parsedTypes(const std::string& types, std::vector<std::string>& names) {
    json::Document t;
    if (!t.parse(types) || t.root().type != json::Type::Array || t.size(t.root()) > kMaxTypes) bad("types.json is damaged");
    for (size_t i = 0; i < t.size(t.root()); ++i) {
        const json::Value& v = t.at(t.root(), i);
        if (v.type != json::Type::String) bad("types.json is damaged");
        names.emplace_back(t.str(v));
    }
    return t;
}

uint64_t markersIn(const json::Document& sections);

// How far a version 3 file is read: its counts and two small files (the
// song list's), every JSON file (the chart without notes), or all of it.
enum class CmUpTo { info, json, all };

// The notes of a big place's blocks as they are read or written (the
// codec's onBlocks), so far: progress within a place (frameNotes counts
// them once, with the rows they are in).
struct BlockTicks {
    const ReadHooks* hooks = nullptr;
    GhxProgress* prog = nullptr;
    uint64_t notes = 0;
    static void tick(void* self, uint64_t n) {
        BlockTicks& t = *static_cast<BlockTicks*>(self);
        t.notes += n;
        if (t.hooks && t.hooks->frameNotes) t.hooks->frameNotes(n);
        if (t.prog && !ghxProgressWritten(n)) bad(kGhxStopped);
    }
    // A frame's notes, less what the ticks said of them.
    uint64_t rest(uint64_t frame) {
        const uint64_t r = frame > notes ? frame - notes : 0;
        notes = 0;
        return r;
    }
};

// Versions 3 and 4: the whole file in memory (its CRC-32 checked), then its
// one stream in order - counts, files, kinds of note, rows - each place to
// the sink as it comes.
void readCm(Source& src, Whole& w, const ReadHooks* hooks, const PlaceSink* sink, CmUpTo upTo) {
    if (src.size() < kCmHead + kCmTail + 1 || src.size() > kCmMaxBytes) bad("cut short");
    const std::string all = src.read(0, size_t(src.size()));
    const auto* b = reinterpret_cast<const unsigned char*>(all.data());
    if (uint32_t(mz_crc32(MZ_CRC32_INIT, b, all.size() - kCmTail)) != get32(b + all.size() - kCmTail)) bad("it is damaged");
    w.version = b[4];
    cm::ChartReader r(std::string_view(all).substr(kCmHead, all.size() - kCmHead - kCmTail),
                      w.version == kVersionBlocks ? cm::Form::blocks : cm::Form::counts);
    BlockTicks ticks;
    ticks.hooks = hooks;
    r.onBlocks(&BlockTicks::tick, &ticks);
    Directory& d = w.dir;
    r.counts(d.notes, d.cells);
    if (Count(d.cells) > d.notes || (d.cells == 0) != d.notes.isZero()) bad("its counts are damaged");
    if (hooks && hooks->directory) hooks->directory(d);
    r.part(cm::Part::song, w.song, kRawCap);
    r.part(cm::Part::stage, w.stage, kRawCap);
    if (upTo == CmUpTo::info) return;
    r.part(cm::Part::sections, w.sections, kRawCap);
    if (!r.part(cm::Part::events, w.events, kRawCap)) w.events.clear();
    if (!r.part(cm::Part::chart, w.chart, kRawCap)) w.chart.clear();
    r.part(cm::Part::types, w.types, kRawCap);
    if (upTo == CmUpTo::json) return;
    parsedTypes(w.types, w.typeNames);
    const std::string channels = r.kinds(kMaxChannels);
    In in(channels);
    w.channels = readChannels(channels, w.typeNames.size(), in.var());
    d.channels = w.channels.size();
    {
        json::Document sec;
        if (!sec.parse(w.sections) || sec.root().type != json::Type::Array) bad("sections.json is damaged");
        d.arrays = markersIn(sec);
    }
    d.rows = r.rows(d.arrays, d.cells);
    if (d.rows && !d.channels) bad("channels.bin is damaged");
    w.rows.inArray.assign(size_t(d.arrays), 0);
    if (hooks && hooks->ready) hooks->ready(w);
    PlaceRead pr;
    std::vector<cm::Place> places;
    uint64_t lastArray = 0, notes = 0;
    for (uint64_t row = 0; row < d.rows; ++row) {
        uint64_t key = 0, array = 0;
        r.row(key, array, places);
        if (array >= d.arrays || array < lastArray) bad("rows.bin is damaged");
        if (!std::isfinite(timeOf(key))) bad("rows.bin has a time that is no number");
        lastArray = array;
        ++w.rows.inArray[size_t(array)];
        pr.row = row;
        pr.array = array;
        pr.key = key;
        for (const cm::Place& c : places) {
            if (c.ch >= d.channels) bad("notes.bin is damaged");
            notes = c.n.fits64() && UINT64_MAX - notes > c.n.w[0] ? notes + c.n.w[0] : UINT64_MAX;
            if (!sink) continue;
            pr.ch = c.ch;
            pr.n = c.n;
            (*sink)(pr);
        }
        if (hooks && hooks->frameNotes && (row % 4096 == 4095 || row + 1 == d.rows)) {
            hooks->frameNotes(ticks.rest(notes));
            notes = 0;
        }
    }
    r.finish();
}

// GHX5D01: DEFLATE over a forest of single-use byte pages. Never expand a
// homogeneous subtree into its logical leaves during large-chart playback.
bool isDedup(Source& src) {
    char magic[8];
    if (src.size() < sizeof magic) return false;
    src.read(0, magic, sizeof magic);
    return std::memcmp(magic, "GHX5D01", 8) == 0;
}

void readDedup(Source& src, Whole& w, const ReadHooks* hooks, const PlaceSink* sink) {
    auto check = [](bool ok) { if (!ok) bad("invalid GHX5D archive"); };
    check(src.size() > 40);
    mz_stream z{};
    check(mz_inflateInit(&z) == MZ_OK);
    struct Guard { mz_stream* z; ~Guard() { mz_inflateEnd(z); } } guard{&z};
    std::array<unsigned char, 32768> input{}, output{};
    uint64_t pos = 8, end = src.size()-32;
    Sha256 sha;
    size_t cursor = 0, available = 0;
    bool ended = false;
    auto refill = [&]() {
        while (!ended && cursor == available) {
            if (!z.avail_in && pos < end) {
                size_t k = size_t(std::min<uint64_t>(input.size(), end-pos));
                src.read(pos, input.data(), k);
                pos += k;
                z.next_in = input.data();
                z.avail_in = unsigned(k);
            }
            z.next_out = output.data();
            z.avail_out = unsigned(output.size());
            unsigned before = z.avail_in;
            int status = mz_inflate(&z, MZ_NO_FLUSH);
            cursor = 0;
            available = output.size()-z.avail_out;
            sha.update(output.data(), available);
            ended = status == MZ_STREAM_END;
            check(ended || (status == MZ_OK && (available || before != z.avail_in)));
        }
    };
    auto read = [&](void* dst, size_t n) {
        auto p = static_cast<unsigned char*>(dst);
        while (n) {
            refill();
            size_t k = std::min(n,available-cursor);
            check(k != 0);
            std::memcpy(p,output.data()+cursor,k);
            cursor += k;
            p += k;
            n -= k;
        }
    };
    std::array<unsigned char,6400> scratch{};
    auto take = [&](size_t n) {
        check(n <= scratch.size());
        read(scratch.data(),n);
        return scratch.data();
    };
    const uint64_t total = get64(take(8));
    w.version = w.dir.version = 5;
    w.dir.notes = Count(total);
    for (auto* part : {&w.song,&w.stage,&w.sections,&w.events,&w.chart,&w.types}) {
        auto n = get64(take(8));
        check(n <= kRawCap);
        part->resize(size_t(n));
        read(part->data(),size_t(n));
    }
    parsedTypes(w.types, w.typeNames);
    json::Document sec;
    check(sec.parse(w.sections) && sec.root().type == json::Type::Array);
    w.dir.arrays = markersIn(sec);
    struct Node {
        uint64_t size = 0, cost = 0, start = 0;
        const unsigned char* bytes = nullptr;
        const unsigned char* uniform = nullptr;
        unsigned level = 0;
    };
    std::deque<std::array<unsigned char,25>> records;
    std::deque<std::array<unsigned char,16>> pairs;
    struct Run { const unsigned char* row; unsigned count; };
    std::vector<Run> runs;
    std::vector<Node> nodes(1);
    auto ref = [&](uint64_t id) -> const Node& {
        check(id && id < nodes.size());
        return nodes[size_t(id)];
    };
    std::vector<bool> used(1);
    auto claim = [&](uint64_t id) -> const Node& {
        const auto& node = ref(id);
        if (used[size_t(id)]) bad("GHX5D reuses a note block; explicit records required");
        used[size_t(id)] = true;
        return node;
    };
    uint32_t len;
    for (;;) {
        unsigned level = *take(1);
        len = get32(take(4));
        if (level == 255) break;
        check(level <= 56 && nodes.size() < kRawCap/sizeof(Node));
        Node n;
        n.level = level;
        const auto* payload = take(len);
        if (!level) {
            check(len && len <= 6400 && len%25 == 0);
            n.size = len/25;
            n.start = runs.size();
            for (unsigned j=0; j<len; j+=25) {
                if (j && !std::memcmp(payload+j,payload+j-25,25)) {
                    ++runs.back().count;
                    continue;
                }
                check(runs.size() < 64000000);
                records.emplace_back();
                std::memcpy(records.back().data(),payload+j,25);
                runs.push_back({records.back().data(),1});
            }
            n.cost = runs.size()-n.start;
            if (n.cost == 1) n.uniform = runs.back().row;
        } else {
            check(len == 16);
            pairs.emplace_back();
            std::memcpy(pairs.back().data(), payload, 16);
            n.bytes = pairs.back().data();
            const Node& a = claim(get64(n.bytes));
            const Node& b = claim(get64(n.bytes+8));
            check(a.level+1 == level && b.level+1 == level &&
                  a.size == (uint64_t(1) << (level+7)) && b.size <= UINT64_MAX-a.size);
            n.size = a.size+b.size;
            if (a.uniform && b.uniform && !std::memcmp(a.uniform,b.uniform,25)) n.uniform=a.uniform;
            n.cost = n.uniform ? 1 : a.cost+b.cost;
        }
        nodes.push_back(n);
        used.push_back(false);
    }
    uint64_t pages = total/256 + (total%256 != 0), left = total;
    std::vector<Node> roots;
    for (int level=56; level>=0; --level) {
        if (!(pages & (uint64_t(1)<<level))) continue;
        const Node& n = claim(get64(take(8)));
        check(n.level == unsigned(level) && n.size == (level==56 ? left :
              std::min(left,uint64_t(256)<<level)));
        left -= n.size;
        w.dir.cells += n.cost;
        roots.push_back(n);
    }
    refill();
    check(std::all_of(used.begin()+1, used.end(), [](bool v){return v;}));
    check(!left && len == roots.size()*8 && cursor == available && ended && pos == end && !z.avail_in);
    std::array<unsigned char,32> expected{};
    src.read(end, expected.data(), expected.size());
    check(sha.finish() == expected);
    if (!hooks || !sink) return;
    if (hooks->directory) hooks->directory(w.dir);
    if (hooks->ready) hooks->ready(w);
    w.channels.resize(1);
    uint64_t previous = 0;
    auto emit = [&](const unsigned char* p, uint64_t count) {
        PlaceRead place;
        const auto bits = get64(p);
        double t;
        std::memcpy(&t,&bits,8);
        place.key = keyOf(t);
        place.array = get64(p+14);
        place.n = Count(count);
        auto& c = w.channels.front();
        c.data = p[8] | (int(p[9])<<8);
        c.lengthBits = get32(p+10);
        c.type = p[22] | (unsigned(p[23])<<8);
        c.alt = p[24] != 0;
        check(std::isfinite(t) && place.array >= previous && place.array < w.dir.arrays &&
              c.data < 2048 && c.type <= w.typeNames.size() && p[24] <= 1 &&
              bitsFloat(c.lengthBits) >= 0);
        previous = place.array;
        (*sink)(place);
    };
    auto visit = [&](auto&& self, const Node& n) -> void {
        if (n.uniform) emit(n.uniform,n.size);
        else if (!n.level) {
            for (size_t i=0; i<n.cost; ++i) {
                const auto& run = runs[size_t(n.start)+i];
                emit(run.row,run.count);
            }
        } else {
            self(self,ref(get64(n.bytes)));
            self(self,ref(get64(n.bytes+8)));
        }
    };
    for (const auto& n : roots) visit(visit,n);
}

#include "ghx_absolute.inc"
#include "ghx_big.inc"

void readWhole(const std::string& path, Whole& w, const ReadHooks& hooks, const PlaceSink& sink) {
    Source src(path);
    if (isAbsolute(src)) return readAbsolute(src, w, &hooks, &sink);
    if (isBigGhx(src)) return readBigGhx(src, w, &hooks, &sink);
    if (isDedup(src)) return readDedup(src, w, &hooks, &sink);
    if (isCmVersion(versionOf(src))) return readCm(src, w, &hooks, &sink, CmUpTo::all);
    w.dir = readDirectory(src);
    if (hooks.directory) hooks.directory(w.dir);
    const Directory& d = w.dir;
    readJsonParts(src, w);
    w.types = readData(src, *d.find(kTypes));
    parsedTypes(w.types, w.typeNames);
    w.channels = readChannels(readData(src, *d.find(kChannels)), w.typeNames.size(), d.channels);
    w.rows = readRows(readData(src, *d.find(kRows)), d);
    if (hooks.ready) hooks.ready(w);
    uint64_t array = 0, arrayEnd = w.rows.inArray.empty() ? 0 : w.rows.inArray[0];
    PlaceRead place;
    const CellSink bits = [&](uint64_t row, uint32_t ch, uint64_t n) {
        while (row >= arrayEnd && array + 1 < w.rows.inArray.size()) arrayEnd += w.rows.inArray[size_t(++array)];
        place.row = row;
        place.array = array;
        place.key = w.rows.key[size_t(row)];
        place.ch = ch;
        place.n = Count(n);
        sink(place);
    };
    w.version = d.version;
    PartReader pr(src, *d.find(kNotes), true);
    Frame f;
    if (d.version == kVersion) {
        NotesReader nr(d, w.channels.size(), bits);
        while (pr.next(f)) {
            const uint64_t n = nr.frame(f);
            if (hooks.frameNotes) hooks.frameNotes(n);
        }
        nr.finish();
        return;
    }
    RecordsReader rr(d, w.channels.size(), bits);
    while (pr.next(f)) {
        const uint64_t n = rr.frame(f);
        if (hooks.frameNotes) hooks.frameNotes(n);
    }
    rr.finish();
}

// The places of the notes in sections.json: 0, 1, 2... in order.
uint64_t markersIn(const json::Document& sections) {
    uint64_t arrays = 0;
    const json::Value& secs = sections.root();
    for (size_t i = 0; i < sections.size(secs); ++i) {
        const json::Value* k = markerOf(sections, sections.at(secs, i));
        if (!k) continue;
        if (k->type != json::Type::Number || k->num != double(arrays)) bad("sections.json is out of order");
        ++arrays;
    }
    return arrays;
}

// The chart's JSON from its files: the song's object (its own keys, its
// background's, its sections with each sectionNotes array's place in the
// notes, its events) and the rest of the chart.
std::string skeletonOf(const Whole& w) {
    json::Document song, stage, sections, events, chart;
    if (!song.parse(w.song) || song.root().type != json::Type::Object) bad("song.json is damaged");
    if (!stage.parse(w.stage) || stage.root().type != json::Type::Object) bad("stage.json is damaged");
    if (!sections.parse(w.sections) || sections.root().type != json::Type::Array) bad("sections.json is damaged");
    if (!w.events.empty() && !events.parse(w.events)) bad("events.json is damaged");
    if (!w.chart.empty() && (!chart.parse(w.chart) || chart.root().type != json::Type::Object)) bad("chart.json is damaged");
    if (markersIn(sections) != w.dir.arrays) bad("sections.json does not match the notes");
    std::string s = "{\"song\":{";
    bool first = true;
    auto members = [&](const json::Document& d) {
        const json::Value& o = d.root();
        for (size_t i = 0; i < d.size(o); ++i) {
            const std::string_view k = d.keyAt(o, i);
            if (k == "notes" || k == "events") bad("song.json is damaged");
            if (!first) s += ',';
            first = false;
            json::Document::dumpString(k, s);
            s += ':';
            d.dump(d.valAt(o, i), s);
        }
    };
    members(song);
    members(stage);
    s += first ? "\"notes\":" : ",\"notes\":";
    sections.dump(sections.root(), s);
    if (!w.events.empty()) {
        s += ",\"events\":";
        events.dump(events.root(), s);
    }
    s += '}';
    if (!w.chart.empty()) {
        const json::Value& o = chart.root();
        for (size_t i = 0; i < chart.size(o); ++i) {
            const std::string_view k = chart.keyAt(o, i);
            if (k == "song") bad("chart.json is damaged");
            s += ',';
            json::Document::dumpString(k, s);
            s += ':';
            chart.dump(chart.valAt(o, i), s);
        }
    }
    s += '}';
    return s;
}

std::string readError(const std::exception& e) { return std::string("not a readable split .ghx: ") + e.what(); }

bool writeSplit(const std::string& path, const std::string& skeleton, const StreamedNotes& sn, std::string& err,
                GhxWriteStats* stats, bool asRead);

}  // namespace

void setGhxLayout(GhxLayout l) { gLayout.store(int(l), std::memory_order_relaxed); }
GhxLayout ghxLayout() { return GhxLayout(gLayout.load(std::memory_order_relaxed)); }
void setGhxSplitCodec(GhxSplitCodec c) { gCodec.store(int(c), std::memory_order_relaxed); }
GhxSplitCodec ghxSplitCodec() { return GhxSplitCodec(gCodec.load(std::memory_order_relaxed)); }
void setGhxSplitNotes(GhxSplitNotes n) { gNotes.store(int(n), std::memory_order_relaxed); }
GhxSplitNotes ghxSplitNotes() { return GhxSplitNotes(gNotes.load(std::memory_order_relaxed)); }

bool isSplitGhxFile(const std::string& path) {
    // GHX5WR01 is a sequential authenticated archive, not the GHX5 split
    // container. Both begin with "GHX5", so extension handling must win.
    if (endsWithI(path, ".ghx5wr")) return false;
    try {
        zst::ChartBytes b;
        std::string err;
        if (!b.open(path, err)) return false;
        char m[4];
        return b.read(m, 4) && (std::memcmp(m, kMagic, 4) == 0 || std::memcmp(m, "GHX5", 4) == 0 || std::memcmp(m, "GHX6", 4) == 0 || std::memcmp(m, "GHX7", 4) == 0);
    } catch (...) {
        return false;
    }
}

bool readSplitGhxInfo(const std::string& path, SplitGhxInfo& out, std::string& err) {
    try {
        Source src(path);
        if (isAbsolute(src) || isBigGhx(src) || isDedup(src) || isCmVersion(versionOf(src))) {
            Whole w;
            if (isAbsolute(src)) readAbsolute(src, w, nullptr, nullptr);
            else if (isBigGhx(src)) readBigGhx(src, w, nullptr, nullptr);
            else if (isDedup(src)) readDedup(src, w, nullptr, nullptr);
            else readCm(src, w, nullptr, nullptr, CmUpTo::info);
            out = SplitGhxInfo{};
            out.notes = w.dir.notes;
            out.cells = w.dir.cells;
            out.version = w.version;
            out.parts.push_back({"stream", src.size(), 0, 1});
            out.song = std::move(w.song);
            out.stage = std::move(w.stage);
            return true;
        }
        const Directory d = readDirectory(src);
        out = SplitGhxInfo{};
        out.version = d.version;
        out.notes = d.notes;
        out.rows = d.rows;
        out.cells = d.cells;
        out.channels = d.channels;
        out.arrays = d.arrays;
        for (const DirPart& p : d.parts) out.parts.push_back({p.name, p.bytes, p.raw, p.frames});
        out.song = readData(src, *d.find(kSong));
        out.stage = readData(src, *d.find(kStage));
        return true;
    } catch (const std::exception& e) {
        err = readError(e);
        return false;
    }
}

// Binary pipe for ghx5stream.py. Source multiplicities never enter the archive.
void streamMaximumV4(const std::string& path, std::ostream& out) {
    auto put = [&](uint64_t value, unsigned bytes) {
        for (unsigned j = 0; j < bytes; ++j) out.put(char((value >> (8*j)) & 255));
    };
    Whole w;
    ReadHooks hooks;
    hooks.ready = [&](const Whole& src) {
        if (src.version != kVersionBlocks || !src.dir.notes.fits64())
            bad("expected Maximum v4 with a 64-bit total");
        out.write("V4IN", 4);
        put(src.dir.notes.w[0], 8);
        for (const auto* part : {&src.song, &src.stage, &src.sections, &src.events, &src.chart, &src.types}) {
            put(part->size(), 8);
            out.write(part->data(), std::streamsize(part->size()));
        }
    };
    readWhole(path, w, hooks, [&](const PlaceRead& p) {
        const auto& c = w.channels.at(p.ch);
        if (!p.n.fits64() || p.n.isZero() || c.data < 0 || c.data >= 2048 || c.type > 4095)
            bad("invalid v4 cell");
        double time = timeOf(p.key);
        uint64_t bits;
        static_assert(sizeof(time) == sizeof(bits));
        std::memcpy(&bits, &time, sizeof(bits));
        put(p.n.w[0], 8);
        put(bits, 8);
        put(uint64_t(c.data), 2);
        put(c.lengthBits, 4);
        put(p.array, 8);
        put(c.type, 2);
        put(c.alt, 1);
    });
    out.write("DONE", 4);
}

bool readSplitGhx(const std::string& path, std::string& skeleton, StreamedNotes& sn, std::string& err, bool* autoChart,
                  bool* listed, uint64_t individual, uint64_t maxCells) {
    if (listed) *listed = false;
    try {
        Whole w;
        StreamedNotes out;
        std::unique_ptr<StreamedNotesBuilder> b;
        bool each = false, counts = false;  // counts: a version 3 place read as one note with how many
        uint64_t array = 0;
        ReadHooks hooks;
        hooks.directory = [&](const Directory& d) {
            each = !(d.notes > Count(individual));
            if (!each && d.cells > maxCells) bad(kGhxTooManyRuns);
        };
        hooks.ready = [&](const Whole& whole) {
            out.preserveIndividualNotes = each;
            out.types = whole.typeNames;  // each type's index as the file has it
            b = std::make_unique<StreamedNotesBuilder>(out);
            out.notes.reserve(size_t(each ? whole.dir.notes.sat64() : whole.dir.cells));
        };
        static const std::string none;
        readWhole(path, w, hooks, [&](const PlaceRead& p) {
            while (array <= p.array) {  // the arrays up to this place's begun
                b->beginArray();
                ++array;
            }
            const Channel& c = w.channels[p.ch];
            const double t = timeOf(p.key);
            const float len = bitsFloat(c.lengthBits);
            // A version 3 place of more than 2^20 notes: one number for them
            // all, how long the run is - a count the file saves, not each
            // note coded (issue #266) - is one note with how many, as a .ghc's
            // run, and WR mode counts it once (Chart::fileCounts).
            const bool counted = w.version == kVersionCm && p.n > Count(cm::kBlockNotes);
            if (counted) out.fileCounts = counts = true;
            const bool apart = each && !counted;
            if (apart && !p.n.fits64()) bad("notes.bin is damaged");
            const uint64_t times = apart ? p.n.w[0] : 1;
            for (uint64_t k = 0; k < times; ++k) {
                const size_t had = out.notes.size();
                b->addCount(t, c.data, double(len), none, apart ? Count(1) : p.n, c.alt);
                if (out.notes.size() != had + 1) bad("a note the game does not take");
                StreamedNote& one = out.notes.back();
                one.length = len;  // to the bit (an endless hold too)
                one.setTypeIdx(uint16_t(c.type));
            }
        });
        if (!b) bad("cut short");
        while (array < w.dir.arrays) {
            b->beginArray();
            ++array;
        }
        b->finish();
        skeleton = skeletonOf(w);
        if (autoChart) {
            json::Document song;
            *autoChart = song.parse(w.song) && json::Document::boolean(song.get(song.root(), "autochart"), false);
        }
        sn = std::move(out);
        if (listed) *listed = !each || counts;
        return true;
    } catch (const std::exception& e) {
        err = std::string_view(e.what()) == kGhxTooManyRuns ? std::string(kGhxTooManyRuns) : readError(e);
        return false;
    }
}

bool readSplitGhxChartJson(const std::string& path, std::string& out, std::string& err) {
    try {
        Source src(path);
        Whole w;
        if (isAbsolute(src)) readAbsolute(src, w, nullptr, nullptr);
        else if (isBigGhx(src)) readBigGhx(src, w, nullptr, nullptr);
        else if (isDedup(src)) readDedup(src, w, nullptr, nullptr);
        else if (isCmVersion(versionOf(src))) {
            readCm(src, w, nullptr, nullptr, CmUpTo::json);
        } else {
            w.dir = readDirectory(src);
            readJsonParts(src, w);
        }
        // Each place in the notes left out: what is not a note stays.
        json::Document sec;
        if (!sec.parse(w.sections) || sec.root().type != json::Type::Array) bad("sections.json is damaged");
        std::string s = "[";
        for (size_t i = 0; i < sec.size(sec.root()); ++i) {
            if (i) s += ',';
            const json::Value& v = sec.at(sec.root(), i);
            if (!markerOf(sec, v)) {
                sec.dump(v, s);
                continue;
            }
            s += '{';
            for (size_t m = 0; m < sec.size(v); ++m) {
                if (m) s += ',';
                const std::string_view k = sec.keyAt(v, m);
                json::Document::dumpString(k, s);
                s += ':';
                const json::Value& a = sec.valAt(v, m);
                if (k != "sectionNotes" || a.type != json::Type::Array) {
                    sec.dump(a, s);
                    continue;
                }
                s += '[';
                for (size_t e = 1; e < sec.size(a); ++e) {
                    if (e > 1) s += ',';
                    sec.dump(sec.at(a, e), s);
                }
                s += ']';
            }
            s += '}';
        }
        s += ']';
        w.sections = s;
        w.dir.arrays = 0;  // no places left
        out = skeletonOf(w);
        return true;
    } catch (const std::exception& e) {
        err = readError(e);
        return false;
    }
}

bool writeSplitGhx(const std::string& path, const std::string& skeleton, const StreamedNotes& sn, std::string& err,
                   GhxWriteStats* stats) {
    return writeSplit(path, skeleton, sn, err, stats, false);
}

namespace {

// The steps of the song's BPMs (the song's, then each change's): where the
// times of its notes likely are, the codec's hints of its grid.
std::vector<double> bpmSteps(const Parts& parts) {
    std::vector<double> out;
    const auto add = [&](const json::Value* bpm) {
        if (!bpm || bpm->type != json::Type::Number || !(bpm->num > 0) || !std::isfinite(bpm->num)) return;
        const double step = ((60.0 / bpm->num) * 1000.0) / 4.0;
        if (out.size() < 8 && std::find(out.begin(), out.end(), step) == out.end()) out.push_back(step);
    };
    json::Document song, sections;
    if (song.parse(parts.song) && song.root().type == json::Type::Object) add(song.get(song.root(), "bpm"));
    if (sections.parse(parts.sections) && sections.root().type == json::Type::Array)
        for (size_t i = 0; i < sections.size(sections.root()); ++i) {
            const json::Value& sec = sections.at(sections.root(), i);
            if (sec.type == json::Type::Object && json::Document::boolean(sections.get(sec, "changeBPM"), false))
                add(sections.get(sec, "bpm"));
        }
    return out;
}

// Version 4: "GHXB", 4, the chart as one stream (ghx_cm.hpp: its counts,
// files, kinds of note, then row by row its times and places, each place's
// notes in blocks of 2^20 at most), and the CRC-32 of all before it.
std::string packCm(const Parts& parts, const NotesPlan& plan, const std::string& types, const std::string& channels,
                   const std::string& rows, GhxProgress* prog) {
    cm::ChartWriter w;
    BlockTicks ticks;
    ticks.prog = prog;
    if (prog) w.onBlocks(&BlockTicks::tick, &ticks);
    w.counts(plan.total, plan.cells);
    w.part(cm::Part::song, parts.song);
    w.part(cm::Part::stage, parts.stage);
    w.part(cm::Part::sections, parts.sections);
    w.part(cm::Part::events, parts.events, !parts.events.empty());
    w.part(cm::Part::chart, parts.chart, !parts.chart.empty());
    w.part(cm::Part::types, types);
    w.kinds(channels);
    w.rows(rows, parts.arrays, bpmSteps(parts));
    std::vector<cm::Place> places;
    uint64_t key = 0, notes = 0, since = 0;
    for (size_t a = 0; a + 1 < plan.arrayAt.size(); ++a)
        for (size_t at = plan.arrayAt[a]; at < plan.arrayAt[a + 1];) {
            at = placesAt(plan, at, plan.arrayAt[a + 1], key, places);
            w.row(places.data(), places.size());
            if (!prog) continue;
            for (const cm::Place& c : places) notes = c.n.fits64() && UINT64_MAX - notes > c.n.w[0] ? notes + c.n.w[0] : UINT64_MAX;
            if (++since == 4096) {
                if (!ghxProgressWritten(ticks.rest(notes))) bad(kGhxStopped);
                notes = since = 0;
            }
        }
    if (prog && !ghxProgressWritten(ticks.rest(notes))) bad(kGhxStopped);
    std::string file(kMagic, 4);
    put8(file, kVersionBlocks);
    file += w.finish();
    put32(file, uint32_t(mz_crc32(MZ_CRC32_INIT, reinterpret_cast<const unsigned char*>(file.data()), file.size())));
    if (file.size() > kCmMaxBytes) bad("more than a version 4 file holds (Options > GHX compression > Zstandard)");
    return file;
}

bool writeSplit(const std::string& path, const std::string& skeleton, const StreamedNotes& sn, std::string& err,
                GhxWriteStats* stats, bool asRead) {
    Parts parts;
    std::string why;
    if (!splitSkeleton(skeleton, sn.rangeStart.empty() ? 0 : sn.rangeStart.size() - 1, parts, why)) {
        if (!why.empty() || asRead) {
            err = why.empty() ? "not a chart the game writes as .ghx" : why;
            return false;
        }
        // Any other chart (V-Slice's, PulseForge's...): as the game reads it, then written from that.
        Chart c;
        if (!parseChartStreamed(skeleton, sn, "", c, err)) return false;
        std::string j;
        StreamedNotes sn2;
        if (!chartAsStreamed(c, j, sn2, err, true)) return false;
        return writeSplit(path, j, sn2, err, stats, true);
    }
    const GhxSplitCodec codec = ghxSplitCodec();
    const bool cmCodec = codec == GhxSplitCodec::Max;
    const bool bits = ghxSplitNotes() == GhxSplitNotes::Bits;
    const uint8_t version = cmCodec ? kVersionBlocks : bits ? kVersion : kVersionRecords;
    NotesPlan plan;
    try {
        planNotes(sn, parts.arrays, plan, cmCodec);
    } catch (const std::exception& e) {
        err = std::string("cannot write ") + path + ": " + e.what();
        return false;
    }
    GhxWriteStats st;
    st.total = plan.total;
    GhxProgress* prog = ghxActiveProgress();
    if (prog) {
        prog->phase = GhxExportPhase::writing;
        prog->written = 0;
        prog->total = std::max<uint64_t>(1, plan.total.sat64());
    }
    const bool packed = zst::isPackedChart(path);
    {
        // Room for it at least. Version 1: a bit a note (packed: 4 bytes for
        // each 2^20 notes in one place of a million or more). Version 2: each
        // note's record (unpacked: all of them; packed: 4 bytes for each 128
        // Ki notes in one place of a million or more). Version 3: about 16
        // bytes a place at the most.
        double need = double(1u << 20);
        std::vector<Cell> cells;
        if (cmCodec) need += double(plan.cells) * 16.0;
        for (size_t a = 0; !cmCodec && a + 1 < plan.arrayAt.size(); ++a)
            for (size_t at = plan.arrayAt[a]; at < plan.arrayAt[a + 1];) {
                at = rowAt(plan, at, plan.arrayAt[a + 1], cells);
                for (const Cell& c : cells) {
                    const bool stored = codec == GhxSplitCodec::None || c.n < kRunMin;
                    if (bits) {
                        need += stored ? double(c.n) / 8.0 : double(c.n) / (8.0 * kRleBlock) * 4.0;
                        continue;
                    }
                    const double rec = double(varLen(uint64_t(c.ch) * 2 + 1));
                    need += stored || rec > 1 ? double(c.n) * rec : double(c.n) / kRleBlock * 4.0;
                }
            }
        st.estimate = uint64_t(std::min(need, 1.8e19));
        std::error_code ec;
        fs::path dir = u8path(path).parent_path();
        if (dir.empty()) dir = ".";
        const auto space = fs::space(dir, ec);
        if (!packed && !ec && double(space.available) < need) {
            st.tooBig = true;
            st.whyTooBig = "about " + ghxSizeText(need) + " as a split .ghx; the disk has " + ghxSizeText(double(space.available)) + " free";
            err = "cannot write " + path + ": " + st.whyTooBig;
            if (stats) *stats = st;
            return false;
        }
    }
    Digest meant;
    std::string channels, rows;
    try {
        digestPlan(plan, meant, cmCodec);
        channels = channelsBin(plan);
        rows = rowsBin(plan, cmCodec);
    } catch (const std::exception& e) {
        err = std::string("cannot write ") + path + ": " + e.what();
        return false;
    }
    const std::string types = typesJson(sn);
    // Written beside it, read back and compared, then put in its place.
    const std::string tmp = path + (packed ? ".part.zst" : ".part");
    std::error_code ec;
    zst::PackPipe pipe;
    FILE* f = packed ? pipe.open(tmp, err) : openFile(tmp, "wb");
    if (!f) {
        if (err.empty()) err = "cannot write " + path;
        return false;
    }
    bool ok = true;
    Sink s;
    s.f = f;
    s.stored = codec == GhxSplitCodec::None;
    try {
        if (cmCodec) {
            s.write(packCm(parts, plan, types, channels, rows, prog));
            st.bytes = s.at;
            st.blocks = 1;
        } else {
            std::string head(kMagic, 4);
            put8(head, version);
            head.append(kHeaderBytes - 5, '\0');
            s.write(head);
            writeData(s, kSong, parts.song);
            writeData(s, kStage, parts.stage);
            writeData(s, kSections, parts.sections);
            if (!parts.events.empty()) writeData(s, kEvents, parts.events);
            if (!parts.chart.empty()) writeData(s, kChartPart, parts.chart);
            writeData(s, kTypes, types);
            writeData(s, kChannels, channels);
            writeData(s, kRows, rows);
            if (bits) writeNotes(s, plan, prog);
            else writeRecords(s, plan, prog);
            // The directory, then the end.
            std::string dir(kDirTag, 4);
            putVar(dir, s.parts.size());
            for (const Sink::Part& p : s.parts) {
                putVar(dir, p.name.size());
                dir += p.name;
                put64(dir, p.offset);
                put64(dir, p.bytes);
                putVar(dir, p.frames);
                putVar(dir, p.raw);
                dir.append(sv(p.chainHash));
            }
            putVar(dir, parts.arrays);
            putVar(dir, plan.rows);
            putVar(dir, plan.channels.size());
            putVar(dir, plan.cells);
            const std::string total = plan.total.str();
            putVar(dir, total.size());
            dir += total;
            const uint64_t dirAt = s.at;
            s.write(dir);
            Sha256 h;
            h.update(dir.data(), dir.size());
            std::string foot;
            put64(foot, dirAt);
            put64(foot, dir.size());
            foot.append(sv(h.finish()));
            foot.append(kFooterTag, 4);
            put8(foot, version);
            foot.append(3, '\0');
            s.write(foot);
            st.bytes = s.at;
            for (const Sink::Part& p : s.parts) st.blocks += p.frames;
        }
    } catch (const std::exception& e) {
        err = std::string_view(e.what()) == kGhxStopped ? std::string(kGhxStopped) : "cannot write " + path + ": " + e.what();
        ok = false;
    }
    ok = std::fclose(f) == 0 && ok;
    if (packed) {
        if (!ok) {
            const std::string w = pipe.abort();
            if (!w.empty() && err != kGhxStopped) err = "cannot write " + path + ": " + w;
            if (err.empty()) err = "cannot write " + path;
            return false;
        }
        std::string perr;
        if (!pipe.finish(perr)) {
            fs::remove(u8path(tmp), ec);
            err = "cannot write " + path + ": " + perr;
            return false;
        }
    } else if (!ok) {
        fs::remove(u8path(tmp), ec);
        if (err.empty()) err = "cannot write " + path;
        return false;
    }
    // Read back: every frame's hash, every note, against what was meant.
    try {
        if (prog) {
            prog->phase = GhxExportPhase::verifying;
            prog->written = 0;
        }
        Whole w;
        Digest got;
        ReadHooks hooks;
        hooks.ready = [&](const Whole& whole) {
            for (const Channel& c : whole.channels)
                for (const uint64_t v : c.key()) got.u64(v);
            if (whole.song != parts.song || whole.stage != parts.stage || whole.sections != parts.sections ||
                whole.events != parts.events || whole.chart != parts.chart || whole.types != types)
                bad("its JSON came back different");
        };
        hooks.frameNotes = [&](uint64_t n) {
            if (prog && !ghxProgressWritten(n)) bad(kGhxStopped);
        };
        readWhole(tmp, w, hooks, [&](const PlaceRead& p) { got.place(p.row, p.array, p.key, p.ch, p.n); });
        if (w.version != version) bad("it came back of another version");
        for (const uint64_t r : w.rows.inArray) got.u64(r);
        if (got.h.finish() != meant.h.finish()) bad("its notes came back different");
    } catch (const std::exception& e) {
        fs::remove(u8path(tmp), ec);
        err = std::string_view(e.what()) == kGhxStopped ? std::string(kGhxStopped)
                                                         : std::string("cannot write ") + path + ": " + e.what();
        return false;
    }
    if (prog) prog->phase = GhxExportPhase::publishing;
    fs::rename(u8path(tmp), u8path(path), ec);
    if (ec) {  // Windows does not rename over a file: the old chart goes first
        std::error_code rm;
        fs::remove(u8path(path), rm);
        ec.clear();
        fs::rename(u8path(tmp), u8path(path), ec);
    }
    if (ec) {
        fs::remove(u8path(tmp), ec);
        err = "cannot replace " + path;
        return false;
    }
    if (packed) {
        std::error_code sz;
        st.bytes = uint64_t(fs::file_size(u8path(path), sz));
    }
    st.notes = plan.total.sat64();
    st.listed = plan.total > Count(ghxListedPast());
    if (prog) {
        prog->written = prog->total.load();
        prog->phase = GhxExportPhase::complete;
    }
    if (stats) *stats = st;
    return true;
}

}  // namespace

}  // namespace gh
