// Pulseforge Rewrite. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

#include "ghx_chart.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <limits>
#include <stdexcept>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <vector>

#include "bigit_chart.hpp"
#include "chart_binary.hpp"
#include "count_charts.hpp"
#include "ghx/reader.hpp"
#include "json.hpp"
#include "miniz.h"
#include "sha256.hpp"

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
constexpr size_t kMaxNoteJson = 1u << 20;
constexpr uint32_t kNoArray = UINT32_MAX;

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

bool isGhxChart(const std::string& path) {
    FILE* f = openFile(path, "rb");
    if (!f) return false;
    unsigned char h[8];
    const bool ok = std::fread(h, 1, 8, f) == 8;
    std::fclose(f);
    const uint32_t rev = uint32_t(h[4]) | uint32_t(h[5]) << 8 | uint32_t(h[6]) << 16 | uint32_t(h[7]) << 24;
    return ok && std::memcmp(h, "GHX1", 4) == 0 && rev >= 1 && rev <= 8;
}

bool readGhxChartJson(const std::string& path, std::string& json) {
    try {
        ghx::Reader r(u8path(path));
        json = r.chart_json();
        return true;
    } catch (const std::exception&) {
        return false;
    }
}

bool readGhxChart(const std::string& path, std::string& skeleton, StreamedNotes& sn, std::string& err, bool* autoChart) {
    try {
        ghx::Reader r(u8path(path));
        if (r.declared_notes() > kGhxMaxNotes)
            throw std::runtime_error("more notes than a .ghx is read with (" + Count(kGhxMaxNotes).grouped() + ")");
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
        sn.notes.reserve(size_t(std::min<uint64_t>(r.declared_notes(), 1u << 24)));
        const unsigned hw = std::thread::hardware_concurrency();
        r.visit_all_parallel(
            [&](const ghx::NoteRecord& rec) {
                if (rec.section != lastSection) {
                    lastSection = rec.section;
                    cur = rec.section < sections ? arrayOf[rec.section] : kNoArray;
                    if (cur == kNoArray) throw std::runtime_error("a note outside the sections' notes");
                    while (begun <= cur) {
                        b.beginArray();
                        ++begun;
                    }
                }
                if (!b.addElement(rec.json, kept[cur])) throw std::runtime_error("a note that is not JSON");
            },
            kGhxMaxNotes, std::clamp(hw ? hw : 1u, 1u, 4u), 64u << 20);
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
        return true;
    } catch (const std::exception& e) {
        err = std::string("not a readable .ghx chart: ") + e.what();
        return false;
    }
}

// ------------------------------------------------------------ writing ----

