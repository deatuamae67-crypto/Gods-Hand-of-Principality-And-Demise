// Pulseforge Rewrite. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

#include "thr_chart.hpp"
#include "vfs.hpp"
#include "ghx_physical.hpp"
#include <limits>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <future>
#include <memory>
#include <string_view>
#include <thread>
#include <vector>

#include "chart_stream.hpp"
#include "common.hpp"
#include "ghx_chart.hpp"
#include "json.hpp"
#include "keys.hpp"
#include "lzma_dec.hpp"
#include "miniz.h"
#include "zstd.h"
#include "zst_file.hpp"

namespace gh {

namespace {

constexpr uint32_t kMagicNotes = 0x4E4C4254u;     // "TBLN"
constexpr uint32_t kMagicSections = 0x534C4254u;  // "TBLS"
constexpr uint32_t kMagicLengths = 0x4C4C4254u;   // "TBLL": holds a float cannot keep
// ADR Engine's .adr keeps the same files with "ADR" for "TBL" ("ADRN",
// "ADRS", "ADRL"): both are read wherever either is.
constexpr uint32_t adrMagic(uint32_t tbl) { return (tbl & 0xFF000000u) | 0x00524441u; }
bool isMagic(uint32_t v, uint32_t tbl) { return v == tbl || v == adrMagic(tbl); }
constexpr size_t kHeader = 32, kNoteRec = 16, kSecRec = 40, kFilterBlock = 65536;
constexpr uint32_t kFiltered = 1, kSecMustHit = 1;
// A section's flags in threadripper's own files: Psych's section fields, each
// with a bit saying the section has it.
constexpr uint32_t kSecChangeBpm = 2, kSecAlt = 4, kSecGf = 8, kSecHasMust = 16, kSecHasChange = 32, kSecHasAlt = 64,
                   kSecHasGf = 128, kSecHasBeats = 256, kSecHasBpm = 512;
constexpr mz_uint kMethodZstd = 93, kMethodLzma = 14;

uint32_t rd32(const uint8_t* p) { return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24; }
uint16_t rd16(const uint8_t* p) { return uint16_t(p[0] | p[1] << 8); }
double rdf64(const uint8_t* p) {
    uint64_t v = 0;
    for (int i = 7; i >= 0; --i) v = v << 8 | p[i];
    double d;
    std::memcpy(&d, &v, 8);
    return d;
}
float rdf32(const uint8_t* p) {
    const uint32_t v = rd32(p);
    float f;
    std::memcpy(&f, &v, 4);
    return f;
}
void wr32(uint8_t* p, uint32_t v) {
    for (int i = 0; i < 4; ++i) p[i] = uint8_t(v >> (8 * i));
}
void wr16(uint8_t* p, uint16_t v) {
    p[0] = uint8_t(v);
    p[1] = uint8_t(v >> 8);
}
void wrf64(uint8_t* p, double d) {
    uint64_t v;
    std::memcpy(&v, &d, 8);
    for (int i = 0; i < 8; ++i) p[i] = uint8_t(v >> (8 * i));
}
void wrf32(uint8_t* p, float f) {
    uint32_t v;
    std::memcpy(&v, &f, 4);
    wr32(p, v);
}

// Byte planes back to records, the first 8 bytes summed back from their differences.
void unfilter(const uint8_t* src, uint8_t* dst, size_t records, size_t rec) {
    for (size_t done = 0; done < records;) {
        const size_t n = std::min(kFilterBlock, records - done);
        const uint8_t* in = src + done * rec;
        uint8_t* out = dst + done * rec;
        uint64_t prev = 0;
        for (size_t i = 0; i < n; ++i) {
            uint64_t d = 0;
            for (int k = 7; k >= 0; --k) d = d << 8 | in[size_t(k) * n + i];
            prev += d;
            uint8_t* r = out + i * rec;
            for (int k = 0; k < 8; ++k) r[k] = uint8_t(prev >> (8 * k));
            for (size_t k = 8; k < rec; ++k) r[k] = in[k * n + i];
        }
        done += n;
    }
}

class Zip {
public:
    explicit Zip(const std::string& path, bool strict = false) : strict_(strict) {
        if (thrPackedName(path)) {
            // A .thr.zst (issue #246): the archive read where it is, through
            // the frames that hold what is read (a mod's inside its zip too).
            std::string why;
            if (!packed_.open(path, why)) return;
            z_.m_pRead = [](void* opaque, mz_uint64 at, void* buf, size_t n) -> size_t {
                zst::File& f = *static_cast<zst::File*>(opaque);
                if (at >= f.size()) return 0;
                const size_t take = size_t(std::min<uint64_t>(n, f.size() - at));
                std::string e;
                return f.read(at, buf, take, e) ? take : 0;
            };
            z_.m_pIO_opaque = &packed_;
            ok_ = mz_zip_reader_init(&z_, packed_.size(), 0);
            return;
        }
        ok_ = mz_zip_reader_init_file(&z_, vfs::openable(path).c_str(), 0);  // a mod's .thr in its zip: its copy
    }
    ~Zip() {
        if (ok_) mz_zip_reader_end(&z_);
    }
    Zip(const Zip&) = delete;
    Zip& operator=(const Zip&) = delete;
    bool ok() const { return ok_; }
    mz_uint count() { return mz_zip_reader_get_num_files(&z_); }
    std::string name(mz_uint i) {
        mz_zip_archive_file_stat st;
        return mz_zip_reader_file_stat(&z_, i, &st) ? std::string(st.m_filename) : std::string();
    }
    int find(const std::string& name) { return mz_zip_reader_locate_file(&z_, name.c_str(), nullptr, 0); }
    // An entry, whole: stored, deflated, or packed with Zstandard or LZMA.
    bool read(int index, std::vector<uint8_t>& out, std::string& err) {
        mz_zip_archive_file_stat st;
        if (index < 0 || !mz_zip_reader_file_stat(&z_, mz_uint(index), &st)) {
            err = "a missing entry";
            return false;
        }
        if (st.m_uncomp_size > (uint64_t(1) << 33) || st.m_uncomp_size > SIZE_MAX || st.m_comp_size > SIZE_MAX) {
            err = std::string(st.m_filename) + " is too big to read";
            return false;
        }
        out.resize(size_t(st.m_uncomp_size));
        if (st.m_method == 0 || st.m_method == MZ_DEFLATED) {
            if (!mz_zip_reader_extract_to_mem(&z_, mz_uint(index), out.data(), out.size(), 0)) {
                err = std::string(st.m_filename) + ": damaged";
                return false;
            }
            return true;
        }
        // miniz verifies normal entries. These two methods are decoded here.
        auto verify = [&]() {
            if (!strict_ || uint32_t(mz_crc32(MZ_CRC32_INIT, out.data(), out.size())) == st.m_crc32) return true;
            err = std::string(st.m_filename) + ": CRC mismatch";
            return false;
        };
        if (st.m_method == kMethodZstd) {
            std::vector<uint8_t> packed(size_t(st.m_comp_size));
            if (!mz_zip_reader_extract_to_mem(&z_, mz_uint(index), packed.data(), packed.size(), MZ_ZIP_FLAG_COMPRESSED_DATA)) {
                err = std::string(st.m_filename) + ": damaged";
                return false;
            }
            const size_t got = ZSTD_decompress(out.data(), out.size(), packed.data(), packed.size());
            if (ZSTD_isError(got) || got != out.size()) {
                err = std::string(st.m_filename) + ": damaged Zstandard data";
                return false;
            }
            return verify();
        }
        if (st.m_method == kMethodLzma) {  // threadripper's "LZMA" packing
            std::vector<uint8_t> packed(size_t(st.m_comp_size));
            if (!mz_zip_reader_extract_to_mem(&z_, mz_uint(index), packed.data(), packed.size(), MZ_ZIP_FLAG_COMPRESSED_DATA) ||
                !lzma::decodeZipEntry(packed.data(), packed.size(), out.data(), out.size(), err)) {
                err = std::string(st.m_filename) + ": damaged" + (err.empty() ? std::string() : " (" + err + ")");
                return false;
            }
            return verify();
        }
        err = std::string(st.m_filename) + " is packed in a way Pulseforge Rewrite does not know (method " + std::to_string(st.m_method) + ")";
        return false;
    }

private:
    zst::File packed_;  // a .thr.zst's bytes (before z_: it reads through them)
    mz_zip_archive z_{};
    bool ok_ = false;
    bool strict_ = false;
};

// Records to byte planes, the first 8 bytes as differences: what unfilter undoes.
void filter(const uint8_t* src, uint8_t* dst, size_t records, size_t rec) {
    for (size_t done = 0; done < records;) {
        const size_t n = std::min(kFilterBlock, records - done);
        const uint8_t* in = src + done * rec;
        uint8_t* out = dst + done * rec;
        uint64_t prev = 0;
        for (size_t i = 0; i < n; ++i) {
            const uint8_t* r = in + i * rec;
            uint64_t v = 0;
            for (int k = 7; k >= 0; --k) v = v << 8 | r[k];
            const uint64_t d = v - prev;
            prev = v;
            for (int k = 0; k < 8; ++k) out[size_t(k) * n + i] = uint8_t(d >> (8 * k));
            for (size_t k = 8; k < rec; ++k) out[k * n + i] = r[k];
        }
        done += n;
    }
}

// The few kinds of Haxe's serialized values (haxe.Serializer) threadripper's
// extras.bin holds: arrays of numbers, strings, null and booleans (objects
// are read and passed over). Anything else stops the reading.
struct HxValue {
    enum Kind : uint8_t { Null, Bool, Number, String, Array, Other } kind = Null;
    double num = 0;
    std::string str;
    std::vector<HxValue> items;
};

class HxReader {
public:
    explicit HxReader(std::string_view t) : t_(t) {}
    bool value(HxValue& v, int depth = 0) {
        if (depth > 64 || i_ >= t_.size()) return false;
        const char c = t_[i_++];
        switch (c) {
            case 'n': v.kind = HxValue::Null; return true;
            case 't': case 'f': v.kind = HxValue::Bool; v.num = c == 't'; return true;
            case 'z': v.kind = HxValue::Number; v.num = 0; return true;
            case 'k': v.kind = HxValue::Number; v.num = std::nan(""); return true;
            case 'm': v.kind = HxValue::Number; v.num = -HUGE_VAL; return true;
            case 'p': v.kind = HxValue::Number; v.num = HUGE_VAL; return true;
            case 'i': case 'd': v.kind = HxValue::Number; return number(v.num);
            case 'y': {
                double len = 0;
                if (!number(len) || i_ >= t_.size() || t_[i_] != ':' || len < 0 || i_ + 1 + size_t(len) > t_.size()) return false;
                ++i_;
                v.kind = HxValue::String;
                v.str = urlDecode(t_.substr(i_, size_t(len)));
                i_ += size_t(len);
                strings_.push_back(v.str);
                return true;
            }
            case 'R': {
                double k = 0;
                if (!number(k) || k < 0 || size_t(k) >= strings_.size()) return false;
                v.kind = HxValue::String;
                v.str = strings_[size_t(k)];
                return true;
            }
            case 'a': case 'l': {
                v.kind = HxValue::Array;
                while (i_ < t_.size() && t_[i_] != 'h') {
                    if (t_[i_] == 'u') {  // a run of nulls
                        ++i_;
                        double n = 0;
                        if (!number(n) || n < 0 || n > 1e6) return false;
                        v.items.resize(v.items.size() + size_t(n));
                        continue;
                    }
                    v.items.emplace_back();
                    if (!value(v.items.back(), depth + 1)) return false;
                }
                return i_++ < t_.size();
            }
            case 'o': {  // an object: its fields read, not kept
                v.kind = HxValue::Other;
                while (i_ < t_.size() && t_[i_] != 'g') {
                    HxValue key, val;
                    if (!value(key, depth + 1) || !value(val, depth + 1)) return false;
                }
                return i_++ < t_.size();
            }
            default: return false;  // a class, an enum, a map...: not in a chart's notes
        }
    }

private:
    bool number(double& out) {
        const size_t from = i_;
        while (i_ < t_.size() && (std::isdigit((unsigned char)t_[i_]) || t_[i_] == '-' || t_[i_] == '+' || t_[i_] == '.' ||
                                  t_[i_] == 'e' || t_[i_] == 'E'))
            ++i_;
        if (i_ == from) return false;
        const std::string n(t_.substr(from, i_ - from));
        char* end = nullptr;
        out = std::strtod(n.c_str(), &end);
        return end && *end == 0;
    }
    static std::string urlDecode(std::string_view s) {
        std::string o;
        for (size_t k = 0; k < s.size(); ++k) {
            if (s[k] == '%' && k + 2 < s.size()) {
                auto hex = [](char h) { return h >= '0' && h <= '9' ? h - '0' : h >= 'a' && h <= 'f' ? h - 'a' + 10 : h >= 'A' && h <= 'F' ? h - 'A' + 10 : -1; };
                const int a = hex(s[k + 1]), b = hex(s[k + 2]);
                if (a >= 0 && b >= 0) {
                    o += char(a * 16 + b);
                    k += 2;
                    continue;
                }
            }
            o += s[k];
        }
        return o;
    }
    std::string_view t_;
    size_t i_ = 0;
    std::vector<std::string> strings_;
};

}  // namespace

bool thrBundleName(const std::string& name) {
    return endsWithI(name, kThrExt) || endsWithI(name, kAdrExt) || endsWithI(name, ".tbl") || thrPackedName(name);
}

bool thrPackedName(const std::string& name) {
    if (!endsWithI(name, ".zst") || name.size() <= 4) return false;
    const std::string inner = name.substr(0, name.size() - 4);
    return endsWithI(inner, kThrExt) || endsWithI(inner, kAdrExt) || endsWithI(inner, ".tbl");
}

bool thrChartPath(const std::string& path, std::string& file, int& part) {
    file = path;
    part = 0;
    const size_t hash = path.rfind('#');
    if (hash != std::string::npos && hash > 0 && thrBundleName(path.substr(0, hash))) {
        const std::string num = path.substr(hash + 1);
        if (!num.empty() && num.size() < 6 && std::all_of(num.begin(), num.end(), [](char c) { return c >= '0' && c <= '9'; })) {
            file = path.substr(0, hash);
            part = std::max(0, std::atoi(num.c_str()) - 1);  // x.thr#2: the second chart of a bundle
            return true;
        }
    }
    return thrBundleName(path);
}

bool isThrChart(const std::string& path) {
    std::string file;
    int part = 0;
    if (!thrChartPath(path, file, part)) return false;
    if (thrPackedName(file)) {  // a .thr.zst: a zip once unpacked
        zst::File f;
        std::string why;
        char m[4] = {};
        return f.open(file, why) && f.size() >= 4 && f.read(0, m, 4, why) && m[0] == 'P' && m[1] == 'K' && m[2] == 3 && m[3] == 4;
    }
    std::string m;  // a mod's file read inside its zip too
    return vfs::readHead(file, m, 4) && m.size() == 4 && m[0] == 'P' && m[1] == 'K' && m[2] == 3 && m[3] == 4;
}

std::vector<std::string> thrPartNames(const std::string& path) {
    std::vector<std::string> names;
    Zip zip(path);
    if (!zip.ok()) return names;
    for (mz_uint i = 0; i < zip.count(); ++i) {
        const std::string n = zip.name(i);
        if (n.find('/') != std::string::npos || toLower(n).find("-metadata.json") == std::string::npos) continue;
        std::vector<uint8_t> bytes;
        std::string err;
        json::Document d;
        if (!zip.read(int(i), bytes, err) || !d.parse(std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size()))) break;
        const json::Value* tbl = d.get(d.root(), "adr");  // ADR Engine's, else threadripper's
        if (!tbl) tbl = d.get(d.root(), "tbl");
        if (const json::Value* parts = tbl ? d.get(*tbl, "parts") : nullptr)
            for (size_t k = 0; k < d.size(*parts); ++k) names.emplace_back(d.strOr(d.get(d.at(*parts, k), "name"), ""));
        break;
    }
    return names;
}

