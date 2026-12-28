// Pulseforge Rewrite. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

// A .ghx in files of its own, one bit a note (3.0.5): see ghx_split.hpp.

#include "ghx_split.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <functional>
#include <memory>
#include <stdexcept>
#include <string_view>
#include <unordered_map>

#include "chart.hpp"
#include "common.hpp"
#include "count_charts.hpp"
#include "ghx_chart.hpp"
#include "ghx_listed.hpp"
#include "json.hpp"
#include "sha256.hpp"
#include "vfs.hpp"
#include "zst_file.hpp"
#include "zstd.h"

namespace gh {

namespace {

namespace fs = std::filesystem;

std::atomic<int> gLayout{int(GhxLayout::Split)};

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
constexpr uint8_t kVersion = 1;
constexpr size_t kHeaderBytes = 16, kFooterBytes = 56;
constexpr size_t kDataHead = 24, kNotesHead = 64;  // a frame's header (with its tag), then its payload, then its SHA-256

enum Codec : uint8_t { kStored = 0, kZstd = 2 };
enum Kind : uint8_t { kData = 0, kBitmap = 1, kUnary = 2, kList = 3 };
constexpr uint16_t kRunFlag = 1;  // a unary frame of ones alone, going on with the place before it

constexpr size_t kDataFrameRaw = 8u << 20;          // a data file's frames, unpacked
constexpr uint64_t kMixedBits = uint64_t(1) << 26;  // a notes frame's bits (8 MiB), runs aside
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
// as they are (stored: a few bytes, or what packing does not make smaller).
void pack(std::string_view raw, unsigned& codec, std::string& out) {
    codec = kStored;
    out.assign(raw.data(), raw.size());
    if (raw.size() < 64) return;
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

// A Zstandard frame of `bytes` bytes of 0xFF (eight notes each), as zstd
// itself packs such bytes: a block of one byte repeated (RLE) for each 128
// KiB, the frame's size in it, no checksum of its own (the frame's SHA-256
// checks it).
struct RleFrame {
    uint64_t bytes = 0;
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
            out += char(0xFF);
        }
    }
};

// Whether a Zstandard frame is only blocks of the byte 0xFF repeated (RLE),
// `raw` bytes in all, as a run of notes packs: the bytes it unpacks to are
// known without unpacking them then. False for anything else (unpacked, as
// any frame is).
bool rleOnes(const unsigned char* p, uint64_t n, uint64_t raw) {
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
        if (((h >> 1) & 3) != 1 || len > kRleBlock || p[at + 3] != 0xFF) return false;  // not 0xFF repeated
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
        pack(piece, codec, payload);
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

// The notes, frame by frame, each frame packed and hashed on its own.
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
                // each 128 KiB: a million notes in 4 bytes).
                flush();
                while (k >= 8) {
                    RleFrame rf;
                    rf.bytes = std::min<uint64_t>(k / 8, kRunRawCap);
                    const uint64_t bits = rf.bytes * 8;
                    s_.runFrame(notesHead(kZstd, kUnary, kRunFlag, rf.size(), rf.bytes, bits, bits, st_, 0), rf);
                    k -= bits;
                    note(bits);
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
            pack(list_, codec, payload);
            s_.frame(notesHead(codec, kList, 0, payload.size(), list_.size(), 0, ones_, start_, 0), payload, list_.size());
            startFrame();
            return;
        }
        if (nbits_ == 0) return;
        std::string raw = activeBytes_;
        raw += bits_;
        unsigned codec = 0;
        std::string payload;
        pack(raw, codec, payload);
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

void planNotes(const StreamedNotes& sn, size_t arrays, NotesPlan& p) {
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

// The notes in frames, rows grouped: each group in the form that takes the
// fewest bits (a bitmap when no place has more than one note), about 8 MiB
// a frame, and places of more than a million notes in frames of their own.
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
std::string rowsBin(const NotesPlan& p) {
    std::string b;
    putVar(b, p.rowsInArray.size());
    for (const uint64_t r : p.rowsInArray) putVar(b, r);
    uint64_t prevKey = 0, prevDelta = 0;
    std::vector<Cell> cells;
    for (size_t a = 0; a + 1 < p.arrayAt.size(); ++a)
        for (size_t at = p.arrayAt[a]; at < p.arrayAt[a + 1];) {
            at = rowAt(p, at, p.arrayAt[a + 1], cells);
            const uint64_t key = cells.front().key;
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
};

void digestPlan(const NotesPlan& p, Digest& d) {
    for (const auto& c : p.channels)
        for (const uint64_t v : c) d.u64(v);
    std::vector<Cell> cells;
    uint64_t row = 0;
    for (size_t a = 0; a + 1 < p.arrayAt.size(); ++a) {
        d.u64(p.rowsInArray[a]);
        for (size_t at = p.arrayAt[a]; at < p.arrayAt[a + 1]; ++row) {
            at = rowAt(p, at, p.arrayAt[a + 1], cells);
            for (const Cell& c : cells) {
                d.u64(row);
                d.u64(c.key);
                d.u64(c.ch);
                d.u64(c.n);
            }
        }
    }
}

// ------------------------------------------------------------ reading ----

struct DirPart {
    std::string name;
    uint64_t offset = 0, bytes = 0, frames = 0, raw = 0;
    std::array<uint8_t, 32> chain{};
};

struct Directory {
    std::vector<DirPart> parts;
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
    if (static_cast<unsigned char>(head[4]) != kVersion) bad("a split .ghx of a later version");
    for (size_t i = 5; i < kHeaderBytes; ++i)
        if (head[i]) bad("a split .ghx of a later version");
    const std::string foot = src.read(src.size() - kFooterBytes, kFooterBytes);
    const auto* f = reinterpret_cast<const unsigned char*>(foot.data());
    if (std::memcmp(f + 48, kFooterTag, 4) != 0 || f[52] != kVersion || f[53] || f[54] || f[55]) bad("its end is damaged");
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
        if ((f.kind == kData) == notes_ || f.kind > kList || (f.codec != kStored && f.codec != kZstd)) bad(p_.name + " is damaged");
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

class NotesReader {
public:
    NotesReader(const Directory& d, size_t channels, const CellSink& sink) : d_(d), channels_(channels), sink_(sink) {}

    // The notes of the frame (what it says it has, checked).
    uint64_t frame(const Frame& f) {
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
            if (!(f.codec == kZstd && rleOnes(reinterpret_cast<const unsigned char*>(f.payload.data()), f.payload.size(), f.raw))) {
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

// Everything of a split .ghx, checked: its JSON files, kinds, rows and
// every note (each place in order to the sink).
struct Whole {
    Directory dir;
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
    std::function<void(const Directory&)> directory;  // before anything big is read: may refuse it
    std::function<void(const Whole&)> ready;          // the files read, before the notes
    std::function<void(uint64_t)> frameNotes;         // each notes frame's notes, after it
};

void readWhole(const std::string& path, Whole& w, const ReadHooks& hooks, const CellSink& sink) {
    Source src(path);
    w.dir = readDirectory(src);
    if (hooks.directory) hooks.directory(w.dir);
    const Directory& d = w.dir;
    readJsonParts(src, w);
    w.types = readData(src, *d.find(kTypes));
    {
        json::Document t;
        if (!t.parse(w.types) || t.root().type != json::Type::Array || t.size(t.root()) > kMaxTypes) bad("types.json is damaged");
        for (size_t i = 0; i < t.size(t.root()); ++i) {
            const json::Value& v = t.at(t.root(), i);
            if (v.type != json::Type::String) bad("types.json is damaged");
            w.typeNames.emplace_back(t.str(v));
        }
    }
    w.channels = readChannels(readData(src, *d.find(kChannels)), w.typeNames.size(), d.channels);
    w.rows = readRows(readData(src, *d.find(kRows)), d);
    if (hooks.ready) hooks.ready(w);
    NotesReader nr(d, w.channels.size(), sink);
    PartReader pr(src, *d.find(kNotes), true);
    Frame f;
    while (pr.next(f)) {
        const uint64_t n = nr.frame(f);
        if (hooks.frameNotes) hooks.frameNotes(n);
    }
    nr.finish();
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

bool isSplitGhxFile(const std::string& path) {
    try {
        zst::ChartBytes b;
        std::string err;
        if (!b.open(path, err)) return false;
        char m[4];
        return b.read(m, 4) && std::memcmp(m, kMagic, 4) == 0;
    } catch (...) {
        return false;
    }
}

bool readSplitGhxInfo(const std::string& path, SplitGhxInfo& out, std::string& err) {
    try {
        Source src(path);
        const Directory d = readDirectory(src);
        out = SplitGhxInfo{};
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

bool readSplitGhx(const std::string& path, std::string& skeleton, StreamedNotes& sn, std::string& err, bool* autoChart,
                  bool* listed, uint64_t individual, uint64_t maxCells) {
    if (listed) *listed = false;
    try {
        Whole w;
        StreamedNotes out;
        std::unique_ptr<StreamedNotesBuilder> b;
        bool each = false;
        uint64_t array = 0, nextArrayRow = 0;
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
        readWhole(path, w, hooks, [&](uint64_t row, uint32_t ch, uint64_t n) {
            while (row >= nextArrayRow && array < w.rows.inArray.size()) {
                b->beginArray();
                nextArrayRow += w.rows.inArray[size_t(array++)];
            }
            const Channel& c = w.channels[ch];
            const double t = timeOf(w.rows.key[size_t(row)]);
            const float len = bitsFloat(c.lengthBits);
            for (uint64_t k = 0; k < (each ? n : 1); ++k) {
                const size_t had = out.notes.size();
                b->addCount(t, c.data, double(len), none, Count(each ? 1 : n), c.alt);
                if (out.notes.size() != had + 1) bad("a note the game does not take");
                StreamedNote& one = out.notes.back();
                one.length = len;  // to the bit (an endless hold too)
                one.setTypeIdx(uint16_t(c.type));
            }
        });
        if (!b) bad("cut short");
        while (array < w.rows.inArray.size()) {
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
        if (listed) *listed = !each;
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
        w.dir = readDirectory(src);
        readJsonParts(src, w);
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
    NotesPlan plan;
    try {
        planNotes(sn, parts.arrays, plan);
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
        // Room for it at least: 4 bytes for each 2^20 notes in one place, a
        // bit for each of the others.
        double need = double(1u << 20);
        std::vector<Cell> cells;
        for (size_t a = 0; a + 1 < plan.arrayAt.size(); ++a)
            for (size_t at = plan.arrayAt[a]; at < plan.arrayAt[a + 1];) {
                at = rowAt(plan, at, plan.arrayAt[a + 1], cells);
                for (const Cell& c : cells) need += c.n >= kRunMin ? double(c.n) / (8.0 * kRleBlock) * 4.0 : double(c.n) / 8.0;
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
        digestPlan(plan, meant);
        channels = channelsBin(plan);
        rows = rowsBin(plan);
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
    try {
        std::string head(kMagic, 4);
        put8(head, kVersion);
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
        writeNotes(s, plan, prog);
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
        put8(foot, kVersion);
        foot.append(3, '\0');
        s.write(foot);
        st.bytes = s.at;
        for (const Sink::Part& p : s.parts) st.blocks += p.frames;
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
        uint64_t arrayAt = 0, arrayEnd = 0;
        ReadHooks hooks;
        hooks.ready = [&](const Whole& whole) {
            for (const Channel& c : whole.channels)
                for (const uint64_t v : c.key()) got.u64(v);
            if (whole.song != parts.song || whole.stage != parts.stage || whole.sections != parts.sections ||
                whole.events != parts.events || whole.chart != parts.chart || whole.types != types)
                bad("its JSON came back different");
            if (!whole.rows.inArray.empty()) {
                arrayEnd = whole.rows.inArray[0];
                got.u64(arrayEnd);
            }
        };
        hooks.frameNotes = [&](uint64_t n) {
            if (prog && !ghxProgressWritten(n)) bad(kGhxStopped);
        };
        readWhole(tmp, w, hooks, [&](uint64_t row, uint32_t ch, uint64_t n) {
            while (row >= arrayEnd && arrayAt + 1 < w.rows.inArray.size()) {
                arrayEnd += w.rows.inArray[size_t(++arrayAt)];
                got.u64(w.rows.inArray[size_t(arrayAt)]);
            }
            got.u64(row);
            got.u64(w.rows.key[size_t(row)]);
            got.u64(ch);
            got.u64(n);
        });
        while (arrayAt + 1 < w.rows.inArray.size()) got.u64(w.rows.inArray[size_t(++arrayAt)]);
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
