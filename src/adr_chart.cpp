// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

#include "adr_chart.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <stdexcept>
#include <string_view>
#include <vector>

#include "chart_stream.hpp"
#include "common.hpp"
#include "count.hpp"
#include "count_charts.hpp"
#include "ghx_chart.hpp"
#include "json.hpp"
#include "keys.hpp"
#include "miniz.h"
#include "thr_chart.hpp"
#include "vfs.hpp"
#include "zst_file.hpp"
#include "zstd.h"

namespace gh {

namespace {

constexpr uint64_t kMaxSafe = (uint64_t(1) << 53) - 1;  // ADR Engine counts in 64-bit floating point
constexpr size_t kMaxString = size_t(16) << 20;          // a string of FNFEBIN's, as ADR reads them
constexpr int kMaxPatternRows = 4096, kBatchesPerRow = 64;

// ------------------------------------------------------------- bytes ----

// Bytes read in order, from a file, a part of one or what unpacks from them.
class Source {
public:
    virtual ~Source() = default;
    // Up to n bytes (fewer only at the end; 0: nothing left).
    virtual size_t read(uint8_t* dst, size_t n) = 0;
    bool failed = false;  // the bytes could not be read (a damaged Zstandard frame...): why says why
    std::string why;
};

// A file (a mod's in its zip: its bytes there), which can be read from anywhere.
class FileSource : public Source {
public:
    explicit FileSource(const std::string& path) {
        try {
            sb_ = vfs::openStreambuf(path);
        } catch (const std::exception& e) {
            failed = true;
            why = e.what();
            return;
        }
        if (!sb_) f_ = std::fopen(vfs::openable(path).c_str(), "rb");
        if (!sb_ && !f_) {
            failed = true;
            why = "cannot read " + path;
        }
    }
    ~FileSource() override {
        if (f_) std::fclose(f_);
    }
    FileSource(const FileSource&) = delete;
    FileSource& operator=(const FileSource&) = delete;
    bool ok() const { return f_ || sb_; }
    size_t read(uint8_t* dst, size_t n) override {
        if (f_) return std::fread(dst, 1, n, f_);
        size_t got = 0;
        while (sb_ && got < n) {
            const std::streamsize r = sb_->sgetn(reinterpret_cast<char*>(dst + got), std::streamsize(n - got));
            if (r <= 0) break;
            got += size_t(r);
        }
        return got;
    }
    bool seek(uint64_t at) {
        if (f_) {
#if defined(_WIN32)
            return _fseeki64(f_, (long long)at, SEEK_SET) == 0;
#else
            return fseeko(f_, off_t(at), SEEK_SET) == 0;
#endif
        }
        return sb_ && sb_->pubseekpos(std::streampos(std::streamoff(at)), std::ios::in) == std::streampos(std::streamoff(at));
    }

private:
    std::unique_ptr<std::streambuf> sb_;
    std::FILE* f_ = nullptr;
};

class MemSource : public Source {
public:
    MemSource(const void* p, size_t n) : p_(static_cast<const uint8_t*>(p)), n_(n) {}
    size_t read(uint8_t* dst, size_t n) override {
        n = std::min(n, n_ - at_);
        if (n) std::memcpy(dst, p_ + at_, n);
        at_ += n;
        return n;
    }

private:
    const uint8_t* p_;
    size_t n_, at_ = 0;
};

// At most `n` bytes of another source; with crc, the CRC-32 of what passed.
class PartSource : public Source {
public:
    PartSource(Source& in, uint64_t n, uint32_t* crc = nullptr) : in_(in), left_(n), crc_(crc) {}
    size_t read(uint8_t* dst, size_t n) override {
        const size_t got = in_.read(dst, size_t(std::min<uint64_t>(n, left_)));
        left_ -= got;
        if (crc_ && got) *crc_ = uint32_t(mz_crc32(*crc_, dst, got));
        if (in_.failed && !failed) {
            failed = true;
            why = in_.why;
        }
        return got;
    }
    uint64_t left() const { return left_; }
    bool drain() {  // reads what is left (for the CRC); false: the file ends first
        uint8_t buf[1 << 14];
        while (left_)
            if (!read(buf, sizeof buf)) return false;
        return true;
    }

private:
    Source& in_;
    uint64_t left_;
    uint32_t* crc_;
};

// What a source's Zstandard frames unpack to (skippable frames, a seek table
// among them, left out).
class ZstdSource : public Source {
public:
    explicit ZstdSource(Source& in) : in_(in), ds_(ZSTD_createDStream()), buf_(ZSTD_DStreamInSize()) {
        if (!ds_) {
            failed = true;
            why = "out of memory";
        } else {
            ZSTD_initDStream(ds_);
        }
    }
    ~ZstdSource() override {
        if (ds_) ZSTD_freeDStream(ds_);
    }
    ZstdSource(const ZstdSource&) = delete;
    ZstdSource& operator=(const ZstdSource&) = delete;
    size_t read(uint8_t* dst, size_t n) override {
        ZSTD_outBuffer ob{dst, n, 0};
        while (ob.pos < ob.size && !failed) {
            if (ib_.pos == ib_.size && !end_) {
                const size_t got = in_.read(buf_.data(), buf_.size());
                if (in_.failed) {
                    failed = true;
                    why = in_.why;
                    break;
                }
                if (got) {
                    ib_ = {buf_.data(), got, 0};
                    started_ = true;
                } else {
                    end_ = true;
                }
            }
            const size_t before = ob.pos, inBefore = ib_.pos;
            const size_t r = ZSTD_decompressStream(ds_, &ob, &ib_);
            if (ZSTD_isError(r)) {
                failed = true;
                why = std::string("Zstandard: ") + ZSTD_getErrorName(r);
                break;
            }
            // 0: a frame ended. A call with nothing to read gives the next
            // frame's header size instead, which is no frame left half read.
            if (ob.pos != before || ib_.pos != inBefore) pending_ = r != 0;
            if (end_ && ib_.pos == ib_.size && ob.pos == before) {
                if (pending_ || !started_) {
                    failed = true;
                    why = started_ ? "the Zstandard data is cut short" : "no Zstandard data";
                }
                break;
            }
        }
        return ob.pos;
    }

private:
    Source& in_;
    ZSTD_DStream* ds_;
    std::vector<uint8_t> buf_;
    ZSTD_inBuffer ib_{nullptr, 0, 0};
    bool end_ = false, pending_ = false, started_ = false;
};

// Big-endian values from a source, as Haxe's Input reads them.
class BeReader {
public:
    explicit BeReader(Source& s) : s_(s), buf_(size_t(1) << 16) {}
    bool bad = false;  // read past the end
    bool more() { return fill(); }
    bool bytes(void* dst, size_t n) {
        auto* d = static_cast<uint8_t*>(dst);
        while (n) {
            if (!fill()) {
                bad = true;
                std::memset(d, 0, n);
                return false;
            }
            const size_t k = std::min(n, end_ - at_);
            std::memcpy(d, buf_.data() + at_, k);
            at_ += k;
            d += k;
            n -= k;
        }
        return true;
    }
    uint8_t u8() {
        uint8_t b = 0;
        bytes(&b, 1);
        return b;
    }
    uint64_t u64() {
        uint8_t b[8];
        bytes(b, 8);
        uint64_t v = 0;
        for (uint8_t x : b) v = v << 8 | x;
        return v;
    }
    int32_t i32() {
        uint8_t b[4];
        bytes(b, 4);
        return int32_t(uint32_t(b[0]) << 24 | uint32_t(b[1]) << 16 | uint32_t(b[2]) << 8 | b[3]);
    }
    int64_t i64() { return int64_t(u64()); }
    double f64() {
        const uint64_t v = u64();
        double d;
        std::memcpy(&d, &v, 8);
        return d;
    }
    bool str(std::string& out) {
        const int32_t n = i32();
        if (bad || n < 0 || size_t(n) > kMaxString) {
            bad = true;
            return false;
        }
        out.resize(size_t(n));
        return bytes(out.data(), size_t(n));
    }

private:
    bool fill() {
        if (at_ < end_) return true;
        at_ = 0;
        end_ = s_.read(buf_.data(), buf_.size());
        return end_ > 0;
    }
    Source& s_;
    std::vector<uint8_t> buf_;
    size_t at_ = 0, end_ = 0;
};

uint32_t le32(const uint8_t* p) { return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24; }
uint64_t le64(const uint8_t* p) { return uint64_t(le32(p)) | uint64_t(le32(p + 4)) << 32; }

// ------------------------------------------------------ chart filling ----

// Notes into a chart as these formats give them: absolute lanes (0 to keys
// - 1 the opponent's), each note counting `count` notes of the file.
struct Fill {
    Chart& out;
    int keys = 4;
    size_t foldedAt = 0;
    Count listed;  // the notes the file holds
    void add(double time, int lane, double hold, const Count& count, std::string_view type = {}) {
        Note n;
        n.time = time;
        n.length = float(std::isfinite(hold) && hold > 0 ? hold : 0.0);
        n.side = uint8_t(lane < keys ? 0 : 1);
        n.lane = uint16_t(lane % keys);
        if (!type.empty()) applyNoteType(type, n, out);
        if (count != Count(1)) {
            out.setCount(n, count);
            out.compressedSpam = true;  // a note counting more than itself (issue #51): ADR's compact patterns
        }
        listed += count;
        out.notes.push_back(n);
        // Past a few million notes the chart is folded as it goes (as a
        // .thr is): what stacks, stacks.
        if (out.notes.size() >= (size_t(8) << 20) && out.notes.size() >= 2 * foldedAt) {
            const bool hadFocus = !out.focus.empty();
            out.finalize(out.tempo.empty() ? 120 : out.tempo.front().bpm);
            if (!hadFocus) out.focus.clear();
            foldedAt = out.notes.size();
        }
    }
};

// Sections from their lengths (steps) and sides, at one tempo, as ADR's song
// object gives them to Psych (sectionBeats = steps / 4).
void setSections(Chart& out, const std::vector<std::pair<int, bool>>& secs, double bpm) {
    out.sections.clear();
    out.focus.clear();
    double at = 0;
    for (const auto& [steps, must] : secs) {
        out.sections.push_back({at, must, false, false, steps / 4.0, bpm, {}});
        if (out.focus.empty() || out.focus.back().side != uint8_t(must)) out.focus.push_back({at, uint8_t(must ? 1 : 0)});
        at += steps * (15000.0 / bpm);
    }
}

// A count as these formats write one: decimal digits only, at least 1.
bool positiveCount(std::string_view s, Count& out) {
    if (s.empty() || !std::all_of(s.begin(), s.end(), [](char c) { return c >= '0' && c <= '9'; })) return false;
    return Count::parse(s, out) && !out.isZero();
}

// A compact pattern (FNFEBIN4, .adrc): `perLane` notes on each lane from
// laneFrom to laneTo, over `rows` rows of rowStepMs from startMs into its
// section, the last row strengthRows' fraction of one - each row's share
// in up to 64 batches across it, as ADR Engine spreads them.
struct Pattern {
    long long section = -1;
    double startMs = 0, rowStepMs = 0, strengthRows = 0;
    long long rows = 0;
    std::string density, perLane;
    long long laneFrom = -1, laneTo = -1;
};
bool expandPattern(const Pattern& p, const std::vector<double>& offsets, int lanes, Fill& fill, std::string& err) {
    auto bad = [&](const char* why) {
        err = std::string("a compact pattern: ") + why;
        return false;
    };
    if (p.section < 0 || size_t(p.section) >= offsets.size()) return bad("it names a section the chart does not have");
    if (!std::isfinite(p.startMs) || p.startMs < 0 || !std::isfinite(p.rowStepMs) || p.rowStepMs <= 0) return bad("an invalid time range");
    const double s = p.strengthRows;
    if (p.rows < 1 || p.rows > kMaxPatternRows || !std::isfinite(s) || s <= 0 || s > double(p.rows) || std::ceil(s) != double(p.rows))
        return bad("an invalid row count");
    if (p.laneFrom < 0 || p.laneTo < p.laneFrom || p.laneTo >= lanes) return bad("an invalid lane range");
    Count density, perLane;
    if (!positiveCount(p.density, density) || !positiveCount(p.perLane, perLane)) return bad("an invalid density or note count");
    if (perLane > density.times(uint64_t(p.rows)) || perLane <= density.times(uint64_t(p.rows - 1)))
        return bad("its note count is outside what its density and rows hold");
    const double base = offsets[size_t(p.section)] + p.startMs;
    const bool small = perLane.fits64() && perLane.w[0] <= kMaxSafe;  // as ADR works it out, in doubles
    Count emitted;
    for (long long row = 0; row < p.rows; ++row) {
        const double fraction = std::min(1.0, s - double(row));
        if (fraction <= 0) continue;
        Count target = perLane;  // the last row: what is left, so they add up exactly
        if (double(row) + 1 < s) {
            const double share = std::ceil(perLane.toDouble() * (double(row) + 1.0) / s);
            target = small ? Count(uint64_t(share)) : Count::fromDouble(share);
            if (target > perLane) target = perLane;
            if (target < emitted) target = emitted;
        }
        Count rowNotes = target - emitted;
        emitted = target;
        if (rowNotes.isZero()) continue;
        const uint32_t batches = rowNotes.fits64() && rowNotes.w[0] < uint64_t(kBatchesPerRow) ? uint32_t(rowNotes.w[0]) : kBatchesPerRow;
        Count each = rowNotes;
        const uint32_t extra = each.divSmall(batches);
        for (uint32_t b = 0; b < batches; ++b) {
            Count c = each;
            if (b < extra) c += Count(1);
            const double t = base + (double(row) + (double(b) / batches) * fraction) * p.rowStepMs;
            for (long long lane = p.laneFrom; lane <= p.laneTo; ++lane) fill.add(t, int(lane), 0, c);
        }
    }
    return true;
}

// --------------------------------------------------- the Rust Editor's ----

// An FNFEBIN1 to 5 into `out`, not yet finalized (a container's fields come
// over it first).
bool readFnfBin(Source& src, Chart& out, std::string& err) {
    BeReader r(src);
    auto bad = [&](const std::string& why) {
        err = "FNFEBIN: " + (src.failed && !src.why.empty() ? src.why : why);
        return false;
    };
    std::string magic;
    if (!r.str(magic) || magic.size() != 8 || magic.compare(0, 7, "FNFEBIN") != 0 || magic[7] < '1' || magic[7] > '5')
        return bad("not a Rust Editor chart");
    const int v = magic[7] - '0';
    out = Chart();
    std::string skip;
    r.str(out.title);
    const double bpm = r.f64();
    if (r.bad) return bad("cut short");
    if (!(bpm > 0) || !std::isfinite(bpm)) return bad("an invalid BPM");
    r.u8();  // needsVoices
    r.str(out.player);
    r.str(out.opponent);
    if (v != 1) r.str(out.gf);
    out.speed = r.f64();
    if (!std::isfinite(out.speed) || out.speed <= 0) out.speed = 1;
    const int32_t lanes = v >= 3 ? r.i32() : 8;
    if (r.bad) return bad("cut short");
    if (lanes < 2 || lanes > 2 * kMaxKeys || lanes % 2) return bad("an unsupported number of lanes");
    const int keys = lanes / 2;
    out.keys = keys;
    if (v == 5) {
        r.str(out.stage);
        r.str(skip);  // the stage's folder
        for (int i = 0; i < 2; ++i) r.f64();  // its zoom, the camera's speed
        r.u8();  // a pixel stage
        for (int i = 0; i < 6; ++i) r.f64();  // where girlfriend, the opponent and the player stand
    }
    const long long declared = v >= 4 ? r.i64() : -1;
    if (r.bad) return bad("cut short");
    if (v >= 4 && declared < 0) return bad("an invalid section count");
    out.tempo.push_back({0, bpm, 0});
    Fill fill{out, keys};
    std::vector<double> offsets;
    std::vector<std::pair<int, bool>> secs;
    double start = 0;
    while (declared < 0 ? r.more() : (long long)offsets.size() < declared) {
        const int32_t length = r.i32();
        const bool must = r.u8() != 0;
        const long long count = r.i64();
        if (r.bad) return bad("cut short");
        if (length < 1 || length > 1000000) return bad("an invalid section length");
        if (count < 0) return bad("an invalid note count");
        offsets.push_back(start);
        secs.push_back({length, must});
        for (long long i = 0; i < count; ++i) {
            const double t = r.f64();
            const int32_t lane = r.i32();
            const double hold = r.f64();
            if (r.bad) return bad("cut short");
            if (!std::isfinite(t) || !std::isfinite(hold)) return bad("a note with no time or hold");
            if (lane >= 0 && lane < lanes) fill.add(t, lane, hold > 0 ? hold : 0, Count(1));  // ADR leaves the others out
        }
        start += length * (15000.0 / bpm);
    }
    if (v >= 4) {
        const long long patterns = r.i64();
        if (r.bad) return bad("cut short");
        if (patterns < 0) return bad("an invalid pattern count");
        for (long long k = 0; k < patterns; ++k) {
            Pattern p;
            p.section = r.i64();
            p.startMs = r.f64();
            p.rowStepMs = r.f64();
            p.rows = r.i64();
            r.str(p.density);
            p.strengthRows = r.f64();
            r.str(p.perLane);
            p.laneFrom = r.i32();
            p.laneTo = r.i32();
            if (r.bad) return bad("cut short");
            if (!expandPattern(p, offsets, lanes, fill, err)) return bad(err);
        }
    }
    if (r.more()) return bad("bytes past its end");
    if (src.failed) return bad(src.why);
    setSections(out, secs, bpm);
    out.rawNoteCount = fill.listed;
    return true;
}

// --------------------------------------------------------- JSON bits ----

// A number as ADR reads one: a number, or text with its commas let be.
double numOf(const json::Document& d, const json::Value* v, double fallback) {
    if (!v) return fallback;
    if (v->type == json::Type::Number) return std::isnan(v->num) ? fallback : v->num;
    if (v->type != json::Type::String) return fallback;
    std::string s;
    for (char c : d.str(*v))
        if (c != ',') s += c;
    const char* b = s.c_str();
    char* e = nullptr;
    const double f = std::strtod(b, &e);
    return e == b || std::isnan(f) ? fallback : f;
}
double firstNum(const json::Document& d, const json::Value& o, std::initializer_list<const char*> names, double fallback) {
    for (const char* n : names)
        if (const json::Value* v = d.get(o, n)) {
            const double f = numOf(d, v, NAN);
            if (!std::isnan(f)) return f;
        }
    return fallback;
}
const json::Value* firstOf(const json::Document& d, const json::Value& o, std::initializer_list<const char*> names) {
    for (const char* n : names)
        if (const json::Value* v = d.get(o, n); v && v->type != json::Type::Null) return v;
    return nullptr;
}
// A count's text: digits as they are, a whole number as its digits.
std::string countText(const json::Document& d, const json::Value* v) {
    if (!v) return {};
    if (v->type == json::Type::String) return std::string(d.str(*v));
    if (v->type == json::Type::Number && std::isfinite(v->num) && std::floor(v->num) == v->num && std::fabs(v->num) < 9007199254740992.0) {
        char b[32];
        std::snprintf(b, sizeof b, "%.0f", v->num);
        return b;
    }
    std::string t;
    d.dump(*v, t);
    return t;
}
std::string textOr(const json::Document& d, const json::Value* v, const std::string& fallback) {
    return v && v->type == json::Type::String ? std::string(d.str(*v)) : fallback;
}

// A container's song fields over what its FNFEBIN said (ADR's own rules: a
// BPM of 100 and a speed of 1 are taken for the defaults they are).
void containerFields(const json::Document& d, const json::Value* o, Chart& c, double& bpm) {
    if (!o || o->type != json::Type::Object) return;
    if (const json::Value* v = d.get(*o, "song"); v && v->type == json::Type::String && c.title.empty()) c.title = std::string(d.str(*v));
    c.stage = textOr(d, d.get(*o, "stage"), c.stage);
    if (d.get(*o, "bpm") && (!(bpm > 0) || bpm == 100)) {
        const double b = numOf(d, d.get(*o, "bpm"), bpm);
        if (b > 0 && std::isfinite(b)) bpm = b;
    }
    if (d.get(*o, "speed") && c.speed == 1) c.speed = numOf(d, d.get(*o, "speed"), c.speed);
    c.player = textOr(d, d.get(*o, "player1"), c.player);
    c.opponent = textOr(d, d.get(*o, "player2"), c.opponent);
    c.gf = textOr(d, d.get(*o, "gfVersion"), c.gf);
}
// {"sections": [{"lengthInSteps", "mustHitSection"}]}: the sections' lengths and sides.
bool sectionList(const json::Document& d, const json::Value* root, std::vector<std::pair<int, bool>>& out) {
    const json::Value* s = root && root->type == json::Type::Object ? d.get(*root, "sections") : nullptr;
    if (!s || s->type != json::Type::Array || !d.size(*s)) return false;
    out.clear();
    for (size_t i = 0; i < d.size(*s); ++i) {
        const json::Value& e = d.at(*s, i);
        int len = 16;
        bool must = false;
        if (e.type == json::Type::Object) {
            if (const json::Value* l = d.get(e, "lengthInSteps")) len = int(std::clamp(numOf(d, l, 16), -1.0, 2e6));
            const json::Value* m = d.get(e, "mustHitSection");
            must = m && m->type == json::Type::Bool && m->b;
        }
        if (len < 1 || len > 1000000) len = 16;
        out.push_back({len, must});
    }
    return true;
}
// A chart's sections again from its own (the FNFEBIN's, or a container's).
void resection(Chart& c, double bpm, const std::vector<std::pair<int, bool>>* secs) {
    std::vector<std::pair<int, bool>> own;
    if (!secs) {
        for (const SectionInfo& s : c.sections) own.push_back({int(std::lround(s.beats * 4)), s.mustHit});
        secs = &own;
    }
    if (c.tempo.empty()) c.tempo.push_back({0, bpm, 0});
    c.tempo.front().bpm = bpm;
    setSections(c, *secs, bpm);
}

// ---------------------------------------------------------- the files ----

bool readWhole(const std::string& path, std::string& out, std::string& err) {
    if (!vfs::read(path, out)) {
        err = "cannot read " + path;
        return false;
    }
    return true;
}

bool loadFnfBinFile(const std::string& path, Chart& out, std::string& err) {
    FileSource file(path);
    if (!file.ok()) {
        err = file.why;
        return false;
    }
    std::string head;
    vfs::readHead(path, head, 4);
    const bool packed = head.size() == 4 && head[0] != 0;  // .bin.zst: an FNFEBIN starts with 00 00 00 08
    std::unique_ptr<ZstdSource> z;
    if (packed) z = std::make_unique<ZstdSource>(file);
    Source& src = packed ? static_cast<Source&>(*z) : static_cast<Source&>(file);
    if (!readFnfBin(src, out, err)) return false;
    out.finalize(out.tempo.front().bpm);
    return true;
}

bool loadAdrcBin(const std::string& path, Chart& out, std::string& err) {
    FileSource file(path);
    uint64_t size = 0;
    if (!file.ok() || !vfs::fileSize(path, size)) {
        err = "cannot read " + path;
        return false;
    }
    uint8_t h[32];
    if (size < 32 || file.read(h, 32) != 32 || std::memcmp(h, "ADRCBIN1", 8) != 0) {
        err = "not an ADRCBIN v1 chart";
        return false;
    }
    const uint64_t version = le64(h + 8);
    const uint32_t metaLen = le32(h + 16), payloadLen = le32(h + 20);
    if (version != 1) {
        err = "ADRCBIN version " + std::to_string(version) + " is not known";
        return false;
    }
    if (!metaLen || 32 + uint64_t(metaLen) + payloadLen > size) {
        err = "ADRCBIN: its header's sizes do not add up";
        return false;
    }
    std::string meta(metaLen, '\0');
    json::Document d;
    if (file.read(reinterpret_cast<uint8_t*>(meta.data()), metaLen) != metaLen || !d.parse(meta)) {
        err = "ADRCBIN: a damaged header";
        return false;
    }
    std::string comp = toLower(textOr(d, d.get(d.root(), "compression"), "zstd"));
    PartSource payload(file, payloadLen);
    std::unique_ptr<ZstdSource> z;
    const bool raw = comp == "none" || comp == "raw" || comp.empty();
    if (!raw) z = std::make_unique<ZstdSource>(payload);
    if (!readFnfBin(raw ? static_cast<Source&>(payload) : static_cast<Source&>(*z), out, err)) return false;
    double bpm = out.tempo.front().bpm;
    containerFields(d, &d.root(), out, bpm);
    resection(out, bpm, nullptr);
    out.finalize(bpm);
    return true;
}

bool loadAdrcX(const std::string& path, Chart& out, std::string& err) {
    FileSource file(path);
    uint64_t size = 0;
    if (!file.ok() || !vfs::fileSize(path, size)) {
        err = "cannot read " + path;
        return false;
    }
    uint8_t h[20];
    if (size < 20 || file.read(h, 20) != 20 || std::memcmp(h, "ADRCX001", 8) != 0) {
        err = "not an ADRCX v1 chart";
        return false;
    }
    const uint32_t version = le32(h + 8), headerSize = le32(h + 12), count = le32(h + 16);
    if (version != 1) {
        err = "ADRCX version " + std::to_string(version) + " is not known";
        return false;
    }
    if (headerSize < 20 || count < 1 || count > 64 || headerSize + uint64_t(count) * 40 > size) {
        err = "ADRCX: a damaged header";
        return false;
    }
    struct Chunk {
        char name[4];
        uint64_t off, comp, raw;
    };
    std::vector<Chunk> chunks(count);
    std::vector<uint8_t> table(size_t(count) * 40);
    if (!file.seek(headerSize) || file.read(table.data(), table.size()) != table.size()) {
        err = "ADRCX: its chunk table is cut short";
        return false;
    }
    for (uint32_t i = 0; i < count; ++i) {
        const uint8_t* e = table.data() + size_t(i) * 40;
        std::memcpy(chunks[i].name, e, 4);
        chunks[i].off = le64(e + 8);
        chunks[i].comp = le64(e + 16);
        chunks[i].raw = le64(e + 24);
        if (!chunks[i].comp || !chunks[i].raw || chunks[i].off > size || chunks[i].comp > size - chunks[i].off) {
            err = "ADRCX: a chunk past the file's end";
            return false;
        }
    }
    auto unpackJson = [&](const Chunk& c, json::Document& d) {
        if (c.raw > (uint64_t(1) << 31) || !file.seek(c.off)) return false;
        PartSource part(file, c.comp);
        ZstdSource z(part);
        std::string text(size_t(c.raw), '\0');
        size_t got = 0;
        while (got < text.size()) {
            const size_t n = z.read(reinterpret_cast<uint8_t*>(text.data()) + got, text.size() - got);
            if (!n) break;
            got += n;
        }
        return got == text.size() && !z.failed && d.parse(text);
    };
    json::Document meta, sect;
    bool haveMeta = false, haveSect = false, haveNotes = false;
    for (const Chunk& c : chunks) {
        if (std::memcmp(c.name, "META", 4) == 0) haveMeta = unpackJson(c, meta);
        else if (std::memcmp(c.name, "SECT", 4) == 0) haveSect = unpackJson(c, sect);
    }
    for (const Chunk& c : chunks) {
        if (std::memcmp(c.name, "NOTE", 4) != 0) continue;
        if (!file.seek(c.off)) break;
        PartSource part(file, c.comp);
        ZstdSource z(part);
        if (!readFnfBin(z, out, err)) return false;
        haveNotes = true;
        break;
    }
    if (!haveNotes) {
        err = "ADRCX: no NOTE chunk";
        return false;
    }
    double bpm = out.tempo.front().bpm;
    if (haveMeta) containerFields(meta, &meta.root(), out, bpm);
    std::vector<std::pair<int, bool>> secs;
    const bool own = haveSect && sectionList(sect, &sect.root(), secs);
    resection(out, bpm, own ? &secs : nullptr);
    out.finalize(bpm);
    return true;
}

// An entry of a zip held in memory by its name, any case: at the zip's top,
// else in any folder of it (as ADR Engine looks them up).
bool zipEntry(const std::string& zip, const std::string& name, std::string& out) {
    mz_zip_archive z;
    std::memset(&z, 0, sizeof z);
    if (!mz_zip_reader_init_mem(&z, zip.data(), zip.size(), 0)) return false;
    const std::string want = toLower(name);
    int found = -1;
    const mz_uint n = mz_zip_reader_get_num_files(&z);
    for (int pass = 0; pass < 2 && found < 0; ++pass)
        for (mz_uint i = 0; i < n && found < 0; ++i) {
            char fn[1024];
            if (!mz_zip_reader_get_filename(&z, i, fn, sizeof fn) || mz_zip_reader_is_file_a_directory(&z, i)) continue;
            std::string s = toLower(fn);
            if (pass == 1)
                if (const size_t sl = s.find_last_of("/\\"); sl != std::string::npos) s = s.substr(sl + 1);
            if (s == want) found = int(i);
        }
    bool ok = false;
    mz_zip_archive_file_stat st;
    if (found >= 0 && mz_zip_reader_file_stat(&z, mz_uint(found), &st) && st.m_uncomp_size < (uint64_t(1) << 31)) {
        out.resize(size_t(st.m_uncomp_size));
        ok = out.empty() || mz_zip_reader_extract_to_mem(&z, mz_uint(found), out.data(), out.size(), 0);
    }
    mz_zip_reader_end(&z);
    return ok;
}

bool loadAdrc(const std::string& path, Chart& out, std::string& err) {
    std::string zip, stuffText, notesText, sectText;
    if (!vfs::read(path, zip, uint64_t(1) << 31)) {
        err = "cannot read " + path;
        return false;
    }
    if (!zipEntry(zip, "Stuff.json", stuffText)) {
        err = "ADRC: no Stuff.json in it";
        return false;
    }
    if (!zipEntry(zip, "Notes.json", notesText)) {
        err = "ADRC: no Notes.json in it";
        return false;
    }
    const bool haveSect = zipEntry(zip, "Sections.json", sectText);
    zip.clear();
    zip.shrink_to_fit();
    json::Document stuff, notes, sect;
    if (!stuff.parse(stuffText) || !notes.parse(notesText) || (haveSect && !sect.parse(sectText))) {
        err = "ADRC: a damaged JSON file";
        return false;
    }
    const json::Value* songV = stuff.get(stuff.root(), "song");
    const json::Value& song = songV && songV->type == json::Type::Object ? *songV : stuff.root();
    if (song.type != json::Type::Object) {
        err = "ADRC: an empty Stuff.json";
        return false;
    }
    out = Chart();
    const json::Document& d = stuff;
    std::string stem = path;
    if (const size_t sl = stem.find_last_of("/\\"); sl != std::string::npos) stem = stem.substr(sl + 1);
    if (const size_t dot = stem.rfind('.'); dot != std::string::npos) stem = stem.substr(0, dot);
    out.title = textOr(d, d.get(song, "song"), stem);
    double bpm = numOf(d, d.get(song, "bpm"), 150);
    if (!(bpm > 0) || !std::isfinite(bpm)) bpm = 150;
    out.speed = numOf(d, d.get(song, "speed"), 1);
    out.player = textOr(d, d.get(song, "player1"), "bf");
    out.opponent = textOr(d, d.get(song, "player2"), "dad");
    out.gf = textOr(d, d.get(song, "gfVersion"), "gf");
    out.stage = textOr(d, d.get(song, "stage"), "");
    int keys = 4;
    if (d.get(song, "keyCount")) {
        keys = int(std::clamp(numOf(d, d.get(song, "keyCount"), 4), -1.0, 1e6));
    } else if (d.get(song, "mania")) {
        const double m = numOf(d, d.get(song, "mania"), 8);
        if (m >= 2 && m <= 2.0 * kMaxKeys && std::fmod(m, 2) == 0) keys = int(m / 2);
    }
    if (keys < 1 || keys > kMaxKeys) keys = 4;
    out.keys = keys;
    const int lanes = keys * 2;
    std::vector<std::pair<int, bool>> secs;
    if (!haveSect || !sectionList(sect, &sect.root(), secs)) secs = {{16, false}};
    std::vector<double> offsets;
    double at = 0;
    for (const auto& s : secs) {
        offsets.push_back(at);
        at += s.first * (15000.0 / bpm);
    }
    out.tempo.push_back({0, bpm, 0});
    Fill fill{out, keys};
    const json::Document& n = notes;
    if (const json::Value* list = n.get(n.root(), "notes"); list && list->type == json::Type::Array) {
        for (size_t i = 0; i < n.size(*list); ++i) {
            const json::Value& e = n.at(*list, i);
            double t = NAN, hold = 0;
            long long lane = -1, section = -1;
            std::string type;
            if (e.type == json::Type::Array) {
                if (n.size(e) < 2) continue;
                t = numOf(n, &n.at(e, 0), NAN);
                lane = (long long)numOf(n, &n.at(e, 1), -1);
                if (n.size(e) > 2) hold = std::max(0.0, numOf(n, &n.at(e, 2), 0));
                if (n.size(e) > 3 && n.at(e, 3).type == json::Type::String) type = std::string(n.str(n.at(e, 3)));
            } else if (e.type == json::Type::Object) {
                t = firstNum(n, e, {"time", "timeMs", "startMs", "startTime", "t"}, NAN);
                lane = (long long)firstNum(n, e, {"lane", "column", "noteData", "data"}, -1);
                hold = std::max(0.0, firstNum(n, e, {"sustain", "length", "sustainMs", "hold", "holdLength"}, 0));
                if (const json::Value* ty = firstOf(n, e, {"type", "noteType"}); ty && ty->type == json::Type::String)
                    type = std::string(n.str(*ty));
                section = (long long)firstNum(n, e, {"sectionIndex", "section"}, -1);
            } else {
                continue;
            }
            if (std::isnan(t)) {  // a note at its section's start
                if (section < 0 || size_t(section) >= offsets.size()) continue;
                t = offsets[size_t(section)];
            }
            if (!std::isfinite(t) || lane < 0 || lane >= lanes) continue;
            // A "Hurt Note" stays one (ADR Engine plays none; the game plays them as mines).
            fill.add(t, int(lane), hold, Count(1), type);
        }
    }
    if (const json::Value* list = n.get(n.root(), "patterns"); list && list->type == json::Type::Array) {
        for (size_t i = 0; i < n.size(*list); ++i) {
            const json::Value& e = n.at(*list, i);
            if (e.type != json::Type::Object) continue;
            Pattern p;
            p.section = (long long)firstNum(n, e, {"sectionIndex", "section"}, -1);
            p.startMs = firstNum(n, e, {"startMs", "startTime", "time"}, 0);
            p.rowStepMs = firstNum(n, e, {"rowStepMs", "stepMs", "rowStep"}, 0);
            p.rows = (long long)firstNum(n, e, {"rows", "rowCount"}, 0);
            p.density = countText(n, firstOf(n, e, {"density"}));
            p.strengthRows = firstNum(n, e, {"strengthRows", "strength"}, 0);
            p.perLane = countText(n, firstOf(n, e, {"noteCountPerLane", "notesPerLane"}));
            p.laneFrom = (long long)firstNum(n, e, {"laneFrom"}, -1);
            p.laneTo = (long long)firstNum(n, e, {"laneTo"}, -1);
            if (!expandPattern(p, offsets, lanes, fill, err)) {
                err = "ADRC: " + err;
                return false;
            }
        }
    }
    setSections(out, secs, bpm);
    out.rawNoteCount = fill.listed;
    out.finalize(bpm);
    return true;
}

// ------------------------------------------------------------ ADRCBINF ----
// ADR Engine's "ADRC Chart Bin Format", coded and decoded by the game's own
// code from what the format is: binary arithmetic coding, each bit with a
// model of its own (the field - time, lane, hold - and its place in the
// value, the 31st and on sharing one), each model counting 0s and 1s from
// 1 and 1, halved at 32,768; values as Exp-Golomb codes (n + 1's bits
// after as many 0s less one), times as zigzag differences.

constexpr uint64_t kHalf = uint64_t(1) << 31, kQuarter = uint64_t(1) << 30, kThreeQuarters = 3 * kQuarter;
constexpr uint32_t kModelTotal = 32768;

struct Models {
    uint32_t c[3 * 64][2];
    Models() {
        for (auto& m : c) m[0] = m[1] = 1;
    }
    uint32_t* at(int field, int position) { return c[field * 64 + std::min(position, 31)]; }
    static void seen(uint32_t* m, int bit) {
        ++m[bit];
        if (m[0] + m[1] >= kModelTotal) {
            m[0] = std::max(1u, (m[0] + 1) / 2);
            m[1] = std::max(1u, (m[1] + 1) / 2);
        }
    }
};

class ArithDecoder {
public:
    explicit ArithDecoder(Source& in) : in_(in) {
        for (int i = 0; i < 32; ++i) code_ = code_ << 1 | uint64_t(raw());
    }
    int bit(int field, int position) {
        uint32_t* m = models_.at(field, position);
        const uint64_t span = high_ - low_ + 1;
        const uint64_t split = low_ + span * m[0] / (uint64_t(m[0]) + m[1]) - 1;
        int b;
        if (code_ <= split) {
            b = 0;
            high_ = split;
        } else {
            b = 1;
            low_ = split + 1;
        }
        for (;;) {
            if (high_ < kHalf) {
            } else if (low_ >= kHalf) {
                code_ -= kHalf;
                low_ -= kHalf;
                high_ -= kHalf;
            } else if (low_ >= kQuarter && high_ < kThreeQuarters) {
                code_ -= kQuarter;
                low_ -= kQuarter;
                high_ -= kQuarter;
            } else {
                break;
            }
            low_ <<= 1;
            high_ = high_ << 1 | 1;
            code_ = code_ << 1 | uint64_t(raw());
        }
        Models::seen(m, b);
        return b;
    }
    // An Exp-Golomb value; false past 53 bits (no such value is written).
    bool value(int field, uint64_t& out) {
        int zeros = 0, position = 0;
        while (bit(field, position) == 0) {
            ++position;
            if (++zeros > 53) return false;
        }
        ++position;
        uint64_t v = 1;
        for (int i = 0; i < zeros; ++i) v = v << 1 | uint64_t(bit(field, position++));
        out = v - 1;
        return true;
    }
    uint32_t fixed(int bits, int field) {
        uint32_t v = 0;
        for (int p = 0; p < bits; ++p) v = v << 1 | uint32_t(bit(field, p));
        return v;
    }

private:
    int raw() {  // the payload's bits, the first byte's highest first; 0 past its end
        if (!left_) {
            if (in_.read(&byte_, 1) != 1) return 0;
            left_ = 8;
        }
        --left_;
        return byte_ >> left_ & 1;
    }
    Source& in_;
    Models models_;
    uint64_t low_ = 0, high_ = 0xFFFFFFFFu, code_ = 0;
    uint8_t byte_ = 0;
    int left_ = 0;
};

class ArithEncoder {
public:
    explicit ArithEncoder(std::vector<uint8_t>& out) : out_(out) {}
    void bit(int b, int field, int position) {
        uint32_t* m = models_.at(field, position);
        const uint64_t span = high_ - low_ + 1;
        const uint64_t split = low_ + span * m[0] / (uint64_t(m[0]) + m[1]) - 1;
        if (b == 0) high_ = split;
        else low_ = split + 1;
        for (;;) {
            if (high_ < kHalf) {
                emit(0);
            } else if (low_ >= kHalf) {
                emit(1);
                low_ -= kHalf;
                high_ -= kHalf;
            } else if (low_ >= kQuarter && high_ < kThreeQuarters) {
                ++pending_;
                low_ -= kQuarter;
                high_ -= kQuarter;
            } else {
                break;
            }
            low_ <<= 1;
            high_ = high_ << 1 | 1;
        }
        Models::seen(m, b);
    }
    void value(uint64_t v, int field) {  // up to 2^53 - 1
        const uint64_t n = v + 1;
        int width = 1;
        while (width < 54 && (uint64_t(1) << width) <= n) ++width;
        int position = 0;
        for (int i = 0; i < width - 1; ++i) bit(0, field, position++);
        for (int b = width - 1; b >= 0; --b) bit(int(n >> b & 1), field, position++);
    }
    void fixed(uint32_t v, int bits, int field) {
        for (int p = 0; p < bits; ++p) bit(int(v >> (bits - 1 - p) & 1), field, p);
    }
    void finish() {
        ++pending_;
        emit(low_ < kQuarter ? 0 : 1);
        if (used_) out_.push_back(uint8_t(cur_ << (8 - used_)));
        used_ = 0;
    }

private:
    void put(int b) {
        cur_ = uint8_t(cur_ << 1 | b);
        if (++used_ == 8) {
            out_.push_back(cur_);
            cur_ = 0;
            used_ = 0;
        }
    }
    void emit(int b) {
        put(b);
        for (; pending_; --pending_) put(1 - b);
    }
    std::vector<uint8_t>& out_;
    Models models_;
    uint64_t low_ = 0, high_ = 0xFFFFFFFFu, pending_ = 0;
    uint8_t cur_ = 0;
    int used_ = 0;
};

int ceilLog2(uint32_t v) {
    int bits = 0;
    for (uint64_t cap = 1; cap < v; cap <<= 1) ++bits;
    return bits;
}
uint64_t zigzag(int64_t v) { return v >= 0 ? uint64_t(v) * 2 : uint64_t(-(v + 1)) * 2 + 1; }
int64_t unzigzag(uint64_t v) { return v % 2 == 0 ? int64_t(v / 2) : -int64_t((v - 1) / 2) - 1; }
uint32_t be32(const uint8_t* p) { return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3]; }
void putBe(std::string& s, uint64_t v, int bytes) {
    for (int i = bytes - 1; i >= 0; --i) s += char(uint8_t(v >> (8 * i)));
}

bool loadAdrcBinF(const std::string& path, Chart& out, std::string& err) {
    auto bad = [&](const std::string& why) {
        err = "ADRCBINF: " + why;
        return false;
    };
    FileSource file(path);
    uint64_t size = 0;
    if (!file.ok() || !vfs::fileSize(path, size)) return bad("cannot read " + path);
    if (size < 24 + 4 + 1) return bad("the file is cut short");
    uint32_t crc = 0;  // of all but its last 4 bytes
    PartSource body(file, size - 4, &crc);
    uint8_t h[24];
    if (body.read(h, 24) != 24 || std::memcmp(h, "ADRCBINF", 8) != 0) return bad("not an ADRC Chart Bin Format chart");
    const uint32_t version = uint32_t(h[8]) << 8 | h[9], flags = uint32_t(h[10]) << 8 | h[11];
    const uint32_t metaLen = be32(h + 12);
    const uint64_t noteCount = uint64_t(be32(h + 16)) << 32 | be32(h + 20);
    if (version != 1) return bad("version " + std::to_string(version) + " is not known");
    if (flags != 3) return bad("flags " + std::to_string(flags) + " are not known");
    if (metaLen > size - 24 - 4 - 1) return bad("its header is longer than the file");
    if (noteCount > kMaxSafe) return bad("more notes than it can count");
    std::string metaText(metaLen, '\0');
    json::Document d;
    if (body.read(reinterpret_cast<uint8_t*>(metaText.data()), metaLen) != metaLen || !d.parse(metaText)) return bad("a damaged header");
    const json::Value& m = d.root();
    const json::Value* song = d.get(m, "song");
    const json::Value* secs = d.get(m, "sections");
    if (d.strOr(d.get(m, "formatId"), "") != "ADRCBINF" || json::Document::num(d.get(m, "version"), 0) != 1 || !song ||
        song->type != json::Type::Object || !secs || secs->type != json::Type::Array)
        return bad("its header is not this format's");
    const double timeScale = numOf(d, d.get(m, "timeScale"), NAN), holdScale = numOf(d, d.get(m, "sustainScale"), NAN);
    const double modulusV = numOf(d, d.get(m, "laneModulus"), NAN), bitsV = numOf(d, d.get(m, "laneBits"), NAN);
    if (!(timeScale > 0) || !(holdScale > 0) || !std::isfinite(timeScale) || !std::isfinite(holdScale)) return bad("an invalid decimal scale");
    if (!(modulusV >= 1 && modulusV <= 65536 && std::floor(modulusV) == modulusV)) return bad("an invalid lane modulus");
    const uint32_t modulus = uint32_t(modulusV);
    if (!(bitsV >= 0 && bitsV <= 16 && std::floor(bitsV) == bitsV) || int(bitsV) != ceilLog2(modulus)) return bad("an invalid lane width");
    const int laneBits = int(bitsV);
    std::vector<uint64_t> counts;
    uint64_t sum = 0;
    for (size_t i = 0; i < d.size(*secs); ++i) {
        const json::Value& s = d.at(*secs, i);
        const double c = s.type == json::Type::Object ? numOf(d, d.get(s, "noteCount"), -1) : -1;
        if (!(c >= 0) || std::floor(c) != c || c > double(kMaxSafe)) return bad("an invalid note count in section " + std::to_string(i));
        counts.push_back(uint64_t(c));
        sum += uint64_t(c);
        if (sum > kMaxSafe) return bad("more notes than it can count");
    }
    if (sum != noteCount) return bad("its sections' note counts are not the file's");
    // Notes with more than time, lane and hold: [[note number, [values...]], ...].
    std::vector<std::pair<uint64_t, const json::Value*>> extras;
    if (const json::Value* x = d.get(m, "extraFields"); x && x->type == json::Type::Array)
        for (size_t i = 0; i < d.size(*x); ++i) {
            const json::Value& pr = d.at(*x, i);
            if (pr.type != json::Type::Array || d.size(pr) < 2 || d.at(pr, 1).type != json::Type::Array) continue;
            const double k = numOf(d, &d.at(pr, 0), -1);
            if (k >= 0 && std::floor(k) == k && k <= double(kMaxSafe)) extras.push_back({uint64_t(k), &d.at(pr, 1)});
        }
    std::stable_sort(extras.begin(), extras.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    // The chart's JSON with its sections' notes streamed (as a JSON chart is read).
    StreamedNotes sn;
    StreamedNotesBuilder builder(sn);
    std::string skel = "{\"song\":{";
    bool firstField = true;
    for (size_t i = 0; i < d.size(*song); ++i) {
        const std::string_view key = d.keyAt(*song, i);
        if (key == "notes") continue;
        if (!firstField) skel += ',';
        firstField = false;
        json::Document::dumpString(key, skel);
        skel += ':';
        d.dump(d.valAt(*song, i), skel);
    }
    skel += std::string(firstField ? "" : ",") + "\"notes\":[";
    PartSource payload(body, body.left());
    ArithDecoder dec(payload);
    int64_t prevTime = 0;
    uint32_t prevLane = 0;
    uint64_t index = 0;
    size_t extraAt = 0;
    std::string type;
    for (size_t s = 0; s < counts.size(); ++s) {
        const json::Value& sv = d.at(*secs, s);
        if (s) skel += ',';
        skel += '{';
        for (size_t i = 0; i < d.size(sv); ++i) {
            const std::string_view key = d.keyAt(sv, i);
            if (key == "noteCount" || key == "sectionNotes") continue;
            json::Document::dumpString(key, skel);
            skel += ':';
            d.dump(d.valAt(sv, i), skel);
            skel += ',';
        }
        skel += "\"sectionNotes\":" + builder.beginArray() + '}';
        for (uint64_t k = 0; k < counts[s]; ++k, ++index) {
            uint64_t dt = 0, hold = 0;
            if (!dec.value(0, dt)) return bad("a damaged note (time)");
            const uint32_t laneDelta = dec.fixed(laneBits, 1);
            if (laneDelta >= modulus) return bad("a damaged note (lane)");
            if (!dec.value(2, hold)) return bad("a damaged note (hold)");
            const int64_t t = prevTime + unzigzag(dt);
            if (t > int64_t(kMaxSafe) || t < -int64_t(kMaxSafe)) return bad("a note's time past what it can hold");
            const uint32_t lane = uint32_t((uint64_t(prevLane) + laneDelta) % modulus);
            prevTime = t;
            prevLane = lane;
            type.clear();
            bool alt = false;
            while (extraAt < extras.size() && extras[extraAt].first < index) ++extraAt;
            if (extraAt < extras.size() && extras[extraAt].first == index && d.size(*extras[extraAt].second)) {
                const json::Value& first = d.at(*extras[extraAt].second, 0);
                if (first.type == json::Type::String) type = std::string(d.str(first));
                else if (first.type == json::Type::Bool) alt = first.b;
                else if (first.type == json::Type::Number && first.num == 3) type = "Hurt Note";  // old Psych's id
            }
            builder.add(double(t) / timeScale, int(lane), double(hold) / holdScale, type, alt);
        }
    }
    builder.finish();
    skel += "]}}";
    if (payload.failed || !payload.drain()) return bad("the file is cut short");
    uint8_t tail[4];
    if (file.read(tail, 4) != 4) return bad("the file is cut short");
    if (be32(tail) != crc) return bad("its CRC-32 is not its bytes' (a damaged or cut short file)");
    if (!parseChartStreamed(skel, sn, "", out, err)) return bad(err);
    return true;
}

}  // namespace

bool adrChartName(const std::string& name) {
    return endsWithI(name, ".adrc") || endsWithI(name, ".adrcbin") || endsWithI(name, ".adrcx") || endsWithI(name, kAdrcBinFExt) ||
           endsWithI(name, ".bin.zst");
}

AdrChartKind adrChartKindOf(const std::string& path, std::string_view head) {
    if (head.size() >= 8) {
        if (head.compare(0, 8, "ADRCBINF") == 0) return AdrChartKind::AdrcBinF;
        if (head.compare(0, 8, "ADRCBIN1") == 0) return AdrChartKind::AdrcBin;
        if (head.compare(0, 8, "ADRCX001") == 0) return AdrChartKind::AdrcX;
    }
    if (head.size() >= 11 && head[0] == 0 && head[1] == 0 && head[2] == 0 && head[3] == 8 && head.compare(4, 7, "FNFEBIN") == 0)
        return AdrChartKind::FnfBin;
    if (head.size() >= 4 && head.compare(0, 4, "PK\x03\x04") == 0 && endsWithI(path, ".adrc")) return AdrChartKind::Adrc;
    if (head.size() >= 4 && endsWithI(path, ".bin.zst")) {
        const uint32_t magic = le32(reinterpret_cast<const uint8_t*>(head.data()));
        if (magic != 0xFD2FB528u && (magic & 0xFFFFFFF0u) != 0x184D2A50u) return AdrChartKind::None;
        // What it unpacks to: an FNFEBIN begins with its signature's length (8) and the signature.
        std::string packed;
        if (!vfs::readHead(path, packed, size_t(256) << 10)) return AdrChartKind::None;
        MemSource ms(packed.data(), packed.size());
        ZstdSource z(ms);
        uint8_t first[11] = {};
        size_t got = 0;
        while (got < sizeof first) {
            const size_t n = z.read(first + got, sizeof first - got);
            if (!n) break;
            got += n;
        }
        if (got == sizeof first && std::memcmp(first, "\0\0\0\x08" "FNFEBIN", 11) == 0) return AdrChartKind::FnfBin;
    }
    return AdrChartKind::None;
}

AdrChartKind adrChartKind(const std::string& path) {
    std::string head;  // a mod's file read inside its zip too
    if (!vfs::readHead(path, head, 16)) return AdrChartKind::None;
    return adrChartKindOf(path, head);
}

bool loadAdrChart(const std::string& path, Chart& out, std::string& err) {
    bool ok = false;
    switch (adrChartKind(path)) {
        case AdrChartKind::FnfBin: ok = loadFnfBinFile(path, out, err); break;
        case AdrChartKind::Adrc: ok = loadAdrc(path, out, err); break;
        case AdrChartKind::AdrcBin: ok = loadAdrcBin(path, out, err); break;
        case AdrChartKind::AdrcX: ok = loadAdrcX(path, out, err); break;
        case AdrChartKind::AdrcBinF: ok = loadAdrcBinF(path, out, err); break;
        default: err = path + " is not an ADR Engine chart"; return false;
    }
    if (!ok && err.empty()) err = "cannot read " + path;
    return ok;
}

bool writeAdrcBinF(const std::string& path, const Chart& c, std::string& err) {
    if (c.autoCharted) {
        err = "an AutoChart chart plays only in Pulseforge Rewrite: it stays .ghx";
        return false;
    }
    const Count total = c.playerNotes + c.opponentNotes;
    if (!total.fits64() || total.w[0] > kMaxSafe) {
        err = "an .adrcbinf counts its notes in 64-bit floating point, up to 9,007,199,254,740,991; this chart has " + total.shown() +
              " (.ghx lists any number)";
        return false;
    }
    std::string skel;
    StreamedNotes sn;
    if (!chartAsStreamed(c, skel, sn, err)) return false;
    json::Document d;
    if (!d.parse(skel)) {
        err = "cannot make the chart's JSON";
        return false;
    }
    const json::Value* song = d.get(d.root(), "song");
    const json::Value* secs = song ? d.get(*song, "notes") : nullptr;
    if (!song || !secs || secs->type != json::Type::Array) {
        err = "cannot make the chart's JSON";
        return false;
    }
    // Each section's notes in the stream: [begin, end) of sn.notes.
    auto rangeOf = [&](const json::Value& sec, size_t& b, size_t& e) {
        b = e = 0;
        const json::Value* arr = sec.type == json::Type::Object ? d.get(sec, "sectionNotes") : nullptr;
        if (!arr || !d.size(*arr)) return;
        const json::Value* k = d.get(d.at(*arr, 0), "__gh_stream");
        if (!k || k->type != json::Type::Number || k->num < 0 || size_t(k->num) >= sn.rangeStart.size()) return;
        const size_t a = size_t(k->num);
        b = sn.rangeStart[a];
        e = a + 1 < sn.rangeStart.size() ? sn.rangeStart[a + 1] : sn.notes.size();
        e = std::max(b, std::min(e, sn.notes.size()));
    };
    // The decimal places times and holds need (9 at most: ADR's), as many as
    // the chart's longest time leaves room for (differences in 53 bits).
    auto places = [](double v) {
        double scale = 1;
        for (int p = 0; p < 9; ++p, scale *= 10) {
            const double x = v * scale;
            if (std::fabs(x - std::round(x)) < 1e-7) return p;
        }
        return 9;
    };
    int timePlaces = 0, holdPlaces = 0, maxLane = 0;
    double maxTime = 0, maxHold = 0;
    uint64_t typed = 0;
    for (size_t i = 0; i < sn.notes.size(); ++i) {
        const StreamedNote& n = sn.notes[i];
        if (timePlaces < 9) timePlaces = std::max(timePlaces, places(n.time));
        if (holdPlaces < 9) holdPlaces = std::max(holdPlaces, places(n.length));
        maxTime = std::max(maxTime, std::fabs(n.time));
        maxHold = std::max(maxHold, double(n.length));
        maxLane = std::max(maxLane, n.noteData());
        if (n.typeIdx() || n.alt()) typed += sn.countAt(i).sat64();
    }
    while (timePlaces > 0 && maxTime * std::pow(10.0, timePlaces) > double(uint64_t(1) << 51)) --timePlaces;
    while (holdPlaces > 0 && maxHold * std::pow(10.0, holdPlaces) > double(kMaxSafe)) --holdPlaces;
    if (maxTime > double(uint64_t(1) << 51) || maxHold > double(kMaxSafe)) {
        err = "a note's time or hold is past what an .adrcbinf holds";
        return false;
    }
    if (typed > 50000000) {
        err = "an .adrcbinf keeps every typed note's type in its header: this chart has too many of them (.ghx keeps them all)";
        return false;
    }
    const double timeScale = std::pow(10.0, timePlaces), holdScale = std::pow(10.0, holdPlaces);
    const uint32_t modulus = uint32_t(maxLane + 1);
    const int laneBits = ceilLog2(modulus);
    // The header: the song's fields and each section's, with how many notes it lists.
    std::string meta = "{\"format\":\"ADRC Chart Bin Format\",\"formatId\":\"ADRCBINF\",\"version\":1,\"timeScale\":";
    json::Document::dumpNumber(timeScale, meta);
    meta += ",\"sustainScale\":";
    json::Document::dumpNumber(holdScale, meta);
    meta += ",\"laneModulus\":" + std::to_string(modulus) + ",\"laneBits\":" + std::to_string(laneBits) + ",\"sections\":[";
    for (size_t s = 0; s < d.size(*secs); ++s) {
        const json::Value& sv = d.at(*secs, s);
        size_t b, e;
        rangeOf(sv, b, e);
        Count listed;
        for (size_t i = b; i < e; ++i) listed += sn.countAt(i);
        if (s) meta += ',';
        meta += '{';
        for (size_t i = 0; sv.type == json::Type::Object && i < d.size(sv); ++i) {
            const std::string_view key = d.keyAt(sv, i);
            if (key == "sectionNotes" || key == "noteCount") continue;
            json::Document::dumpString(key, meta);
            meta += ':';
            d.dump(d.valAt(sv, i), meta);
            meta += ',';
        }
        meta += "\"noteCount\":" + listed.str() + '}';
    }
    meta += "],\"song\":{";
    bool firstField = true;
    for (size_t i = 0; i < d.size(*song); ++i) {
        const std::string_view key = d.keyAt(*song, i);
        if (key == "notes") continue;
        if (!firstField) meta += ',';
        firstField = false;
        json::Document::dumpString(key, meta);
        meta += ':';
        d.dump(d.valAt(*song, i), meta);
    }
    meta += "},\"extraFields\":[";
    {
        uint64_t index = 0;
        bool first = true;
        for (size_t s = 0; s < d.size(*secs); ++s) {
            size_t b, e;
            rangeOf(d.at(*secs, s), b, e);
            for (size_t i = b; i < e; ++i) {
                const StreamedNote& n = sn.notes[i];
                const uint64_t copies = sn.countAt(i).sat64();
                if (n.typeIdx() || n.alt()) {
                    std::string value;
                    if (n.typeIdx() && n.typeIdx() <= sn.types.size()) json::Document::dumpString(sn.types[n.typeIdx() - 1], value);
                    else value = "true";
                    for (uint64_t k = 0; k < copies; ++k) {
                        meta += first ? "[" : ",[";
                        first = false;
                        meta += std::to_string(index + k) + ",[" + value + "]]";
                    }
                    if (meta.size() > 0xFFFFFFF0u) {
                        err = "an .adrcbinf's header holds at most 4 GiB: this chart's typed notes need more (.ghx keeps them all)";
                        return false;
                    }
                }
                index += copies;
            }
        }
    }
    meta += "]}";
    // The file: header, then the notes - each a record of its own - as written.
    const std::string tmp = path + ".part";
    std::FILE* f = std::fopen(tmp.c_str(), "wb");
    if (!f) {
        err = "cannot write " + path;
        return false;
    }
    bool ok = true;
    uint32_t crc = 0;
    auto put = [&](const void* p, size_t n) {
        if (!ok || !n) return;
        crc = uint32_t(mz_crc32(crc, static_cast<const unsigned char*>(p), n));
        ok = std::fwrite(p, 1, n, f) == n;
    };
    std::string head = "ADRCBINF";
    putBe(head, 1, 2);
    putBe(head, 3, 2);  // arithmetic coding, lane differences
    putBe(head, meta.size(), 4);
    putBe(head, total.w[0], 8);
    put(head.data(), head.size());
    put(meta.data(), meta.size());
    std::vector<uint8_t> bytes;
    bytes.reserve(size_t(1) << 20);
    ArithEncoder enc(bytes);
    int64_t prevTime = 0;
    uint32_t prevLane = 0;
    uint64_t written = 0, reported = 0;
    ghxProgressStart(total.w[0]);  // a screen showing how far (a save of billions of notes), which can stop it
    for (size_t s = 0; s < d.size(*secs) && ok; ++s) {
        size_t b, e;
        rangeOf(d.at(*secs, s), b, e);
        for (size_t i = b; i < e && ok; ++i) {
            const StreamedNote& n = sn.notes[i];
            const int64_t t = std::llround(n.time * timeScale);
            const uint64_t hold = uint64_t(std::llround(std::max(0.0, double(n.length)) * holdScale));
            const uint32_t lane = uint32_t(n.noteData());
            const uint64_t copies = sn.countAt(i).sat64();
            for (uint64_t k = 0; k < copies && ok; ++k) {
                enc.value(zigzag(t - prevTime), 0);
                enc.fixed((lane + modulus - prevLane) % modulus, laneBits, 1);
                enc.value(hold, 2);
                prevTime = t;
                prevLane = lane;
                ++written;
                if (bytes.size() >= (size_t(1) << 20)) {
                    put(bytes.data(), bytes.size());
                    bytes.clear();
                }
                if (written - reported >= (uint64_t(1) << 22)) {
                    if (!ghxProgressWritten(written - reported)) {
                        ok = false;
                        err = kGhxStopped;
                    }
                    reported = written;
                }
            }
        }
    }
    if (ok) {
        enc.finish();
        put(bytes.data(), bytes.size());
        ghxProgressWritten(written - reported);
        std::string tail;
        putBe(tail, crc, 4);
        if (ok) ok = std::fwrite(tail.data(), 1, 4, f) == 4;
    }
    ok = std::fclose(f) == 0 && ok;
    if (ok) {
        std::remove(path.c_str());
        ok = std::rename(tmp.c_str(), path.c_str()) == 0;
    }
    if (!ok) {
        std::remove(tmp.c_str());
        if (err.empty()) err = "cannot write " + path;
    }
    return ok;
}

bool writeFnfBin(const std::string& path, const Chart& c, bool packed, std::string& err) {
    if (c.autoCharted) {
        err = "an AutoChart chart plays only in Pulseforge Rewrite: it stays .ghx";
        return false;
    }
    // One key count for both sides (a Leather chart's larger one).
    const int keys = std::max(c.keysOf(0), c.keysOf(1));
    const double bpm = c.tempo.empty() ? 120.0 : c.tempo.front().bpm;
    if (!(bpm > 0) || !std::isfinite(bpm) || keys < 1 || keys > kMaxKeys) {
        err = "the chart has no tempo or keys an FNFEBIN holds";
        return false;
    }
    // One tempo (the chart's first): each section's length in its steps,
    // each section starting within half a step of where it does (at least a
    // step long; past 1,000,000 steps, as the readers take, split).
    const double step = 15000.0 / bpm;
    const double endMs = std::max(c.lengthMs, c.notes.empty() ? 0.0 : c.notes.back().time) + 1.0;
    if (!std::isfinite(endMs) || endMs / step > 1e12) {
        err = "a note's time is past what an FNFEBIN holds";
        return false;
    }
    std::vector<std::pair<int64_t, bool>> starts;  // its first step, mustHitSection
    auto addStart = [&](double ms, bool must) {
        const int64_t s = starts.empty() ? 0 : std::max(starts.back().first + 1, int64_t(std::llround(ms / step)));
        starts.push_back({s, must});
    };
    if (!c.sections.empty()) {
        if (c.sections.front().timeMs > 0.5) addStart(0, c.focusAt(1) == 1);
        for (const SectionInfo& si : c.sections) addStart(si.timeMs, si.mustHit);
    } else {
        for (double t = 0; t < endMs;) {
            addStart(t, c.focusAt(t + 1) == 1);
            const double b = c.bpmAt(t + 0.01);
            t += 4 * 60000.0 / (b > 0 && std::isfinite(b) ? b : bpm);
        }
    }
    if (starts.empty()) starts.push_back({0, true});
    struct Sec {
        int32_t steps;
        bool must;
        size_t from = 0, to = 0;  // its notes in c.notes
        uint64_t count = 0;       // the records they make
    };
    std::vector<Sec> secs;
    const int64_t endStep = std::max(starts.back().first + 1, int64_t(std::ceil(endMs / step)));
    for (size_t i = 0; i < starts.size(); ++i) {
        const int64_t e = i + 1 < starts.size() ? starts[i + 1].first : endStep;
        for (int64_t s = starts[i].first; s < e;) {
            const int64_t len = std::min<int64_t>(e - s, 1000000);
            secs.push_back({int32_t(len), starts[i].second});
            s += len;
        }
    }
    // Each note in the section its time falls in, as the readers count them
    // (lengths times the step, one after the other): every note a record
    // of its own - a stack, a count chart's cell, as that many.
    uint64_t total = 0;
    {
        double start = 0;
        size_t i = 0;
        for (size_t s = 0; s < secs.size(); ++s) {
            const double next = start + secs[s].steps * step;
            secs[s].from = i;
            while (i < c.notes.size() && (s + 1 == secs.size() || c.notes[i].time < next)) {
                const Count n = c.countOf(c.notes[i]);
                if (!n.fits64() || n.w[0] > uint64_t(INT64_MAX) - secs[s].count) {
                    err = "an FNFEBIN section holds at most 9,223,372,036,854,775,807 notes (.ghx lists any number)";
                    return false;
                }
                secs[s].count += n.w[0];
                ++i;
            }
            secs[s].to = i;
            total = UINT64_MAX - total < secs[s].count ? UINT64_MAX : total + secs[s].count;
            start = next;
        }
    }
    bool needsVoices = true;
    if (const std::string* v = c.extra("needsVoices")) needsVoices = *v != "false";
    std::string buf;
    auto str = [&](const std::string& s) {
        putBe(buf, uint32_t(s.size()), 4);
        buf += s;
    };
    auto f64 = [&](double v) {
        uint64_t u;
        std::memcpy(&u, &v, 8);
        putBe(buf, u, 8);
    };
    str(packed ? "FNFEBIN4" : "FNFEBIN3");
    str(c.title);
    f64(bpm);
    buf += char(needsVoices ? 1 : 0);
    str(c.player.empty() ? "bf" : c.player);
    str(c.opponent.empty() ? "dad" : c.opponent);
    str(c.gf.empty() ? "gf" : c.gf);
    f64(c.speed > 0 && std::isfinite(c.speed) ? c.speed : 1.0);
    putBe(buf, uint32_t(2 * keys), 4);
    if (packed) putBe(buf, uint64_t(secs.size()), 8);
    // The file: as it is (.part, renamed when whole), or packed as it is
    // written (zst::Packer: its own .part).
    const std::string tmp = path + ".part";
    std::FILE* f = nullptr;
    zst::Packer z;
    if (packed ? !z.open(path, err) : !(f = std::fopen(tmp.c_str(), "wb"))) {
        if (err.empty()) err = "cannot write " + path;
        return false;
    }
    bool ok = true;
    auto flush = [&] {
        if (ok && !buf.empty()) ok = packed ? z.write(buf.data(), buf.size()) : std::fwrite(buf.data(), 1, buf.size(), f) == buf.size();
        buf.clear();
    };
    uint64_t written = 0, reported = 0;
    ghxProgressStart(total);  // a screen showing how far (a save of billions of notes), which can stop it
    for (const Sec& sc : secs) {
        if (!ok) break;
        putBe(buf, uint32_t(sc.steps), 4);
        buf += char(sc.must ? 1 : 0);
        putBe(buf, sc.count, 8);
        for (size_t i = sc.from; i < sc.to && ok; ++i) {
            const Note& n = c.notes[i];
            const uint32_t lane = uint32_t(n.side ? n.lane + keys : n.lane);  // the player's after the opponent's
            const double hold = n.length > 0 ? double(n.length) : 0.0;
            const uint64_t copies = c.countOf(n).w[0];
            for (uint64_t k = 0; k < copies && ok; ++k) {
                f64(n.time);
                putBe(buf, lane, 4);
                f64(hold);
                if (buf.size() >= (size_t(1) << 20)) flush();
                if (++written - reported >= (uint64_t(1) << 22)) {
                    if (!ghxProgressWritten(written - reported)) {
                        ok = false;
                        err = kGhxStopped;
                    }
                    reported = written;
                }
            }
        }
    }
    if (packed) putBe(buf, 0, 8);  // FNFEBIN4's patterns: none (every note is listed)
    flush();
    if (ok) ghxProgressWritten(written - reported);
    if (packed) {
        if (ok) ok = z.finish(err);
        else {
            if (err.empty()) err = z.error();
            z.abort();
        }
    } else {
        ok = std::fclose(f) == 0 && ok;
        if (ok) {
            std::remove(path.c_str());
            ok = std::rename(tmp.c_str(), path.c_str()) == 0;
        }
        if (!ok) std::remove(tmp.c_str());
    }
    if (!ok && err.empty()) err = "cannot write " + path;
    return ok;
}

}  // namespace gh