static bool readThr(const std::string& chartPath, Chart& out, std::string& err, PhysicalGhx* sink) {
    auto reject = [&](const char* reason) { err = std::string(".thr: ") + reason; return false; };
    auto natural = [](double n, double limit) { return n >= 0 && n <= limit && std::floor(n) == n; };
    std::string path;
    int partIndex = 0;
    thrChartPath(chartPath, path, partIndex);
    Zip zip(path, sink != nullptr);
    if (!zip.ok()) {
        err = path + " is not a .thr archive";
        return false;
    }
    int metaIndex = -1, eventsIndex = -1;
    for (mz_uint i = 0; i < zip.count(); ++i) {
        const std::string n = zip.name(i);
        if (n.find('/') != std::string::npos) continue;
        if (toLower(n).find("-metadata.json") != std::string::npos) metaIndex = int(i);
        if (toLower(n).find("-events.json") != std::string::npos) eventsIndex = int(i);
    }
    if (metaIndex < 0) {
        err = ".thr: no -metadata.json inside";
        return false;
    }
    std::vector<uint8_t> metaBytes;
    if (!zip.read(metaIndex, metaBytes, err)) return false;
    json::Document d;
    if (!d.parse(std::string_view(reinterpret_cast<const char*>(metaBytes.data()), metaBytes.size()))) {
        err = ".thr: a damaged metadata.json";
        return false;
    }
    const json::Value& root = d.root();
    const json::Value* tbl = d.get(root, "adr");  // ADR Engine's .adr, else threadripper's "tbl"
    if (!tbl) tbl = d.get(root, "tbl");
    const json::Value* parts = tbl ? d.get(*tbl, "parts") : nullptr;
    if (!parts || d.size(*parts) == 0) {
        err = ".thr: it lists no charts";
        return false;
    }
    if (size_t(partIndex) >= d.size(*parts)) {
        err = ".thr: it holds " + std::to_string(d.size(*parts)) + " charts, not " + std::to_string(partIndex + 1);
        return false;
    }
    const json::Value& part = d.at(*parts, size_t(partIndex));
    const std::string prefix(d.strOr(d.get(part, "prefix"), ""));
    const double keyCount = json::Document::num(d.get(part, "keyCount"), 4);
    const double fileCount = json::Document::num(d.get(part, "noteFiles"), 0);
    if (!natural(fileCount, zip.count())) return reject("invalid note file count");
    const auto noteFiles = static_cast<long long>(fileCount);
    const bool validKeys = keyCount >= 1 && natural(keyCount, kMaxKeys);
    const int keys = validKeys ? int(keyCount) : 4;
    if (sink) {
        const double declared = json::Document::num(d.get(part, "noteCount"), -1);
        if (!validKeys || !natural(declared, 9007199254740992.0) ||
            json::Document::num(d.get(part, "extras"), 0) != 0 ||
            zip.find("notes/" + prefix + "extras.bin") >= 0)
            return reject("GHX needs a declared number of individual notes without Haxe extras");
        sink->begin(uint64_t(declared));
    }
    std::vector<std::string> types;
    if (const json::Value* t = d.get(part, "types"))
        for (size_t i = 0; i < d.size(*t); ++i) {
            const json::Value& v = d.at(*t, i);
            if (sink && v.type != json::Type::String && v.type != json::Type::Null) return reject("unsupported note type");
            types.push_back(v.type == json::Type::String ? std::string(d.str(v)) : std::string());
        }
    // A bundle's later charts keep their own song fields and events.
    const json::Value* song = partIndex > 0 && d.get(part, "song") ? d.get(part, "song") : d.get(root, "song");
    const json::Value& s = song ? *song : root;  // no "song": every field its default
    const bool v1 = std::string(d.strOr(d.get(s, "format"), "")).rfind("psych_v1", 0) == 0;

    out = Chart();
    out.title = std::string(d.strOr(d.get(s, "song"), ""));
    out.player = std::string(d.strOr(d.get(s, "player1"), ""));
    out.opponent = std::string(d.strOr(d.get(s, "player2"), ""));
    out.gf = std::string(d.strOr(d.get(s, "gfVersion"), d.strOr(d.get(s, "player3"), "")));
    out.stage = std::string(d.strOr(d.get(s, "stage"), ""));
    out.speed = json::Document::num(d.get(s, "speed"), 1.0);
    out.keys = keys;
    double bpm = json::Document::num(d.get(s, "bpm"), 100.0);
    if (!(bpm > 0)) bpm = 100;
    out.tempo.push_back({0, bpm, 0});
    if (sink) {
        if (s.type != json::Type::Object || d.get(s, "notes") || json::Document::boolean(d.get(s, "autochart"), false))
            return reject("ambiguous or generated song metadata");
        auto& os = sink->out;
        os << R"({"song":{"keyCount":)" << keys;
        for (size_t i=0; i<d.size(s); ++i) {
            const auto key=d.keyAt(s,i);
            if (key=="keyCount" || key=="events") continue;
            std::string field;
            json::Document::dumpString(key, field);
            field += ':';
            d.dump(d.valAt(s,i),field);
            os << ',' << field;
        }
        if (!d.get(s,"bpm")) os << R"(,"bpm":100)";
        const json::Value* events = partIndex > 0 ? d.get(part,"events") : d.get(s,"events");
        const json::Document* eventDoc = &d;
        json::Document external;
        std::vector<uint8_t> evBytes;
        if (!events && !partIndex && eventsIndex >= 0) {
            if (!zip.read(eventsIndex,evBytes,err) ||
                !external.parse(std::string_view(reinterpret_cast<const char*>(evBytes.data()),evBytes.size())))
                return reject("damaged events");
            eventDoc = &external;
            const auto* container = external.get(external.root(),"song");
            events = external.get(container ? *container : external.root(),"events");
            if (!events) return reject("missing events array");
        }
        if (events) {
            if (events->type != json::Type::Array) return reject("invalid events array");
            std::string eventJson;
            eventDoc->dump(*events,eventJson);
            os << R"(,"events":)" << eventJson;
        }
        os << R"(,"notes":[)";
    } else if (partIndex > 0) {
        psych::parseEventArray(d, d.get(part, "events"), out.events);  // the part's own
    } else if (d.get(s, "events")) {
        psych::parseEvents(d, out.events);
    } else if (eventsIndex >= 0) {  // threadripper keeps them apart: <song>-events.json
        std::vector<uint8_t> evBytes;
        std::string evErr;
        if (zip.read(eventsIndex, evBytes, evErr))
            psych::parseEvents(std::string_view(reinterpret_cast<const char*>(evBytes.data()), evBytes.size()), out.events);
    }

    // Sections: how many notes each holds, and whose side it is.
    std::vector<uint8_t> sec;
    if (!zip.read(zip.find("notes/" + prefix + "sections.bin"), sec, err)) {
        err = ".thr: its sections: " + err;
        return false;
    }
    if (sec.size() < kHeader || !isMagic(rd32(sec.data()), kMagicSections)) {
        err = ".thr: damaged sections";
        return false;
    }
    const double sectionCount = rdf64(sec.data() + 8);
    if (!natural(sectionCount, double((sec.size()-kHeader)/kSecRec))) return reject("invalid section count");
    const size_t secCount = size_t(sectionCount);
    if (sink && (kHeader + secCount * kSecRec != sec.size() ||
                 json::Document::num(d.get(part,"sectionCount"),sectionCount) != sectionCount)) {
        err = ".thr: damaged sections";
        return false;
    }
    if (rd32(sec.data() + 24) & kFiltered) {
        std::vector<uint8_t> plain(sec.size());
        std::memcpy(plain.data(), sec.data(), kHeader);
        unfilter(sec.data() + kHeader, plain.data() + kHeader, secCount, kSecRec);
        sec.swap(plain);
    }
    auto secNotes = [&](size_t i) {
        const uint8_t* p = sec.data() + kHeader + i * kSecRec;
        return uint64_t(rd32(p + 8)) | uint64_t(rd32(p + 32)) << 32;
    };
    // Two layouts. threadripper's own: a section starts with the number of
    // its first note, and keeps Psych's fields - sectionBeats at +16, bpm at
    // +24, changeBPM, mustHitSection, gfSection, altAnim in its flags - so
    // the tempo comes from them as Psych works it out. God's Hand's earlier
    // .thr (strand's layout): a section starts with its time, its BPM at +16.
    // With neither threadripper's header nor Psych's fields, starts that are
    // the running note count say numbered - unless they are also where the
    // earlier layout's own clock puts them (each section ending where its
    // BPM and beats say), as in a chart of one note a millisecond.
    bool numbered = (rd16(sec.data() + 4) >= 1 && rd16(sec.data() + 6) == kSecRec);
    {
        double first = 0, bpmThere = bpm;
        bool chained = true, timed = true;
        for (size_t i = 0; i < secCount && (chained || timed); ++i) {
            const uint8_t* p = sec.data() + kHeader + i * kSecRec;
            if (rd32(p + 12) & 0x3F0u) numbered = true;
            const double t0 = rdf64(p), b = rdf64(p + 16), beats = rdf64(p + 24);
            chained = chained && t0 == first;
            first += double(secNotes(i));
            if (std::isfinite(b) && b > 0) bpmThere = b;
            if (i + 1 < secCount) {
                const double next = rdf64(p + kSecRec);
                const double end = t0 + (std::isfinite(beats) && beats > 0 ? beats : 4.0) * 60000.0 / bpmThere;
                timed = timed && std::isfinite(t0) && std::fabs(next - end) <= 1e-3 + 1e-9 * std::fabs(next);
            }
        }
        numbered = numbered || (chained && !timed && secCount > 1);
    }
    if (numbered) {
        // ADR Engine's .adr (and threadripper's newer files) can give fields
        // every section has ("sectionDefaults") and a section's own
        // ("sectionExtras": {"k": {...}}, "~missing" listing the fields it
        // lacks), over what its flags say - read as ADR reads them. Fields
        // other than Psych's six stay with the section, for the editor.
        const json::Value* defaults = d.get(part, "sectionDefaults");
        const json::Value* extrasBy = d.get(part, "sectionExtras");
        if (defaults && defaults->type != json::Type::Object) defaults = nullptr;
        std::vector<const json::Value*> ownFields;
        if (extrasBy && extrasBy->type == json::Type::Object)
            for (size_t k = 0; k < d.size(*extrasBy); ++k) {
                const std::string key(d.keyAt(*extrasBy, k));
                char* end = nullptr;
                const unsigned long long at = std::strtoull(key.c_str(), &end, 10);
                if (key.empty() || *end || at >= secCount || d.valAt(*extrasBy, k).type != json::Type::Object) continue;
                if (ownFields.empty()) ownFields.assign(secCount, nullptr);
                ownFields[size_t(at)] = &d.valAt(*extrasBy, k);
            }
        struct Fields {
            bool must = false, gf = false, alt = false, change = false, hasBeats = false, hasBpm = false;
            double beats = 4, bpm = 0;
            std::vector<std::pair<std::string, std::string>> other;  // key, JSON text
        };
        auto apply = [&](const json::Value& o, Fields& f) {
            auto drop = [&](std::string_view key) {
                f.other.erase(std::remove_if(f.other.begin(), f.other.end(), [&](const auto& kv) { return kv.first == key; }),
                              f.other.end());
            };
            for (size_t k = 0; k < d.size(o); ++k) {
                const std::string_view key = d.keyAt(o, k);
                const json::Value& v = d.valAt(o, k);
                if (key == "~missing") {
                    for (size_t m = 0; m < d.size(v); ++m) {
                        const std::string_view g = d.str(d.at(v, m));
                        if (g == "mustHitSection") f.must = false;
                        else if (g == "gfSection") f.gf = false;
                        else if (g == "altAnim") f.alt = false;
                        else if (g == "changeBPM") f.change = false;
                        else if (g == "sectionBeats") f.hasBeats = false;
                        else if (g == "bpm") f.hasBpm = false;
                        else drop(g);
                    }
                } else if (key == "mustHitSection") f.must = json::Document::boolean(&v, false);
                else if (key == "gfSection") f.gf = json::Document::boolean(&v, false);
                else if (key == "altAnim") f.alt = json::Document::boolean(&v, false);
                else if (key == "changeBPM") f.change = json::Document::boolean(&v, false);
                else if (key == "sectionBeats") {
                    f.hasBeats = v.type == json::Type::Number;
                    f.beats = f.hasBeats ? v.num : 4;
                } else if (key == "bpm") {
                    f.hasBpm = v.type == json::Type::Number;
                    f.bpm = f.hasBpm ? v.num : 0;
                } else if (key != "sectionNotes") {
                    drop(key);
                    std::string text;
                    d.dump(v, text);
                    f.other.emplace_back(std::string(key), std::move(text));
                }
            }
        };
        double cur = bpm, at = 0;
        for (size_t i = 0; i < secCount; ++i) {
            const uint8_t* p = sec.data() + kHeader + i * kSecRec;
            const uint32_t fl = rd32(p + 12);
            Fields f;
            f.must = (fl & kSecMustHit) != 0;
            f.gf = (fl & kSecHasGf) && (fl & kSecGf);
            f.alt = (fl & kSecHasAlt) && (fl & kSecAlt);
            f.change = (fl & kSecHasChange) && (fl & kSecChangeBpm);
            f.hasBeats = (fl & kSecHasBeats) != 0;
            f.beats = rdf64(p + 16);
            f.hasBpm = (fl & kSecHasBpm) != 0;
            f.bpm = rdf64(p + 24);
            if (defaults) apply(*defaults, f);
            if (!ownFields.empty() && ownFields[i]) apply(*ownFields[i], f);
            if (f.change && f.hasBpm && std::isfinite(f.bpm) && f.bpm > 0 && f.bpm != cur) {
                cur = f.bpm;
                out.tempo.push_back({at, f.bpm, 0});
            }
            const double beats = f.hasBeats && std::isfinite(f.beats) && f.beats > 0 ? f.beats : 4.0;
            std::string other;
            for (const auto& [k, v] : f.other) {
                if (!other.empty()) other += ',';
                json::Document::dumpString(k, other);
                other += ':' + v;
            }
            out.sections.push_back({at, f.must, f.gf, f.alt, beats, cur, std::move(other)});
            if (out.focus.empty() || out.focus.back().side != uint8_t(f.must)) out.focus.push_back({at, uint8_t(f.must ? 1 : 0)});
            at += beats * 60000.0 / cur;  // as God's Hand reads a Psych chart's sections
        }
    } else {
        // Every section (with notes or not) holds its start and the BPM in
        // force there; a change wherever it differs from the one before.
        for (size_t i = 0; i < secCount; ++i) {
            const uint8_t* p = sec.data() + kHeader + i * kSecRec;
            const double t0 = rdf64(p), b = rdf64(p + 16), beats = rdf64(p + 24);
            const bool must = (rd32(p + 12) & kSecMustHit) != 0;
            if (sink && (!std::isfinite(t0) || (i == 0 ? t0 != 0 : t0 <= out.sections.back().timeMs)))
                return reject("timed sections must start at zero and increase");
            if (std::isfinite(t0)) {
                const double at = std::max(0.0, t0);
                if (sink && i) {
                    // Legacy THR has absolute starts. Psych computes them
                    // cumulatively, so the next start determines this length.
                    auto& previous = out.sections.back();
                    previous.beats = (at - previous.timeMs) * previous.bpm / 60000.0;
                    if (!(previous.beats > 0) || !std::isfinite(previous.beats))
                        return reject("unrepresentable timed section");
                }
                if (std::isfinite(b) && b > 0 && b != out.tempo.back().bpm) out.tempo.push_back({at, b, 0});
                out.sections.push_back({at, must, false, false, std::isfinite(beats) && beats > 0 ? beats : 4.0, out.tempo.back().bpm, {}});
                if (out.focus.empty() || out.focus.back().side != uint8_t(must)) out.focus.push_back({at, uint8_t(must ? 1 : 0)});
            }
        }
    }
    if (sink) {
        if (out.sections.size() != secCount) return reject("invalid section timing");
        uint64_t total = 0;
        for (size_t i=0; i<secCount; ++i) {
            if ((numbered && rdf64(sec.data()+kHeader+i*kSecRec) != double(total)) || secNotes(i) > sink->expected-total)
                return reject("inconsistent section offset or size");
            total += secNotes(i);
        }
        if (total != sink->expected) return reject("section and physical note totals differ");
    }
    auto emitSection = [&](size_t i) {
        const auto& info = out.sections[i];
        auto& os = sink->out;
        if (i) os << "]},";
        os << R"({"mustHitSection":)" << (info.mustHit ? "true" : "false")
           << R"(,"gfSection":)" << (info.gf ? "true" : "false")
           << R"(,"altAnim":)" << (info.alt ? "true" : "false")
           << R"(,"sectionBeats":)" << info.beats << R"(,"bpm":)" << info.bpm
           << R"(,"changeBPM":)" << (info.bpm != (i ? out.sections[i-1].bpm : bpm) ? "true" : "false");
        if (!info.extras.empty()) os << ',' << info.extras;  // an .adr section's other fields
        os << R"(,"sectionNotes":[)";
    };
    // Holds a float cannot keep exactly, by note number (lengths.bin).
    std::vector<std::pair<double, double>> exact;
    const double exactCount = json::Document::num(d.get(part, "exactLengths"), 0);
    if (sink && !natural(exactCount, double(sink->expected))) return reject("invalid exact length count");
    if (exactCount > 0) {
        std::vector<uint8_t> lb;
        std::string lerr;
        const int li = zip.find("notes/" + prefix + "lengths.bin");
        if (li >= 0 && zip.read(li, lb, lerr) && lb.size() >= kHeader && isMagic(rd32(lb.data()), kMagicLengths)) {
            if (sink && (rdf64(lb.data()+8) != exactCount || (lb.size()-kHeader)%16 ||
                         double((lb.size()-kHeader)/16) != exactCount || (rd32(lb.data()+24) & kFiltered)))
                return reject("invalid exact length table");
            const size_t n = size_t(std::max(0.0, std::min(rdf64(lb.data() + 8), double((lb.size() - kHeader) / 16))));
            exact.reserve(n);
            for (size_t i = 0; i < n; ++i) exact.push_back({rdf64(lb.data() + kHeader + i * 16), rdf64(lb.data() + kHeader + i * 16 + 8)});
        }
    }
    if (sink && double(exact.size()) != exactCount) return reject("missing exact lengths");
    size_t exactAt = 0;
    double noteNumber = 0;
    size_t section = 0;
    uint64_t secLeft = 0;
    bool must = false;
    bool started = false;
    std::vector<uint8_t> raw, plain;
    // Records of the same note one after the other (spam, listed: 2.9.0
    // writes every note a record) are one note counting all of them, as
    // finalize would stack them: memory stays with the chart's different
    // notes, never with its count. Past a few million different ones the
    // chart is folded as it goes (as a count chart is).
    uint64_t records = 0, run = 0;
    size_t foldedAt = 0;
    auto endRun = [&] {
        if (run && !out.notes.empty()) out.setCount(out.notes.back(), out.countOf(out.notes.back()) + Count(run));
        run = 0;
    };
    auto same = [](const Note& a, const Note& b) {
        return std::memcmp(&a.time, &b.time, sizeof a.time) == 0 && std::memcmp(&a.length, &b.length, sizeof a.length) == 0 &&
               a.lane == b.lane && a.side == b.side && a.kind == b.kind && a.flags == b.flags && a.type == b.type;
    };
    for (long long f = 0; f < noteFiles; ++f) {
        char name[64];
        std::snprintf(name, sizeof name, "notes-%05lld.bin", f);
        if (!zip.read(zip.find("notes/" + prefix + name), raw, err)) {
            err = std::string(".thr: ") + name + ": " + err;
            return false;
        }
        if (raw.size() < kHeader || !isMagic(rd32(raw.data()), kMagicNotes)) {
            err = std::string(".thr: damaged ") + name;
            return false;
        }
        const double rows = rdf64(raw.data()+8);
        if (!natural(rows, double((raw.size()-kHeader)/kNoteRec))) return reject("invalid note count");
        const size_t count = size_t(rows);
        if (sink && (kHeader + count * kNoteRec != raw.size() ||
                     (rd16(raw.data()+4) && (rd16(raw.data()+6) != kNoteRec || rdf64(raw.data()+16) != noteNumber)))) {
            err = std::string(".thr: damaged ") + name;
            return false;
        }
        const uint8_t* recs = raw.data() + kHeader;
        if (rd32(raw.data() + 24) & kFiltered) {
            plain.resize(count * kNoteRec);
            unfilter(recs, plain.data(), count, kNoteRec);
            recs = plain.data();
        }
        if (!sink) out.notes.reserve(out.notes.size() + count);
        for (size_t i = 0; i < count; ++i) {
            while (secLeft == 0 && (started ? section + 1 : section) < secCount) {
                if (started) ++section;
                started = true;
                const uint8_t* p = sec.data() + kHeader + section * kSecRec;
                secLeft = secNotes(section);
                if (sink) emitSection(section);
                // The section's side as its fields came out (an .adr's defaults and extras too).
                must = numbered && section < out.sections.size() ? out.sections[section].mustHit : (rd32(p + 12) & kSecMustHit) != 0;
            }
            if (sink && !secLeft) return reject("unassigned physical note");
            if (secLeft) --secLeft;
            const uint8_t* r = recs + i * kNoteRec;
            const int data = rd16(r + 12);
            const bool firstHalf = data % (keys * 2) < keys;
            Note n;
            n.time = rdf64(r);
            double len = rdf32(r + 8);
            if (exactAt < exact.size() && exact[exactAt].first == noteNumber) len = exact[exactAt++].second;
            noteNumber += 1;
            if (sink) {
                const uint16_t type = rd16(r+14);
                if (!std::isfinite(n.time) || !std::isfinite(len) || len < 0 ||
                    len > std::numeric_limits<float>::max() || (len && !float(len)) || data >= keys*2 ||
                    (type >= types.size() && (type || !types.empty()))) return reject("invalid physical note");
                sink->note();
                if (secLeft+1 < secNotes(section)) sink->out << ',';
                sink->out << '[' << n.time << ',' << data << ',' << len;
                if (type < types.size() && !types[type].empty()) {
                    std::string quoted;
                    json::Document::dumpString(types[type],quoted);
                    sink->out << ',' << quoted;
                }
                sink->out << ']';
                continue;
            }
            n.length = float(std::max(0.0, std::isfinite(len) ? len : 0.0));
            n.lane = uint16_t(data % keys);
            n.side = uint8_t((v1 ? firstHalf : firstHalf == must) ? 1 : 0);
            const uint16_t type = rd16(r + 14);
            if (type < types.size() && !types[type].empty()) applyNoteType(types[type], n, out);
            if (!std::isfinite(n.time)) continue;
            ++records;
            if (!out.notes.empty() && same(out.notes.back(), n) && !(out.notes.back().flags & kFlagBigCount)) {
                ++run;
                continue;
            }
            endRun();
            out.notes.push_back(n);
            if (out.notes.size() >= (size_t(8) << 20) && out.notes.size() >= 2 * foldedAt) {
                const bool hadFocus = !out.focus.empty();
                out.finalize(out.tempo.empty() ? 120 : out.tempo.front().bpm);
                if (!hadFocus) out.focus.clear();
                foldedAt = out.notes.size();
            }
        }
    }
    if (sink) {
        if (!started || sink->seen != sink->expected || exactAt != exact.size() || secLeft)
            return reject("incomplete note or exact length data");
        while (++section < secCount) emitSection(section);
        sink->out << "]}]}}";
        return true;
    }
    endRun();
    // Notes too big for a 16-byte record (more fields, odd values), kept
    // whole in extras.bin with their section: [[section, [time, lane, length, type...]], ...].
    if (json::Document::num(d.get(part, "extras"), 0) > 0) {
        std::vector<uint8_t> xb;
        std::string xerr;
        const int xi = zip.find("notes/" + prefix + "extras.bin");
        HxValue all;
        if (xi >= 0 && zip.read(xi, xb, xerr) && xb.size() > kHeader &&
            HxReader(std::string_view(reinterpret_cast<const char*>(xb.data()) + kHeader, xb.size() - kHeader)).value(all) &&
            all.kind == HxValue::Array) {
            for (const HxValue& pair : all.items) {
                if (pair.kind != HxValue::Array || pair.items.size() < 2) continue;
                const HxValue& nv = pair.items[1];
                if (nv.kind != HxValue::Array || nv.items.size() < 2 || nv.items[0].kind != HxValue::Number ||
                    nv.items[1].kind != HxValue::Number || !(nv.items[1].num >= 0))
                    continue;
                const double k = pair.items[0].kind == HxValue::Number ? pair.items[0].num : -1;
                const bool secMust = k >= 0 && k < double(secCount) &&
                                     (numbered && size_t(k) < out.sections.size()
                                          ? out.sections[size_t(k)].mustHit
                                          : (rd32(sec.data() + kHeader + size_t(k) * kSecRec + 12) & kSecMustHit) != 0);
                const int data = int(std::min(nv.items[1].num, 1e9));
                const bool firstHalf = data % (keys * 2) < keys;
                Note n;
                n.time = nv.items[0].num;
                if (!std::isfinite(n.time)) continue;
                n.lane = uint16_t(data % keys);
                n.side = uint8_t((v1 ? firstHalf : firstHalf == secMust) ? 1 : 0);
                if (nv.items.size() > 2 && nv.items[2].kind == HxValue::Number && nv.items[2].num > 0 && std::isfinite(nv.items[2].num))
                    n.length = float(nv.items[2].num);
                if (nv.items.size() > 3) {
                    const HxValue& t = nv.items[3];
                    if (t.kind == HxValue::String && !t.str.empty()) applyNoteType(t.str, n, out);
                    else if (t.kind == HxValue::Number && t.num == 3) applyNoteType("Hurt Note", n, out);  // old Psych's id
                }
                out.notes.push_back(n);
                ++records;
            }
        }
    }
    out.rawNoteCount = Count(records);  // the file's records: each one a note
    out.finalize(bpm);
    return true;
}