namespace {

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

struct Block {
    std::string raw;
    uint32_t rows = 0;
    std::vector<uint32_t> sections;  // per record (the column transform needs them)
    std::vector<uint32_t> noteAt;    // where each record's JSON starts in raw
    // Packed:
    unsigned codec = 0;
    std::string payload;
    std::array<uint8_t, 32> sha{};
};

// The smallest of stored, zlib and columns + zlib.
void packBlock(Block& b) {
    Sha256 h;
    h.update(b.raw.data(), b.raw.size());
    b.sha = h.finish();
    b.codec = 0;
    b.payload = b.raw;
    std::string z;
    if (zlibPack(b.raw, z, 6) && z.size() < b.payload.size()) {
        b.codec = 1;
        b.payload = std::move(z);
    }
    Columns cols;
    bool ok = true;
    for (uint32_t i = 0; i < b.rows && ok; ++i) {
        const uint32_t at = b.noteAt[i];
        uint32_t len = 0;
        std::memcpy(&len, b.raw.data() + at - 4, 4);  // little-endian hosts (every one the game runs on)
        ok = cols.add(b.sections[i], std::string_view(b.raw.data() + at, len));
    }
    if (!ok) return;
    const std::string t = cols.finish();
    if (t.size() < 24 || t.size() > (8u << 20)) return;
    std::string zc;
    if (!zlibPack(t, zc, 9)) return;
    if (zc.size() + 4 < b.payload.size()) {
        b.codec = 4;
        b.payload.clear();
        put32(b.payload, uint32_t(t.size()));
        b.payload += zc;
    }
}

// The file: blocks packed on every core, written in order.
class GhxFile {
public:
    explicit GhxFile(FILE* f) : f_(f) { write(std::string("GHX1\x01\0\0\0", 8)); }
    void note(uint32_t section, const std::string& json, uint64_t copies) {
        if (json.size() > kMaxNoteJson) throw std::runtime_error("a note of more than 1 MiB");
        if (section < lastSection_) throw std::runtime_error("sections out of order");
        lastSection_ = section;
        for (uint64_t c = 0; c < copies; ++c) {
            if (cur_.rows && cur_.raw.size() + 8 + json.size() > kBlockTarget) next();
            put32(cur_.raw, section);
            put32(cur_.raw, uint32_t(json.size()));
            cur_.sections.push_back(section);
            cur_.noteAt.push_back(uint32_t(cur_.raw.size()));
            cur_.raw += json;
            ++cur_.rows;
            ++notes_;
        }
    }
    void finish(const std::string& chart) {
        if (cur_.rows) next();
        drain();
        std::string m = "{\"chart\":" + chart + ",\"blocks\":[";
        for (size_t i = 0; i < offsets_.size(); ++i) {
            if (i) m += ',';
            m += std::to_string(offsets_[i]);
        }
        m += "],\"notes\":" + std::to_string(notes_) + "}";
        // GHXZ (the manifest deflated) when it is smaller.
        const char* tag = "GHXE";
        std::string stored = m, z;
        if (m.size() <= (64u << 20) && zlibPack(m, z, 9) && z.size() + 4 < m.size()) {
            stored.clear();
            put32(stored, uint32_t(m.size()));
            stored += z;
            tag = "GHXZ";
        }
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
    uint64_t notes() const { return notes_; }
    uint64_t blocks() const { return offsets_.size(); }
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
        // Identical blocks (a run of the same notes) are packed once.
        std::vector<int> same(pending_.size(), -1);
        for (size_t i = 0; i < pending_.size(); ++i) {
            if (i && pending_[i].raw == pending_[i - 1].raw) same[i] = same[i - 1] >= 0 ? same[i - 1] : int(i - 1);
            else if (!lastRaw_.empty() && pending_[i].raw == lastRaw_) same[i] = -2;
        }
        std::atomic<size_t> nextJob{0};
        auto work = [&] {
            for (size_t i; (i = nextJob++) < pending_.size();)
                if (same[i] == -1) packBlock(pending_[i]);
        };
        const unsigned hw = std::thread::hardware_concurrency();
        const size_t workers = std::min<size_t>(pending_.size(), std::clamp(hw ? hw : 2u, 1u, 16u));
        std::vector<std::thread> pool;
        for (size_t w = 1; w < workers; ++w) pool.emplace_back(work);
        work();
        for (auto& t : pool) t.join();
        for (size_t i = 0; i < pending_.size(); ++i) {
            Block& b = pending_[i];
            if (same[i] >= 0) {
                const Block& s = pending_[size_t(same[i])];
                b.codec = s.codec, b.payload = s.payload, b.sha = s.sha;
            } else if (same[i] == -2) {
                b.codec = last_.codec, b.payload = last_.payload, b.sha = last_.sha;
            }
            offsets_.push_back(pos_);
            std::string head = "BLK1";
            head += char(b.codec);
            head.append(3, '\0');
            put32(head, b.rows);
            put32(head, uint32_t(b.raw.size()));
            put32(head, uint32_t(b.payload.size()));
            head.append(reinterpret_cast<const char*>(b.sha.data()), 32);
            write(head);
            write(b.payload);
        }
        Block& tail = pending_.back();
        lastRaw_ = std::move(tail.raw);
        last_.codec = tail.codec, last_.payload = std::move(tail.payload), last_.sha = tail.sha;
        pending_.clear();
    }
    void write(const std::string& s) {
        if (!s.empty() && std::fwrite(s.data(), 1, s.size(), f_) != s.size()) throw std::runtime_error("cannot write");
        pos_ += s.size();
    }
    FILE* f_;
    uint64_t pos_ = 0, notes_ = 0;
    uint32_t lastSection_ = 0;
    std::vector<uint64_t> offsets_;
    Block cur_;
    std::vector<Block> pending_;
    std::string lastRaw_;
    Block last_;
};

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
bool recordOf(const json::Document& d, const json::Value& v, std::string& out) {
    if (v.type != json::Type::Array || d.size(v) < 3) return false;
    const json::Value &t = d.at(v, 0), &l = d.at(v, 1), &s = d.at(v, 2);
    if (t.type != json::Type::Number || l.type != json::Type::Number || s.type != json::Type::Number) return false;
    if (!std::isfinite(t.num) || !std::isfinite(s.num) || l.num != std::floor(l.num) || std::fabs(l.num) > 9e15) return false;
    out = "[";
    putNumber(t.num, out);
    out += ',';
    out += std::to_string(int64_t(l.num));
    out += ',';
    putNumber(s.num, out);
    for (size_t i = 3; i < d.size(v); ++i) {
        out += ',';
        putValue(d, d.at(v, i), out);
    }
    out += ']';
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

bool writeGhxPsych(const std::string& path, const json::Document& d, const json::Value& songObj, bool wrapped,
                   const StreamedNotes& sn, std::string& err, GhxWriteStats& st, bool countEachOnce) {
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
    const bool once = total > Count(kGhxMaxNotes);
    if (once && !countEachOnce) {
        err = "this chart counts " + total.grouped() + " notes: a .ghx lists every note, " +
              Count(kGhxMaxNotes).grouped() + " at most";
        return false;
    }
    st.countedOnce = once;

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
            } else if (recordOf(d, el, r)) {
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
    const std::string tmp = path + ".part";
    FILE* f = openFile(tmp, "wb");
    if (!f) {
        err = "cannot write " + path;
        return false;
    }
    bool ok = true;
    try {
        GhxFile out(f);
        size_t k = 0;
        for (size_t s = 0; s < d.size(*notes); ++s) {
            for (; k < sectionOfArray.size() && sectionOfArray[k] == s; ++k) {
                for (uint32_t i = sn.rangeStart[k]; i < sn.rangeStart[k + 1]; ++i) {
                    const StreamedNote& n = sn.notes[i];
                    uint64_t copies = once ? 1 : sn.countAt(i).sat64();
                    if (n.alt() && n.typeIdx() && copies > 1) {
                        out.note(uint32_t(s), noteJson(n, sn, true), 1);
                        --copies;
                    }
                    out.note(uint32_t(s), noteJson(n, sn), copies);
                }
            }
            for (const std::string& r : extra[s]) out.note(uint32_t(s), r, 1);
        }
        out.finish(chart);
        st.notes = out.notes();
        st.blocks = out.blocks();
        st.bytes = out.bytes();
    } catch (const std::exception& e) {
        err = std::string("cannot write ") + path + ": " + e.what();
        ok = false;
    }
    ok = std::fclose(f) == 0 && ok;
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

}  // namespace

bool writeGhx(const std::string& path, const std::string& skeleton, const StreamedNotes& sn, std::string& err,
              GhxWriteStats* stats, bool countEachOnce) {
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
        ok = writeGhxPsych(path, d, *song, false, sn, err, st, countEachOnce);
    } else if ((notes = d.get(root, "notes")) && notes->type == json::Type::Array && root.type == json::Type::Object &&
               (!song || song->type != json::Type::Object)) {
        // Psych 1.0's chart (its song's fields at the top): inside "song", as GHX keeps charts.
        ok = writeGhxPsych(path, d, root, true, sn, err, st, countEachOnce);
    } else {
        err = "not a Psych chart";
    }
    if (!ok && err.rfind("cannot write", 0) != 0 && err.find("a .ghx lists every note") == std::string::npos) {
        // Any other chart (V-Slice, PulseForge...): as the game reads it, then written from that.
        Chart c;
        std::string e2;
        if (!parseChartStreamed(skeleton, sn, "", c, e2)) {
            err = e2;
            return false;
        }
        err.clear();
        return writeChartAsGhx(path, c, err, stats, countEachOnce);
    }
    if (stats) *stats = st;
    return ok;
}

bool writeChartAsGhx(const std::string& path, const Chart& chart, std::string& err, GhxWriteStats* stats,
                     bool countEachOnce) {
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
    const bool ok = writeGhxPsych(path, d, *song, false, sn, err, st, countEachOnce);
    if (stats) *stats = st;  // refused, what the chart counts
    return ok;
}

Count streamedTotal(const StreamedNotes& sn) {
    // The stack bytes in a machine word (255 a note at most: no overflow
    // before 2^56 notes), each note past them (stack 0) by its count.
    uint64_t small = 0, zeros = 0;
    for (const StreamedNote& n : sn.notes) {
        small += n.stack;
        zeros += n.stack == 0;
    }
    Count total(small);
    for (const auto& [i, v] : sn.big)
        if (i < sn.notes.size() && sn.notes[size_t(i)].stack == 0 && v < sn.bigValues.size() && zeros) {
            total += sn.bigValues[v];
            --zeros;
        }
    return total + Count(zeros);  // a stack 0 with no count of its own counts one (countAt)
}

std::string ghcBeside(const std::string& path) {
    const fs::path p = u8path(path);
    const std::u8string o = (p.parent_path() / fs::path(p.stem().u8string() + u8".ghc")).u8string();
    return std::string(o.begin(), o.end());
}

bool writeOwnChart(const std::string& path, const std::string& skeleton, const StreamedNotes& sn, std::string& saved,
                   std::string& err, GhxWriteStats* stats) {
    const Count total = streamedTotal(sn);
    if (!(total > Count(kGhxMaxNotes))) {
        saved = path;
        return writeGhx(path, skeleton, sn, err, stats);
    }
    // More than a .ghx lists: the .ghc keeps each stack with its count.
    saved = ghcBeside(path);
    GhxWriteStats st;
    st.total = total;
    st.asGhc = true;
    st.notes = sn.notes.size();
    const bool ok = writeBinaryChart(saved, skeleton, sn, 3, err, true);
    if (ok) st.bytes = fileSize(saved);
    if (stats) *stats = st;
    return ok;
}

bool writeChartAsOwn(const std::string& path, const Chart& chart, std::string& saved, std::string& err,
                     GhxWriteStats* stats) {
    std::string j;
    StreamedNotes sn;
    if (!chartAsStreamed(chart, j, sn, err, true)) return false;
    return writeOwnChart(path, j, sn, saved, err, stats);
}

bool isLegacyOwnChart(const std::string& path) {
    return isBinaryChart(path) || isBigitChart(path) || countChartKind(path) == CountChartKind::Ghn;
}

bool convertLegacyToGhx(const std::string& path, std::string& ghxPath, std::string& err, GhxWriteStats* stats,
                        bool countEachOnce) {
    const fs::path p = u8path(path);
    const std::u8string stem = p.stem().u8string();
    const fs::path out = p.parent_path() / fs::path(stem + u8".ghx");
    const std::u8string o = out.u8string();
    ghxPath.assign(o.begin(), o.end());
    if (isBinaryChart(path) || isBigitChart(path)) {
        std::string skeleton;
        StreamedNotes sn;
        if (!(isBinaryChart(path) ? readBinaryChart(path, skeleton, sn, err) : readBigitChart(path, skeleton, sn, err)))
            return false;
        return writeGhx(ghxPath, skeleton, sn, err, stats, countEachOnce);
    }
    if (countChartKind(path) == CountChartKind::Ghn) {
        Chart c;
        if (!loadCountChart(path, c, err)) return false;
        return writeChartAsGhx(ghxPath, c, err, stats, countEachOnce);
    }
    err = "not one of God's Hand's old charts";
    return false;
}

}  // namespace gh
