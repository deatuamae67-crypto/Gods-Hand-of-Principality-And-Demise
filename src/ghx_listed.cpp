// Pulseforge Rewrite. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

// Charts listed note by note (2.9.0, issues #122 and #124): the .ghx writer
// for charts whose notes count for more than one each (stacks, a count
// chart's cells), each of them written as a record of its own, and the
// reader of .ghx files that list long runs of the same note (trillions of
// notes), run by run. See ghx_listed.hpp.
#include "ghx_listed.hpp"

#include "ghx_gameplay_note.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <functional>
#include <memory>
#include <limits>
#include <mutex>
#include <stdexcept>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "chart.hpp"
#include "chart_stream.hpp"
#include "count_charts.hpp"
#include "ghx/codec.hpp"
#include "ghx/reader.hpp"
#include "json.hpp"
#include "miniz.h"
#include "sha256.hpp"
#include "vfs.hpp"
#include "zst_file.hpp"

namespace gh {

namespace {

namespace fs = std::filesystem;
fs::path u8path(const std::string& s) { return fs::path(std::u8string(s.begin(), s.end())); }

FILE* openFile(const std::string& path, const char* mode) {
#if defined(_WIN32)
    const std::wstring m(mode, mode + std::strlen(mode));
    return _wfopen(u8path(path).wstring().c_str(), m.c_str());  // names in any alphabet
#else
    return std::fopen(path.c_str(), mode);
#endif
}

constexpr size_t kBlockTarget = 1u << 20;  // raw bytes a block (GHX allows 8 MiB)
// Past a billion (revision 3), blocks of 8 MiB, the most GHX takes (big
// pages, 2.9.0): each block's header, SHA-256 and directory entry carry 8
// times the notes they did at 1 MiB - AMFOTERNOST's listing 1.80 GB instead
// of 11.0 GB. Its first read takes longer (240 s instead of 39): each
// different block is checked whole, 8 MiB of SHA-256 for 1.
constexpr size_t kListedBlock = 8u << 20;
constexpr size_t kMaxNoteJson = 1u << 20;
constexpr uint32_t kNoArray = UINT32_MAX;


using RunSink = std::function<void(uint32_t section, std::string_view note, const Count& copies)>;
void readListed(ghx::Reader& r, const std::string& path, const RunSink& sink, bool hash);

// Issue #228: what reading a chart that lists trillions of notes costs is the
// SHA-256 of every copy of every record, each block checked as GHX checks it
// - minutes at each start of AMFOTERNOST. A file whose bytes are those of one
// read before and found right decodes to the same records, the same hashes:
// Options > GHX notes check, First time (the default), checks them once and
// then knows the file by its own bytes - their SHA-256, or a mod's zip
// entry's CRC-32 and size - any change to it, and it is checked again. Every
// time: as before. Never: every other check, not the notes' hashes.
std::atomic<int> gCheckMode{0};
std::mutex gCheckedMtx;
bool gCheckedLoaded = false;
std::string gCheckedFrom;
std::unordered_set<std::string> gChecked;
std::vector<std::string> gCheckedOrder;
constexpr size_t kCheckedKept = 4000;  // files remembered (the oldest forgotten first)

std::string checkedListFile() {
    const std::string d = chartCacheDir();
    return d.empty() ? std::string() : d + "ghx-checked.txt";
}
// The files checked before, from the cache (under gCheckedMtx).
void loadChecked() {
    const std::string p = checkedListFile();
    if (gCheckedLoaded && p == gCheckedFrom) return;
    gCheckedLoaded = true;
    gCheckedFrom = p;
    gChecked.clear();
    gCheckedOrder.clear();
    if (p.empty()) return;
    FILE* f = openFile(p, "rb");
    if (!f) return;
    char line[512];
    while (std::fgets(line, sizeof line, f)) {
        std::string k(line);
        while (!k.empty() && (k.back() == '\n' || k.back() == '\r')) k.pop_back();
        if (!k.empty() && gChecked.insert(k).second) gCheckedOrder.push_back(k);
    }
    std::fclose(f);
}
bool wasChecked(const std::string& key) {
    std::lock_guard<std::mutex> lk(gCheckedMtx);
    loadChecked();
    return gChecked.count(key) != 0;
}
void markChecked(const std::string& key) {
    std::lock_guard<std::mutex> lk(gCheckedMtx);
    loadChecked();
    if (!gChecked.insert(key).second) return;
    gCheckedOrder.push_back(key);
    bool rewrite = false;
    while (gCheckedOrder.size() > kCheckedKept) {
        gChecked.erase(gCheckedOrder.front());
        gCheckedOrder.erase(gCheckedOrder.begin());
        rewrite = true;
    }
    const std::string p = checkedListFile();
    if (p.empty()) return;
    std::error_code ec;
    fs::create_directories(u8path(p).parent_path(), ec);
    if (FILE* f = openFile(p, rewrite ? "wb" : "ab")) {
        if (rewrite)
            for (const std::string& k : gCheckedOrder) std::fprintf(f, "%s\n", k.c_str());
        else
            std::fprintf(f, "%s\n", key.c_str());
        std::fclose(f);
    }
}
bool seekFile(FILE* f, uint64_t at) {
#if defined(_WIN32)
    return _fseeki64(f, (long long)at, SEEK_SET) == 0;
#else
    return fseeko(f, off_t(at), SEEK_SET) == 0;
#endif
}
// What tells the file's bytes from any other's: their SHA-256 (a file on the
// disk, or one a mod's zip keeps stored), or the zip entry's CRC-32 and size
// (deflated in its zip). "" when it cannot be read.
std::string fileKey(const std::string& path) {
    vfs::Slice sl;
    if (vfs::slice(path, sl) && !sl.file.empty()) {
        FILE* f = openFile(sl.file, "rb");
        if (!f) return {};
        Sha256 h;
        std::vector<char> buf(1u << 20);
        uint64_t left = sl.size;
        bool ok = seekFile(f, sl.offset);
        while (ok && left) {
            const size_t n = std::fread(buf.data(), 1, size_t(std::min<uint64_t>(left, buf.size())), f);
            if (!n) ok = false;
            h.update(buf.data(), n);
            left -= n;
        }
        std::fclose(f);
        return ok ? "sha256 " + h.finishHex() + " " + std::to_string(sl.size) : std::string();
    }
    uint64_t size = 0;
    uint32_t crc = 0;
    if (vfs::entryCrc(path, size, crc)) {
        char c[16];
        std::snprintf(c, sizeof c, "%08x", unsigned(crc));
        return std::string("crc32 ") + c + " " + std::to_string(size) + " " + path;
    }
    return {};
}

// The loading screen's line (ghxListedProgress): blocks read of how many,
// and whether their notes' hashes are checked.
std::atomic<uint64_t> gProgressDone{0}, gProgressTotal{0};
std::atomic<int> gProgressState{0};  // 0 none, 1 read, 2 read and checked
struct ProgressScope {
    explicit ProgressScope(uint64_t total, bool hash) {
        gProgressDone.store(0, std::memory_order_relaxed);
        gProgressTotal.store(total, std::memory_order_relaxed);
        gProgressState.store(hash ? 2 : 1, std::memory_order_release);
    }
    ~ProgressScope() { gProgressState.store(0, std::memory_order_release); }
};

// ------------------------------------------------------------ reading ----

// The chart's JSON with each sectionNotes array as the JSON reader leaves it
// in a skeleton: its marker, then the elements that are not notes.
class SkeletonWriter {
public:
    SkeletonWriter(const std::vector<std::string>& kept, std::string& out) : kept_(kept), out_(out) {}
    void section(const json::Document& d, const json::Value& s) {
        if (s.type != json::Type::Object) return d.dump(s, out_);
        out_ += '{';
        for (size_t i = 0; i < d.size(s); ++i) {
            if (i) out_ += ',';
            const std::string_view key = d.keyAt(s, i);
            json::Document::dumpString(key, out_);
            out_ += ':';
            if (key == "sectionNotes") {
                const size_t k = next_++;
                out_ += "[{\"__gh_stream\":" + std::to_string(k) + "}";
                if (k < kept_.size() && !kept_[k].empty()) out_ += "," + kept_[k];
                out_ += ']';
            } else {
                d.dump(d.valAt(s, i), out_);
            }
        }
        out_ += '}';
    }
    size_t arrays() const { return next_; }

private:
    const std::vector<std::string>& kept_;
    std::string& out_;
    size_t next_ = 0;
};

}  // namespace

bool readListedGhx(const std::string& path, std::string& skeleton, StreamedNotes& sn, std::string& err, bool* autoChart,
                   uint64_t maxRuns) {
    try {
        // The notes' hashes: every time, never, or the first time (issue #228).
        const int mode = gCheckMode.load(std::memory_order_relaxed);
        const std::string key = mode == 0 ? fileKey(path) : std::string();
        const bool hash = mode == 1 || (mode == 0 && (key.empty() || !wasChecked(key)));
        ghx::Reader r(u8path(path));
        // Which sections hold a sectionNotes array (the JSON reader's arrays, in order).
        const uint64_t sections = r.sections();
        std::vector<uint32_t> arrayOf(size_t(sections), kNoArray);
        uint32_t arrays = 0;
        for (uint64_t i = 0; i < sections; ++i)
            if (r.section_has_notes(i)) arrayOf[size_t(i)] = arrays++;
        sn = StreamedNotes{};
        StreamedNotesBuilder b(sn);
        std::vector<std::string> kept(arrays);
        uint32_t begun = 0, cur = kNoArray;
        uint64_t lastSection = UINT64_MAX;
        auto arrayFor = [&](uint64_t section) {
            if (section == lastSection) return;
            lastSection = section;
            cur = section < sections ? arrayOf[size_t(section)] : kNoArray;
            if (cur == kNoArray) throw std::runtime_error("a note outside the sections' notes");
            while (begun <= cur) {
                b.beginArray();
                ++begun;
            }
        };
        // Each run of one record, one note counting all of it - as the .ghc
        // keeps each stack (issue #124).
        uint64_t runs = 0;
        json::Document noteDoc;
        readListed(r, path, [&](uint32_t section, std::string_view note, const Count& copies) {
            arrayFor(section);
            if (++runs > maxRuns) throw std::runtime_error(kGhxTooManyRuns);
            // As GHX's gameplay reads a record: no field it does not play
            // (one that could stand for more notes) passed over.
            (void)ghx_detail::parseRecord(note, noteDoc);
            if (!b.addElements(note, copies, kept[cur])) throw std::runtime_error("a note that is not JSON");
        }, hash);
        while (begun < arrays) {
            b.beginArray();
            ++begun;
        }
        b.finish();

        // The skeleton: the chart's JSON, its sections from the root (revisions
        // 1 to 5) or from the section pages (6 and 7).
        const std::string chart = r.chart_json();
        json::Document doc;
        std::string perr;
        if (!doc.parse(chart, &perr)) throw std::runtime_error("its chart JSON: " + perr);
        const json::Value& root = doc.root();
        const json::Value* song = doc.get(root, "song");
        if (root.type != json::Type::Object || !song || song->type != json::Type::Object)
            throw std::runtime_error("no song in its chart JSON");
        if (autoChart) *autoChart = json::Document::boolean(doc.get(*song, "autochart"), false);
        skeleton.clear();
        skeleton.reserve(chart.size() + 64 * size_t(arrays));
        SkeletonWriter w(kept, skeleton);
        skeleton += '{';
        for (size_t i = 0; i < doc.size(root); ++i) {
            if (i) skeleton += ',';
            const std::string_view key = doc.keyAt(root, i);
            json::Document::dumpString(key, skeleton);
            skeleton += ':';
            const json::Value& v = doc.valAt(root, i);
            if (key != "song" || &v != song) {
                doc.dump(v, skeleton);
                continue;
            }
            skeleton += '{';
            for (size_t j = 0; j < doc.size(v); ++j) {
                if (j) skeleton += ',';
                const std::string_view sk = doc.keyAt(v, j);
                json::Document::dumpString(sk, skeleton);
                skeleton += ':';
                const json::Value& sv = doc.valAt(v, j);
                if (sk != "notes" || sv.type != json::Type::Array) {
                    doc.dump(sv, skeleton);
                    continue;
                }
                skeleton += '[';
                size_t n = 0;
                auto sectionOf = [&](const json::Document& d, const json::Value& s) {
                    if (n++) skeleton += ',';
                    w.section(d, s);
                };
                if (r.base_revision() >= 6) {
                    for (uint64_t p = 0; p < r.section_pages(); ++p) {
                        json::Document page;
                        if (!page.parse(r.section_page_json(p), &perr)) throw std::runtime_error("a section page: " + perr);
                        for (size_t k = 0; k < page.size(page.root()); ++k) sectionOf(page, page.at(page.root(), k));
                    }
                } else {
                    for (size_t k = 0; k < doc.size(sv); ++k) sectionOf(doc, doc.at(sv, k));
                }
                skeleton += ']';
            }
            skeleton += '}';
        }
        skeleton += '}';
        if (w.arrays() != arrays) throw std::runtime_error("its sections do not match its notes");
        if (mode == 0 && hash && !key.empty()) markChecked(key);  // read whole and right: known from now on
        return true;
    } catch (const std::exception& e) {
        err = std::string("not a readable .ghx chart: ") + e.what();
        return false;
    }
}

// ------------------------------------------------------------ writing ----

namespace {

// `notes` more written: the screen's count goes on, and a stop asked for
// ends the writing.
void reportWritten(uint64_t notes) {
    GhxProgress* p = ghxActiveProgress();
    if (!p) return;
    // (Saturating: past 2^64 - 1 notes, where its total stops too.)
    uint64_t was = p->written.load(std::memory_order_relaxed);
    while (!p->written.compare_exchange_weak(was, was > UINT64_MAX - notes ? UINT64_MAX : was + notes,
                                              std::memory_order_relaxed)) {
    }
    if (p->cancel.load(std::memory_order_relaxed)) throw std::runtime_error(kGhxStopped);
}

// The digits that read back (as a chart's JSON is read) as the same number:
// the fewest that do, 15 to 17 significant ones, plain when they can be.
void putNumber(double v, std::string& out) {
    if (!std::isfinite(v)) v = 0;
    if (v == 0) {  // -0 too
        out += '0';
        return;
    }
    char b[48];
    if (std::fabs(v) < 9.007199254740992e15 && v == std::floor(v)) {
        std::snprintf(b, sizeof b, "%.0f", v);
        out += b;
        return;
    }
    for (int prec = 15; prec <= 17; ++prec) {
        std::snprintf(b, sizeof b, "%.*g", prec, v);
        const char* p = b;
        double back = 0;
        if (readNoteNumber(p, b + std::strlen(b), back) && back == v) break;
    }
    out += b;
}

// A sustain (a float in the game): the fewest digits that give that float back.
void putLength(float f, std::string& out) {
    if (!(f > 0) || !std::isfinite(f)) {
        out += '0';
        return;
    }
    char b[48];
    for (int prec = 6; prec <= 9; ++prec) {
        std::snprintf(b, sizeof b, "%.*g", prec, double(f));
        const char* p = b;
        double back = 0;
        if (readNoteNumber(p, b + std::strlen(b), back) && float(back) == f) break;
    }
    out += b;
}

// A JSON string GHX takes: valid UTF-8 (anything else becomes U+FFFD),
// control characters escaped.
void putString(std::string_view s, std::string& out) {
    out += '"';
    const auto* p = reinterpret_cast<const unsigned char*>(s.data());
    const auto* e = p + s.size();
    while (p < e) {
        const unsigned char c = *p;
        if (c < 0x80) {
            if (c == '"' || c == '\\') {
                out += '\\';
                out += char(c);
            } else if (c == '\n') {
                out += "\\n";
            } else if (c == '\t') {
                out += "\\t";
            } else if (c == '\r') {
                out += "\\r";
            } else if (c < 0x20 || c == 0x7F) {
                char b[8];
                std::snprintf(b, sizeof b, "\\u%04x", unsigned(c));
                out += b;
            } else {
                out += char(c);
            }
            ++p;
            continue;
        }
        // RFC 3629: no overlong forms, no surrogates, nothing past U+10FFFF.
        int n = 0;
        unsigned char lo = 0x80, hi = 0xBF;
        if (c >= 0xC2 && c <= 0xDF) n = 1;
        else if (c == 0xE0) { n = 2; lo = 0xA0; }
        else if (c >= 0xE1 && c <= 0xEC) n = 2;
        else if (c == 0xED) { n = 2; hi = 0x9F; }
        else if (c >= 0xEE && c <= 0xEF) n = 2;
        else if (c == 0xF0) { n = 3; lo = 0x90; }
        else if (c >= 0xF1 && c <= 0xF3) n = 3;
        else if (c == 0xF4) { n = 3; hi = 0x8F; }
        bool ok = n > 0 && e - p > n;
        for (int i = 1; ok && i <= n; ++i) {
            const unsigned char t = p[i];
            ok = i == 1 ? (t >= lo && t <= hi) : (t >= 0x80 && t <= 0xBF);
        }
        if (ok) {
            out.append(reinterpret_cast<const char*>(p), size_t(n + 1));
            p += n + 1;
        } else {
            out += "\xEF\xBF\xBD";
            ++p;
        }
    }
    out += '"';
}

// Any JSON value as GHX takes it: strings as above, an object's key once
// (the first, as the game reads it), numbers that read back the same.
void putValue(const json::Document& d, const json::Value& v, std::string& out) {
    switch (v.type) {
        case json::Type::Null: out += "null"; break;
        case json::Type::Bool: out += v.b ? "true" : "false"; break;
        case json::Type::Number: putNumber(v.num, out); break;
        case json::Type::String: putString(d.str(v), out); break;
        case json::Type::Array:
            out += '[';
            for (size_t i = 0; i < d.size(v); ++i) {
                if (i) out += ',';
                putValue(d, d.at(v, i), out);
            }
            out += ']';
            break;
        case json::Type::Object: {
            out += '{';
            std::vector<std::string_view> seen;
            bool first = true;
            for (size_t i = 0; i < d.size(v); ++i) {
                const std::string_view k = d.keyAt(v, i);
                if (std::find(seen.begin(), seen.end(), k) != seen.end()) continue;
                seen.push_back(k);
                if (!first) out += ',';
                first = false;
                putString(k, out);
                out += ':';
                putValue(d, d.valAt(v, i), out);
            }
            out += '}';
            break;
        }
    }
}

void put32(std::string& s, uint32_t v) {
    for (int i = 0; i < 4; ++i) s += char((v >> (8 * i)) & 0xFF);
}
void put64(std::string& s, uint64_t v) {
    for (int i = 0; i < 8; ++i) s += char((v >> (8 * i)) & 0xFF);
}
void putVar(std::string& s, uint64_t v) {
    while (v >= 128) {
        s += char((v & 127) | 128);
        v >>= 7;
    }
    s += char(v);
}
uint64_t zigzag(int64_t v) { return v >= 0 ? uint64_t(v) << 1 : (uint64_t(-(v + 1)) << 1) | 1; }

// GHX's v0.2 column transform (codec 4's filter; ghx_columns.py): the
// records split into five streams - section steps, times, lanes, sustains and
// the rest of each note - the numbers as fixed-point decimals predicted from
// the ones before. Nothing rounded, nothing merged: one token a record in
// every stream. False: a record it does not take (codec 4 is not used then).
class Columns {
public:
    bool add(uint32_t section, std::string_view note) {
        if (note.size() < 2 || note.front() != '[' || note.back() != ']') return false;
        const std::string_view in = note.substr(1, note.size() - 2);
        size_t c1 = in.find(','), c2 = c1 == std::string_view::npos ? c1 : in.find(',', c1 + 1);
        if (c2 == std::string_view::npos) return false;
        const size_t c3 = in.find(',', c2 + 1);
        putVar(col_[0], zigzag(int64_t(section) - int64_t(prev_)));
        prev_ = section;
        num(col_[1], time_, in.substr(0, c1));
        num(col_[2], lane_, in.substr(c1 + 1, c2 - c1 - 1));
        num(col_[3], sustain_, in.substr(c2 + 1, c3 == std::string_view::npos ? std::string_view::npos : c3 - c2 - 1));
        if (c3 == std::string_view::npos) {
            putVar(col_[4], 0);
        } else {
            const std::string_view tail = in.substr(c3);  // ",..." as it is
            putVar(col_[4], tail.size());
            col_[4].append(tail);
        }
        ++rows_;
        return true;
    }
    std::string finish() const {
        std::string out;
        put32(out, uint32_t(rows_));
        for (const auto& c : col_) put32(out, uint32_t(c.size()));
        for (const auto& c : col_) out += c;
        return out;
    }

private:
    struct Predictor {
        int order;
        int64_t last[13] = {}, gap[13] = {};
        int64_t predict(int s) const { return order == 0 ? 0 : last[s] + (order == 2 ? gap[s] : 0); }
    };
    // A plain decimal of up to 12 places and 10^18 at most (not -0): its scale
    // and its digits, predicted; anything else literally (13, length, bytes).
    static void num(std::string& col, Predictor& pr, std::string_view t) {
        size_t i = 0;
        const bool neg = !t.empty() && t[0] == '-';
        if (neg) ++i;
        const size_t w0 = i;
        while (i < t.size() && t[i] >= '0' && t[i] <= '9') ++i;
        const size_t wn = i - w0;
        size_t frac = 0;
        bool ok = wn > 0 && !(wn > 1 && t[w0] == '0') && t.size() <= 32;
        if (ok && i < t.size()) {
            if (t[i] != '.') ok = false;
            else {
                ++i;
                const size_t f0 = i;
                while (i < t.size() && t[i] >= '0' && t[i] <= '9') ++i;
                frac = i - f0;
                ok = frac >= 1 && frac <= 12 && i == t.size();
            }
        }
        // The value of all the digits (whole and fraction) as one integer.
        int64_t n = 0;
        if (ok) {
            uint64_t acc = 0;  // stops past 10^18, well inside 64 bits
            for (size_t k = w0; k < t.size(); ++k) {
                if (t[k] == '.') continue;
                acc = acc * 10 + unsigned(t[k] - '0');
                if (acc > 1000000000000000000ull) {
                    ok = false;
                    break;
                }
            }
            n = int64_t(acc);
            if (ok && neg && n == 0) ok = false;  // -0: literal
            if (neg) n = -n;
        }
        if (!ok) {
            col += char(13);
            putVar(col, t.size());
            col.append(t);
            return;
        }
        const int s = int(frac);
        col += char(s);
        putVar(col, zigzag(n - pr.predict(s)));
        pr.gap[s] = n - pr.last[s];
        pr.last[s] = n;
    }
    std::string col_[5];
    uint64_t rows_ = 0;
    uint32_t prev_ = 0;
    Predictor time_{2}, lane_{1}, sustain_{0};
};

bool zlibPack(const std::string& in, std::string& out, int level) {
    mz_ulong bound = mz_compressBound(mz_ulong(in.size()));
    out.resize(size_t(bound));
    if (mz_compress2(reinterpret_cast<unsigned char*>(out.data()), &bound,
                     reinterpret_cast<const unsigned char*>(in.data()), mz_ulong(in.size()), level) != MZ_OK)
        return false;
    out.resize(size_t(bound));
    return true;
}

// A block's records as runs of one record each (issue #124): each run's
// record once (its section, its JSON's length and its JSON, as a record is
// written) and how many copies of it come in a row.
struct Block {
    std::string recs;               // each run's record
    std::vector<uint32_t> recAt;    // where each run's record starts in recs
    std::vector<uint32_t> copies;   // each run's copies
    uint32_t rows = 0;
    uint64_t raw = 0;  // the records' bytes, every copy
    // A long run: one record alone filling this block `repeat` times in a
    // row, after `lead` copies of it as a block of their own.
    uint64_t repeat = 1;
    uint32_t lead = 0;
    // Packed: each frame (block header and payload) as written.
    std::string frame, leadFrame;
    size_t runs() const { return copies.size(); }
    std::string_view rec(size_t i) const {
        uint32_t len = 0;
        std::memcpy(&len, recs.data() + recAt[i] + 4, 4);  // little-endian hosts (every one the game runs on)
        return std::string_view(recs.data() + recAt[i], 8 + size_t(len));
    }
    bool sameRecords(const Block& o) const { return lead == 0 && o.lead == 0 && copies == o.copies && recs == o.recs; }
};

// `copies` of a record into the hash, many at a time.
void hashCopies(Sha256& h, std::string_view rec, uint64_t copies, std::string& chunk) {
    if (copies == 0) return;
    const uint64_t per = std::max<uint64_t>(1, (64u << 10) / rec.size());
    const uint64_t m = std::min(per, copies);
    if (m < 4) {
        for (uint64_t i = 0; i < copies; ++i) h.update(rec.data(), rec.size());
        return;
    }
    if (chunk.size() != m * rec.size() || chunk.compare(0, rec.size(), rec) != 0) {
        chunk.clear();
        for (uint64_t i = 0; i < m; ++i) chunk.append(rec);
    }
    for (uint64_t k = copies / m; k--;) h.update(chunk.data(), chunk.size());
    if (copies % m) h.update(chunk.data(), size_t(copies % m) * rec.size());
}

// The smallest of stored, zlib and columns + zlib (codecs 0, 1 and 4) for
// these records.
void packRecords(const std::string& raw, uint32_t rows, unsigned& codec, std::string& payload) {
    codec = 0;
    payload = raw;
    std::string z;
    if (zlibPack(raw, z, 6) && z.size() < payload.size()) {
        codec = 1;
        payload = std::move(z);
    }
    Columns cols;
    size_t at = 0;
    for (uint32_t i = 0; i < rows; ++i) {
        uint32_t section = 0, len = 0;
        std::memcpy(&section, raw.data() + at, 4);
        std::memcpy(&len, raw.data() + at + 4, 4);
        if (!cols.add(section, std::string_view(raw.data() + at + 8, len))) return;
        at += 8 + size_t(len);
    }
    const std::string t = cols.finish();
    if (t.size() < 24 || t.size() > (8u << 20)) return;
    std::string zc;
    if (!zlibPack(t, zc, 9)) return;
    if (zc.size() + 4 < payload.size()) {
        codec = 4;
        payload.clear();
        put32(payload, uint32_t(t.size()));
        payload += zc;
    }
}

// Codec 35, GHX's record dictionary (issue #124): each different record
// once (its section and its JSON), then which of them each row is, w bits
// a row (w from 1: one record is a bit a row, all 0), deflated - a block of
// one note repeated is a few dozen bytes. Empty: too big for a block.
std::string dictionaryPayload(const Block& b, uint32_t rows, bool leadOnly) {
    std::string body;
    put32(body, rows);
    put32(body, 0);  // the different records, below
    std::unordered_map<std::string_view, uint32_t> ids;
    std::vector<uint32_t> idOf(leadOnly ? 1 : b.runs());
    for (size_t i = 0; i < idOf.size(); ++i) {
        const std::string_view r = b.rec(i);
        const auto [it, fresh] = ids.emplace(r, uint32_t(ids.size()));
        idOf[i] = it->second;
        if (!fresh) continue;
        put32(body, uint32_t(r.size() - 4));  // its section, then its JSON
        body.append(r.substr(0, 4));
        body.append(r.substr(8));
    }
    const uint32_t distinct = uint32_t(ids.size());
    std::memcpy(body.data() + 4, &distinct, 4);
    unsigned w = 1;
    while ((uint64_t(1) << w) < distinct) ++w;
    const size_t at = body.size();
    body.resize(at + size_t((uint64_t(rows) * w + 7) / 8), '\0');
    if (body.size() > (8u << 20)) return {};
    if (distinct > 1) {
        uint64_t bit = 0;
        for (size_t i = 0; i < idOf.size(); ++i) {
            const uint32_t id = idOf[i], n = b.copies[i];
            if (id == 0) {
                bit += uint64_t(n) * w;
                continue;
            }
            for (uint32_t c = 0; c < n; ++c, bit += w)
                for (uint64_t v = uint64_t(id) << (bit & 7), p = at + bit / 8; v; v >>= 8, ++p) body[size_t(p)] |= char(v & 0xFF);
        }
    }
    std::string out(1, '\0');  // mode 0: each record's section in it
    std::string z;
    const bool deflated = zlibPack(body, z, 9) && z.size() < body.size();
    out += char(deflated ? 1 : 0);
    put32(out, uint32_t(body.size()));
    out += deflated ? z : body;
    return out;
}

std::string frameOf(unsigned codec, uint32_t rows, uint64_t raw, const std::array<uint8_t, 32>& sha, const std::string& payload) {
    std::string f = "BLK1";
    f += char(codec);
    f.append(3, '\0');
    put32(f, rows);
    put32(f, uint32_t(raw));
    put32(f, uint32_t(payload.size()));
    f.append(reinterpret_cast<const char*>(sha.data()), 32);
    f += payload;
    return f;
}

// A block's frames. Records that repeat (a long run, or runs of few
// different records) as codec 35, hashed copy by copy without being laid
// out; notes listed apart as before: the smallest of codecs 0, 1 and 4.
void packBlock(Block& b) {
    std::string chunk;
    if (b.runs() * 2 <= b.rows || b.lead) {
        Sha256 h;
        if (b.lead) {  // one pass for both: the lead's hash on the way
            hashCopies(h, b.rec(0), b.lead, chunk);
            Sha256 lh = h;
            const auto leadSha = lh.finish();
            const uint64_t leadRaw = uint64_t(b.lead) * b.rec(0).size();
            std::string p = dictionaryPayload(b, b.lead, true);
            if (p.empty() || leadRaw <= p.size()) {
                p.clear();
                for (uint32_t i = 0; i < b.lead; ++i) p.append(b.rec(0));
                b.leadFrame = frameOf(0, b.lead, leadRaw, leadSha, p);
            } else {
                b.leadFrame = frameOf(35, b.lead, leadRaw, leadSha, p);
            }
            hashCopies(h, b.rec(0), uint64_t(b.rows) - b.lead, chunk);
        } else {
            for (size_t i = 0; i < b.runs(); ++i) hashCopies(h, b.rec(i), b.copies[i], chunk);
        }
        const auto sha = h.finish();
        std::string p = dictionaryPayload(b, b.rows, false);
        if (!p.empty() && p.size() < b.raw) {
            b.frame = frameOf(35, b.rows, b.raw, sha, p);
            return;
        }
    }
    std::string raw;
    raw.reserve(size_t(b.raw));
    for (size_t i = 0; i < b.runs(); ++i)
        for (uint32_t c = 0; c < b.copies[i]; ++c) raw.append(b.rec(i));
    Sha256 h;
    h.update(raw.data(), raw.size());
    unsigned codec = 0;
    std::string payload;
    packRecords(raw, b.rows, codec, payload);
    b.frame = frameOf(codec, b.rows, b.raw, h.finish(), payload);
}

// Revision 3's paged directory (issue #124: more blocks than revision 1's
// manifest holds): the blocks' offsets 4096 a page - "PGD1", then each
// one's distance from the one before (LEB128), deflated when smaller - each
// page found by a 56-byte entry: where it is, its first block, its sizes and
// its SHA-256.
class Pages {
public:
    static constexpr uint64_t kRows = 4096;
    // `times` blocks of `size` bytes from `at` on.
    void add(uint64_t at, uint64_t times, uint64_t size) {
        while (times) {
            if (rows_ == 0 && times >= kRows) {  // whole pages of one gap: one page body for them all
                const uint32_t body = sameGap(size);
                for (uint64_t k = times / kRows; k--; at += kRows * size, times -= kRows) pages_.push_back({at, body});
                continue;
            }
            if (rows_ == 0) {
                first_ = last_ = at;
                raw_.assign("PGD1", 4);
            } else {
                putVar(raw_, at - last_);
                last_ = at;
            }
            at += size;
            --times;
            if (++rows_ == kRows) close();
        }
    }
    void finish() {
        if (rows_) close();
    }
    struct Page {
        uint64_t first;
        uint32_t body;
    };
    const std::vector<Page>& pages() const { return pages_; }
    const std::string& stored(uint32_t body) const { return bodies_[body].stored; }
    uint32_t rawSize(uint32_t body) const { return bodies_[body].raw; }
    const std::array<uint8_t, 32>& sha(uint32_t body) const { return bodies_[body].sha; }

private:
    struct Body {
        std::string stored;
        uint32_t raw;
        std::array<uint8_t, 32> sha;
    };
    uint32_t pack(const std::string& raw) {
        Body b;
        std::string z;
        b.stored = zlibPack(raw, z, 9) && z.size() < raw.size() ? std::move(z) : raw;
        b.raw = uint32_t(raw.size());
        Sha256 h;
        h.update(b.stored.data(), b.stored.size());
        b.sha = h.finish();
        bodies_.push_back(std::move(b));
        return uint32_t(bodies_.size() - 1);
    }
    void close() {
        pages_.push_back({first_, pack(raw_)});
        rows_ = 0;
    }
    uint32_t sameGap(uint64_t size) {
        const auto it = same_.find(size);
        if (it != same_.end()) return it->second;
        std::string raw("PGD1", 4);
        for (uint64_t i = 1; i < kRows; ++i) putVar(raw, size);
        return same_[size] = pack(raw);
    }
    std::vector<Page> pages_;
    std::vector<Body> bodies_;
    std::unordered_map<uint64_t, uint32_t> same_;
    uint64_t first_ = 0, last_ = 0;
    uint64_t rows_ = 0;
    std::string raw_;
};

// The file: blocks packed on every core, written in order. Revision 1 (a
// manifest listing every block) up to a billion notes; past that (issue
// #124), revision 3, its blocks found through the paged directory.
class GhxFile {
public:
    GhxFile(FILE* f, bool paged, size_t blockTarget) : f_(f), paged_(paged), target_(blockTarget) {
        write(std::string(paged ? "GHX1\x03\0\0\0" : "GHX1\x01\0\0\0", 8));
    }
    // `copies` notes of one record, each listed: any number of them (2.9.1:
    // past 2^64 too, the count kept whole).
    void note(uint32_t section, const std::string& json, const Count& copies) {
        if (json.size() > kMaxNoteJson) throw std::runtime_error("a note of more than 1 MiB");
        if (section < lastSection_) throw std::runtime_error("sections out of order");
        lastSection_ = section;
        if (copies.isZero()) return;
        notes_ += copies;
        std::string rec;
        put32(rec, section);
        put32(rec, uint32_t(json.size()));
        rec += json;
        // Records a full block holds (fewer than 2^32: a record is 9 bytes at least).
        const uint64_t per = std::max<uint64_t>(1, target_ / rec.size());
        if (copies >= Count(per)) {  // a long run: full blocks of it alone
            if (cur_.rows) next();
            Block b;
            b.recs = std::move(rec);
            b.recAt.push_back(0);
            b.copies.push_back(uint32_t(per));
            b.rows = uint32_t(per);
            b.raw = per * b.recs.size();
            Count full = copies;
            b.lead = full.divSmall(uint32_t(per));  // copies % per; full: copies / per
            if (!full.fits64()) throw std::runtime_error("more blocks than a file can hold");
            b.repeat = full.w[0];
            pending_.push_back(std::move(b));
            if (pending_.size() >= batch()) drain();
            return;
        }
        for (uint64_t left = copies.w[0]; left;) {  // (fewer than per)
            uint64_t room = (target_ - std::min<uint64_t>(target_, cur_.raw)) / rec.size();
            if (!cur_.rows) room = std::max<uint64_t>(room, 1);
            if (room == 0) {
                next();
                continue;
            }
            const uint32_t k = uint32_t(std::min(left, room));
            if (cur_.runs() && cur_.rec(cur_.runs() - 1) == std::string_view(rec)) {
                cur_.copies.back() += k;
            } else {
                cur_.recAt.push_back(uint32_t(cur_.recs.size()));
                cur_.recs += rec;
                cur_.copies.push_back(k);
            }
            cur_.rows += k;
            cur_.raw += uint64_t(k) * rec.size();
            left -= k;
        }
    }
    void finish(const std::string& chart) {
        if (cur_.rows) next();
        drain();
        if (paged_) return finishPaged(chart);
        std::string m = "{\"chart\":" + chart + ",\"blocks\":[";
        for (size_t i = 0; i < offsets_.size(); ++i) {
            if (i) m += ',';
            m += std::to_string(offsets_[i]);
        }
        m += "],\"notes\":" + notes_.str() + "}";
        if (m.size() > (64u << 20)) throw std::runtime_error("more blocks than a manifest lists");
        // GHXZ (the manifest deflated) when it is smaller.
        const char* tag = "GHXE";
        std::string stored = m, z;
        if (zlibPack(m, z, 9) && z.size() + 4 < m.size()) {
            stored.clear();
            put32(stored, uint32_t(m.size()));
            stored += z;
            tag = "GHXZ";
        }
        footer(tag, stored);
    }
    const Count& notes() const { return notes_; }
    uint64_t blocks() const { return blocks_; }
    uint64_t bytes() const { return pos_; }

private:
    void next() {
        pending_.push_back(std::move(cur_));
        cur_ = Block{};
        if (pending_.size() >= batch()) drain();
    }
    static size_t batch() {
        const unsigned hw = std::thread::hardware_concurrency();
        return size_t(std::clamp(hw ? hw : 2u, 1u, 16u)) * 2;
    }
    void drain() {
        if (pending_.empty()) return;
        // A block of the same records as the one before it is packed once.
        std::vector<char> same(pending_.size(), 0);
        for (size_t i = 0; i < pending_.size(); ++i)
            same[i] = i ? pending_[i].sameRecords(pending_[i - 1]) : (haveLast_ && pending_[i].sameRecords(last_));
        std::atomic<size_t> nextJob{0};
        auto work = [&] {
            for (size_t i; (i = nextJob++) < pending_.size();)
                if (!same[i]) packBlock(pending_[i]);
        };
        const unsigned hw = std::thread::hardware_concurrency();
        const size_t workers = std::min<size_t>(pending_.size(), std::clamp(hw ? hw : 2u, 1u, 16u));
        std::vector<std::thread> pool;
        for (size_t w = 1; w < workers; ++w) pool.emplace_back(work);
        work();
        for (auto& t : pool) t.join();
        for (size_t i = 0; i < pending_.size(); ++i) {
            Block& b = pending_[i];
            if (same[i]) b.frame = i ? pending_[i - 1].frame : last_.frame;
            if (b.lead) emit(b.leadFrame, 1, b.lead);
            emit(b.frame, b.repeat, b.rows);
        }
        last_ = std::move(pending_.back());
        haveLast_ = true;
        pending_.clear();
    }
    // `times` copies of a frame (of `rows` notes) in a row.
    void emit(const std::string& frame, uint64_t times, uint64_t rows) {
        if (times == 0) return;
        if (paged_) pages_.add(pos_, times, frame.size());
        else
            for (uint64_t t = 0; t < times; ++t) offsets_.push_back(pos_ + t * frame.size());
        blocks_ += times;
        if (times == 1) {
            write(frame);
            return reportWritten(rows);
        }
        const uint64_t per = std::max<uint64_t>(1, (1u << 20) / frame.size());
        std::string run;
        for (uint64_t i = std::min(times, per); i--;) run += frame;
        for (uint64_t left = times; left;) {
            const uint64_t k = std::min(left, per);
            write(std::string_view(run.data(), size_t(k * frame.size())));
            left -= k;
            reportWritten(k * rows);
        }
    }
    void finishPaged(const std::string& chart) {
        pages_.finish();
        const uint64_t blockEnd = pos_;
        for (const auto& p : pages_.pages()) write(pages_.stored(p.body));
        const uint64_t directory = pos_;
        Sha256 dh;
        std::string entries;
        uint64_t at = blockEnd;
        for (const auto& p : pages_.pages()) {
            const std::string& s = pages_.stored(p.body);
            std::string e;
            put64(e, at);
            put64(e, p.first);
            put32(e, uint32_t(s.size()));
            put32(e, pages_.rawSize(p.body));
            e.append(reinterpret_cast<const char*>(pages_.sha(p.body).data()), 32);
            dh.update(e.data(), e.size());
            entries += e;
            at += s.size();
            if (entries.size() >= (1u << 20)) {
                write(entries);
                entries.clear();
            }
        }
        write(entries);
        // "notes": every digit, a number past 2^64 - 1 too (GHX's reader takes
        // that, a local change: third_party/ghx/UPSTREAM.md).
        const std::string root = "{\"chart\":" + chart + ",\"notes\":" + notes_.str() + ",\"blocks\":" +
                                 std::to_string(blocks_) + ",\"page_rows\":" + std::to_string(Pages::kRows) +
                                 ",\"block_end\":" + std::to_string(blockEnd) + ",\"directory\":" + std::to_string(directory) +
                                 ",\"directory_sha256\":\"" + dh.finishHex() + "\",\"indexed\":false}";
        if (root.size() > (64u << 20)) throw std::runtime_error("a chart too big for a .ghx's root");
        // Its envelope: 0 and the root as it is, or 1 and the root deflated when smaller.
        std::string env, z;
        const bool deflated = zlibPack(root, z, 9) && z.size() < root.size();
        env += char(deflated ? 1 : 0);
        put64(env, root.size());
        env += deflated ? z : root;
        footer("GHP3", env);
    }
    // The manifest (or root) and the 52-byte footer: tag, where it is, its size, its SHA-256.
    void footer(const char* tag, const std::string& stored) {
        const uint64_t at = pos_;
        write(stored);
        Sha256 h;
        h.update(stored.data(), stored.size());
        const auto sha = h.finish();
        std::string foot(tag, 4);
        put64(foot, at);
        put64(foot, stored.size());
        foot.append(reinterpret_cast<const char*>(sha.data()), 32);
        write(foot);
    }
    void write(std::string_view s) {
        if (!s.empty() && std::fwrite(s.data(), 1, s.size(), f_) != s.size()) throw std::runtime_error("cannot write");
        pos_ += s.size();
    }
    FILE* f_;
    bool paged_;
    size_t target_;
    uint64_t pos_ = 0, blocks_ = 0;
    Count notes_;
    uint32_t lastSection_ = 0;
    std::vector<uint64_t> offsets_;
    Pages pages_;
    Block cur_;
    std::vector<Block> pending_;
    Block last_;
    bool haveLast_ = false;
};

// A .ghx listing more notes than a billion (issue #124), read run by run:
// every block checked as GHX's reader checks it - its frame, its records,
// its SHA-256 - but a block the same, byte for byte, as the one before it is
// that block again (no need to undo it), a block of codec 35 is checked
// without laying its records out (each different record checked once, each
// copy hashed), and the rest are undone and checked on every core. What
// comes out is each run of one record, however long: the notes it lists, as
// one note counting all of them.
class ListedReader {
public:
    using Sink = std::function<void(uint32_t section, std::string_view note, const Count& copies)>;
    ListedReader(ghx::Reader& r, const std::string& path, bool hash) : r_(r), path_(path), hash_(hash) {}
    void read(const Sink& sink) {
        r_.validate_sections();
        // What it says it has, every digit (past 2^64 - 1 too, 2.9.1).
        if (!Count::parse(r_.declared_notes_text(), declared_)) throw std::runtime_error("not a note count");
        const uint64_t blocks = r_.blocks(), end = r_.note_region_end();
        // (Revisions 1 to 3, unindexed: GHX's own reader checks the rest.)
        const bool own = r_.revision() <= 3 && !r_.indexed();
        // The file as it is, or packed with Zstandard (<chart>.ghx.zst):
        // read where it is, frame by frame (zst_file.hpp).
        zst::ChartBytes f;
        std::string why;
        if (!f.open(path_, why)) throw std::runtime_error(why);
        // Checked before (its file key the same): its frames' checksums not
        // computed again. Either way each frame's repeats found as it is
        // unpacked, for the long runs' blocks.
        f.readAs(!hash_, true);
        uint64_t pos = 8;
        if (!f.seek(pos)) throw std::runtime_error(f.err());
        std::string frame, prev;
        ProgressScope progress(blocks, hash_);
        // A .ghx.zst checked before (issue #228): each block's end from its
        // own header, one after another to the end of the notes, as GHX
        // writes them - the index's pages (a gigabyte unpacked for the
        // biggest charts) not unpacked again to say where they are.
        const bool byHeader = !hash_ && own && f.packed();
        for (uint64_t i = 0; i < blocks; ++i) {
            gProgressDone.store(i, std::memory_order_relaxed);
            uint64_t start = pos, stop = 0;
            if (byHeader) {
                const char* h = nullptr;
                char copy[52];
                if (!f.peek(52, h)) {  // across two frames
                    if (!f.read(copy, sizeof copy) || !f.seek(pos)) throw std::runtime_error(f.err());
                    h = copy;
                }
                if (std::memcmp(h, "BLK1", 4) != 0) throw std::runtime_error("invalid block header");
                const uint32_t stored = le32(h + 16);
                stop = start + 52 + stored;
                if (stored > ghx::max_block || stop > end || (i + 1 == blocks && stop != end))
                    throw std::runtime_error("blocks that do not follow one another");
            } else {
                start = r_.block_offset(size_t(i));
                stop = i + 1 < blocks ? r_.block_offset(size_t(i + 1)) : end;
                if (start != pos || stop <= start || stop - start > ghx::max_block + 52)
                    throw std::runtime_error("blocks that do not follow one another");
            }
            if (!own) {
                flush(sink);
                std::vector<Run> runs;
                r_.visit_block(size_t(i), [&](const ghx::NoteRecord& rec) { addRun(runs, rec.section, rec.json, 1); },
                               UINT64_MAX);
                if (!f.seek(stop)) throw std::runtime_error(f.err());
                pos = stop;
                for (const Run& run : runs) give(sink, run.section, run.note, run.copies);
                continue;
            }
            // Compared where it was unpacked (a .ghx.zst): copied only when it is new.
            const size_t len = size_t(stop - start);
            const char* in = nullptr;
            bool again;
            if (f.next(len, in)) {
                pos = stop;
                again = i && len == prev.size() && std::memcmp(in, prev.data(), len) == 0;
                if (!again) frame.assign(in, len);
            } else {
                frame.resize(len);
                if (!f.read(frame.data(), frame.size())) throw std::runtime_error(f.err());
                pos = stop;
                again = i && frame == prev;
            }
            if (again) {  // the block before, again
                ++items_.back().times;
                // And the ones after it where the bytes go on being the block
                // before's (a long run's full blocks, millions in a row): each
                // block the same bytes, so the same notes, each one counted -
                // gone past at once, where they are in the index checked too.
                uint64_t to = 0;
                if (i + 1 < blocks && f.repeatEnd(uint32_t(len), to)) {
                    const uint64_t more = std::min<uint64_t>((std::min(to, end) - pos) / len, blocks - 1 - i);
                    if (more) {
                        if (!byHeader && !r_.block_offsets_step(size_t(i + 1), size_t(more), pos, len))
                            throw std::runtime_error("blocks that do not follow one another");
                        items_.back().times += more;
                        i += more;
                        pos += more * len;
                        if (!f.seek(pos)) throw std::runtime_error(f.err());
                    }
                }
                continue;
            }
            // A codec 35 block after one of the same record but fewer copies
            // (a long run's lead, then its full blocks): hashed in one pass.
            const bool chain = !jobs_.empty() && jobs_.back().frames.size() == 1 && items_.back().job == jobs_.size() - 1 &&
                               codecOf(frame) == 35 && codecOf(jobs_.back().frames[0]) == 35 &&
                               rowsOf(jobs_.back().frames[0]) < rowsOf(frame);
            if (chain) {
                jobs_.back().frames.push_back(frame);
                jobs_.back().runs.emplace_back();
            } else {
                jobs_.emplace_back();
                jobs_.back().frames.push_back(frame);
                jobs_.back().runs.emplace_back();
            }
            items_.push_back({uint32_t(jobs_.size() - 1), uint32_t(jobs_.back().frames.size() - 1), 1});
            work_ += rawOf(frame);
            held_ += frame.size();
            prev.swap(frame);
            // A first load (its hashes computed) in batches big enough for
            // every core's lanes to stay busy (sha256_many.cpp).
            if (jobs_.size() >= (hash_ ? 8192u : 512u) || work_ >= (hash_ ? uint64_t(16) << 30 : uint64_t(512) << 20) ||
                held_ >= (128u << 20))
                flush(sink);
        }
        flush(sink);
        if (pos != end) throw std::runtime_error("blocks that do not reach their end");
        if (count_ != declared_) throw std::runtime_error("not the notes it says it has");
        if (started_) sink(section_, note_, copies_);
    }

private:
    struct Run {
        uint32_t section;
        std::string note;
        uint64_t copies;
    };
    struct Job {
        std::vector<std::string> frames;
        std::vector<std::vector<Run>> runs;  // each frame's
        std::vector<Sha256Message> msgs;     // its records to hash (checked after, many at once)
        std::string err;
        uint32_t errAt = UINT32_MAX;  // the frame it is in
    };
    struct Item {
        uint32_t job, frame;  // job kLast: the last frame of the batch before
        uint64_t times;
    };
    static constexpr uint32_t kLast = UINT32_MAX;

