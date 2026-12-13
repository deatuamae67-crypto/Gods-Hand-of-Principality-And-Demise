// Pulseforge Rewrite. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

// The game's own chart format, .ghx (issue #114): the files the GHX
// repository's own packers make - every revision and kind - read as the JSON
// they came from; the game's writer makes files that read back the same, one
// record a note; damaged files are turned away; the old formats become .ghx.

#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "chart.hpp"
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
    CHECK(wrote && st.notes == 22 && nj.rawCount == 21 && st.blocks == 1 && st.bytes == fs::file_size(base / "engine.ghx") && !st.countedOnce);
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
    CHECK(!writeChartAsGhx(str(base / "huge.ghx"), huge, err) && err.find("1,000,000,000") != std::string::npos &&
          !fs::exists(base / "huge.ghx"));
    GhxWriteStats hs;
    CHECK(writeChartAsGhx(str(base / "huge.ghx"), huge, err, &hs, true) && hs.countedOnce && hs.notes == 4 &&
          hs.total == Count(uint64_t(1600000000)));
    {
        Chart h;
        CHECK(loadChartFile(str(base / "huge.ghx"), "Normal", h, err) && h.notes.size() == 4 && h.playerNotes == Count(4));
    }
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

}  // namespace

void runGhxTests() {
    const fs::path base = fs::temp_directory_path() / "gh_ghx_tests";
    fs::remove_all(base);
    fs::create_directories(base);
    testNoteShapes();
    testSha256();
    testReferenceFiles(base);
    testWriter(base);
    fs::remove_all(base);
}
