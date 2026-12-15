// Pulseforge Rewrite. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

// The game's own chart format, .ghx (issue #114): the files the GHX
// repository's own packers make - every revision and kind - read as the JSON
// they came from; the game's writer makes files that read back the same, one
// record a note; damaged files are turned away; the old formats become .ghx.

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "chart.hpp"
#include "chart_binary.hpp"
#include "chart_stream.hpp"
#include "common.hpp"
#include "count_charts.hpp"
#include "ghx_chart.hpp"
#include "ghx/reader.hpp"
#include "sha256.hpp"

using namespace gh;
namespace fs = std::filesystem;

extern int g_fail, g_pass;
#define CHECK(cond)                                                              \
    do {                                                                         \
        if (cond) ++g_pass;                                                      \
        else { ++g_fail; std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } \
    } while (0)

namespace {

#include "ghx_vectors.inc"

std::string unhex(const char* h) {
    auto v = [](char c) { return c <= '9' ? c - '0' : (c | 0x20) - 'a' + 10; };
    std::string out;
    for (size_t i = 0; h[i] && h[i + 1]; i += 2) out += char(v(h[i]) << 4 | v(h[i + 1]));
    return out;
}
std::string str(const fs::path& p) {
    auto s = p.u8string();
    return std::string(s.begin(), s.end());
}
void put(const fs::path& p, const std::string& bytes) {
    fs::create_directories(p.parent_path());
    std::ofstream o(p, std::ios::binary | std::ios::trunc);
    o.write(bytes.data(), std::streamsize(bytes.size()));
}
std::string slurp(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

// The notes as the JSON reader keeps them: each one, its stack, type and alt.
bool sameStreamed(const StreamedNotes& a, const StreamedNotes& b, std::string& why) {
    if (a.rangeStart != b.rangeStart) {
        why = "the arrays of notes differ";
        return false;
    }
    if (a.notes.size() != b.notes.size() || a.rawCount != b.rawCount) {
        why = std::to_string(a.notes.size()) + " notes (" + std::to_string(a.rawCount) + ") against " + std::to_string(b.notes.size()) +
              " (" + std::to_string(b.rawCount) + ")";
        return false;
    }
    auto type = [](const StreamedNotes& s, const StreamedNote& n) { return n.typeIdx() ? s.types[n.typeIdx() - 1] : std::string(); };
    for (size_t i = 0; i < a.notes.size(); ++i) {
        const StreamedNote &x = a.notes[i], &y = b.notes[i];
        if (x.time != y.time || x.length != y.length || x.noteData() != y.noteData() || x.stack != y.stack || x.alt() != y.alt() ||
            type(a, x) != type(b, y) || !(a.countAt(i) == b.countAt(i))) {
            char buf[256];
            std::snprintf(buf, sizeof buf, "note %zu: %.17g lane %d against %.17g lane %d", i, x.time, x.noteData(), y.time, y.noteData());
            why = buf;
            return false;
        }
    }
    return true;
}

// The chart as played: every note, event, section, tempo and field.
bool sameChart(const Chart& a, const Chart& b, std::string& why) {
    if (a.notes.size() != b.notes.size()) {
        why = std::to_string(a.notes.size()) + " chart notes against " + std::to_string(b.notes.size());
        return false;
    }
    for (size_t i = 0; i < a.notes.size(); ++i) {
        const Note &x = a.notes[i], &y = b.notes[i];
        if (x.time != y.time || x.lane != y.lane || x.side != y.side || x.length != y.length || !(a.countOf(x) == b.countOf(y)) ||
            x.flags != y.flags || x.kind != y.kind || x.type != y.type) {
            why = "chart note " + std::to_string(i);
            return false;
        }
    }
    if (a.noteTypes != b.noteTypes) {
        why = "note types";
        return false;
    }
    if (a.events.size() != b.events.size()) {
        why = std::to_string(a.events.size()) + " events against " + std::to_string(b.events.size());
        return false;
    }
    for (size_t i = 0; i < a.events.size(); ++i)
        if (a.events[i].timeMs != b.events[i].timeMs || a.events[i].name != b.events[i].name || a.events[i].v1 != b.events[i].v1 ||
            a.events[i].v2 != b.events[i].v2) {
            why = "event " + std::to_string(i);
            return false;
        }
    if (a.sections.size() != b.sections.size() || a.tempo.size() != b.tempo.size() || a.focus.size() != b.focus.size()) {
        why = "sections or tempo";
        return false;
    }
    for (size_t i = 0; i < a.tempo.size(); ++i)
        if (a.tempo[i].timeMs != b.tempo[i].timeMs || a.tempo[i].bpm != b.tempo[i].bpm) {
            why = "tempo " + std::to_string(i);
            return false;
        }
    if (a.title != b.title || a.speed != b.speed || a.player != b.player || a.opponent != b.opponent || a.gf != b.gf ||
        a.stage != b.stage || a.keys != b.keys || a.songExtras != b.songExtras || a.autoCharted != b.autoCharted) {
        why = "the song's fields";
        return false;
    }
    if (!(a.playerNotes == b.playerNotes) || !(a.opponentNotes == b.opponentNotes)) {
        why = "the counts";
        return false;
    }
    return true;
}

// The GHX repository's own files: every revision and kind of its reader.
void testReferenceFiles(const fs::path& base) {
    put(base / "basic.json", kGhxBasicJson);
    std::string sj, err;
    StreamedNotes nj;
    CHECK(streamChartSkeleton(str(base / "basic.json"), sj, nj, err));
    Chart cj;
    CHECK(parseChartStreamed(sj, nj, "Normal", cj, err) && cj.title == "Edge \xC3\x91o\xC3\xB1o \xE2\x99\xAA" && !cj.notes.empty());
    unsigned revisions = 0;
    for (const GhxVector& v : kGhxVectors) {
        const fs::path f = base / (std::string(v.name) + ".ghx");
        put(f, unhex(v.hex));
        revisions |= 1u << v.revision;
        CHECK(isGhxChart(str(f)));
        std::string sg, why;
        StreamedNotes ng;
        const bool read = readGhxChart(str(f), sg, ng, err);
        if (!read) std::printf("    %s (revision %u): %s\n", v.name, v.revision, err.c_str());
        CHECK(read);
        Chart cg;
        const bool same = read && sameStreamed(nj, ng, why) && parseChartStreamed(sg, ng, "Normal", cg, err) && sameChart(cj, cg, why);
        if (read && !same) std::printf("    %s (revision %u): %s\n", v.name, v.revision, why.c_str());
        CHECK(same);
        Chart lc;  // through the loader
        CHECK(loadChartFile(str(f), "Normal", lc, err) && sameChart(cj, lc, why));
        std::string head;  // the song's fields alone, for a peek
        const bool peek = readGhxChartJson(str(f), head) && head.find("Edge") != std::string::npos;
        if (!peek) std::printf("    %s (revision %u): peek %s\n", v.name, v.revision, head.substr(0, 300).c_str());
        CHECK(peek);
    }
    CHECK(revisions == (1u << 1 | 1u << 2 | 1u << 3 | 1u << 4 | 1u << 6 | 1u << 8));
    // The game's own: one record a note (22: the 21 notes and the element
    // with an object in it, kept as it is), read back the same, damage caught.
    GhxWriteStats st;
    const bool wrote = writeGhx(str(base / "engine.ghx"), sj, nj, err, &st);
    if (!wrote || st.notes != 22 || st.blocks != 1)
        std::printf("    engine.ghx: %s, %llu notes of %llu, %llu blocks\n", wrote ? "written" : err.c_str(), (unsigned long long)st.notes,
                    (unsigned long long)nj.rawCount, (unsigned long long)st.blocks);
    CHECK(wrote && st.notes == 22 && nj.rawCount == 21 && st.blocks == 1 && st.bytes == fs::file_size(base / "engine.ghx"));
    {
        std::string sw, why;
        StreamedNotes nw;
        Chart cw;
        CHECK(readGhxChart(str(base / "engine.ghx"), sw, nw, err) && sameStreamed(nj, nw, why) &&
              parseChartStreamed(sw, nw, "Normal", cw, err) && sameChart(cj, cw, why));
    }
    const std::string bytes = slurp(base / "engine.ghx");
    CHECK(bytes.size() > 120 && bytes.compare(0, 4, "GHX1") == 0 && bytes[4] == 1 && bytes.compare(8, 4, "BLK1") == 0);
    for (size_t at : {size_t(8 + 52 + 3), bytes.size() / 2, bytes.size() - 60, bytes.size() - 2}) {
        std::string bad = bytes;
        bad[at] = char(bad[at] ^ 0x5A);
        put(base / "bad.ghx", bad);
        std::string sb;
        StreamedNotes nb;
        CHECK(!readGhxChart(str(base / "bad.ghx"), sb, nb, err) && !err.empty());
    }
    put(base / "cut.ghx", bytes.substr(0, bytes.size() - 20));
    {
        std::string sb;
        StreamedNotes nb;
        CHECK(!readGhxChart(str(base / "cut.ghx"), sb, nb, err));
    }
    std::string future = bytes;
    future[4] = 99;  // a revision this reader does not know
    put(base / "future.ghx", future);
    CHECK(!isGhxChart(str(base / "future.ghx")) && !isGhxChart(str(base / "basic.json")));
}

// Charts the writer has to think about: stacks past a reader's 255, alt and
// types together, old events among the notes, invalid text, a Psych 1.0
// chart with no "song" around it, and more notes than a .ghx lists.
void testWriter(const fs::path& base) {
    std::string err;
    std::string json = "{\"song\":{\"song\":\"Bad \xFF\xFE name\",\"bpm\":175,\"speed\":3.1,\"player1\":\"bf\",\"player2\":\"dad\","
                       "\"events\":[],\"notes\":[";
    for (int s = 0; s < 6; ++s) {
        json += std::string(s ? "," : "") + "{\"mustHitSection\":" + (s % 2 ? "true" : "false") + ",\"sectionNotes\":[";
        bool first = true;
        auto add = [&](const std::string& n) {
            json += (first ? "" : ",") + n;
            first = false;
        };
        const int t0 = s * 1371;
        if (s == 1)
            for (int k = 0; k < 600; ++k) add("[" + std::to_string(t0) + ",2,0]");  // one stack of 600
        if (s == 2) {
            add("[" + std::to_string(t0) + ",1,0,true]");  // alt, then a typed one on it
            add("[" + std::to_string(t0) + ".5,1,0,\"Hurt Note\"]");
            add("[" + std::to_string(t0 + 10) + ",-1,\"Hey!\",\"BF\",\"0.6\"]");  // an old event among the notes
        }
        for (int k = 0; k < 40; ++k)
            add("[" + std::to_string(t0 + 20 + k * 7) + "." + std::to_string(k % 10) + "," + std::to_string(k % 8) + "," +
                (k % 5 == 0 ? "125.25" : "0") + (k % 13 == 0 ? ",\"GF Sing\"" : "") + "]");
        json += "]}";
    }
    json += "]}}";
    put(base / "writer.json", json);
    std::string sj;
    StreamedNotes nj;
    CHECK(streamChartSkeleton(str(base / "writer.json"), sj, nj, err));
    GhxWriteStats st;
    CHECK(writeGhx(str(base / "writer.ghx"), sj, nj, err, &st) && st.notes == 6 * 40 + 600 + 2 && st.eventsMoved == 1);
    // (Compared with the JSON as its streaming reader reads it, which the
    // .ghx reader follows step by step: a stack takes the first note type
    // given in it.)
    Chart a, b;
    std::string why;
    CHECK(parseChartStreamed(sj, nj, "Normal", a, err) && loadChartFile(str(base / "writer.ghx"), "Normal", b, err));
    // The same notes, the old event as one of the song's, the name made valid text.
    bool same = a.notes.size() == b.notes.size() && a.playerNotes == b.playerNotes && a.opponentNotes == b.opponentNotes;
    if (!same)
        std::printf("    writer.ghx: %zu notes (%s + %s) against %zu (%s + %s)\n", a.notes.size(), a.playerNotes.grouped().c_str(),
                    a.opponentNotes.grouped().c_str(), b.notes.size(), b.playerNotes.grouped().c_str(), b.opponentNotes.grouped().c_str());
    for (size_t i = 0; same && i < a.notes.size(); ++i) {
        same = a.notes[i].time == b.notes[i].time && a.notes[i].lane == b.notes[i].lane && a.notes[i].side == b.notes[i].side &&
               a.countOf(a.notes[i]) == b.countOf(b.notes[i]) && a.notes[i].flags == b.notes[i].flags && a.notes[i].type == b.notes[i].type;
        if (!same)
            std::printf("    writer.ghx: note %zu: %.17g %d/%d x%s f%d t%d against %.17g %d/%d x%s f%d t%d\n", i, a.notes[i].time, a.notes[i].side,
                        a.notes[i].lane, a.countOf(a.notes[i]).grouped().c_str(), a.notes[i].flags, a.notes[i].type, b.notes[i].time,
                        b.notes[i].side, b.notes[i].lane, b.countOf(b.notes[i]).grouped().c_str(), b.notes[i].flags, b.notes[i].type);
    }
    CHECK(same);
    CHECK(b.events.size() == 1 && b.events[0].name == "Hey!" && b.events[0].v2 == "0.6");
    CHECK(b.title == "Bad \xEF\xBF\xBD\xEF\xBF\xBD name");
    // Written again from the .ghx, the same file.
    {
        std::string sg;
        StreamedNotes ng;
        GhxWriteStats st2;
        CHECK(readGhxChart(str(base / "writer.ghx"), sg, ng, err) && writeGhx(str(base / "writer2.ghx"), sg, ng, err, &st2) &&
              st2.notes == st.notes && slurp(base / "writer2.ghx") == slurp(base / "writer.ghx"));
    }
    // Psych 1.0's layout (no "song" around the chart) reads back the same.
    put(base / "root.json",
        "{\"song\":\"Root\",\"bpm\":120,\"speed\":2,\"format\":\"psych_v1\",\"player1\":\"bf\",\"player2\":\"dad\",\"events\":[[500,[[\"Hey!\",\"\",\"\"]]]],"
        "\"notes\":[{\"mustHitSection\":true,\"sectionNotes\":[[0,0,0],[250,5,100,\"Hurt Note\"]]},{\"mustHitSection\":false,\"sectionNotes\":[[2000,1,0]]}]}");
    {
        Chart r1, r2;
        CHECK(convertChartFile(str(base / "root.json"), str(base / "root.ghx")) == 0 && loadChartFile(str(base / "root.json"), "Normal", r1, err) &&
              loadChartFile(str(base / "root.ghx"), "Normal", r2, err) && sameChart(r1, r2, why));
    }
    // Past a billion notes: refused, or each note once when asked (what No
    // Multipliers plays), saying so.
    Chart huge;
    huge.title = "Huge";
    for (int k = 0; k < 4; ++k) {
        Note n;
        n.time = 1000 + 100.0 * k;
        n.lane = uint16_t(k);
        n.side = 1;
        huge.notes.push_back(n);
        huge.setCount(huge.notes.back(), Count(uint64_t(400000000)));
    }
    huge.finalize(120);
    // Past a billion notes writeGhx refuses (writeOwnChart lists them all,
    // below); no writer counts each of them once (2.9.0: no note left out).
    GhxWriteStats hs;
    CHECK(!writeChartAsGhx(str(base / "huge.ghx"), huge, err, &hs) && err.find("1,000,000,000") != std::string::npos &&
          !fs::exists(base / "huge.ghx") && hs.total == Count(uint64_t(1600000000)));
    // AutoChart's mark, kept through the file.
    Chart ac = huge;
    ac.notes.resize(2);
    for (Note& n : ac.notes) ac.setCount(n, Count(1));
    ac.autoCharted = true;
    ac.finalize(120);
    {
        Chart m;
        bool mark = false;
        std::string sk;
        StreamedNotes sn;
        CHECK(writeChartAsGhx(str(base / "ac.ghx"), ac, err) && readGhxChart(str(base / "ac.ghx"), sk, sn, err, &mark) && mark &&
              loadChartFile(str(base / "ac.ghx"), "Normal", m, err) && m.autoCharted && m.notes.size() == 2);
    }
    // No file left half-written.
    CHECK(!fs::exists(base / "writer.ghx.part") && !fs::exists(base / "huge.ghx.part"));
}

// The reader's quick check of plain notes takes exactly what its parser does.
void testNoteShapes() {
    auto ok = [](const std::string& note) {
        try {
            ghx::validate_note_json(note);
            return true;
        } catch (const std::exception&) {
            return false;
        }
    };
    const char* good[] = {"[1,2,3]", " [ 1.5 , 0 , 0 , \"Hurt Note\" ] ", "[1,2,3,true,null,false]", "[1e3,2,-3E-2]", "[-0,0,0]",
                          "[1,2,3,\"\\u00e9\\ud83d\\ude00 \\n\\/\"]", "[1,2,3,\"\xC3\xA9\xF0\x9F\x98\x80\"]",
                          "[1,2,3,{\"a\":1}]", "[1,2,3,[4]]", "[0.25,7,0,\"\",\"x\"]"};
    for (const char* n : good) CHECK(ok(n));
    const char* bad[] = {"[1,2.5,3]", "[1,2E5,3]", "[1,2]", "[\"1\",2,3]", "[1,2,3,]", "[01,2,3]", "[1,2,3,\"\\ud800\"]",
                         "[1,2,3,\"\xC0\x80\"]", "[1,2,3,\"\xED\xA0\x80\"]", "[1,2,3,tru]", "[1,2,3] x", "[1,2,3,{\"a\":1,\"a\":2}]",
                         "[1,2,1e]", "[1,2,3,\"a\x01\"]", "[1,2,3,\"\\q\"]", "[1,2,-]", "[1,2,3", "{\"a\":[1,2,3]}", "[1,true,3]",
                         "[1,2,3,\"\\u12\"]", "[1,2,3,\"\xF4\x90\x80\x80\"]", "[.5,1,0]", "[1,2,3,nul]"};
    for (const char* n : bad) CHECK(!ok(n));
    CHECK(!ok(std::string("[1,2,3,\"a\0b\"]", 13)));
}

// SHA-256 (every .ghx block is checked with it) with the processor's own
// instructions where it has them, as the portable code gives it.
void testSha256() {
    auto hex = [](const std::string& m) {
        gh::Sha256 h;
        h.update(m.data(), m.size());
        return h.finishHex();
    };
    CHECK(hex("abc") == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    CHECK(hex("") == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    CHECK(hex("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq") ==
          "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
    CHECK(hex(std::string(1000000, 'a')) == "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
    uint32_t x = 12345;
    auto next = [&] {
        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;
        return x;
    };
    bool same = true;
    for (int t = 0; t < 400 && same; ++t) {
        const size_t n = t < 200 ? size_t(t) : next() % 20000;
        std::string m(n, '\0');
        for (char& c : m) c = char(next());
        uint8_t ref[32];
        gh::sha256Portable(m.data(), n, ref);
        gh::Sha256 h;
        for (size_t at = 0; at < n;) {
            const size_t k = std::min<size_t>(n - at, 1 + next() % 200);
            h.update(m.data() + at, k);
            at += k;
        }
        const auto d = h.finish();
        same = std::memcmp(d.data(), ref, 32) == 0;
    }
    CHECK(same);
    std::printf("  SHA-256: %s\n", gh::sha256Accelerated() ? "the processor's instructions" : "portable");
}

// Issue #120: the game's own chart is a .ghx while a .ghx lists it, else
// the old .ghc beside it, every note counted; and a .ghx of spam - a great
// many records stacking into few notes - comes back from the chart cache.
void testOwnChartAndCache(const fs::path& base) {
    std::string err;
    // The total of stacked notes: stack bytes, and counts past them.
    {
        StreamedNotes sn;
        StreamedNotesBuilder b(sn);
        b.beginArray();
        b.add(100, 0, 0, "");
        b.add(100.2, 0, 0, "");  // stacked on the first
        b.addCount(200, 1, 0, "", Count(300));                     // past a stack byte: one of `big`
        b.addCount(300, 2, 0, "", Count::allOnes(100));            // 2^100 - 1
        b.addCount(400, 3, 0, "", Count(7));
        b.finish();
        CHECK(sn.notes.size() == 4 && sn.big.size() == 2);
        Count each;
        for (size_t i = 0; i < sn.notes.size(); ++i) each += sn.countAt(i);
        CHECK(streamedTotal(sn) == each && each == Count::allOnes(100) + Count(309));
    }
    // A chart of a few notes, and the same counting four billion (stacks of a billion each).
    Chart small;
    small.title = "Own";
    small.tempo.push_back({0, 120, 0});
    for (int k = 0; k < 4; ++k) {
        Note n;
        n.time = 1000 + 250.0 * k;
        n.lane = uint16_t(k);
        n.side = 1;
        small.notes.push_back(n);
    }
    small.finalize(120);
    Chart big = small;
    for (Note& n : big.notes) big.setCount(n, Count(uint64_t(1000000000)));
    big.finalize(120);
    {
        std::string saved;
        GhxWriteStats st;
        CHECK(writeChartAsOwn(str(base / "own-small.ghx"), small, saved, err, &st) && saved == str(base / "own-small.ghx") &&
              !st.asGhc && st.total == Count(4) && fs::exists(base / "own-small.ghx"));
        // Past a billion notes: every one listed all the same (issue #124),
        // revision 3 - each block of a long run a frame of about a hundred
        // bytes, the same frame block after block.
        CHECK(writeChartAsOwn(str(base / "own-big.ghx"), big, saved, err, &st) && saved == str(base / "own-big.ghx") && !st.asGhc &&
              st.listed && st.notes == 4000000000ull && st.total == Count(uint64_t(4000000000ull)) && st.bytes == fileSize(saved) &&
              st.bytes < 16000000 && !fs::exists(base / "own-big.ghc"));
        {
            ghx::Reader r(base / "own-big.ghx");
            CHECK(r.revision() == 3 && r.declared_notes() == 4000000000ull && r.blocks() > 4096 && r.blocks() == st.blocks);
        }
        Chart back;
        CHECK(loadChartFile(saved, "Normal", back, err) && back.notes.size() == 4 && back.playerNotes == Count(uint64_t(4000000000ull)) &&
              !back.compressedSpam && back.countOf(back.notes[3]) == Count(uint64_t(1000000000)));
        // The .ghc asked for (Save as .ghc, issue #122): every note listed
        // too (2.9.0: no file the game writes keeps notes counting for
        // more) - four billion of them in about twenty megabytes (a block of
        // one note's notes the same as the one before it is packed once, at
        // what deflate packs it to), read back as the four stacks they are.
        {
            GhxWriteStats gst;
            CHECK(writeChartAsOwnGhc(str(base / "asked.ghc"), big, err, &gst) && gst.asGhc && gst.total == Count(uint64_t(4000000000ull)) &&
                  gst.notes == 4000000000ull && gst.bytes == fileSize(str(base / "asked.ghc")) && gst.bytes < 24000000);
            Chart askedBack;
            CHECK(loadChartFile(str(base / "asked.ghc"), "Normal", askedBack, err) && askedBack.playerNotes == big.playerNotes &&
                  askedBack.notes.size() == 4 && !askedBack.compressedSpam &&
                  askedBack.countOf(askedBack.notes[2]) == Count(uint64_t(1000000000)));
            CHECK(writeChartAsOwnGhc(str(base / "asked-small.ghc"), small, err, &gst) && gst.total == Count(4) && gst.notes == 4);
            // Compressed spam (notes worth three): listed, each a note.
            Chart spamSmall = small;
            for (Note& n : spamSmall.notes) spamSmall.setCount(n, Count(3));
            spamSmall.compressedSpam = true;
            CHECK(writeChartAsOwnGhc(str(base / "spam-small.ghc"), spamSmall, err, &gst) && gst.notes == 12);
            std::string sk;
            StreamedNotes sn;
            CHECK(readBinaryChart(str(base / "spam-small.ghc"), sk, sn, err) && sn.rawCount == 12 && sn.notes.size() == 4 &&
                  !sn.compressedSpam && sn.big.empty());
            Chart ss;
            CHECK(loadChartFile(str(base / "spam-small.ghc"), "Normal", ss, err) && ss.playerNotes == Count(12) && !ss.compressedSpam);
        }
        // A chart of compressed spam (iutk .bin counts) past a billion: each
        // writer lists its notes.
        Chart spam = big;
        spam.compressedSpam = true;
        CHECK(writeChartAsGhc(str(base / "spam.ghc"), spam, err) && fs::exists(base / "spam.ghc"));
        CHECK(writeChartAsOwn(str(base / "spam.ghx"), spam, saved, err, &st) && st.listed && saved == str(base / "spam.ghx"));
        // More than any .ghx lists (2^64 notes), or more than the disk holds
        // listed: nothing is written (never a file of notes counting for
        // more), and why.
        Chart vast = small;
        Count c64;
        CHECK(Count::parseExpr("2^64", c64));
        vast.setCount(vast.notes[0], c64);
        vast.finalize(120);
        CHECK(!writeChartAsOwn(str(base / "vast.ghx"), vast, saved, err, &st) && st.tooBig && !st.asGhc &&
              st.whyTooBig.find("2^64") != std::string::npos && !fs::exists(base / "vast.ghx") && !fs::exists(base / "vast.ghc"));
        Chart wide = small;
        wide.setCount(wide.notes[0], Count(uint64_t(1) << 62));
        wide.finalize(120);
        CHECK(!writeChartAsOwn(str(base / "wide.ghx"), wide, saved, err, &st) && st.tooBig && !st.asGhc &&
              st.whyTooBig.find("would take about") != std::string::npos && st.estimate > 1000000000000000ull &&
              !fs::exists(base / "wide.ghx") && !fs::exists(base / "wide.ghc"));
        // The formats of before past what they list: refused, nothing written.
        CHECK(!writeChartAsOwnGhc(str(base / "wide.ghc"), wide, err) && err.find(".ghx lists any number") != std::string::npos &&
              !fs::exists(base / "wide.ghc") && !fs::exists(base / "wide.ghc.part"));
    }
    // The cache: a .ghx of 3,000,000 records (1,000 notes a lane each
    // millisecond for 0.75 s) stacked into 12,000 notes - kept once read,
    // here at once (the game: when reading took a tenth of a second).
    {
        MaxNotesSpec sp;
        sp.fromMs = 1000;
        sp.toMs = 1749;
        sp.total = Count(uint64_t(3000000));
        Chart m;
        CHECK(makeMaxNotesChart(sp, m, err) && writeChartAsGhx(str(base / "spam-cells.ghx"), m, err));
        const fs::path dir = base / "cache";
        const std::string was = chartCacheDir();
        setChartCacheDir(str(dir));
        setGhxCacheThreshold(0);
        auto cacheFiles = [&] {
            size_t n = 0;
            std::error_code ec;
            for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) n += it->path().extension() == ".ghcc";
            return n;
        };
        Chart a, b;
        CHECK(loadChartFile(str(base / "spam-cells.ghx"), "Normal", a, err) && a.playerNotes == Count(uint64_t(3000000)) &&
              cacheFiles() == 1);
        // The second load reads the cache, not the file: a .ghx damaged in
        // place (its size and time kept) still loads - from the cache.
        {
            const fs::path f = base / "spam-cells.ghx";
            const auto when = fs::last_write_time(f);
            std::fstream io(f, std::ios::in | std::ios::out | std::ios::binary);
            io.seekp(std::streamoff(fs::file_size(f) / 2));
            io.put('\x5A');
            io.close();
            fs::last_write_time(f, when);
            std::string sk;
            StreamedNotes direct;
            CHECK(!readGhxChart(str(f), sk, direct, err));  // the .ghx itself: its checksums say no
        }
        CHECK(loadChartFile(str(base / "spam-cells.ghx"), "Normal", b, err) && b.playerNotes == a.playerNotes &&
              b.notes.size() == a.notes.size() && b.lengthMs == a.lengthMs && !b.autoCharted);
        bool same = a.notes.size() == b.notes.size();
        for (size_t i = 0; same && i < a.notes.size(); ++i)
            same = a.notes[i].time == b.notes[i].time && a.notes[i].lane == b.notes[i].lane && a.countOf(a.notes[i]) == b.countOf(b.notes[i]);
        CHECK(same);
        // Changed (a new time): read from the file again - damaged, refused.
        fs::last_write_time(base / "spam-cells.ghx", fs::last_write_time(base / "spam-cells.ghx") + std::chrono::seconds(5));
        Chart c;
        CHECK(!loadChartFile(str(base / "spam-cells.ghx"), "Normal", c, err));
        // AutoChart's mark comes back from the cache.
        Chart ac = m;
        ac.autoCharted = true;
        CHECK(writeChartAsGhx(str(base / "ac-cells.ghx"), ac, err));
        Chart ac1, ac2;
        CHECK(loadChartFile(str(base / "ac-cells.ghx"), "Normal", ac1, err) && ac1.autoCharted && cacheFiles() == 2 &&
              loadChartFile(str(base / "ac-cells.ghx"), "Normal", ac2, err) && ac2.autoCharted && ac2.playerNotes == ac1.playerNotes);
        // A .ghx of notes listed apart is not kept: its cache would be as
        // big as the time it saves is small.
        setGhxCacheThreshold(0.1);
        Chart d;
        CHECK(loadChartFile(str(base / "own-small.ghx"), "Normal", d, err) && cacheFiles() == 2);
        setChartCacheDir(was);
    }
}


// Issue #124: past a billion notes (here past a lowered limit) every note is
// listed all the same - notes apart, short runs, long runs (codec 35 blocks:
// a lead, then full blocks, the same frame again and again), holds, notes of
// a type - in revision 3: read by GHX's own reader record by record, and by
// the game run by run (each run one note counting all of it), damage caught,
// the cache keeping the notes that count more than a stack byte.
void testListed(const fs::path& base) {
    std::string err;
    setGhxListedPast(1000);
    Chart mix;
    mix.title = "Mix";
    mix.tempo.push_back({0, 120, 0});
    mix.noteTypes.push_back("Hurt Note");
    for (int k = 0; k < 3000; ++k) {
        Note n;
        n.time = 1000 + 37.5 * k;
        n.lane = uint16_t(k % 4);
        n.side = uint8_t((k / 4) % 2);
        if (k % 7 == 0) n.length = 120;
        if (k % 11 == 0) n.type = 1;
        mix.notes.push_back(n);
        // (After the last long run, notes apart: a block of codec 1 or 4.)
        const uint64_t c = k > 2500 ? 1 : k % 97 == 0 || k == 2500 ? 150000 : k % 13 == 0 ? 300 : k < 600 ? 4 : 1;
        mix.setCount(mix.notes.back(), Count(c));
    }
    mix.finalize(120);
    const Count total = mix.playerNotes + mix.opponentNotes;
    std::string saved;
    GhxWriteStats st;
    CHECK(writeChartAsOwn(str(base / "mix.ghx"), mix, saved, err, &st) && saved == str(base / "mix.ghx") && st.listed && !st.asGhc &&
          Count(st.notes) == total && st.bytes == fileSize(saved));
    if (!st.listed) std::printf("    mix.ghx: %s\n", err.c_str());
    uint64_t blockEnd = 0;
    {
        ghx::Reader r(base / "mix.ghx");
        unsigned codecs = 0;
        for (size_t i = 0; i < r.blocks(); ++i) codecs |= 1u << (r.block_header(i).codec == 35 ? 5 : r.block_header(i).codec);
        blockEnd = r.block_end();
        CHECK(r.revision() == 3 && Count(r.declared_notes()) == total && r.visit_all(nullptr, UINT64_MAX) == r.declared_notes() &&
              (codecs & 1u << 5) && (codecs & (1u << 1 | 1u << 4)));
    }
    auto sameAs = [&](const Chart& b) {
        bool same = b.notes.size() == mix.notes.size() && b.playerNotes == mix.playerNotes && b.opponentNotes == mix.opponentNotes &&
                    !b.compressedSpam;
        for (size_t i = 0; same && i < mix.notes.size(); ++i) {
            const Note &x = mix.notes[i], &y = b.notes[i];
            same = x.time == y.time && x.lane == y.lane && x.side == y.side && x.length == y.length && mix.countOf(x) == b.countOf(y) &&
                   mix.noteTypes[x.type] == b.noteTypes[y.type];
            if (!same) std::printf("    mix.ghx: note %zu differs\n", i);
        }
        return same;
    };
    Chart back;
    CHECK(loadChartFile(saved, "Normal", back, err) && sameAs(back));
    // Written again from what was read: the same file.
    {
        std::string sk;
        StreamedNotes sn;
        std::string again;
        CHECK(readGhxChart(saved, sk, sn, err) && writeOwnChart(str(base / "mix2.ghx"), sk, sn, again, err, &st) &&
              slurp(base / "mix2.ghx") == slurp(base / "mix.ghx"));
    }
    // Damage anywhere is caught: in a block, the last block, a page.
    const std::string good = slurp(base / "mix.ghx");
    for (const uint64_t at : {uint64_t(good.size() / 3), uint64_t(good.size() / 2), blockEnd - 1, blockEnd + 1}) {
        std::string bad = good;
        bad[size_t(at)] = char(bad[size_t(at)] ^ 0x5A);
        put(base / "bad.ghx", bad);
        std::string sk;
        StreamedNotes sn;
        const bool read = readGhxChart(str(base / "bad.ghx"), sk, sn, err);
        if (read) std::printf("    mix.ghx damaged at %llu of %zu: read\n", (unsigned long long)at, good.size());
        CHECK(!read);
    }
    // The cache keeps it, counts and all: damaged in place, it still loads.
    {
        const fs::path dir = base / "listed-cache";
        const std::string was = chartCacheDir();
        setChartCacheDir(str(dir));
        setGhxCacheThreshold(0);
        Chart a, b;
        CHECK(loadChartFile(saved, "Normal", a, err) && sameAs(a));
        const auto when = fs::last_write_time(base / "mix.ghx");
        {
            std::fstream io(base / "mix.ghx", std::ios::in | std::ios::out | std::ios::binary);
            io.seekp(std::streamoff(good.size() / 2));
            io.put(char(good[good.size() / 2] ^ 0x5A));
        }
        fs::last_write_time(base / "mix.ghx", when);
        CHECK(loadChartFile(saved, "Normal", b, err) && sameAs(b));
        setGhxCacheThreshold(0.1);
        setChartCacheDir(was);
    }
    // What will be made, how far a write is, and a stop: no file made, the
    // one there kept as it was.
    {
        std::string sk, out;
        StreamedNotes sn;
        CHECK(readGhxChart(str(base / "mix2.ghx"), sk, sn, err));
        const OwnChartPlan plan = planOwnChart(str(base / "p.ghx"), sn);
        GhxProgress prog;
        setGhxProgress(&prog);
        const bool wrote = writeOwnChart(str(base / "p.ghx"), sk, sn, out, err, &st);
        setGhxProgress(nullptr);
        CHECK(plan.pastBillion && !plan.tooBig && plan.total == total && plan.blockTarget == (1u << 20) && wrote &&
              prog.total.load() == total.sat64() && prog.written.load() == total.sat64() && prog.fraction() == 1.0 &&
              plan.estimate > st.bytes / 2 && plan.estimate < st.bytes * 2);
        if (!(plan.estimate > st.bytes / 2 && plan.estimate < st.bytes * 2))
            std::printf("    estimate %llu for %llu bytes\n", (unsigned long long)plan.estimate, (unsigned long long)st.bytes);
        GhxProgress stop;
        stop.cancel = true;
        setGhxProgress(&stop);
        const std::string before = slurp(base / "p.ghx");
        const bool stopped = !writeOwnChart(str(base / "p.ghx"), sk, sn, out, err, &st) && err == kGhxStopped;
        setGhxProgress(nullptr);
        CHECK(stopped && slurp(base / "p.ghx") == before && !fs::exists(base / "p.ghx.part"));
        Chart small;
        small.tempo.push_back({0, 120, 0});
        small.notes.push_back(Note{});
        small.finalize(120);
        std::string j;
        StreamedNotes one;
        CHECK(chartAsStreamed(small, j, one, err, true) && !planOwnChart(str(base / "q.ghx"), one).pastBillion);
    }
    setGhxListedPast(0);
    CHECK(ghxListedPast() == kGhxMaxNotes);
}
}  // namespace

void runGhxTests() {
    const fs::path base = fs::temp_directory_path() / "gh_ghx_tests";
    fs::remove_all(base);
    fs::create_directories(base);
    testNoteShapes();
    testSha256();
    testReferenceFiles(base);
    testWriter(base);
    testOwnChartAndCache(base);
    testListed(base);
    fs::remove_all(base);
}