    static uint32_t le32(const char* p) {
        uint32_t v;
        std::memcpy(&v, p, 4);  // little-endian hosts (every one the game runs on)
        return v;
    }
    static unsigned codecOf(const std::string& f) { return f.size() >= 52 ? unsigned(uint8_t(f[4])) : 256u; }
    static uint32_t rowsOf(const std::string& f) { return f.size() >= 52 ? le32(f.data() + 8) : 0; }
    static uint32_t rawOf(const std::string& f) { return f.size() >= 52 ? le32(f.data() + 12) : 0; }

    static void addRun(std::vector<Run>& runs, uint32_t section, std::string_view note, uint64_t copies) {
        if (!runs.empty() && runs.back().section == section && runs.back().note == note) runs.back().copies += copies;
        else runs.push_back({section, std::string(note), copies});
    }

    // One frame of revisions 1 to 3, checked as GHX's reader checks it.
    struct Chain {
        std::string rec;
        uint64_t fed = 0;
        Sha256 h;
        size_t msg = SIZE_MAX;  // (hashed after) the message it goes on in
    };
    static void check(bool ok, const char* what) {
        if (!ok) throw std::runtime_error(what);
    }
    // hash false: a file checked before (issue #228), its records' hashes known right.
    // msgs: its records' hashes left to check after (many at once, every
    // core), each tagged with the frame's number; else computed here.
    static void frameRuns(const std::string& f, std::vector<Run>& runs, Chain& chain, bool hash,
                          std::vector<Sha256Message>* msgs = nullptr, uint32_t frame = 0) {
        check(f.size() > 52 && f.compare(0, 4, "BLK1") == 0 && f[5] == 0 && f[6] == 0 && f[7] == 0, "invalid block header");
        const unsigned codec = uint8_t(f[4]);
        const uint32_t rows = le32(f.data() + 8), raw = le32(f.data() + 12), stored = le32(f.data() + 16);
        check(stored == f.size() - 52 && raw > 0 && raw <= ghx::max_block && stored <= ghx::max_block && rows > 0 &&
                  rows <= raw / 8,
              "invalid block sizes");
        const std::string_view sha(f.data() + 20, 32), payload(f.data() + 52, stored);
        if (codec == 35) return dictionaryRuns(payload, rows, raw, sha, runs, chain, hash, msgs, frame);
        const std::string data = ghx::decode_block(codec, payload, raw);
        if (hash) {
            Sha256 h;
            h.update(data.data(), data.size());
            check(std::memcmp(h.finish().data(), sha.data(), 32) == 0, "a block's SHA-256 is wrong");
        }
        size_t at = 0;
        uint32_t found = 0;
        std::string_view last;
        while (at < data.size()) {
            check(data.size() - at >= 8, "truncated note record");
            const uint32_t section = le32(data.data() + at), n = le32(data.data() + at + 4);
            at += 8;
            check(n > 0 && n <= ghx::max_note && n <= data.size() - at && ++found <= rows, "invalid note record");
            const std::string_view note(data.data() + at, n);
            at += n;
            if (note != last) ghx::validate_note_json(note);
            last = note;
            addRun(runs, section, note, 1);
        }
        check(found == rows, "actual block count differs from declaration");
    }
    static bool allZero(std::string_view v) {
        static const char zeros[4096] = {};
        for (size_t i = 0; i < v.size(); i += sizeof zeros)
            if (std::memcmp(v.data() + i, zeros, std::min(sizeof zeros, v.size() - i)) != 0) return false;
        return true;
    }
    // A record dictionary's first bytes (stored, or the start of its DEFLATE
    // stream unpacked): one record, its rows that record - true, its run
    // added. False for any other (unpacked whole then).
    static bool oneRecord(std::string_view stored, unsigned codec, uint32_t n, uint32_t rows, uint32_t expected,
                          std::vector<Run>& runs) {
        char head[4096];
        size_t got = std::min<size_t>(sizeof head, n);
        if (codec == 0) {
            got = std::min(got, stored.size());
            std::memcpy(head, stored.data(), got);
        } else {
            tinfl_decompressor inf;
            tinfl_init(&inf);
            size_t in = stored.size();
            const tinfl_status st = tinfl_decompress(&inf, reinterpret_cast<const mz_uint8*>(stored.data()), &in,
                                                     reinterpret_cast<mz_uint8*>(head), reinterpret_cast<mz_uint8*>(head), &got,
                                                     TINFL_FLAG_PARSE_ZLIB_HEADER | TINFL_FLAG_USING_NON_WRAPPING_OUTPUT_BUF);
            if (st < TINFL_STATUS_DONE) return false;
        }
        if (got < 12) return false;
        const uint32_t count = le32(head), distinct = le32(head + 4), len = le32(head + 8);
        if (distinct != 1 || len <= 4 || len > ghx::max_note + 4 || 12 + uint64_t(len) > got) return false;
        const uint64_t note = len - 4;
        check(count == rows && count <= expected / 9 && uint64_t(count) * (8 + note) == expected &&
                  n == 12 + uint64_t(len) + (uint64_t(count) + 7) / 8,
              "invalid dictionary counters");
        const std::string_view key(head + 12, len);
        ghx::validate_note_json(key.substr(4));
        addRun(runs, le32(key.data()), key.substr(4), count);
        return true;
    }
    // Codec 35 (ghx's record_dictionary, the same checks), its rows as runs.
    static void dictionaryRuns(std::string_view data, uint32_t rows, uint32_t expected, std::string_view sha,
                               std::vector<Run>& runs, Chain& chain, bool hash, std::vector<Sha256Message>* msgs,
                               uint32_t frame) {
        check(data.size() > 6, "invalid record dictionary header");
        const unsigned mode = uint8_t(data[0]), codec = uint8_t(data[1]);
        const uint32_t n = le32(data.data() + 2);
        check(mode <= 1 && (codec == 0 || codec == 1 || codec == 21) && n >= 8 && n <= ghx::max_block,
              "invalid record dictionary header");
        // A file checked before (or never to be): a block of one record told
        // by what its dictionary starts with - its rows, the record - and not
        // by the rest, unpacked no further (its rows' identifiers, every one
        // 0, as the time it was checked showed: tens of kB a block, for the
        // millions of blocks of a chart of every note).
        if (!hash && mode == 0 && (codec == 0 || codec == 1) && oneRecord(data.substr(6), codec, n, rows, expected, runs)) return;
        const std::string stored = codec == 21 ? std::string(1, '\0') + std::string(data.substr(6)) : std::string(data.substr(6));
        const std::string body = ghx::decode_block(codec, stored, n);
        size_t at = 0;
        auto take = [&](size_t k) {
            check(k <= body.size() - at, "truncated record dictionary");
            const std::string_view v(body.data() + at, k);
            at += k;
            return v;
        };
        const uint32_t count = le32(take(4).data()), distinct = le32(take(4).data());
        check(distinct > 0 && distinct <= count && count <= expected / 9 && count == rows, "invalid dictionary counters");
        std::vector<std::string_view> keys(distinct);
        std::unordered_set<std::string_view> unique;
        const uint32_t prefix = mode == 0 ? 4 : 0;
        for (auto& k : keys) {
            const uint32_t len = le32(take(4).data());
            check(len > prefix && len <= ghx::max_note + prefix, "invalid dictionary entry length");
            k = take(len);
            check(unique.insert(k).second, "duplicate dictionary entry");
        }
        const std::string_view sections = mode == 1 ? take(size_t(count) * 4) : std::string_view();
        unsigned w = 1;
        while ((uint64_t(1) << w) < distinct) ++w;
        const std::string_view ids = take(size_t((uint64_t(count) * w + 7) / 8));
        check(at == body.size(), "trailing dictionary bytes");
        // The rows, each a record of its key: runs of the same key (and section).
        std::vector<std::pair<uint32_t, uint32_t>> idRuns;  // (row, id) where a run starts
        uint64_t acc = 0, out = 0;
        unsigned used = 0;
        size_t byte = 0;
        uint32_t next = 0;
        if (distinct == 1 && mode == 0) {  // one record: every bit 0
            check(allZero(ids), "invalid dictionary identifier");
            idRuns.push_back({0, 0});
            next = 1;
            const uint64_t note = keys[0].size() - prefix;
            check(note <= expected && uint64_t(count) * (8 + note) == expected, "dictionary output limit");
            out = expected;
        } else {
            // Sixty-four rows at a time where they are all the run's record:
            // their identifiers 64 of the same w bits, the same 8w bytes (a
            // run in a block of several records).
            unsigned char group[8 * 32];
            uint32_t groupId = UINT32_MAX;
            for (uint32_t i = 0; i < count; ++i) {
                if (!(i & 63) && count - i >= 64 && !idRuns.empty()) {  // here no bits read ahead (used 0)
                    const uint32_t id = idRuns.back().second;
                    if (id != groupId) {
                        std::memset(group, 0, 8 * w);
                        for (unsigned j = 0; j < 64; ++j)
                            for (unsigned b = 0; b < w; ++b)
                                if ((id >> b) & 1) group[(j * w + b) / 8] |= uint8_t(1u << ((j * w + b) % 8));
                        groupId = id;
                    }
                    const size_t at = size_t(i / 64) * 8 * w;
                    if (std::memcmp(ids.data() + at, group, 8 * w) == 0 &&
                        (mode == 0 || sections.compare(4 * size_t(i), 256, sections, 4 * size_t(i - 1), 256) == 0)) {
                        const uint64_t note = keys[id].size() - prefix;
                        check(out <= expected && 64 * (8 + note) <= expected - out, "dictionary output limit");
                        out += 64 * (8 + note);
                        byte = at + 8 * w;
                        i += 63;
                        continue;
                    }
                }
                while (used < w) {
                    acc |= uint64_t(uint8_t(ids[byte++])) << used;
                    used += 8;
                }
                const uint32_t id = uint32_t(acc & ((uint64_t(1) << w) - 1));
                acc >>= w;
                used -= w;
                check(id < distinct && id <= next, "invalid dictionary identifier");
                if (id == next) ++next;
                const bool newRun = idRuns.empty() || idRuns.back().second != id ||
                                    (mode == 1 && sections.compare(4 * size_t(i), 4, sections, 4 * size_t(i - 1), 4) != 0);
                if (newRun) idRuns.push_back({i, id});
                const uint64_t note = keys[id].size() - prefix;
                check(out <= expected && 8 + note <= expected - out, "dictionary output limit");
                out += 8 + note;
            }
            check(acc == 0 && byte == ids.size(), "dictionary extent, padding or usage mismatch");
        }
        check(next == distinct && out == expected, "dictionary extent, padding or usage mismatch");
        // Each key's record once (its shape checked), each copy hashed.
        std::vector<char> checked(distinct, 0);
        Sha256 own;
        const bool one = distinct == 1 && mode == 0;
        std::string rec, chunk;
        // Hashed after (msgs): the block's records as parts - each run a
        // record and its copies, each key's record once in its bytes.
        Sha256Message* block = nullptr;
        std::vector<uint32_t> recAt;
        if (hash && msgs && !one) {
            msgs->emplace_back();
            block = &msgs->back();
            if (mode == 0) recAt.assign(distinct, UINT32_MAX);
        }
        for (size_t r = 0; r < idRuns.size(); ++r) {
            const uint32_t id = idRuns[r].second;
            const uint32_t copies = (r + 1 < idRuns.size() ? idRuns[r + 1].first : count) - idRuns[r].first;
            const std::string_view key = keys[id];
            const std::string_view sec = mode == 0 ? key.substr(0, 4) : sections.substr(4 * size_t(idRuns[r].first), 4);
            const std::string_view note = mode == 0 ? key.substr(4) : key;
            if (!checked[id]) {
                ghx::validate_note_json(note);
                checked[id] = 1;
            }
            if (!hash) {  // checked before: the run as it is
                addRun(runs, le32(sec.data()), note, copies);
                continue;
            }
            if (block) {
                uint32_t at = mode == 0 ? recAt[id] : UINT32_MAX;
                if (at == UINT32_MAX) {
                    at = uint32_t(block->bytes.size());
                    block->bytes.append(sec);
                    put32(block->bytes, uint32_t(note.size()));
                    block->bytes.append(note);
                    if (mode == 0) recAt[id] = at;
                }
                const uint32_t len = uint32_t(8 + note.size());
                if (!block->parts.empty() && block->parts.back().at == at && block->parts.back().len == len)
                    block->parts.back().copies += copies;
                else
                    block->parts.push_back({at, len, copies});
                addRun(runs, le32(sec.data()), note, copies);
                continue;
            }
            rec.assign(sec);
            put32(rec, uint32_t(note.size()));
            rec.append(note);
            if (one && msgs) {  // a long run: on in the lead's message when it is the same record
                if (chain.msg == SIZE_MAX || chain.rec != rec || chain.fed > copies) {
                    msgs->emplace_back();
                    chain.msg = msgs->size() - 1;
                    chain.rec = rec;
                    msgs->back().bytes = rec;
                    msgs->back().parts.push_back({0, uint32_t(rec.size()), 0});
                }
                Sha256Message& m = (*msgs)[chain.msg];
                m.parts[0].copies = copies;
                chain.fed = copies;
                Sha256Check c;
                c.length = uint64_t(copies) * rec.size();
                std::memcpy(c.digest, sha.data(), 32);
                c.tag = frame;
                m.checks.push_back(c);
            } else if (one) {  // a long run: on from the lead's hash when it is the same record
                if (chain.rec != rec || chain.fed > copies) {
                    chain.rec = rec;
                    chain.fed = 0;
                    chain.h = Sha256();
                }
                hashCopies(chain.h, rec, copies - chain.fed, chunk);
                chain.fed = copies;
                Sha256 done = chain.h;
                check(std::memcmp(done.finish().data(), sha.data(), 32) == 0, "a block's SHA-256 is wrong");
            } else {
                hashCopies(own, rec, copies, chunk);
            }
            addRun(runs, le32(sec.data()), note, copies);
        }
        if (block) {
            Sha256Check c;
            c.length = expected;
            std::memcpy(c.digest, sha.data(), 32);
            c.tag = frame;
            block->checks.push_back(c);
        } else if (!one && hash) {
            check(std::memcmp(own.finish().data(), sha.data(), 32) == 0, "a block's SHA-256 is wrong");
        }
    }