namespace {
// zlib's crc32_combine: the CRC-32 of A then B, from A's, B's and B's length.
uint32_t gf2Times(const uint32_t* mat, uint32_t vec) {
    uint32_t sum = 0;
    for (; vec; vec >>= 1, ++mat)
        if (vec & 1) sum ^= *mat;
    return sum;
}
void gf2Square(uint32_t* square, const uint32_t* mat) {
    for (int n = 0; n < 32; ++n) square[n] = gf2Times(mat, mat[n]);
}
}  // namespace

uint32_t crc32Combine(uint32_t crc1, uint32_t crc2, uint64_t len2) {
    if (!len2) return crc1;
    uint32_t even[32], odd[32];
    odd[0] = 0xEDB88320u;  // the CRC-32 polynomial: one zero bit
    uint32_t row = 1;
    for (int n = 1; n < 32; ++n) {
        odd[n] = row;
        row <<= 1;
    }
    gf2Square(even, odd);  // two zero bits
    gf2Square(odd, even);  // four
    do {  // len2 zero bytes on crc1
        gf2Square(even, odd);
        if (len2 & 1) crc1 = gf2Times(even, crc1);
        len2 >>= 1;
        if (!len2) break;
        gf2Square(odd, even);
        if (len2 & 1) crc1 = gf2Times(odd, crc1);
        len2 >>= 1;
    } while (len2);
    return crc1 ^ crc2;
}
bool loadThrChart(const std::string& path, Chart& out, std::string& err) {
    return readThr(path, out, err, nullptr);
}
#ifdef GH_ENABLE_GHX
bool stageThrNotes(const std::string& path, PhysicalGhx& sink, std::string& err) {
    Chart metadata;
    return readThr(path, metadata, err, &sink);
}
#endif

