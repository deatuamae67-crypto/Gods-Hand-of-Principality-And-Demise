// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

// The tests' own .thr writer (see thr_writer.hpp).
#include "thr_writer.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <vector>

#include "miniz.h"

namespace gh {

namespace {

constexpr uint32_t kMagicNotes = 0x4E4C4254u;     // "TBLN"
constexpr uint32_t kMagicSections = 0x534C4254u;  // "TBLS"
constexpr size_t kHeader = 32, kNoteRec = 16, kSecRec = 40, kFilterBlock = 65536;
constexpr uint32_t kFiltered = 1, kSecMustHit = 1;
constexpr uint32_t kSecChangeBpm = 2, kSecHasMust = 16, kSecHasChange = 32, kSecHasBeats = 256, kSecHasBpm = 512;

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

}  // namespace

bool writeThrChart(const std::string& path, const Chart& c, std::string& err) {
    if (c.autoCharted) {
        err = "an AutoChart chart plays only in God's Hand: it stays .ghac";
        return false;
    }
    const Count total = c.playerNotes + c.opponentNotes;
    if (!total.fits64() || total.w[0] > (uint64_t(1) << 31)) {
        err = "a .thr lists its notes, and this chart counts " + total.grouped() + ": keep it as .ghn";
        return false;
    }
    const int keys = std::max(1, c.keys);
    const double bpm = c.tempo.empty() ? 120.0 : c.tempo.front().bpm;
    // Types: the plain note (null), then the chart's own.
    std::string types = "[null";
    for (size_t i = 1; i < c.noteTypes.size(); ++i) types += ",\"" + c.noteTypes[i] + "\"";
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
    std::vector<uint8_t> recs, packed;
    size_t noteIdx = 0;
    uint64_t copyIdx = 0;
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
    size_t ti = 0;
    for (double t = 0; t <= endMs;) {
        while (ti < c.tempo.size() && c.tempo[ti].timeMs <= t + kSame) ++ti;
        const double bpm = ti ? c.tempo[ti - 1].bpm : c.tempo.empty() ? 120.0 : c.tempo.front().bpm;
        double len = 4 * 60000.0 / bpm;
        if (ti < c.tempo.size() && c.tempo[ti].timeMs < t + len) len = c.tempo[ti].timeMs - t;
        secs.push_back({t, c.focusAt(t + 1) == 1, 0, len * bpm / 60000.0});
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
    for (size_t f = 0; f < files && ok; ++f) {
        const size_t count = size_t(std::min<uint64_t>(perFile, listed - uint64_t(f) * perFile));
        recs.assign(kHeader + count * kNoteRec, 0);
        for (size_t i = 0; i < count; ++i) {
            while (noteIdx < c.notes.size() && copyIdx >= c.countOf(c.notes[noteIdx]).sat64()) {
                ++noteIdx;
                copyIdx = 0;
            }
            const Note& n = c.notes[noteIdx];
            ++copyIdx;
            uint8_t* r = recs.data() + kHeader + i * kNoteRec;
            wrf64(r, n.time);
            wrf32(r + 8, n.length);
            wr16(r + 12, uint16_t(n.side ? n.lane : n.lane + keys));
            wr16(r + 14, n.type);
        }
        // Filtered: the same records, packed smaller. The header as
        // threadripper writes it: version 1, the record's size, the records,
        // the first one's number, flags (1 filtered, 2 in time order).
        packed.assign(recs.size(), 0);
        wr32(packed.data(), kMagicNotes);
        wr16(packed.data() + 4, 1);
        wr16(packed.data() + 6, uint16_t(kNoteRec));
        wrf64(packed.data() + 8, double(count));
        wrf64(packed.data() + 16, double(uint64_t(f) * perFile));
        wr32(packed.data() + 24, kFiltered | 2u);
        filter(recs.data() + kHeader, packed.data() + kHeader, count, kNoteRec);
        char name[64];
        std::snprintf(name, sizeof name, "notes/notes-%05zu.bin", f);
        ok = mz_zip_writer_add_mem(&zip, name, packed.data(), packed.size(), MZ_DEFAULT_LEVEL);
    }
    if (ok) {
        // Sections as threadripper keeps them: the number of the first note,
        // its notes, Psych's fields in the flags (mustHitSection, changeBPM,
        // sectionBeats, bpm - each with the bit saying it is there), the
        // beats at +16 and the BPM at +24.
        std::vector<uint8_t> s(kHeader + secs.size() * kSecRec, 0);
        wr32(s.data(), kMagicSections);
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
        auto esc = [](const std::string& v) {
            std::string o = "\"";
            for (char ch : v) {
                if (ch == '"' || ch == '\\') o += '\\';
                if ((unsigned char)ch >= 0x20) o += ch;
            }
            return o + "\"";
        };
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
        meta += events + "},\"tbl\":{\"format\":1,\"minReader\":1,\"madeBy\":\"God's Hand Engine\",\"compression\":\"Normal\"," +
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
        err = "cannot write " + path;
    }
    return ok;
}

}  // namespace gh