    // The batch's frames checked on every core, then their runs given in order.
    void flush(const Sink& sink) {
        if (items_.empty()) return;
        std::atomic<size_t> nextJob{0};
        auto work = [&] {
            for (size_t j; (j = nextJob++) < jobs_.size();) {
                Job& job = jobs_[j];
                size_t k = 0;
                try {
                    Chain chain;
                    for (; k < job.frames.size(); ++k)
                        frameRuns(job.frames[k], job.runs[k], chain, hash_, hash_ ? &job.msgs : nullptr, uint32_t(k));
                } catch (const std::exception& e) {
                    job.err = e.what();
                    job.errAt = uint32_t(k);
                }
            }
        };
        const unsigned hw = std::thread::hardware_concurrency();
        const size_t cores = std::clamp(hw ? hw : 2u, 1u, 16u);
        const size_t workers = std::min<size_t>(jobs_.size(), cores);
        std::vector<std::thread> pool;
        for (size_t w = 1; w < workers; ++w) pool.emplace_back(work);
        work();
        for (auto& t : pool) t.join();
        pool.clear();
        // Then the records' hashes, every byte of every copy, many messages
        // at once on every core (sha256_many.cpp), the longest first.
        // A record's copies in several blocks of the batch (a long run's lead,
        // full block and tail, each a frame of its own): one message, the
        // most copies of it, each block's digest checked where its copies end
        // - the same bytes hashed once, every byte of them still hashed.
        std::vector<std::pair<uint64_t, Sha256Message*>> byLength;
        std::unordered_map<std::string_view, size_t> byRecord;
        std::vector<std::vector<Sha256Message*>> groups;
        for (Job& job : jobs_)
            for (Sha256Message& m : job.msgs) {
                if (m.checks.empty()) continue;
                if (m.parts.size() != 1 || m.parts[0].at != 0 || m.parts[0].len != m.bytes.size()) {
                    byLength.push_back({m.length(), &m});
                    continue;
                }
                const auto [it, added] = byRecord.try_emplace(std::string_view(m.bytes), groups.size());
                if (added) groups.emplace_back();
                groups[it->second].push_back(&m);
            }
        std::vector<Sha256Message> merged;
        std::vector<Sha256Check*> origin;  // a merged check's own (by its tag)
        merged.reserve(groups.size());
        for (const auto& g : groups) {
            if (g.size() == 1) {
                byLength.push_back({g[0]->length(), g[0]});
                continue;
            }
            Sha256Message& m = merged.emplace_back();
            m.bytes = g[0]->bytes;
            uint64_t most = 0;
            for (Sha256Message* one : g) {
                most = std::max(most, one->parts[0].copies);
                for (Sha256Check& c : one->checks) {
                    m.checks.push_back(c);
                    m.checks.back().tag = uint32_t(origin.size());
                    origin.push_back(&c);
                }
            }
            m.parts.push_back({0, uint32_t(m.bytes.size()), most});
            std::stable_sort(m.checks.begin(), m.checks.end(),
                             [](const Sha256Check& a, const Sha256Check& b) { return a.length < b.length; });
            byLength.push_back({m.length(), &m});
        }
        if (!byLength.empty()) {
            std::sort(byLength.begin(), byLength.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
            std::vector<Sha256Message*> msgs;
            msgs.reserve(byLength.size());
            for (const auto& lm : byLength) msgs.push_back(lm.second);
            std::atomic<size_t> next{0};
            std::atomic<bool> failed{false};
            auto hashing = [&] {
                try {
                    sha256CheckMany(msgs.data(), msgs.size(), next);
                } catch (...) {
                    failed = true;
                }
            };
            for (size_t w = 1; w < std::min(cores, msgs.size()); ++w) pool.emplace_back(hashing);
            hashing();
            for (auto& t : pool) t.join();
            if (failed) throw std::runtime_error("out of memory checking the blocks");
            for (const Sha256Message& m : merged)
                for (const Sha256Check& c : m.checks) origin[c.tag]->ok = c.ok;
            for (Job& job : jobs_)
                for (const Sha256Message& m : job.msgs)
                    for (const Sha256Check& c : m.checks)
                        if (!c.ok && c.tag < job.errAt) {
                            job.err = "a block's SHA-256 is wrong";
                            job.errAt = c.tag;
                        }
        }
        for (const Job& job : jobs_)
            if (!job.err.empty()) throw std::runtime_error(job.err);
        for (const Item& it : items_) {
            const std::vector<Run>& runs = it.job == kLast ? last_ : jobs_[it.job].runs[it.frame];
            if (runs.size() == 1) {  // one record: all its copies at once
                const Run& run = runs[0];
                give(sink, run.section, run.note,
                     run.copies && it.times > UINT64_MAX / run.copies ? Count(run.copies).times(it.times)
                                                                       : Count(run.copies * it.times));
                continue;
            }
            for (uint64_t t = 0; t < it.times; ++t)
                for (const Run& run : runs) give(sink, run.section, run.note, run.copies);
        }
        const Item& tail = items_.back();
        if (tail.job != kLast) last_ = std::move(jobs_[tail.job].runs[tail.frame]);
        jobs_.clear();
        items_.clear();
        items_.push_back({kLast, 0, 0});  // the next batch's repeats of its last frame
        work_ = 0;
        held_ = 0;
    }
    // A run on to the sink, joined to the one before when it is the same record.
    void give(const Sink& sink, uint32_t section, std::string_view note, const Count& copies) {
        if (copies.isZero()) return;
        count_ += copies;
        check(count_ <= declared_, "more notes than it says it has");
        check(section < r_.sections() && r_.section_has_notes(section) && (!started_ || section >= section_),
              "invalid note record");
        if (started_ && section == section_ && note == note_) {
            copies_ += copies;
            return;
        }
        if (started_) sink(section_, note_, copies_);
        started_ = true;
        section_ = section;
        note_.assign(note);
        copies_ = copies;
    }

    ghx::Reader& r_;
    std::string path_;
    bool hash_ = true;
    std::vector<Job> jobs_;
    std::vector<Item> items_;
    std::vector<Run> last_;
    uint64_t work_ = 0, held_ = 0;  // the batch's bytes to hash, and its frames' own
    Count count_, declared_;  // the notes read, and what it says it has: any number
    bool started_ = false;
    uint32_t section_ = 0;
    std::string note_;
    Count copies_;
};

void readListed(ghx::Reader& r, const std::string& path, const RunSink& sink, bool hash) {
    ListedReader(r, path, hash).read(sink);
}

// One record: [time, noteData, sustain, "type" | true]. A stacked note can
// be both: its first note's `true` and a later one's type (reading keeps
// both), so asAlt gives the first copy's record, with `true`.
std::string noteJson(const StreamedNote& n, const StreamedNotes& sn, bool asAlt = false) {
    std::string j = "[";
    putNumber(n.time, j);
    j += ',';
    j += std::to_string(n.noteData());
    j += ',';
    putLength(n.length, j);
    if (!asAlt && n.typeIdx() && n.typeIdx() <= sn.types.size()) {
        j += ',';
        putString(sn.types[n.typeIdx() - 1], j);
    } else if (n.alt()) {
        j += ",true";
    }
    j += ']';
    return j;
}

bool isMarker(const json::Document& d, const json::Value& v, size_t& k) {
    if (v.type != json::Type::Object || d.size(v) != 1 || d.keyAt(v, 0) != "__gh_stream") return false;
    const json::Value& n = d.valAt(v, 0);
    if (n.type != json::Type::Number || !(n.num >= 0)) return false;
    k = size_t(n.num);
    return true;
}

// A kept sectionNotes element GHX can hold as a record: [time, integer, sustain, ...].
// A note the chart's JSON kept (one the stream does not read as its notes)
// as a record GHX's gameplay reads (ghx_gameplay_note.hpp): its time, data
// and length, then a type (a string), an alt flag (a boolean) or nothing -
// the game plays it the same. Its other fields are left out (`dropped`
// counts the notes that had some). False: not a note the game plays (a data
// outside 0..2047, a time that is not a number).
bool recordOf(const json::Document& d, const json::Value& v, std::string& out, uint64_t& dropped) {
    if (v.type != json::Type::Array || d.size(v) < 3) return false;
    const json::Value &t = d.at(v, 0), &l = d.at(v, 1), &s = d.at(v, 2);
    if (t.type != json::Type::Number || l.type != json::Type::Number || s.type != json::Type::Number) return false;
    if (!std::isfinite(t.num) || l.num != std::floor(l.num) || l.num < 0 || l.num >= kNoteDataValues) return false;
    // A hold as the game holds it (a float, no less than 0).
    double len = std::isfinite(s.num) && s.num > 0 && s.num <= double(std::numeric_limits<float>::max()) ? s.num : 0.0;
    if (len != 0 && (float(len) == 0 || !std::isfinite(t.num + double(float(len))))) len = 0;
    out = "[";
    putNumber(t.num, out);
    out += ',';
    out += std::to_string(int64_t(l.num));
    out += ',';
    putNumber(len, out);
    bool lost = len != s.num && !(s.num == 0 && len == 0);
    if (d.size(v) > 3) {
        const json::Value& k = d.at(v, 3);
        if (k.type == json::Type::String || k.type == json::Type::Bool) {
            out += ',';
            putValue(d, k, out);
        } else if (k.type != json::Type::Null) {
            lost = true;
        }
        if (d.size(v) > 4) lost = true;
    }
    out += ']';
    dropped += lost;
    return true;
}

// A legacy event in sectionNotes ([time, -1, name, value 1, value 2]) as
// one of song.events ([time, [[name, value 1, value 2]]]).
bool legacyEvent(const json::Document& d, const json::Value& v, std::string& out) {
    if (v.type != json::Type::Array || d.size(v) < 3) return false;
    const json::Value &t = d.at(v, 0), &l = d.at(v, 1), &name = d.at(v, 2);
    if (t.type != json::Type::Number || l.type != json::Type::Number || !(l.num < 0) || name.type != json::Type::String)
        return false;
    out = "[";
    putNumber(t.num, out);
    out += ",[[";
    putString(d.str(name), out);
    for (size_t i = 3; i < 5; ++i) {
        out += ',';
        const json::Value* x = i < d.size(v) ? &d.at(v, i) : nullptr;
        if (x && x->type == json::Type::String) putString(d.str(*x), out);
        else if (x && x->type == json::Type::Number) {
            std::string n;
            putNumber(x->num, n);
            putString(n, out);
        } else {
            out += "\"\"";
        }
    }
    out += "]]]";
    return true;
}

// What a chart past a billion notes is written as (issue #124): refused,
// or every note listed. (Never each note once: no file the game writes
// leaves notes out, 2.9.0.)
enum class Past { Refuse, ListAll };

// log10(a + b), from log10(a) and log10(b) (-inf: 0).
double addLog10(double a, double b) {
    if (a < b) std::swap(a, b);
    return b == -HUGE_VAL ? a : a + std::log10(1 + std::pow(10.0, b - a));
}

// About how many bytes a .ghx listing every note of sn takes with blocks of
// `target` bytes, as a power of ten (any number of notes: past a double's
// 10^308 too): each block of a long run a frame of a hundred bytes or so
// (most of them the same), the other notes about a third of their records.
double listedBytesLog10(const StreamedNotes& sn, size_t target) {
    // A long run: its frames, each the record once and its ids in bits. The
    // notes of shorter runs share blocks: each record about a third of its
    // bytes (packed), each of its copies a few bits (codec 35's ids, packed)
    // - a run of many copies, the same id again, deflated a thousand to one.
    double bytes = 4096, frames = 0, mixedRecs = 0, mixedIds = 0, mixedRaw = 0;
    double huge = -HUGE_VAL;  // the runs too long for a double's frames: log10 of their bytes
    // (Notes read one by one, the same record again: one run, as written.)
    std::string json, next;
    for (size_t i = 0; i < sn.notes.size(); ++i) {
        Count c = sn.countAt(i);
        json = noteJson(sn.notes[i], sn);
        while (i + 1 < sn.notes.size() && (next = noteJson(sn.notes[i + 1], sn)) == json) c += sn.countAt(++i);
        const double rec = 8.0 + double(json.size());
        const uint64_t per = std::max<uint64_t>(1, uint64_t(double(target) / rec));
        const double frame = 94 + rec + double(per) / 8000;  // and its row of a page, 2.06 bytes
        if (c.bits() > 960) {
            huge = addLog10(huge, c.log10() - std::log10(double(per)) + std::log10(frame + 2.06));
        } else if (c >= Count(per)) {
            const double f = std::ceil(c.toDouble() / double(per));
            frames += f;
            bytes += f * frame;
        } else {
            const double k = double(c.w[0]);
            mixedRecs += rec;
            mixedIds += std::min(k / 20, 8 + k / 1000);
            mixedRaw += k * rec;
        }
    }
    return addLog10(std::log10(bytes + mixedRecs / 3 + mixedIds + (mixedRaw / double(target) + 1) * 52 + frames * 2.06), huge);
}

std::string sizeText(double bytes) {
    const char* units[] = {"bytes", "KB", "MB", "GB", "TB", "PB", "EB"};
    int u = 0;
    while (bytes >= 1000 && u < 6) {
        bytes /= 1000;
        ++u;
    }
    char b[48];
    std::snprintf(b, sizeof b, u ? "%.1f %s" : "%.0f %s", bytes, units[u]);
    return b;
}

// The same from a power of ten: past a million EB, "10^N bytes".
std::string sizeTextLog10(double lg) {
    if (lg < 24) return sizeText(std::pow(10.0, lg));
    return "10^" + Count(uint64_t(lg)).grouped() + " bytes";
}

// The most a file can be (2^63 - 1 bytes: 8 EiB, a 64-bit system's file offsets).
constexpr double kFileMax = 9223372036854775807.0;

}  // namespace

// The most notes a .ghx of kFileMax bytes lists, by listedBytesLog10's
// reckoning: a long run of the shortest record ([0,0,0], 15 bytes with its
// section and length), blocks of 8 MiB.
const Count& ghxMostListed() {
    static const Count most = [] {
        const uint64_t per = kListedBlock / 15;
        const double frame = 94 + 15 + double(per) / 8000 + 2.06;
        return Count(uint64_t(kFileMax / frame)).times(per);
    }();
    return most;
}

namespace {

// Past a billion, every note listed (issue #124): blocks of 8 MiB (big
// pages, 2.9.0; 1 MiB before) - any number of them (2.9.1: past 2^64 too,
// every one counted), when the .ghx is no bigger than a file can be (8 EiB)
// and the disk holds it (with 1 GiB to spare). False: nothing written, why
// saying why (without the count, which err has too). need: the bytes, about
// (HUGE_VAL past a double).
bool planListed(const std::string& path, const StreamedNotes& sn, const Count& total, size_t& target, double& need,
                std::string& why, std::string& err) {
    const double lg = listedBytesLog10(sn, target = kListedBlock);
    need = lg < 308 ? std::pow(10.0, lg) : HUGE_VAL;
    if (!(need <= kFileMax)) {
        why = "listing every one, the .ghx would take about " + sizeTextLog10(lg) + ": more than a file can be (8 EiB)";
        err = "listing every one of its " + total.shown(30) + " notes, the .ghx would take about " + sizeTextLog10(lg) +
              ": more than a file can be (8 EiB)";
        return false;
    }
    // Packed as it is written (x.ghx.zst, 2.9.1): it takes what it packs to,
    // unknown until it has (a chart of repeated blocks a thousandth); a disk
    // that fills stops it, nothing kept.
    if (zst::isPackedChart(path)) return true;
    std::error_code sec;
    const fs::path dir = u8path(path).parent_path();
    const fs::space_info sp = fs::space(dir.empty() ? fs::path(".") : dir, sec);
    if (!sec && need + double(1u << 30) > double(sp.available)) {
        const std::string sizes = sizeText(need) + " (" + sizeText(double(sp.available)) + " free)";
        why = "listing every one, the .ghx would take about " + sizes;
        err = "listing every one of its " + total.shown(30) + " notes, the .ghx would take about " + sizes;
        return false;
    }
    return true;
}

bool writeGhxPsych(const std::string& path, const json::Document& d, const json::Value& songObj, bool wrapped,
                   const StreamedNotes& sn, std::string& err, GhxWriteStats& st, Past past) {
    const json::Value* notes = d.get(songObj, "notes");
    // The sections' arrays: marker k -> section index.
    std::vector<uint32_t> sectionOfArray(sn.rangeStart.empty() ? 0 : sn.rangeStart.size() - 1, kNoArray);
    for (size_t i = 0; i < d.size(*notes); ++i) {
        const json::Value& sec = d.at(*notes, i);
        const json::Value* arr = d.get(sec, "sectionNotes");
        size_t k = 0;
        if (arr && arr->type == json::Type::Array && d.size(*arr) && isMarker(d, d.at(*arr, 0), k) && k < sectionOfArray.size())
            sectionOfArray[k] = uint32_t(i);
    }
    for (const uint32_t s : sectionOfArray)
        if (s == kNoArray) {
            err = "notes outside the song's sections";
            return false;
        }
    // How many notes each note of sn is: the chart's total decides whether
    // they are listed (see writeGhx).
    const Count total = streamedTotal(sn);
    st.total = total;
    const bool beyond = total > Count(ghxListedPast());
    if (beyond && past == Past::Refuse) {
        err = "this chart counts " + total.shown(30) + " notes: a .ghx lists every note, " +
              Count(ghxListedPast()).grouped() + " at most";
        return false;
    }
    // Every note listed past a billion (issue #124): revision 3 (a paged
    // directory finds the blocks), blocks of 8 MiB, if the disk holds it.
    const bool paged = beyond && past == Past::ListAll;
    size_t target = kBlockTarget;
    if (paged) {
        st.listed = true;
        double need = 0;
        const bool fits = planListed(path, sn, total, target, need, st.whyTooBig, err);
        st.estimate = uint64_t(std::min(need, 1.8e19));
        if (!fits) {
            st.tooBig = true;
            return false;
        }
    }

    // The chart for the manifest: each sectionNotes [], legacy events moved
    // into the song's events.
    std::vector<std::string> moved;
    std::vector<std::vector<std::string>> extra(d.size(*notes));  // kept records, by section
    for (size_t i = 0; i < d.size(*notes); ++i) {
        const json::Value* arr = d.get(d.at(*notes, i), "sectionNotes");
        if (!arr || arr->type != json::Type::Array) continue;
        for (size_t e = 0; e < d.size(*arr); ++e) {
            size_t k = 0;
            const json::Value& el = d.at(*arr, e);
            if (e == 0 && isMarker(d, el, k)) continue;
            std::string r;
            if (legacyEvent(d, el, r)) {
                moved.push_back(std::move(r));
                ++st.eventsMoved;
            } else if (recordOf(d, el, r, st.fieldsLeftOut)) {
                extra[i].push_back(std::move(r));
            } else {
                ++st.leftOut;
            }
        }
    }
    std::string song = "{";
    bool first = true, hadEvents = false;
    std::vector<std::string_view> seen;
    for (size_t i = 0; i < d.size(songObj); ++i) {
        const std::string_view k = d.keyAt(songObj, i);
        if (std::find(seen.begin(), seen.end(), k) != seen.end()) continue;
        seen.push_back(k);
        if (!first) song += ',';
        first = false;
        putString(k, song);
        song += ':';
        const json::Value& v = d.valAt(songObj, i);
        if (k == "notes") {
            song += '[';
            for (size_t s = 0; s < d.size(v); ++s) {
                if (s) song += ',';
                const json::Value& sec = d.at(v, s);
                if (sec.type != json::Type::Object) {
                    putValue(d, sec, song);
                    continue;
                }
                song += '{';
                std::vector<std::string_view> sk;
                bool f = true;
                for (size_t m = 0; m < d.size(sec); ++m) {
                    const std::string_view key = d.keyAt(sec, m);
                    if (std::find(sk.begin(), sk.end(), key) != sk.end()) continue;
                    sk.push_back(key);
                    if (!f) song += ',';
                    f = false;
                    putString(key, song);
                    song += ':';
                    if (key == "sectionNotes") song += "[]";
                    else putValue(d, d.valAt(sec, m), song);
                }
                song += '}';
            }
            song += ']';
        } else if (k == "events" && v.type == json::Type::Array) {
            hadEvents = true;
            std::string ev;
            putValue(d, v, ev);
            if (!moved.empty()) {
                ev.pop_back();  // ']'
                for (const std::string& m : moved) {
                    if (ev.size() > 1) ev += ',';
                    ev += m;
                }
                ev += ']';
            }
            song += ev;
        } else {
            putValue(d, v, song);
        }
    }
    if (!hadEvents && !moved.empty()) {
        song += std::string(first ? "" : ",") + "\"events\":[";
        for (size_t i = 0; i < moved.size(); ++i) song += (i ? "," : "") + moved[i];
        song += ']';
    }
    song += '}';
    std::string chart;
    if (wrapped) {
        chart = "{\"song\":" + song + "}";
    } else {
        chart = "{";
        bool f = true;
        std::vector<std::string_view> rk;
        const json::Value& root = d.root();
        for (size_t i = 0; i < d.size(root); ++i) {
            const std::string_view k = d.keyAt(root, i);
            if (std::find(rk.begin(), rk.end(), k) != rk.end()) continue;
            rk.push_back(k);
            if (!f) chart += ',';
            f = false;
            putString(k, chart);
            chart += ':';
            if (k == "song") chart += song;
            else putValue(d, d.valAt(root, i), chart);
        }
        chart += '}';
    }

    // The records, section by section.
    if (GhxProgress* p = ghxActiveProgress()) {
        p->written = 0;
        p->total = std::max<uint64_t>(1, total.sat64());  // (saturating, as written does)
    }
    const std::string tmp = path + ".part";
    // x.ghx.zst: packed as it is written, through a pipe (never whole on the disk).
    const bool packed = zst::isPackedChart(path);
    zst::PackPipe pipe;
    FILE* f = packed ? pipe.open(path, err) : openFile(tmp, "wb");
    if (!f) {
        if (err.empty()) err = "cannot write " + path;
        return false;
    }
    bool ok = true;
    try {
        GhxFile out(f, paged, target);
        // The same record again (notes read one by one, as a .ghx's own
        // records come back): one run of it, written as a stack is.
        // Counts of any size (2.9.1): each note's, and a run's, kept whole.
        std::string run;
        Count runCopies;
        uint32_t runSection = 0;
        auto flushRun = [&] {
            if (!runCopies.isZero()) out.note(runSection, run, runCopies);
            runCopies = Count();
        };
        auto put = [&](uint32_t section, std::string json, const Count& copies) {
            if (!runCopies.isZero() && section == runSection && json == run) {
                runCopies += copies;
                return;
            }
            flushRun();
            run = std::move(json);
            runSection = section;
            runCopies = copies;
        };
        size_t k = 0;
        for (size_t s = 0; s < d.size(*notes); ++s) {
            for (; k < sectionOfArray.size() && sectionOfArray[k] == s; ++k) {
                for (uint32_t i = sn.rangeStart[k]; i < sn.rangeStart[k + 1]; ++i) {
                    const StreamedNote& n = sn.notes[i];
                    Count copies = sn.countAt(i);
                    if (n.alt() && n.typeIdx() && copies > Count(1)) {
                        put(uint32_t(s), noteJson(n, sn, true), Count(1));
                        copies -= Count(1);
                    }
                    put(uint32_t(s), noteJson(n, sn), copies);
                }
            }
            flushRun();
            for (const std::string& r : extra[s]) out.note(uint32_t(s), r, Count(1));
        }
        out.finish(chart);
        st.notes = out.notes().sat64();  // (total has every digit)
        st.blocks = out.blocks();
        st.bytes = out.bytes();
    } catch (const std::exception& e) {
        err = std::string_view(e.what()) == kGhxStopped ? std::string(kGhxStopped)
                                                         : std::string("cannot write ") + path + ": " + e.what();
        ok = false;
    }
    ok = std::fclose(f) == 0 && ok;
    if (packed) {  // the packing's end: its last frame and seek table, then renamed in place
        std::string perr;
        if (!ok) {
            // The packing stopped first (the disk full): that is why the writing failed.
            const std::string why = pipe.abort();
            if (!why.empty() && err != kGhxStopped) err = "cannot write " + path + ": " + why;
            return false;
        }
        if (!pipe.finish(perr)) {
            err = "cannot write " + path + ": " + perr;
            return false;
        }
        std::error_code sz;
        st.bytes = uint64_t(fs::file_size(u8path(path), sz));
        return true;
    }
    std::error_code ec;
    if (ok) {
        fs::rename(u8path(tmp), u8path(path), ec);
        if (ec) {  // Windows does not rename over a file: the old chart goes first
            std::error_code rm;
            fs::remove(u8path(path), rm);
            ec.clear();
            fs::rename(u8path(tmp), u8path(path), ec);
        }
    }
    if (!ok || ec) {
        fs::remove(u8path(tmp), ec);
        if (err.empty()) err = "cannot write " + path;
        return false;
    }
    return true;
}

bool writeChartAsGhxPast(const std::string& path, const Chart& chart, std::string& err, GhxWriteStats* stats, Past past);

bool writeGhxPast(const std::string& path, const std::string& skeleton, const StreamedNotes& sn, std::string& err,
                  GhxWriteStats* stats, Past past) {
    GhxWriteStats st;
    json::Document d;
    std::string perr;
    if (!d.parse(skeleton, &perr)) {
        err = "the chart's JSON: " + perr;
        return false;
    }
    const json::Value& root = d.root();
    const json::Value* song = d.get(root, "song");
    const json::Value* notes = song && song->type == json::Type::Object ? d.get(*song, "notes") : nullptr;
    bool ok = false;
    if (notes && notes->type == json::Type::Array) {
        ok = writeGhxPsych(path, d, *song, false, sn, err, st, past);
    } else if ((notes = d.get(root, "notes")) && notes->type == json::Type::Array && root.type == json::Type::Object &&
               (!song || song->type != json::Type::Object)) {
        // Psych 1.0's chart (its song's fields at the top): inside "song", as GHX keeps charts.
        ok = writeGhxPsych(path, d, root, true, sn, err, st, past);
    } else {
        err = "not a Psych chart";
    }
    if (!ok && !st.tooBig && err.rfind("cannot write", 0) != 0 && err.find("a .ghx lists every note") == std::string::npos) {
        // Any other chart (V-Slice, PulseForge...): as the game reads it, then written from that.
        Chart c;
        std::string e2;
        if (!parseChartStreamed(skeleton, sn, "", c, e2)) {
            err = e2;
            return false;
        }
        err.clear();
        return writeChartAsGhxPast(path, c, err, stats, past);
    }
    if (stats) *stats = st;
    return ok;
}

bool writeChartAsGhxPast(const std::string& path, const Chart& chart, std::string& err, GhxWriteStats* stats, Past past) {
    std::string j;
    StreamedNotes sn;
    if (!chartAsStreamed(chart, j, sn, err, true)) return false;
    json::Document d;
    std::string perr;
    if (!d.parse(j, &perr)) {
        err = "the chart's JSON: " + perr;
        return false;
    }
    const json::Value* song = d.get(d.root(), "song");
    GhxWriteStats st;
    const bool ok = writeGhxPsych(path, d, *song, false, sn, err, st, past);
    if (stats) *stats = st;  // refused, what the chart counts
    return ok;
}

}  // namespace

bool writeListedGhx(const std::string& path, const std::string& skeleton, const StreamedNotes& sn, std::string& err,
                    GhxWriteStats* stats, bool listAll) {
    return writeGhxPast(path, skeleton, sn, err, stats, listAll ? Past::ListAll : Past::Refuse);
}

bool writeChartAsListedGhx(const std::string& path, const Chart& chart, std::string& err, GhxWriteStats* stats,
                           bool listAll) {
    return writeChartAsGhxPast(path, chart, err, stats, listAll ? Past::ListAll : Past::Refuse);
}

bool planListedGhx(const std::string& path, const StreamedNotes& sn, const Count& total, size_t& target, double& need,
                   std::string& why) {
    std::string err;
    return planListed(path, sn, total, target, need, why, err);
}

std::string ghxSizeText(double bytes) { return sizeText(bytes); }

void setGhxCheckMode(int mode) { gCheckMode.store(std::clamp(mode, 0, 2), std::memory_order_relaxed); }

bool ghxListedProgress(double& fraction, bool& checking) {
    const int st = gProgressState.load(std::memory_order_acquire);
    if (!st) return false;
    const uint64_t total = gProgressTotal.load(std::memory_order_relaxed), done = gProgressDone.load(std::memory_order_relaxed);
    fraction = total ? std::clamp(double(done) / double(total), 0.0, 1.0) : 0.0;
    checking = st == 2;
    return true;
}

}  // namespace gh