static bool writeThrFile(const std::string& path, const Chart& c, std::string& err);

bool writeThrChart(const std::string& path, const Chart& c, std::string& err) {
    if (!thrPackedName(path)) return writeThrFile(path, c, err);
    // A .thr.zst (issue #246): the .thr beside it, every note a record as
    // ever, then packed whole with Zstandard (zstd's seekable format, as a
    // .ghx.zst) - what a long run of notes packs to: their records repeat.
    const std::string inner = path.substr(0, path.size() - 4);
    const std::string ext = endsWithI(inner, kAdrExt) ? kAdrExt : endsWithI(inner, ".tbl") ? ".tbl" : kThrExt;
    const std::string plain = inner.substr(0, inner.size() - ext.size()) + ".packing" + ext;
    if (!writeThrFile(plain, c, err)) {
        std::remove(plain.c_str());
        return false;
    }
    const bool ok = packGhxFile(plain, path, err);  // a screen showing how far, which can stop it
    std::remove(plain.c_str());
    return ok;
}

static bool writeThrFile(const std::string& path, const Chart& c, std::string& err) {
    if (c.autoCharted) {
        err = "an AutoChart chart plays only in Pulseforge Rewrite: it stays .ghx";
        return false;
    }
    // Each note a record of its own, numbered (and counted per section) in
    // 64-bit floating point by threadripper's own files: exact up to 2^53.
    const Count total = c.playerNotes + c.opponentNotes;
    if (!total.fits64() || total.w[0] > (uint64_t(1) << 53)) {
        err = "a .thr lists every note as a record numbered in 64-bit floating point, exact up to 9,007,199,254,740,992; "
              "this chart has " + total.shown() + " (.ghx lists any number)";
        return false;
    }
    const int keys = std::max(1, c.keys);
    const double bpm = c.tempo.empty() ? 120.0 : c.tempo.front().bpm;
    // ADR Engine's .adr: the same files, with its own magics ("ADRN"...) and
    // its metadata under "adr" (ADR reads threadripper's too).
    const bool adr = endsWithI(path, kAdrExt);
    auto esc = [](const std::string& v) {  // a JSON string
        std::string o = "\"";
        for (char ch : v) {
            if (ch == '"' || ch == '\\') o += '\\';
            if ((unsigned char)ch >= 0x20) o += ch;
        }
        return o + "\"";
    };
    // Types: the plain note (null), then the chart's own; then, for notes
    // whose singer or animation came from their section or a flag of their
    // own (Psych's gfSection, altAnim, a note's alt) rather than from a type,
    // the type saying so - a .thr keeps a note's type and nothing else.
    std::vector<std::string> typeNames = c.noteTypes;
    if (typeNames.empty()) typeNames.push_back("");
    auto typeIndex = [&](const std::string& name) {
        for (size_t i = 1; i < typeNames.size(); ++i)
            if (typeNames[i] == name) return uint16_t(i);
        typeNames.push_back(name);
        return uint16_t(typeNames.size() - 1);
    };
    bool needGf = false, needAlt = false, needBoth = false;
    for (const Note& n : c.notes) {
        if (n.type) continue;
        const bool g = (n.flags & kFlagGF) != 0, al = (n.flags & kFlagAlt) != 0;
        needGf = needGf || (g && !al);
        needAlt = needAlt || (al && !g);
        needBoth = needBoth || (g && al);
    }
    const uint16_t gfType = needGf ? typeIndex("GF Sing") : 0, altType = needAlt ? typeIndex("Alt Animation") : 0,
                   bothType = needBoth ? typeIndex("GF Sing Alt Animation") : 0;
    auto typeOf = [&](const Note& n) -> uint16_t {
        if (n.type) return n.type;
        const bool g = (n.flags & kFlagGF) != 0, al = (n.flags & kFlagAlt) != 0;
        return g && al ? bothType : g ? gfType : al ? altType : 0;
    };
    std::string types = "[null";
    for (size_t i = 1; i < typeNames.size(); ++i) types += "," + esc(typeNames[i]);
    types += "]";
    // Every counted note, a record each, by time (psych_v1: under keyCount is the player's).
    const uint64_t listed = total.w[0];
    const size_t perFile = size_t(1) << 22;  // 4,194,304, as strand writes
    const size_t files = size_t((listed + perFile - 1) / perFile);
    mz_zip_archive zip{};
    if (!mz_zip_writer_init_file_v2(&zip, (path + ".part").c_str(), 0, MZ_ZIP_FLAG_WRITE_ZIP64)) {
        err = "cannot write " + path;
        return false;
    }
    bool ok = true;
    size_t noteIdx = 0;
    uint64_t copyIdx = 0;
    // The note's count, worked out once per note, not once per record.
    auto countAt = [&](size_t i) { return i < c.notes.size() ? c.countOf(c.notes[i]).sat64() : 0; };
    uint64_t noteCount = countAt(0);
    // Sections of four beats with the side the camera follows; each knows its
    // notes. A tempo change ends a section there, so every section has one BPM
    // (and the reader gets each change back where it was).
    struct Sec {
        double t0;
        bool must;
        uint64_t notes = 0;
        double beats = 4;
    };
    std::vector<Sec> secs;
    const double endMs = std::max(c.lengthMs, c.tempo.empty() ? 0.0 : c.tempo.back().timeMs) + 1.0;  // the last change too
    // One pass over the tempo map: `ti` is the first change after the
    // section's start (a change within a millionth of a millisecond of it -
    // rounding - is at it), so a change however close after a start still
    // ends a section there.
    constexpr double kSame = 1e-6;
    size_t ti = 0, fi = 0;
    for (double t = 0; t <= endMs;) {
        while (ti < c.tempo.size() && c.tempo[ti].timeMs <= t + kSame) ++ti;
        while (fi < c.focus.size() && c.focus[fi].timeMs <= t + kSame) ++fi;
        const double bpm = ti ? c.tempo[ti - 1].bpm : c.tempo.empty() ? 120.0 : c.tempo.front().bpm;
        double len = 4 * 60000.0 / bpm;
        if (ti < c.tempo.size() && c.tempo[ti].timeMs < t + len) len = c.tempo[ti].timeMs - t;
        // The camera turning to the other side ends a section there too (a
        // .thr keeps the side a section at a time, as Psych's mustHitSection).
        const int side = c.focusAt(t + kSame);
        for (size_t k = fi; k < c.focus.size() && c.focus[k].timeMs < t + len; ++k)
            if (c.focus[k].side != side) {
                len = c.focus[k].timeMs - t;
                break;
            }
        secs.push_back({t, side == 1, 0, len * bpm / 60000.0});
        t += len;
    }
    for (const Note& n : c.notes) {
        size_t si = 0;
        if (!secs.empty()) {
            si = size_t(std::upper_bound(secs.begin(), secs.end(), n.time, [](double t, const Sec& s) { return t < s.t0; }) - secs.begin());
            si = si ? si - 1 : 0;
            secs[si].notes += c.countOf(n).sat64();
        }
    }
    // The note files, several at once on the processor's cores (each one's
    // records, filtered and deflated, then put into the zip in order): where
    // each file starts is found first, a whole note at a time. A file's
    // header (its number, how many records) is a stored block of its own
    // before its deflated records, so that a file of one note's records
    // (spam, listed) the same as one before it is those records again:
    // filtered and deflated once, written each time.
    struct Start {
        size_t note = 0;
        uint64_t copy = 0;
    };
    struct Packed {
        void* data = nullptr;
        size_t bytes = 0, raw = 0;
        mz_uint32 crc = 0;
        Packed() = default;
        Packed(const Packed&) = delete;
        Packed& operator=(const Packed&) = delete;
        ~Packed() { mz_free(data); }
    };
    using Job = std::shared_future<std::shared_ptr<const Packed>>;
    auto makeRecords = [&c, &countAt, &typeOf, keys](size_t count, Start st) {
        std::vector<uint8_t> rec(count * kNoteRec, 0), pk(count * kNoteRec, 0);
        uint64_t k = countAt(st.note);
        for (size_t i = 0; i < count; ++i) {
            while (st.note < c.notes.size() && st.copy >= k) {
                k = countAt(++st.note);
                st.copy = 0;
            }
            const Note& n = c.notes[std::min(st.note, c.notes.size() - 1)];
            ++st.copy;
            uint8_t* r = rec.data() + i * kNoteRec;
            wrf64(r, n.time);
            wrf32(r + 8, n.length);
            wr16(r + 12, uint16_t(n.side ? n.lane : n.lane + keys));
            wr16(r + 14, typeOf(n));
        }
        // Filtered: the same records, packed smaller.
        filter(rec.data(), pk.data(), count, kNoteRec);
        auto out = std::make_shared<Packed>();
        out->raw = pk.size();
        out->crc = mz_uint32(mz_crc32(MZ_CRC32_INIT, pk.data(), pk.size()));
        out->data = tdefl_compress_mem_to_heap(pk.data(), pk.size(), &out->bytes,
                                               int(tdefl_create_comp_flags_from_zip_params(MZ_DEFAULT_LEVEL, -MZ_DEFAULT_WINDOW_BITS, MZ_DEFAULT_STRATEGY)));
        return std::shared_ptr<const Packed>(std::move(out));
    };
    // The same record: what a note file keeps of a note.
    auto sameRecord = [&typeOf](const Note& a, const Note& b) {
        return std::memcmp(&a.time, &b.time, sizeof a.time) == 0 && std::memcmp(&a.length, &b.length, sizeof a.length) == 0 &&
               a.side == b.side && a.lane == b.lane && typeOf(a) == typeOf(b);
    };
    const size_t workers = std::clamp<size_t>(std::thread::hardware_concurrency(), 1, 4);  // two 64 MB buffers each
    struct InFlight {
        size_t file, count;
        Job job;
    };
    std::deque<InFlight> flight;
    Job uniform;  // the last file of one note's records: that note and how many
    size_t uniformNote = 0, uniformCount = 0;
    ghxProgressStart(listed);  // a screen showing how far (a save past a billion notes), which can stop it
    auto settle = [&](size_t keep) {
        while (flight.size() > keep) {
            const InFlight fl = std::move(flight.front());
            flight.pop_front();
            const std::shared_ptr<const Packed> pk = fl.job.get();
            if (!ok) continue;
            if (!pk || !pk->data) {
                ok = false;
                continue;
            }
            // The header as threadripper writes it: version 1, the record's
            // size, the records, the first one's number, flags (1 filtered,
            // 2 in time order) - stored, then the records as deflated.
            uint8_t head[kHeader] = {};
            wr32(head, adr ? adrMagic(kMagicNotes) : kMagicNotes);
            wr16(head + 4, 1);
            wr16(head + 6, uint16_t(kNoteRec));
            wrf64(head + 8, double(fl.count));
            wrf64(head + 16, double(uint64_t(fl.file) * perFile));
            wr32(head + 24, kFiltered | 2u);
            std::vector<uint8_t> data(5 + kHeader + pk->bytes);
            data[0] = 0;  // a stored block, not the last
            data[1] = uint8_t(kHeader);
            data[2] = uint8_t(kHeader >> 8);
            data[3] = uint8_t(~kHeader);
            data[4] = uint8_t(~kHeader >> 8);
            std::memcpy(data.data() + 5, head, kHeader);
            std::memcpy(data.data() + 5 + kHeader, pk->data, pk->bytes);
            const mz_uint32 crc = crc32Combine(mz_uint32(mz_crc32(MZ_CRC32_INIT, head, kHeader)), pk->crc, pk->raw);
            char name[64];
            std::snprintf(name, sizeof name, "notes/notes-%05zu.bin", fl.file);
            ok = mz_zip_writer_add_mem_ex(&zip, name, data.data(), data.size(), nullptr, 0,
                                          mz_uint(MZ_DEFAULT_LEVEL) | mz_uint(MZ_ZIP_FLAG_COMPRESSED_DATA), kHeader + pk->raw, crc);
            if (ok && !ghxProgressWritten(fl.count)) {
                err = kGhxStopped;
                ok = false;
            }
        }
    };
    for (size_t f = 0; f < files && ok; ++f) {
        const size_t count = size_t(std::min<uint64_t>(perFile, listed - uint64_t(f) * perFile));
        const Start st{noteIdx, copyIdx};
        const bool oneNote = noteIdx < c.notes.size() && noteCount - copyIdx >= count;
        Job job;
        if (oneNote && uniform.valid() && uniformCount == count && sameRecord(c.notes[uniformNote], c.notes[noteIdx])) {
            job = uniform;
        } else {
            job = std::async(std::launch::async, makeRecords, count, st).share();
            if (oneNote) {
                uniform = job;
                uniformNote = noteIdx;
                uniformCount = count;
            }
        }
        flight.push_back({f, count, job});
        // The next file's start: this one's records further on.
        uint64_t left = count;
        while (left > 0 && noteIdx < c.notes.size()) {
            const uint64_t take = std::min(noteCount - copyIdx, left);
            copyIdx += take;
            left -= take;
            if (copyIdx >= noteCount) {
                noteCount = countAt(++noteIdx);
                copyIdx = 0;
            }
        }
        settle(workers - 1);
    }
    settle(0);
    if (ok) {
        // Sections as threadripper keeps them: the number of the first note,
        // its notes, Psych's fields in the flags (mustHitSection, changeBPM,
        // sectionBeats, bpm - each with the bit saying it is there), the
        // beats at +16 and the BPM at +24.
        std::vector<uint8_t> s(kHeader + secs.size() * kSecRec, 0);
        wr32(s.data(), adr ? adrMagic(kMagicSections) : kMagicSections);
        wr16(s.data() + 4, 1);
        wr16(s.data() + 6, uint16_t(kSecRec));
        wrf64(s.data() + 8, double(secs.size()));
        double first = 0, prevBpm = bpm;
        for (size_t i = 0; i < secs.size(); ++i) {
            uint8_t* p = s.data() + kHeader + i * kSecRec;
            const double secBpm = c.bpmAt(secs[i].t0 + 0.01);
            const bool change = secBpm != prevBpm;
            prevBpm = secBpm;
            wrf64(p, first);
            wr32(p + 8, uint32_t(secs[i].notes));
            wr32(p + 12, (secs[i].must ? kSecMustHit : 0) | kSecHasMust | kSecHasChange | (change ? kSecChangeBpm : 0) | kSecHasBeats |
                             kSecHasBpm);
            wrf64(p + 16, secs[i].beats);
            wrf64(p + 24, secBpm);
            wr32(p + 32, uint32_t(secs[i].notes >> 32));
            first += double(secs[i].notes);
        }
        ok = mz_zip_writer_add_mem(&zip, "notes/sections.bin", s.data(), s.size(), MZ_DEFAULT_LEVEL);
    }
    if (ok) {
        char num[64];
        std::snprintf(num, sizeof num, "%.17g", bpm);
        std::string meta = "{\"song\":{\"song\":" + esc(c.title) + ",\"bpm\":" + num;
        std::snprintf(num, sizeof num, "%.17g", c.speed);
        meta += std::string(",\"speed\":") + num + ",\"player1\":" + esc(c.player.empty() ? "bf" : c.player) + ",\"player2\":" +
                esc(c.opponent.empty() ? "dad" : c.opponent) + ",\"gfVersion\":" + esc(c.gf) + ",\"stage\":" + esc(c.stage) +
                ",\"format\":\"psych_v1\",\"keyCount\":" + std::to_string(keys) + ",\"events\":";
        std::string events = "[";
        for (size_t i = 0; i < c.events.size(); ++i) {
            std::snprintf(num, sizeof num, "%.17g", c.events[i].timeMs);
            events += std::string(i ? "," : "") + "[" + num + ",[[" + esc(c.events[i].name) + "," + esc(c.events[i].v1) + "," +
                      esc(c.events[i].v2) + "]]]";
        }
        events += "]";
        // The metadata as threadripper writes it (its "tbl" format 1), the
        // events in the song too, for God's Hand's earlier versions.
        char times[96];
        std::snprintf(times, sizeof times, ",\"firstTime\":%.17g,\"lastTime\":%.17g", c.notes.empty() ? 0.0 : c.notes.front().time,
                      c.notes.empty() ? 0.0 : c.notes.back().time);
        meta += events + "},\"" + std::string(adr ? "adr" : "tbl") + "\":{\"format\":1,\"minReader\":1,\"madeBy\":\"Pulseforge Rewrite\",\"compression\":\"Normal\"," +
                "\"method\":\"Deflate\",\"filter\":true,\"parts\":[{\"name\":\"normal\",\"prefix\":\"\",\"keyCount\":" +
                std::to_string(keys) + ",\"maxLane\":" + std::to_string(2 * keys - 1) + ",\"types\":" + types +
                ",\"notesPerFile\":" + std::to_string(perFile) + ",\"noteFiles\":" + std::to_string(files) +
                ",\"noteCount\":" + std::to_string(listed) + ",\"sectionCount\":" + std::to_string(secs.size()) +
                ",\"extras\":0,\"exactLengths\":0,\"playOrder\":true" + times + "}]}}";
        std::string metaName = c.title.empty() ? std::string("chart") : c.title;
        for (char& ch : metaName)
            if (ch == '/' || ch == '\\') ch = '_';
        const std::string evJson = "{\"song\":{\"events\":" + events + "}}";  // threadripper reads them here
        ok = mz_zip_writer_add_mem(&zip, (metaName + "-events.json").c_str(), evJson.data(), evJson.size(), MZ_DEFAULT_LEVEL) &&
             mz_zip_writer_add_mem(&zip, (metaName + "-metadata.json").c_str(), meta.data(), meta.size(), MZ_DEFAULT_LEVEL);
    }
    ok = ok && mz_zip_writer_finalize_archive(&zip);
    mz_zip_writer_end(&zip);
    const std::string tmp = path + ".part";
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

}  // namespace gh
