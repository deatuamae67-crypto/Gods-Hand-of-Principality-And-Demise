#include <fstream>
// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

// Headless tests for the engine core: JSON, chart import, gameplay rules and
// the procedural composer. Run: gh_tests [--audio] [--wav <dir>]
// Also: --chart <files...> (benchmark), --psych-corpus <dir> (mod content check).
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cmath>
#include <cfloat>
#include <climits>
#include <cstdio>
#include <charconv>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <limits>
#include <string>
#include <thread>
#if !defined(_WIN32)
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#endif

#include "zstd.h"
#include "hud_text.hpp"
#include "ghx_chart.hpp"
#include "ghx_split.hpp"
#include "chart.hpp"
#include "chart_binary.hpp"
#include "chart_stream.hpp"
#include "count_charts.hpp"
#include "discord_rpc.hpp"
#include "common.hpp"
#include "composer.hpp"
#include "json.hpp"
#include "keys.hpp"
#include "note_colors.hpp"
#include "colorblind.hpp"
#include "session.hpp"
#include "spectrum.hpp"
#include "miniz.h"

using namespace gh;

int g_fail = 0, g_pass = 0;
void runPsychTests();
void runScanTests();
bool runScanTest(const char* name);
void runUpdateTests();
void runVfsTests();
#ifdef GH_AUDIO_TESTS
void runAudioTests();
#endif
int printFlp(int argc, char** argv, int first);
void runExtraTests(bool audio);
void runRasterTests(bool timings);
void runPacerTests();
void runEditorTests();
void runMediaTests();
void runGhxTests();
void runMpTests();
int runPsychCorpus(const char* dir);
#define CHECK(cond)                                                              \
    do {                                                                         \
        if (cond) ++g_pass;                                                      \
        else { ++g_fail; std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } \
    } while (0)

static bool near(double a, double b, double eps = 1e-6) { return std::fabs(a - b) <= eps; }

// json::generalNumber, the text of to_chars(general) where the standard
// library has no floating-point to_chars: the same as to_chars here.
static void testGeneralNumber() {
#ifdef __cpp_lib_to_chars
    uint64_t x = 0x9E3779B97F4A7C15ull;
    int differ = 0;
    auto one = [&](double d) {
        if (!std::isfinite(d)) return;
        char b[64];
        const auto r = std::to_chars(b, b + sizeof b, d, std::chars_format::general);
        if (json::generalNumber(d) != std::string(b, r.ptr)) ++differ;
    };
    for (double d : {0.0, -0.0, 0.1, 1e-7, 1e-4, 9.999999999999999e-5, 100.0, 1000.5, 37.5, 123456.0, 999999.5, 1234567.0,
                     1e15, 1e16, 1e21, 1e22, 1e100, 5e-324, 2.2250738585072014e-308, 1.7976931348623157e308})
        one(d);
    for (int i = 0; i < 200000; ++i) {
        x ^= x << 13, x ^= x >> 7, x ^= x << 17;
        double d;
        std::memcpy(&d, &x, sizeof d);
        one(d);
        one(double(x % 100000000) / double(1 + (x >> 40) % 1000));
        one(double(int64_t(x % 2000001) - 1000000) * 0.125);
    }
    CHECK(differ == 0);
#endif
}

static void testJson() {
    testGeneralNumber();
    json::Document d;
    CHECK(d.parse(R"({"a": [1, 2.5, -3e2], "s": "x\"yé", "t": true, "n": null, "o": {"k": false},})"));
    const json::Value& r = d.root();
    const json::Value* a = d.get(r, "a");
    CHECK(a && d.size(*a) == 3);
    CHECK(a && near(d.at(*a, 1).num, 2.5) && near(d.at(*a, 2).num, -300));
    CHECK(d.str(*d.get(r, "s")) == "x\"y\xC3\xA9");
    CHECK(json::Document::boolean(d.get(r, "t"), false));
    CHECK(d.get(r, "n") && d.get(r, "n")->type == json::Type::Null);
    CHECK(!json::Document::boolean(d.get(*d.get(r, "o"), "k"), true));
    std::string err;
    CHECK(!d.parse("{\"a\": [1, 2", &err) && !err.empty());
}

static const char* kLegacy = R"({"song": {
  "song": "Test Song", "bpm": 120, "speed": 2.2, "player1": "bf", "player2": "dad",
  "notes": [
    {"mustHitSection": true, "lengthInSteps": 16, "sectionNotes": [[0, 0, 0], [500, 5, 0], [600, 1, 400], [700, -1, 0, "event"]]},
    {"mustHitSection": false, "sectionBeats": 4, "changeBPM": true, "bpm": 60, "sectionNotes": [[2000, 2, 0], [2100, 6, 50, "Hurt Note"]]}
  ]}})";

static void testLegacyChart() {
    Chart c;
    std::string err;
    CHECK(parseChart(kLegacy, "Hard", c, err));
    CHECK(c.title == "Test Song");
    CHECK(c.keys == 4);
    CHECK(c.notes.size() == 5);
    // Section 1 mustHit: lanes 0-3 are the player.
    CHECK(c.notes[0].side == 1 && c.notes[0].lane == 0);
    CHECK(c.notes[1].side == 0 && c.notes[1].lane == 1);   // 5 -> opponent lane 1
    CHECK(c.notes[2].side == 1 && near(c.notes[2].length, 400));
    // Section 2 not mustHit: lane 2 is the opponent, lane 6 the player.
    CHECK(c.notes[3].side == 0 && c.notes[3].lane == 2);
    CHECK(c.notes[4].side == 1 && c.notes[4].lane == 2 && c.notes[4].kind == kMine);
    CHECK(near(c.notes[4].length, 0));  // 50 ms < one step at 60 bpm
    CHECK(c.tempo.size() == 2 && near(c.tempo[1].timeMs, 2000) && near(c.tempo[1].bpm, 60));
    CHECK(near(c.beatAt(2000), 4.0) && near(c.beatAt(3000), 5.0));
    CHECK(near(c.msAtBeat(5.0), 3000));
    CHECK(c.focusAt(100) == 1 && c.focusAt(2500) == 0);
}

// The song's clocks past 2^53 (issue #251: spam at 10^24 BPM): the far
// clock goes on by one a beat after the spam, at the song's 505 BPM.
static void testFarClock() {
    CHECK(foldWhole(0.0) == 0 && foldWhole(3.0) == 3 && foldWhole(-1.0) == kFarClockMask &&
          foldWhole(std::ldexp(1.0, 60)) == 0 && foldWhole(std::ldexp(1.0, 61) + 1024.0) == 1024 &&
          foldWhole(1e24) == 850842700583272448ull && foldWhole(std::ldexp(1.0, 300)) == 0);
    Chart c;
    const double crochet = 60000.0 / 505.0;
    c.tempo = {{0, 505, 0}, {1000, 1e24, 1000 * 505 / 60000.0}, {2000, 505, 0}};
    c.tempo[2].beat = c.tempo[1].beat + 1000 * 1e24 / 60000.0;
    // Below 2^53: the floor of beatAt, as ever.
    for (const double ms : {-500.0, 0.0, 500.0, 999.0})
        CHECK(c.clockAt(ms, 1.0) == int64_t(std::floor(c.beatAt(ms))) && c.clockAt(ms, 4.0) == int64_t(std::floor(c.beatAt(ms) * 4.0)));
    CHECK(c.clockAt(1500, 1.0) >= kFarClock && c.clockAt(1500, 4.0) >= kFarClock);
    // After the spam, one a beat (four steps a beat), though beatAt stays put.
    int64_t beat = c.clockAt(2000 + 0.375 * crochet, 1.0), step = c.clockAt(2000 + 0.375 * crochet, 4.0);  // mid-step
    CHECK(beat >= kFarClock && step >= kFarClock && c.beatAt(2000 + 5 * crochet) == c.beatAt(2000 + 0.375 * crochet));
    for (int k = 1; k <= 40; ++k) {
        const double ms = 2000 + (k + 0.375) * crochet;
        const int64_t b = c.clockAt(ms, 1.0), s = c.clockAt(ms, 4.0);
        CHECK(b == kFarClock + int64_t((uint64_t(beat - kFarClock) + 1) & kFarClockMask));
        CHECK(s == kFarClock + int64_t((uint64_t(step - kFarClock) + 4) & kFarClockMask));
        CHECK(clockFirstTick(beat, b, 4) == b && clockMod(b, 4) == double(uint64_t(b - kFarClock) % 4));
        CHECK(clockLastStepOfBeat(clockPrev(b)) == clockPrev(c.clockAt(2000 + k * crochet + 1e-6, 4.0)));
        beat = b;
        step = s;
    }
    // In the spam, past 2^53 beats since its tempo change: the clocks go up
    // every frame (60 a second), by more than the 4 beats and 9 steps a frame
    // gives, never round - also from 2^112 beats on (10^97 and 10^305 BPM),
    // where the beats modulo 2^60 stay 0.
    for (const double bpm : {1e24, 1e97, 1e305}) {
        int64_t lastB = songClock(8, beatsIn(1000, bpm), 1), lastS = songClock(8, beatsIn(1000, bpm), 4);
        for (int f = 1; f <= 600; ++f) {
            const double local = beatsIn(1000 + f * 1000.0 / 60.0, bpm);
            const int64_t b = songClock(8, local, 1), s = songClock(8, local, 4);
            CHECK(b >= kFarClock && s >= kFarClock && b - lastB >= 4 && s - lastS >= 9);
            CHECK(clockFirstTick(lastB, b, 4) == b - 3 && clockFirstTick(lastS, s, 9) == s - 8);
            lastB = b;
            lastS = s;
        }
    }
    CHECK(farLocal(0.0) == 0 && farLocal(12.5) == 12 && farLocal(9007199254740991.0) == 9007199254740991ull &&
          farLocal(9007199254740992.0) > 9007199254740991ull && farLocal(std::numeric_limits<double>::max()) <= kFarClockMask &&
          farLocal(std::nextafter(std::ldexp(1.0, 200), 0.0)) < farLocal(std::ldexp(1.0, 200)));
    // From the plain clock onto the far one: the latest ticks, all far.
    CHECK(clockFirstTick(400, kFarClock + 2, 4) == kFarClock && clockFirstTick(kFarClock + 9, kFarClock + 3, 4) == kFarClock + 10);
    CHECK(clockPrev(kFarClock) == kFarClock + int64_t(kFarClockMask) && clockPrev(7) == 6);
    CHECK(clockLastStepOfBeat(5) == 23 && clockLastStepOfBeat(int64_t(1) << 52) >= kFarClock);
    CHECK(songClock(-1e30, 0, 1) == -int64_t(kClockIndexLimit) && songClock(std::nan(""), 0, 4) == -int64_t(kClockIndexLimit));
    CHECK(songClock(1e308, 1e308, 4) == kFarClock && clockShown(kFarClock + 3, 1.5e23) == 1.5e23 && clockShown(12, 99) == 12);
    CHECK(clockIndexHeld(1e30) == int64_t(kClockIndexLimit) && clockIndexHeld(-1e30) == -int64_t(kClockIndexLimit) &&
          clockIndexHeld(std::nan("")) == 0 && clockIndexHeld(12.5) == 12);
    CHECK(clockMod(10, 4) == 2 && clockMod(kFarClock + 6, 4) == 2 && clockMod(kFarClock + 7, 2.5) == std::fmod(7.0, 2.5));
    // Tempos past 10^303 BPM for seconds: beats the other way round, only
    // where dt * bpm passes a double's range (the same bits below it).
    for (const double dt : {0.0, 1.5, 475.2475247524752, 45623.762376237624, -12.25})
        for (const double bpm : {100.0, 505.0, 1e12, 1e24, 1e97})
            CHECK(beatsIn(dt, bpm) == dt * bpm / 60000.0 && msIn(dt, bpm) == dt * 60000.0 / bpm);
    CHECK(beatsIn(45623.762376237624, 1e305) == 45623.762376237624 / 60000.0 * 1e305 && std::isfinite(beatsIn(45623.76, 1e305)));
    CHECK(std::isfinite(msIn(7.6e304, 1e305)) && std::fabs(msIn(7.6e304, 1e305) - 45600.0) < 1e-6);
    CHECK(std::isinf(beatsIn(1e300, 1e300)) && std::isnan(beatsIn(std::nan(""), 505)));
    Chart m;  // Abode of the Dead's Max: 96 sections at 10^305 BPM, then 505 again
    m.tempo = {{0, 505, 0}, {60831.68316831683, 1e305, 0}, {106455.44554455446, 505, 0}};
    m.finalize(505);
    CHECK(std::isfinite(m.tempo[2].beat) && m.tempo[2].beat > 7e304 && std::isfinite(m.beatAt(100000)) && std::isfinite(m.beatAt(200000)));
    CHECK(std::fabs(m.msAtBeat(m.beatAt(80000)) - 80000) < 1e-3 && m.beatAt(1000) == 1000 * 505 / 60000.0);  // in the spam: there and back
    int64_t last = m.clockAt(106455.44554455446 + 0.375 * crochet, 1.0);
    for (int k = 1; k <= 8; ++k) {  // back at 505 BPM: one a beat again
        const int64_t b = m.clockAt(106455.44554455446 + (k + 0.375) * crochet, 1.0);
        CHECK(b >= kFarClock && b == kFarClock + int64_t((uint64_t(last - kFarClock) + 1) & kFarClockMask));
        last = b;
    }
}

static void testPsychV1AndExtraKeys() {
    const char* v1 = R"({"song": {"song": "V1", "bpm": 100, "speed": 1, "format": "psych_v1",
      "notes": [{"mustHitSection": false, "sectionNotes": [[0, 1, 0], [10, 6, 0]]}]}})";
    Chart c;
    std::string err;
    CHECK(parseChart(v1, "Normal", c, err));
    CHECK(c.notes.size() == 2);
    CHECK(c.notes[0].side == 1 && c.notes[0].lane == 1);  // v1: 0-3 always player
    CHECK(c.notes[1].side == 0 && c.notes[1].lane == 2);

    const char* nine = R"({"song": {"song": "9K", "bpm": 150, "speed": 3, "mania": 8,
      "notes": [{"mustHitSection": true, "sectionNotes": [[0, 0, 0], [5, 8, 0], [10, 17, 0], [15, 9, 0]]}]}})";
    CHECK(parseChart(nine, "Hard", c, err));
    CHECK(c.keys == 9);
    CHECK(c.notes.size() == 4 && c.playerNotes == 2 && c.opponentNotes == 2);

    // No key count in the file: 4 keys like Psych and JS Engine, whatever
    // values the notes use (lane = value % 4, 4 and up is the other side).
    const char* noCount = R"({"song": {"song": "Eons", "bpm": 150, "speed": 3,
      "notes": [{"mustHitSection": true, "sectionNotes": [[0, 0, 0], [5, 8, 0], [10, 17, 0], [15, 9, 0]]}]}})";
    CHECK(parseChart(noCount, "Hard", c, err));
    CHECK(c.keys == 4);
    CHECK(c.notes.size() == 4 && c.playerNotes == 1 && c.opponentNotes == 3);
    CHECK(c.notes[2].side == 0 && c.notes[2].lane == 1);  // 17 -> opponent lane 1

    // "mania": 3 is 9 keys in Kade forks and 4 keys in Psych Extra Keys: the notes decide.
    std::string kade = R"({"song": {"song": "K", "bpm": 150, "mania": 3, "notes": [{"mustHitSection": true, "sectionNotes": [)";
    std::string ek = kade;
    for (int i = 0; i < 40; ++i) {
        kade += (i ? "," : "") + std::string("[") + std::to_string(i * 10) + "," + std::to_string(i % 18) + ",0]";
        ek += (i ? "," : "") + std::string("[") + std::to_string(i * 10) + "," + std::to_string(i % 8) + ",0]";
    }
    kade += "]}]}}";
    ek += "]}]}}";
    CHECK(parseChart(kade, "Hard", c, err) && c.keys == 9);
    CHECK(parseChart(ek, "Hard", c, err) && c.keys == 4);

    // Shaggy-style multi-key numbers mania 0-8 as 4, 6, 9, 5, 7, 8, 1, 2, 3 keys.
    // Notes mostly on the section's own side: every lane of a side in use
    // (0-4 with mania 3, 0-7 with mania 5) says 5 and 8 keys, not Extra Keys' 4 and 6.
    auto chartWith = [](int mania, const std::vector<int>& lanes) {
        std::string j = R"({"song": {"song": "M", "bpm": 150, "mania": )" + std::to_string(mania) +
                        R"(, "notes": [{"mustHitSection": true, "sectionNotes": [)";
        for (size_t i = 0; i < lanes.size(); ++i)
            j += (i ? "," : "") + std::string("[") + std::to_string(i * 10) + "," + std::to_string(lanes[i]) + ",0]";
        return j + "]}]}}";
    };
    std::vector<int> five, eight, six;
    for (int i = 0; i < 50; ++i) {
        five.push_back(i % 5);
        eight.push_back(i % 8);
        six.push_back(i % 12);
    }
    eight.push_back(14);  // a stray note on the other side
    CHECK(parseChart(chartWith(3, five), "Hard", c, err) && c.keys == 5);
    CHECK(parseChart(chartWith(5, eight), "Hard", c, err) && c.keys == 8);
    CHECK(parseChart(chartWith(5, six), "Hard", c, err) && c.keys == 6);  // Extra Keys 6K, both sides

    // "options": {"mania": 3} (Andromeda / Dave & Bambi forks) is 9 keys only
    // when the notes use 9 lanes: Eons keeps it with notes on lanes 0-3 only and
    // plays with 4 keys in Psych and JS Engine.
    auto optionsChart = [](const std::vector<int>& lanes) {
        std::string j = R"({"song": {"song": "O", "bpm": 150, "notes": [{"mustHitSection": true, "sectionNotes": [)";
        for (size_t i = 0; i < lanes.size(); ++i)
            j += (i ? "," : "") + std::string("[") + std::to_string(i * 10) + "," + std::to_string(lanes[i]) + ",0]";
        return j + R"(]}], "options": {"mania": 3, "crits": false, "allowBot": true}}})";
    };
    std::vector<int> eons, both, dnb9;
    for (int i = 0; i < 60; ++i) {
        eons.push_back(i % 4);
        both.push_back(i % 8);
        dnb9.push_back(i % 18);
    }
    CHECK(parseChart(optionsChart(eons), "Hard", c, err) && c.keys == 4);
    CHECK(c.playerNotes == 60 && c.opponentNotes == 0);
    CHECK(parseChart(optionsChart(both), "Hard", c, err) && c.keys == 4);
    CHECK(parseChart(optionsChart(dnb9), "Hard", c, err) && c.keys == 9);
    // A song-level "mania" whose readings all fit worse than 4 keys: 4 keys.
    CHECK(parseChart(chartWith(2, both), "Hard", c, err) && c.keys == 4);

    // Stacked notes (same lane within 1 ms) are one note that counts as all of them.
    const char* stacked = R"({"song": {"song": "S", "bpm": 100, "notes": [{"mustHitSection": true,
      "sectionNotes": [[100, 0, 0], [100.4, 0, 0], [100, 1, 0], [100.2, 0, 0]]}]}})";
    CHECK(parseChart(stacked, "", c, err));
    CHECK(c.notes.size() == 2);
    CHECK(c.notes[0].lane == 0 && c.notes[0].stack == 3 && c.notes[1].stack == 1);
    CHECK(c.playerNotes == 4 && c.rawNoteCount == 4);
    Session s;
    SessionConfig bot;
    bot.botplay = true;
    s.init(c, bot);
    CHECK(s.totalPlayerNotes == 4);
    s.update(200);
    CHECK(s.judged() == 4 && s.combo == 4 && s.misses == 0);
    s.init(c, SessionConfig{});
    s.update(1000);  // nothing pressed: every stacked note is a miss
    CHECK(s.misses == 4 && s.judged() == 0);

    // No 32-bit limits: a full stack (65535 notes) hit with JS Engine's note
    // multiplier at 100000 counts 6.5 billion notes in one hit.
    Chart big;
    big.keys = 4;
    Note bn;
    bn.time = 500;
    bn.lane = 0;
    bn.side = 1;
    bn.stack = 65535;
    big.notes.push_back(bn);
    bn.side = 0;
    big.notes.push_back(bn);
    big.finalize(120);
    s.init(big, bot);
    s.setNoteMultiplier(1, 100000);
    s.setNoteMultiplier(0, 100000);
    s.update(600);
    const long long expect = 65535LL * 100000LL;
    CHECK(s.judged() == expect && s.combo == expect && s.maxCombo == expect);
    CHECK(s.score.satLL() == expect * ratingInfo(kDivine).score && !s.score.negative());
    CHECK(s.opponentHits == expect);
    CHECK(s.totalPlayerNotes == 65535 && s.totalOpponentNotes == 65535);
    CHECK(fmtThousands(expect) == "6,553,500,000");
}

// H-Slice's and JS Engine's Rendered/Skipped (issue #104): the notes coming
// on screen count every note of a stack (big counts too) times the note
// multiplier, a lane of any length adds up in a few steps the same as note by
// note, a note played past one still waiting is left out, and a note hit
// before it was ever drawn is skipped.
static void testRenderedNotes() {
    Chart c;
    c.keys = 4;
    Note n;
    n.side = 1;
    for (int i = 0; i < 3000; ++i) {  // past the running counts' steps (256 notes)
        n.time = 1000 + 5.0 * i;
        n.lane = 0;
        n.stack = i == 1500 ? 7 : 1;
        c.notes.push_back(n);
    }
    n.stack = 1;
    n.lane = 3;
    n.time = 20000;
    c.notes.push_back(n);
    const Count huge = Count::allOnes(100);
    c.setCount(c.notes.back(), huge);
    n.side = 0;
    n.lane = 2;
    for (int i = 0; i < 10; ++i) {
        n.time = 1000 + 100.0 * i;
        c.notes.push_back(n);
    }
    c.finalize(120);
    Session s;
    SessionConfig bot;
    bot.botplay = true;
    s.init(c, bot);
    s.update(0);
    CHECK(s.pendingUntil(1, 1e9) == huge + Count(3006));
    CHECK(s.pendingUntil(1, 8495) == 1500);
    CHECK(s.pendingUntil(1, 8500) == 1507);  // the stack of 7
    CHECK(s.pendingUntil(0, 1e9) == 10);
    s.setNoteMultiplier(1, 1000);
    CHECK(s.pendingUntil(1, 8500) == 1507000);
    s.setNoteMultiplier(1, 1);
    auto brute = [&](int side, double to) {
        Count b;
        for (int l = 0; l < 4; ++l)
            for (const LaneNote& x : s.lane(side, l))
                if (x.state == kPending && x.t <= to) b += s.countOf(x);
        return b;
    };
    bool same = true;
    for (double t = 0; t < 21000; t += 377) {
        s.update(t);
        for (double ahead : {0.0, 3.0, 1500.0, 6123.0, 1e9})
            same = same && s.pendingUntil(1, t + ahead) == brute(1, t + ahead) && s.pendingUntil(0, t + ahead) == brute(0, t + ahead);
        if (t == 5655) {
            // Nothing was drawn: the bot's hits and the opponent's are all skipped.
            CHECK(s.takeSkipped() == Count(932 + 10));  // 1000..5655 ms: 932 notes
        }
    }
    CHECK(same);
    CHECK(s.pendingUntil(1, 1e9).isZero() && s.pendingUntil(0, 1e9).isZero());
    // Many notes of big counts, a dozen different ones (issue #123: each
    // added once, times its notes): the same sums as note by note.
    {
        Chart b;
        b.keys = 4;
        Note m;
        m.side = 1;
        std::vector<Count> bigs;
        for (int k = 0; k < 12; ++k) bigs.push_back(Count(1).shiftLeft(size_t(2000 + 61 * k)) + Count(uint64_t(k)));
        Count want;
        for (int i = 0; i < 4000; ++i) {
            m.time = 1000 + 2.0 * i;
            m.lane = uint16_t(i % 4);
            m.flags = 0;
            m.setCount32(1);
            b.notes.push_back(m);
            if (i % 5) b.setCount(b.notes.back(), bigs[size_t(i % 12)]);
            want += i % 5 ? bigs[size_t(i % 12)] : Count(1);
        }
        b.finalize(120);
        CHECK(b.playerNotes == want);
        Session t;
        t.init(b, bot);
        CHECK(t.totalPlayerNotes == want);
        t.update(0);
        CHECK(t.pendingUntil(1, 1e9) == want);
        auto bruteB = [&](double to) {
            Count r;
            for (int l = 0; l < 4; ++l)
                for (const LaneNote& x : t.lane(1, l))
                    if (x.state == kPending && x.t <= to) r += t.countOf(x);
            return r;
        };
        bool sameB = true;
        for (double at = 0; at < 9500; at += 611) {
            t.update(at);
            for (double ahead : {0.0, 7.0, 1500.0, 1e9}) sameB = sameB && t.pendingUntil(1, at + ahead) == bruteB(at + ahead);
        }
        CHECK(sameB);
    }
    // Drawn once (seen), a note is not skipped; the multiplier counts in it.
    s.init(c, bot);
    for (LaneNote& x : s.laneMut(1, 0)) x.seen = x.t < 2000;
    s.setNoteMultiplier(0, 3);
    s.update(2500);
    CHECK(s.takeSkipped() == Count(101 + 10 * 3));  // 2000..2500 unseen; the opponent's ten, three each
    CHECK(s.takeSkipped().isZero());
    // Issue #151: a multiplier counts from its own time on, whichever frame
    // plays past it - one long frame, many short ones or a stop just before
    // it count the same, on a restart too.
    {
        Session a, b, d;
        for (Session* x : {&a, &b, &d}) x->init(c, bot);
        for (Session* x : {&a, &b}) {
            x->setNoteMultiplier(0, 7, 1000.0);
            x->setNoteMultiplier(1, 7, 1000.0);
        }
        a.update(9500);
        for (double at = 0; at < 9500; at += 16.7) b.update(at);
        b.update(9500);
        d.update(999.9);
        d.setNoteMultiplier(0, 7);
        d.setNoteMultiplier(1, 7);
        d.update(9500);
        CHECK(a.judged() == d.judged() && b.judged() == d.judged());
        CHECK(a.opponentHits == d.opponentHits && b.opponentHits == d.opponentHits);
        CHECK(a.noteMultiplier(1) == 7 && a.multAt(1, 999.0) == 1 && a.multAt(0, 1000.0) == 7);
        a.init(c, bot);  // a restart starts from no multiplier
        CHECK(a.noteMultiplier(0) == 1 && a.multAt(1, 5000.0) == 1);
    }

    // A key plays a note past a mine still waiting: the mine counts, the note does not.
    Chart h;
    h.keys = 4;
    Note m;
    m.side = 1;
    m.lane = 1;
    m.time = 1000;
    m.kind = kMine;
    h.notes.push_back(m);
    m.kind = kNormal;
    m.time = 1010;
    h.notes.push_back(m);
    m.time = 1020;
    h.notes.push_back(m);
    h.finalize(120);
    s.init(h, SessionConfig{});
    s.update(990);
    s.press(1, 1010);
    s.release(1, 1011);
    s.update(1011);
    CHECK(s.lane(1, 1)[0].state == kPending && s.lane(1, 1)[1].state == kHit);
    CHECK(s.pendingUntil(1, 1e9) == 2);
    CHECK(s.takeSkipped() == 1);
}

// Options > Max notes shown (#104): the nearest notes over every lane, each
// lane's from its first unplayed one, and no more.
static void testNearestNoteEnds() {
    auto lane = [](std::initializer_list<double> ts) {
        std::vector<LaneNote> v;
        for (double t : ts) v.push_back(LaneNote{t});
        return v;
    };
    const std::vector<LaneNote> a = lane({0, 10, 20, 30}), b = lane({5, 15, 25}), c;
    std::vector<size_t> end{7, 7, 7};
    CHECK(nearestNoteEnds({&a, &b, &c}, {1, 0, 0}, 3, 100, end));
    CHECK((end == std::vector<size_t>{2, 2, 0}));  // b's 5, a's 10, b's 15 (a's 0 is played)
    end = {7, 7, 7};
    CHECK(!nearestNoteEnds({&a, &b, &c}, {1, 0, 0}, 6, 100, end) && end[0] == 7);  // six coming: nothing cut
    CHECK(nearestNoteEnds({&a, &b, &c}, {1, 0, 0}, 1, 12, end));                    // up to 12 ms: a's 10 and b's 5
    CHECK((end == std::vector<size_t>{1, 1, 0}));
    const std::vector<LaneNote> d = lane({10, 10}), e = lane({10});
    CHECK(nearestNoteEnds({&d, &e}, {0, 0}, 2, 100, end) && end[0] + end[1] == 2);  // a stack: just two of the three
    // Against every note sorted, on random lanes: `count` notes, none farther than one left out.
    uint64_t r = 12345;
    auto rnd = [&] { return (r = r * 6364136223846793005ull + 1442695040888963407ull) >> 33; };
    bool same = true;
    for (int round = 0; round < 200; ++round) {
        std::vector<std::vector<LaneNote>> ls(1 + rnd() % 6);
        std::vector<size_t> from;
        for (auto& l : ls) {
            double t = 0;
            for (size_t k = rnd() % 40; k > 0; --k) l.push_back(LaneNote{t += double(rnd() % 4)});
            from.push_back(l.empty() ? 0 : rnd() % (l.size() + 1));
        }
        std::vector<const std::vector<LaneNote>*> ptrs;
        for (auto& l : ls) ptrs.push_back(&l);
        const double until = double(rnd() % 120);
        size_t coming = 0;
        for (size_t i = 0; i < ls.size(); ++i)
            for (size_t k = from[i]; k < ls[i].size(); ++k) coming += ls[i][k].t <= until;
        const size_t count = 1 + rnd() % 30;
        std::vector<size_t> got;
        const bool cut = nearestNoteEnds(ptrs, from, count, until, got);
        same = same && cut == (coming > count);
        if (!cut) continue;
        size_t taken = 0;
        double farIn = -1, nearOut = 1e300;
        for (size_t i = 0; i < ls.size(); ++i) {
            same = same && got[i] >= from[i] && got[i] <= ls[i].size();
            taken += got[i] - from[i];
            if (got[i] > from[i]) farIn = std::max(farIn, ls[i][got[i] - 1].t);
            if (got[i] < ls[i].size() && ls[i][got[i]].t <= until) nearOut = std::min(nearOut, ls[i][got[i]].t);
        }
        same = same && taken == count && farIn <= nearOut;
    }
    CHECK(same);
}

// Psych Extra Keys up to 18 keys (mania 17), Denpa's "options" mania and
// Leather Engine's own key count for each side.

// A .ghc file as God's Hand 1.9.0 to 2.0.0 wrote them (version 2: noteData
// in one byte, 256 counts), to check that they still load.
static bool writeGhcV2(const std::string& path, const std::string& skeleton, const StreamedNotes& sn) {
    auto u32 = [](std::string& o, uint32_t v) { for (int i = 0; i < 4; ++i) o += char(v >> (8 * i) & 0xFF); };
    auto u64 = [](std::string& o, uint64_t v) { for (int i = 0; i < 8; ++i) o += char(v >> (8 * i) & 0xFF); };
    auto var = [](std::string& o, uint64_t v) {
        for (; v >= 0x80; v >>= 7) o += char(uint8_t(v) | 0x80);
        o += char(uint8_t(v));
    };
    auto zig = [](int64_t v) { return (uint64_t(v) << 1) ^ uint64_t(v >> 63); };
    auto deflate = [](const std::string& raw, std::string& out) {
        mz_ulong n = mz_compressBound(mz_ulong(raw.size()));
        out.resize(size_t(n));
        const bool ok = mz_compress2(reinterpret_cast<unsigned char*>(out.data()), &n,
                                     reinterpret_cast<const unsigned char*>(raw.data()), mz_ulong(raw.size()), 3) == MZ_OK;
        out.resize(size_t(n));
        return ok;
    };
    const size_t n = sn.notes.size();
    if (n > (1u << 18)) return false;  // one block
    std::string t, l, d, st, y;
    int64_t prevT = 0, prevGap = 0;
    for (const StreamedNote& x : sn.notes) {
        if (x.noteData() > 255) return false;
        const int64_t ns = std::llround(x.time * 1e6), gap = ns - prevT;
        var(t, zig(gap - prevGap));
        prevGap = gap;
        prevT = ns;
        var(l, zig(std::llround(double(x.length) * 1000.0)));
        d += char(x.noteData());
        st += char(x.stack);
        var(y, x.type & (StreamedNote::kAltBit | StreamedNote::kTypeMask));
    }
    std::string block;
    for (const std::string* c : {&t, &l, &d, &st, &y}) u32(block, uint32_t(c->size()));
    for (const std::string* c : {&t, &l, &d, &st, &y}) block += *c;
    std::string head, skel, ranges, rangesPacked, blockPacked;
    uint32_t prev = 0;
    for (uint32_t r : sn.rangeStart) {
        var(ranges, r - prev);
        prev = r;
    }
    if (!deflate(skeleton, skel) || !deflate(ranges, rangesPacked) || !deflate(block, blockPacked)) return false;
    u32(head, 0x42434847u);
    u32(head, 2);
    u64(head, n);
    u64(head, sn.rawCount);
    u32(head, uint32_t(sn.maxData));
    u32(head, 1u << 18);
    u32(head, n ? 1 : 0);
    u32(head, uint32_t(sn.types.size()));
    for (int i = 0; i < 256; ++i) u64(head, sn.dataCount[size_t(i)]);
    for (const std::string& ty : sn.types) {
        u32(head, uint32_t(ty.size()));
        head += ty;
    }
    u64(head, skeleton.size());
    u64(head, skel.size());
    head += skel;
    u64(head, sn.rangeStart.size());
    u64(head, ranges.size());
    u64(head, rangesPacked.size());
    head += rangesPacked;
    if (n) {
        u32(head, uint32_t(block.size()));
        u32(head, uint32_t(blockPacked.size()));
        head += blockPacked;
    }
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return false;
    const bool ok = std::fwrite(head.data(), 1, head.size(), f) == head.size();
    return std::fclose(f) == 0 && ok;
}

static void testExtraKeys18() {
    // Notes on every value 0-35, in sections on both sides.
    auto ekChart = [](const std::string& fields, int values, bool alsoOpponentSection = true) {
        std::string j = R"({"song": {"song": "EK", "bpm": 150, )" + fields + R"(, "notes": [)";
        for (int sec = 0; sec < (alsoOpponentSection ? 2 : 1); ++sec) {
            j += std::string(sec ? "," : "") + R"({"mustHitSection": )" + (sec ? "false" : "true") + R"(, "sectionNotes": [)";
            for (int i = 0; i < values * 3; ++i)
                j += (i ? "," : "") + std::string("[") + std::to_string(sec * 2000 + i * 10) + "," + std::to_string(i % values) + ",0]";
            j += "]}";
        }
        return j + "]}}";
    };
    Chart c;
    std::string err;
    // slidenoteification 9 (Normal): "mania": 17 and values up to 35.
    CHECK(parseChart(ekChart(R"("mania": 17)", 36), "Normal", c, err) && c.keys == 18);
    CHECK(c.notes.size() == 216 && c.playerNotes == 108 && c.opponentNotes == 108);
    CHECK(c.keysOf(0) == 18 && c.keysOf(1) == 18);
    {
        bool lanes[2][18] = {};
        for (const Note& n : c.notes) lanes[n.side][n.lane] = true;
        int used = 0;
        for (auto& side : lanes)
            for (bool b : side) used += b;
        CHECK(used == 36);  // every lane of both sides
    }
    // Its Nerfed chart keeps "mania": 17 but is a 4-key chart (values 0-7, most
    // on the section's own side): 4 keys, every note kept.
    CHECK(parseChart(ekChart(R"("mania": 17)", 8), "Nerfed", c, err) && c.keys == 4 && c.notes.size() == 48);
    // Extra keys off: 4 keys whatever the chart says.
    CHECK(parseChart(ekChart(R"("mania": 17)", 36), "Normal", c, err, {}, false) && c.keys == 4);
    CHECK(c.notes.size() == 216);
    // A "keyCount" (Leather Engine) of 1 to 18.
    CHECK(parseChart(ekChart(R"("keyCount": 14)", 28), "Hard", c, err) && c.keys == 14 && c.notes.size() == 168);
    CHECK(parseChart(ekChart(R"("keyCount": 19)", 8), "Hard", c, err) && c.keys == 19);  // past 18 too (up to 100)

    // Denpa Engine: Extra Keys' "mania" in "options" (7 = 8 keys).
    CHECK(parseChart(ekChart(R"("options": {"mania": 7})", 16), "Insanity", c, err) && c.keys == 8);
    CHECK(c.playerNotes == 48 && c.opponentNotes == 48);
    CHECK(parseChart(ekChart(R"("options": {"mania": 17})", 36), "Insanity", c, err) && c.keys == 18);

    // Leather Engine: "keyCount" is the opponent's and "playerKeyCount" the
    // player's. A value under the section side's key count is that side's,
    // the rest the other side's; the lane is the value modulo that side's keys.
    const char* leather = R"({"song": {"song": "L", "bpm": 120, "keyCount": 4, "playerKeyCount": 6, "notes": [
      {"mustHitSection": true, "sectionNotes": [[0, 0, 0], [10, 5, 0], [20, 6, 0], [30, 9, 0]]},
      {"mustHitSection": false, "sectionNotes": [[2000, 3, 0], [2010, 4, 0], [2020, 9, 0]]}]}})";
    CHECK(parseChart(leather, "Hard", c, err));
    CHECK(c.keys == 6 && c.keysOf(0) == 4 && c.keysOf(1) == 6);
    CHECK(c.notes.size() == 7 && c.playerNotes == 4 && c.opponentNotes == 3);
    if (c.notes.size() == 7) {
        CHECK(c.notes[0].side == 1 && c.notes[0].lane == 0);
        CHECK(c.notes[1].side == 1 && c.notes[1].lane == 5);
        CHECK(c.notes[2].side == 0 && c.notes[2].lane == 2);  // 6 % 4
        CHECK(c.notes[3].side == 0 && c.notes[3].lane == 1);  // 9 % 4
        CHECK(c.notes[4].side == 0 && c.notes[4].lane == 3);
        CHECK(c.notes[5].side == 1 && c.notes[5].lane == 4);  // 4 % 6
        CHECK(c.notes[6].side == 1 && c.notes[6].lane == 3);  // 9 % 6
    }
    c.mirror();  // playing as the opponent swaps the sides' key counts too
    CHECK(c.keysOf(0) == 6 && c.keysOf(1) == 4);
    // Both sides the same: a plain key count.
    CHECK(parseChart(ekChart(R"("keyCount": 7, "playerKeyCount": 7)", 14), "Hard", c, err));
    CHECK(c.keys == 7 && c.sideKeys[0] == 0 && c.sideKeys[1] == 0);
    CHECK(parseChart(leather, "Hard", c, err, {}, false) && c.keys == 4 && c.sideKeys[0] == 0);

    // The bot plays every lane of an 18-key chart, holds included.
    CHECK(parseChart(ekChart(R"("mania": 17)", 36, false), "Normal", c, err) && c.keys == 18);
    Note hold;
    hold.time = 1500;
    hold.length = 400;
    hold.lane = 17;
    hold.side = 1;
    c.notes.push_back(hold);
    c.finalize(150);
    Session s;
    SessionConfig bot;
    bot.botplay = true;
    s.init(c, bot);
    CHECK(s.keys() == 18);
    s.update(3000);
    CHECK(s.misses == 0 && s.judged() == s.totalPlayerNotes && s.accuracy() > 0.999);
    // By hand: lane 17 is the eighteenth key.
    s.init(c, SessionConfig{});
    s.press(17, 1500);
    s.update(1700);
    CHECK(s.isHolding(1, 17));
    s.release(17, 1950);
    s.update(2000);
    CHECK(!s.isHolding(1, 17));

    // The tables for 10 to 18 keys: one key and one direction per lane.
    for (int k = 10; k <= ek::kTableKeys; ++k) {
        const char* keysRow = ek::kControls[k - 10];
        CHECK(int(std::strlen(keysRow)) == k);
        for (int a = 0; a < k; ++a) {
            CHECK(ek::kDirs[k - 10][a] >= 0 && ek::kDirs[k - 10][a] <= 4);
            for (int b = a + 1; b < k; ++b) CHECK(keysRow[a] != keysRow[b]);
        }
        CHECK(ek::kLaneWidth[k] <= ek::kLaneWidth[k - 1]);
        CHECK(ek::kLaneWidth[k] * float(k) <= 640.0f);  // a side fits on half the screen
    }
    // Past 18 keys: directions 0-4, a centre arrow in the middle of odd counts,
    // and a side still fits on half the screen at 1024 keys.
    for (int k = ek::kTableKeys + 1; k <= kMaxKeys; ++k) {
        bool dirs = true;
        for (int a = 0; a < k; ++a) dirs = dirs && ek::manyDir(k, a) >= 0 && ek::manyDir(k, a) <= 4;
        CHECK(dirs);
        CHECK((ek::manyDir(k, k / 2) == 4) == (k % 2 == 1));
        CHECK(ek::manyLaneWidth(k) * float(k) <= 640.0f && ek::manyLaneWidth(k) <= ek::kLaneWidth[ek::kTableKeys]);
    }
    {
        std::string row = ek::kManyControls;
        std::sort(row.begin(), row.end());
        CHECK(std::adjacent_find(row.begin(), row.end()) == row.end());  // no key twice
    }

    // Up to 100 keys a side: "mania" 99 or "keyCount" 100, values up to 199.
    CHECK(parseChart(ekChart(R"("mania": 99)", 200), "Insane", c, err) && c.keys == 100);
    CHECK(c.notes.size() == 1200 && c.playerNotes == 600 && c.opponentNotes == 600);
    CHECK(parseChart(ekChart(R"("keyCount": 50)", 100), "Insane", c, err) && c.keys == 50 && c.notes.size() == 600);
    // Up to 1024 keys a side (issue #36): "mania" 1023 or "keyCount" 1024, values up to 2047.
    CHECK(parseChart(ekChart(R"("mania": 1023)", 2048), "Insane", c, err) && c.keys == 1024);
    CHECK(c.notes.size() == 12288 && c.playerNotes == 6144 && c.opponentNotes == 6144);
    {
        static bool lanes[2][1024];
        for (auto& side : lanes) std::fill(std::begin(side), std::end(side), false);
        for (const Note& n : c.notes) lanes[n.side][n.lane] = true;
        int used = 0;
        for (auto& side : lanes)
            for (bool b : side) used += b;
        CHECK(used == 2048);  // every lane of both sides
    }
    CHECK(parseChart(ekChart(R"("keyCount": 1024)", 2048), "Insane", c, err) && c.keys == 1024 && c.notes.size() == 12288);
    CHECK(parseChart(ekChart(R"("keyCount": 513)", 8), "Insane", c, err) && c.keys == 513);
    CHECK(parseChart(ekChart(R"("keyCount": 1025)", 8), "Insane", c, err) && c.keys == 4);  // past 1024: ignored
    // 1024 keys through the streaming reader and a binary chart (version 3:
    // values past 255 as varints, beside the alt flag and the note types).
    {
        std::string j = ekChart(R"("mania": 1023)", 2048);
        const size_t at = j.find("[7000,700,0]");
        CHECK(at != std::string::npos);
        if (at != std::string::npos) j.replace(at, 12, "[7000,700,0,true]");  // an alt note on value 700
        const size_t at2 = j.find("[19000,1900,0]");
        CHECK(at2 != std::string::npos);
        if (at2 != std::string::npos) j.replace(at2, 14, R"([19000,1900,0,"Hurt Note"])");  // a typed note on 1900
        const std::string dir = std::string(std::getenv("TMPDIR") ? std::getenv("TMPDIR") : "/tmp");
        const std::string jpath = dir + "/gh_1024k.json", bpath = dir + "/gh_1024k.ghc";
        if (FILE* f = std::fopen(jpath.c_str(), "wb")) {
            std::fwrite(j.data(), 1, j.size(), f);
            std::fclose(f);
        }
        std::string skel, err2;
        StreamedNotes sn;
        CHECK(streamChartSkeleton(jpath, skel, sn, err2, 0));
        CHECK(sn.maxData == 2047 && sn.dataCount[700] == 6 && sn.dataCount[2047] == 6);
        int alts = 0, hurts = 0;
        for (const StreamedNote& n : sn.notes) {
            alts += n.alt() && n.noteData() == 700;
            hurts += n.typeIdx() != 0 && n.noteData() == 1900 && sn.types[n.typeIdx() - 1] == "Hurt Note";
        }
        CHECK(alts == 1 && hurts == 1);
        Chart a;
        CHECK(parseChartStreamed(skel, sn, "Insane", a, err2) && a.keys == 1024 && a.notes.size() == 12288);
        CHECK(writeBinaryChart(bpath, skel, sn, 3, err2));
        std::string skel2;
        StreamedNotes back;
        CHECK(readBinaryChart(bpath, skel2, back, err2));
        bool same = back.notes.size() == sn.notes.size() && back.dataCount == sn.dataCount && back.maxData == sn.maxData;
        for (size_t i = 0; same && i < sn.notes.size(); ++i)
            same = back.notes[i].noteData() == sn.notes[i].noteData() && back.notes[i].type == sn.notes[i].type &&
                   back.notes[i].stack == sn.notes[i].stack;
        CHECK(same);
        Chart b;
        CHECK(parseChartStreamed(skel2, back, "Insane", b, err2) && b.keys == 1024 && b.notes.size() == 12288);
        std::remove(jpath.c_str());
        std::remove(bpath.c_str());
    }
    // A version 2 file (1.9.0 to 2.0.0) still loads, note for note.
    {
        const std::string j = ekChart(R"("mania": 99)", 200);
        const std::string dir = std::string(std::getenv("TMPDIR") ? std::getenv("TMPDIR") : "/tmp");
        const std::string jpath = dir + "/gh_v2.json", bpath = dir + "/gh_v2.ghc";
        if (FILE* f = std::fopen(jpath.c_str(), "wb")) {
            std::fwrite(j.data(), 1, j.size(), f);
            std::fclose(f);
        }
        std::string skel, err2, skel2;
        StreamedNotes sn, back;
        CHECK(streamChartSkeleton(jpath, skel, sn, err2, 0) && writeGhcV2(bpath, skel, sn));
        CHECK(readBinaryChart(bpath, skel2, back, err2) && skel2 == skel);
        bool same = back.notes.size() == sn.notes.size() && back.dataCount == sn.dataCount && back.maxData == sn.maxData;
        for (size_t i = 0; same && i < sn.notes.size(); ++i)
            same = back.notes[i].noteData() == sn.notes[i].noteData() && back.notes[i].type == sn.notes[i].type &&
                   back.notes[i].time == sn.notes[i].time;
        CHECK(same);
        std::remove(jpath.c_str());
        std::remove(bpath.c_str());
    }
    // The same through the streaming reader and a binary chart (version 2:
    // values past 63, and the alt flag kept apart from them).
    {
        std::string j = ekChart(R"("mania": 99)", 200);
        const size_t at = j.find("[10,1,0]");
        CHECK(at != std::string::npos);
        if (at != std::string::npos) j.replace(at, 8, "[10,150,0,true]");  // an alt note on value 150
        const std::string dir = std::string(std::getenv("TMPDIR") ? std::getenv("TMPDIR") : "/tmp");
        const std::string jpath = dir + "/gh_100k.json", bpath = dir + "/gh_100k.ghc";
        if (FILE* f = std::fopen(jpath.c_str(), "wb")) {
            std::fwrite(j.data(), 1, j.size(), f);
            std::fclose(f);
        }
        std::string skel, err2;
        StreamedNotes sn;
        CHECK(streamChartSkeleton(jpath, skel, sn, err2, 0));
        CHECK(sn.maxData == 199 && sn.dataCount[150] == 7 && sn.dataCount[199] == 6);
        int alts = 0;
        for (const StreamedNote& n : sn.notes) alts += n.alt() && n.noteData() == 150;
        CHECK(alts == 1);
        Chart a;
        CHECK(parseChartStreamed(skel, sn, "Insane", a, err2) && a.keys == 100 && a.notes.size() == 1200);
        CHECK(writeBinaryChart(bpath, skel, sn, 3, err2));
        std::string skel2;
        StreamedNotes back;
        CHECK(readBinaryChart(bpath, skel2, back, err2));
        bool same = back.notes.size() == sn.notes.size() && back.dataCount == sn.dataCount && back.maxData == sn.maxData;
        for (size_t i = 0; same && i < sn.notes.size(); ++i)
            same = back.notes[i].data == sn.notes[i].data && back.notes[i].type == sn.notes[i].type;
        CHECK(same);
        std::remove(jpath.c_str());
        std::remove(bpath.c_str());
    }

    // Lanes no key reaches are played by the bot; the others by the player.
    CHECK(parseChart(ekChart(R"("mania": 99)", 200, false), "Insane", c, err) && c.keys == 100);
    {
        SessionConfig human;
        for (int l = 43; l < 100; ++l) human.keylessLanes.set(size_t(l));
        Session s100;
        s100.init(c, human);
        s100.update(5000);  // nothing pressed
        // Values 43-99 of the player's side went to the bot (3 times each), 0-42 were missed.
        CHECK(s100.misses == 43 * 3 && s100.judged() == (long long)57 * 3);
    }
}

// The audio visualizer's bars: a tone lights the bar of its pitch, silence lets
// every bar fall.
static void testSpectrum() {
    Spectrum sp(40, 4096);
    CHECK(sp.fftSize() == 4096 && sp.bars() == 40);
    std::vector<float> tone(4096), quiet(4096, 0.0f);
    for (int i = 0; i < 4096; ++i) tone[size_t(i)] = 0.5f * float(std::sin(2.0 * 3.14159265358979 * 1000.0 * i / 44100.0));
    for (int k = 0; k < 10; ++k) sp.analyse(tone.data(), 0.016);
    const auto& t = sp.target();
    const int best = int(std::max_element(t.begin(), t.end()) - t.begin());
    CHECK(std::fabs(std::log2(sp.centreHz(best) / 1000.0)) < 0.15);  // the bar of 1 kHz
    CHECK(t[size_t(best)] > 0.8f && sp.levels()[size_t(best)] > 0.7f && sp.peaks()[size_t(best)] >= sp.levels()[size_t(best)]);
    for (int b = 0; b < sp.bars(); ++b)
        if (std::fabs(std::log2(sp.centreHz(b) / 1000.0)) > 2.0) CHECK(t[size_t(b)] < 0.1f);  // two octaves off: dark
    for (int k = 0; k < 40; ++k) sp.analyse(quiet.data(), 0.05);
    CHECK(*std::max_element(sp.levels().begin(), sp.levels().end()) < 0.01f && sp.energy() < 0.01f);
    CHECK(*std::max_element(sp.peaks().begin(), sp.peaks().end()) < 0.01f);
}

static void testVSlice() {
    const char* meta = R"({"songName": "Slice", "timeChanges": [{"t": 0, "bpm": 150}],
      "playData": {"difficulties": ["easy", "hard"], "characters": {"player": "bf", "opponent": "pico"}}})";
    const char* chart = R"({"version": "2.0.0", "scrollSpeed": {"easy": 1.5, "hard": 2.5},
      "events": [{"t": 0, "e": "FocusCamera", "v": {"char": 1}}, {"t": 1000, "e": "FocusCamera", "v": {"char": 0}}],
      "notes": {"easy": [{"t": 0, "d": 0}], "hard": [{"t": 0, "d": 0, "l": 500}, {"t": 400, "d": 7}, {"t": 800, "d": 2, "k": "hurt"}]}})";
    Chart c;
    std::string err;
    CHECK(parseChart(chart, "Hard", c, err, meta));
    CHECK(c.title == "Slice");
    CHECK(near(c.speed, 2.5));
    CHECK(c.notes.size() == 3);
    CHECK(c.notes[0].side == 1 && near(c.notes[0].length, 500));
    CHECK(c.notes[1].side == 0 && c.notes[1].lane == 3);
    CHECK(c.notes[2].kind == kMine);
    CHECK(c.focusAt(10) == 0 && c.focusAt(1500) == 1);
    CHECK(near(c.bpmAt(0), 150));
}

static Chart simpleChart() {
    Chart c;
    c.keys = 4;
    auto add = [&](double t, int lane, int side, double len = 0, uint8_t kind = kNormal) {
        Note n; n.time = t; n.lane = uint8_t(lane); n.side = uint8_t(side); n.length = len; n.kind = kind;
        c.notes.push_back(n);
    };
    add(1000, 0, 1);
    add(1500, 1, 1);
    add(2000, 2, 1, 1000);
    add(4000, 3, 1);
    add(5000, 0, 1, 0, kMine);
    add(6000, 1, 1);
    add(1000, 0, 0);
    c.finalize(120);
    return c;
}

// Discord status (issue #36): Discord's IPC frames, and a whole exchange
// with a stand-in for Discord on a Unix socket (hello, then the activity).
static void testDiscord() {
    using namespace gh::discord;
    const std::string f = frame(1, "{}");
    CHECK(f.size() == 10 && f[0] == 1 && f[4] == 2 && f.substr(8) == "{}");
    CHECK(jsonString("a\"b\\c\n") == "\"a\\\"b\\\\c\\n\"" && jsonString(std::string(300, 'x')).size() == 129);
    CHECK(jsonString("\xC3\xA9\xC3\xA9", 3) == "\"\xC3\xA9\"");  // never half a character
    // Issue #81: the owner's application, and the icon's address within the
    // 128 bytes Discord takes (it is cut there otherwise).
    CHECK(std::string(kAppId) == "1579560991270903880");
    CHECK(Activity().largeImage == kIconUrl && std::strlen(kIconUrl) <= 128 && std::string(kIconUrl).rfind("https://", 0) == 0);
    // Issue #132: Pulseforge Rewrite's name over the application's, and its
    // icon at a new address (Discord keeps the old picture by its address).
    CHECK(Activity().name == "Pulseforge Rewrite" && std::string(kIconUrl).find("?pfr") != std::string::npos);
    Activity a;
    a.largeImage = "icon";
    a.details = "Demise [Hard]";
    a.state = "Score 1,234";
    a.endEpoch = 2000000000;
    a.largeText = "God's Hand";
    const std::string cmd = activityCommand(a, 42, "7");
    CHECK(cmd == "{\"cmd\":\"SET_ACTIVITY\",\"args\":{\"pid\":42,\"activity\":{\"name\":\"Pulseforge Rewrite\","
                 "\"details\":\"Demise [Hard]\",\"state\":\"Score 1,234\","
                 "\"timestamps\":{\"end\":2000000000},\"assets\":{\"large_image\":\"icon\",\"large_text\":\"God's Hand\"},"
                 "\"instance\":false}},\"nonce\":\"7\"}");
#if !defined(_WIN32)
    char dirTmpl[] = "/tmp/gh_discord_XXXXXX";
    const char* dir = mkdtemp(dirTmpl);
    CHECK(dir != nullptr);
    if (!dir) return;
    const std::string path = std::string(dir) + "/discord-ipc-0";
    const int srv = socket(AF_UNIX, SOCK_STREAM, 0);
    sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    std::memcpy(addr.sun_path, path.c_str(), path.size() + 1);
    CHECK(srv >= 0 && bind(srv, reinterpret_cast<sockaddr*>(&addr), sizeof addr) == 0 && listen(srv, 1) == 0);
    std::string hello, activity, activity2;
    std::atomic<int> frames{0};
    std::thread fake([&] {
        const int c = accept(srv, nullptr, nullptr);
        if (c < 0) return;
        auto readFrame = [&](std::string& out) {
            unsigned char h[8];
            size_t got = 0;
            while (got < 8) {
                const ssize_t r = recv(c, h + got, 8 - got, 0);
                if (r <= 0) return false;
                got += size_t(r);
            }
            const uint32_t len = uint32_t(h[4]) | uint32_t(h[5]) << 8 | uint32_t(h[6]) << 16 | uint32_t(h[7]) << 24;
            out.assign(len, '\0');
            got = 0;
            while (got < len) {
                const ssize_t r = recv(c, out.data() + got, len - got, 0);
                if (r <= 0) return false;
                got += size_t(r);
            }
            return true;
        };
        const std::string ready = frame(1, "{\"cmd\":\"DISPATCH\",\"evt\":\"READY\"}");
        if (readFrame(hello)) (void)!send(c, ready.data(), ready.size(), 0);
        if (readFrame(activity)) (void)!send(c, ready.data(), ready.size(), 0);
        frames = 2;
        if (readFrame(activity2)) (void)!send(c, ready.data(), ready.size(), 0);
        frames = 3;  // the second change arrived
        close(c);
    });
    setenv("XDG_RUNTIME_DIR", dir, 1);
    // Discord answering before the game has said what it is doing: nothing is
    // sent until it has (a CI run saw an empty status go first, from a worker
    // that woke between start() and set(), and Discord kept it four seconds).
    start("123456789");
    for (int i = 0; i < 500 && !connected(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    CHECK(connected());
    set(a);
    for (int i = 0; i < 500 && frames < 2; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    // A change soon after a send waits for Discord's four seconds asleep, not
    // spinning (the worker took a whole core while it waited).
    Activity b = a;
    b.state = "Score 2,345";
    set(b);
    const std::clock_t cpu0 = std::clock();
    std::this_thread::sleep_for(std::chrono::milliseconds(1500));
    const double cpu = double(std::clock() - cpu0) / CLOCKS_PER_SEC;
    CHECK(frames == 2 && cpu < 0.4);  // not sent yet, and nothing spun
    fake.join();  // and it goes once the four seconds are up
    stop();
    close(srv);
    unlink(path.c_str());
    rmdir(dir);
    CHECK(hello == "{\"v\":1,\"client_id\":\"123456789\"}");
    CHECK(activity.find("\"details\":\"Demise [Hard]\"") != std::string::npos && activity.find("SET_ACTIVITY") != std::string::npos);
    CHECK(activity2.find("Score 2,345") != std::string::npos);
#endif
}

// Issue #50: the note color presets; Quant-Based and Rainbow as JS Engine's (issue #75).
static void testNoteColors() {
    namespace nc = notecolor;
    // JS Engine's quants: the beat (from the tempo change before the note) in
    // 1536ths, the coarsest of its 20 divisions it falls on.
    CHECK(nc::quantOf(3.0) == 4 && nc::quantOf(3.5) == 8 && nc::quantOf(2.0 + 1.0 / 3) == 12 && nc::quantOf(2.25) == 16);
    CHECK(nc::quantOf(1.0 / 6) == 24 && nc::quantOf(0.125) == 32 && nc::quantOf(1.0 / 12) == 48 && nc::quantOf(1.0 / 16) == 64);
    CHECK(nc::quantOf(1.0 / 24) == 96 && nc::quantOf(1.0 / 32) == 128 && nc::quantOf(1.0 / 48) == 192 && nc::quantOf(1.0 / 1536) == 6144);
    // 0.37 beats is 568 1536ths (8 x 71): a 768th; a hair off the beat (under a 3072nd of a beat) is still on it.
    CHECK(nc::quantOf(0.37) == 768 && nc::quantOf(3.0002) == 4 && nc::quantOf(-1.0) == 4 && nc::quantOf(std::nan("")) == 4);
    CHECK(nc::quantColor(4) == 0xF9393F && nc::quantColor(8) == 0x3A48F5 && nc::quantColor(12) == 0xB200FF && nc::quantColor(16) == 0xFFD800);
    CHECK(nc::quantColor(1536) == 0x000000 && nc::quantColor(6144) == 0xFF6A00 && nc::quantColor(7) == nc::quantColor(4));
    // The beat is counted from the tempo change before the note (JS Engine's latestBpmChange).
    {
        Chart t;
        t.tempo = {{0, 120, 0}, {1100, 240, 2.2}};
        CHECK(std::fabs(t.beatsSinceTempoChange(500) - 1.0) < 1e-9 && std::fabs(t.beatsSinceTempoChange(1600) - 2.0) < 1e-9);
        CHECK(nc::quantOf(t.beatsSinceTempoChange(1600)) == 4 && nc::quantOf(t.beatAt(1600)) != 4);  // 4.2 beats into the song
    }
    // Normal keeps the notes' own colours; the others give one.
    CHECK(nc::of(nc::kNormal, 1, 0, 1.0, 0x123456, 0) == nc::kOwn);
    CHECK(nc::of(nc::kCharacter, 0, 2, 1.0, 0xAF66CE, 0) == 0xAF66CE && nc::of(nc::kCharacter, 1, 0, 7.3, 0x31B0D1, 0) == 0x31B0D1);
    CHECK(nc::of(nc::kQuant, 1, 3, 4.5, 0, 0) == nc::quantColor(8) && nc::of(nc::kGrayscale, 0, 1, 2.2, 0, 0) == 0xA0A0A0);
    // Rainbow (issue #57, as JS Engine): once round every Rainbow shift speed
    // seconds (hue = time / rainbowTime * 360), or once a beat at 0.
    CHECK(nc::rainbowTurns(2500, 4.0, 5.0) == 0.5 && nc::rainbowTurns(2500, 4.25, 0) == 4.25 && nc::rainbowTurns(150000, 0, 100) == 1.5);
    // One hue for every note at one time, whatever its side and lane, any hue
    // (issue #75) - or in steps, for the CPU note renderer.
    const uint32_t r0 = nc::of(nc::kRainbow, 0, 0, 0.0, 0, 0.0);
    CHECK(r0 == 0xFF0000 && nc::of(nc::kRainbow, 1, 3, 9.0, 0, 0.5) == 0x00FFFF && nc::of(nc::kRainbow, 1, 2, 7.0, 0, 3.0) == r0);
    CHECK(nc::of(nc::kRainbow, 0, 1, 0.0, 0, 1.0 / 3) == 0x00FF00 && nc::of(nc::kRainbow, 0, 1, 0.0, 0, 0.02) == 0xFF1F00);
    CHECK(nc::of(nc::kRainbow, 0, 1, 0.0, 0, 0.02, 6.0) == 0xFF1900 && nc::of(nc::kRainbow, 0, 1, 0.0, 0, 0.02, 15.0) == r0);
    CHECK(nc::of(nc::kRainbow, 0, 0, 0.0, 0, -0.5) == 0x00FFFF && nc::of(nc::kRainbow, 1, 0, 0.0, 0, 0.0) == r0);
    // Issue #174: JS Engine 0.6.3's presets on a skin with colours of its own
    // draw every note from the red arrow, under Psych 0.6.3's colour swap
    // (hue turned, saturation added and held at 0..1, brightness times 1 + b).
    {
        const float none[3] = {0, 0, 0}, grey[3] = {0, -1, 0}, black[3] = {0, 0, -1};
        CHECK(nc::colorSwap(nc::kRedArrow, none) == 0xF9393F && nc::colorSwap(nc::kRedArrow, grey) == 0xF9F9F9 &&
              nc::colorSwap(nc::kRedArrow, black) == 0x000000);
        // Quant-Based: checkNoteQuant's swaps - 4th the red arrow as it is,
        // 8th blue, 12th purple, 16th yellow, 192nd (saturation held at 1)
        // turquoise, 1536th black - not 0.7.3+'s colours.
        CHECK(nc::of(nc::kQuant, 1, 0, 2.0, 0, 0, 0, true) == 0xF9393F && nc::of(nc::kQuant, 1, 3, 4.5, 0, 0, 0, true) == 0x3947F9);
        CHECK(nc::of(nc::kQuant, 0, 2, 2.0 + 1.0 / 3, 0, 0, 0, true) == 0xCD39F9 && nc::of(nc::kQuant, 1, 1, 2.25, 0, 0, 0, true) == 0xF9EB39);
        CHECK(nc::of(nc::kQuant, 1, 1, 1.0 / 48, 0, 0, 0, true) == 0x00F998 && nc::of(nc::kQuant, 1, 1, 1.0 / 384, 0, 0, 0, true) == 0x000000);
        CHECK(nc::of(nc::kQuant, 1, 3, 4.5, 0, 0) == 0x3A48F5 && nc::of(nc::kQuant, 0, 2, 2.0 + 1.0 / 3, 0, 0) == 0xB200FF);
        // A division whose colour the player changed keeps it.
        uint32_t mine[nc::kQuantCount][3];
        for (int i = 0; i < nc::kQuantCount; ++i)
            for (int k = 0; k < 3; ++k) mine[i][k] = nc::kDefaultQuantColors[i][k];
        mine[1][0] = 0x123456;
        nc::setQuantColors(mine);
        CHECK(nc::of(nc::kQuant, 1, 3, 4.5, 0, 0, 0, true) == 0x123456 && nc::of(nc::kQuant, 1, 0, 2.0, 0, 0, 0, true) == 0xF9393F);
        nc::setQuantColors(nc::kDefaultQuantColors);
        // Rainbow: the red arrow's own hue turned (red at the song's start);
        // Grayscale: GRAY_NOTE_assets' grey; Char-Based: the singer's colour.
        CHECK(nc::of(nc::kRainbow, 0, 0, 0.0, 0, 0.0, 0, true) == 0xF9393F && nc::of(nc::kRainbow, 1, 2, 0.0, 0, 0.5, 0, true) == 0x39F9F3);
        CHECK(nc::of(nc::kGrayscale, 0, 1, 2.2, 0, 0, 0, true) == 0x737373 && nc::of(nc::kCharacter, 0, 2, 1.0, 0xAF66CE, 0, 0, true) == 0xAF66CE);
        CHECK(nc::of(nc::kNormal, 1, 0, 1.0, 0x123456, 0, 0, true) == nc::kOwn);
    }

    // Issue #104: the quants' colours set in Note colors (three each, JS
    // Engine's quantRGB until changed), their names, and the division a
    // main colour belongs to.
    CHECK(std::string(nc::quantName(0)) == "4th" && std::string(nc::quantName(10)) == "192nd" && std::string(nc::quantName(19)) == "6144th" &&
          std::string(nc::quantName(20)).empty() && std::string(nc::quantName(-1)).empty());
    CHECK(nc::quantIndex(4) == 0 && nc::quantIndex(3072) == 18 && nc::quantIndex(6144) == 19 && nc::quantIndex(5) == -1);
    CHECK(nc::kDefaultQuantColors[1][0] == 0x3A48F5 && nc::kDefaultQuantColors[1][2] == 0x0C3D60 && nc::kDefaultQuantColors[18][2] == 0x45442F);
    {
        uint32_t mine[nc::kQuantCount][3];
        for (int i = 0; i < nc::kQuantCount; ++i)
            for (int k = 0; k < 3; ++k) mine[i][k] = nc::kDefaultQuantColors[i][k];
        mine[0][0] = 0x00FF00, mine[0][2] = 0x0000FF;
        nc::setQuantColors(mine);
        uint32_t got[3] = {0, 0, 0};
        CHECK(nc::quantColor(4) == 0x00FF00 && nc::of(nc::kQuant, 1, 0, 2.0, 0, 0) == 0x00FF00 && nc::quantColor(8) == 0x3A48F5);
        CHECK(nc::quantPalette(0x00FF00, got) && got[0] == 0x00FF00 && got[1] == 0xFFFFFF && got[2] == 0x0000FF);
        // 32nd and 6144th share a colour: the first one's.
        CHECK(nc::quantPalette(0xFF6A00, got) && got[2] == 0x652800 && !nc::quantPalette(0x123456, got));
        nc::setQuantColors(nc::kDefaultQuantColors);
        CHECK(nc::quantColor(4) == 0xF9393F);
    }
    // Copy and paste: colours as text and back.
    {
        const uint32_t two[2] = {0x123456, 0xABCDEF};
        CHECK(nc::hexText(two, 2) == "123456,ABCDEF" && nc::hexText(two, 1) == "123456");
        std::vector<uint32_t> c;
        CHECK(nc::parseHexColors("#FF0000", c) && c.size() == 1 && c[0] == 0xFF0000);
        CHECK(nc::parseHexColors("0xff00ff", c) && c.size() == 1 && c[0] == 0xFF00FF);
        CHECK(nc::parseHexColors("0xFF12ab34", c) && c.size() == 1 && c[0] == 0x12AB34);  // FlxColor's: the alpha dropped
        CHECK(nc::parseHexColors(" FF0000, 00FF00;0000FF\n", c) && c.size() == 3 && c[1] == 0x00FF00 && c[2] == 0x0000FF);
        c = {7};
        CHECK(!nc::parseHexColors("GG0000", c) && !nc::parseHexColors("", c) && !nc::parseHexColors("12345", c) &&
              !nc::parseHexColors("FF0000,nope", c) && c.size() == 1 && c[0] == 7);
    }
    // Saved presets: names cleaned (no "|", no control characters, 40 bytes
    // of whole letters), one line each, and back.
    {
        CHECK(nc::cleanPresetName("  a|b\tc  ") == "abc" && nc::cleanPresetName("") == "Preset" && nc::cleanPresetName("|||") == "Preset");
        CHECK(nc::cleanPresetName(std::string(41, 'a')).size() == 40);
        std::string cedillas;
        for (int k = 0; k < 20; ++k) cedillas += "\xC3\xA7";  // 40 bytes
        CHECK(nc::cleanPresetName(cedillas) == cedillas && nc::cleanPresetName("a" + cedillas).size() == 39 &&
              nc::cleanPresetName(cedillas + "a") == cedillas);
        nc::SavedPreset p;
        p.name = "Warm";
        for (int i = 0; i < 12; ++i) p.colors.push_back(uint32_t(i) * 0x111111u);
        const std::string line = nc::presetText(p);
        CHECK(line.rfind("A|Warm|000000,111111,", 0) == 0);
        nc::SavedPreset back;
        CHECK(nc::parsePreset(line, back) && back.name == "Warm" && !back.quants && back.colors == p.colors);
        p.quants = true;  // a quants' preset has 60 colours, not 12
        CHECK(!nc::parsePreset(nc::presetText(p), back) && !nc::parsePreset("X|a|FF0000", back) && !nc::parsePreset("A|", back));
        p.colors.assign(size_t(nc::kQuantCount * 3), 0xFEDCBA);
        CHECK(nc::parsePreset(nc::presetText(p), back) && back.quants && back.colors.size() == 60 && back.colors[59] == 0xFEDCBA);
    }
    // The palette to pick from (JS Engine's noteColorMenu/palette.png).
    CHECK(nc::kPalette[0][0] == 0x000000 && nc::kPalette[0][2] == 0xFF0000 && nc::kPalette[1][0] == 0xFFFFFF && nc::kPalette[3][15] == 0x7F3F4D);
}

// Issue #104: Options > Colorblind filter - Machado's simulation and the
// daltonization made from it, on linear RGB.
static void testColorblind() {
    namespace cb = colorblind;
    using Rgb = std::array<float, 3>;
    auto apply = [](const cb::Matrix& m, Rgb c) {
        Rgb o{};
        for (int r = 0; r < 3; ++r) o[r] = std::clamp(m[r * 3] * c[0] + m[r * 3 + 1] * c[1] + m[r * 3 + 2] * c[2], 0.0f, 1.0f);
        return o;
    };
    auto near = [](float a, float b) { return std::fabs(a - b) < 1e-4f; };
    // Off, or a kind there is not: the colours as they are, either way.
    CHECK(cb::correction(cb::kOff) == cb::kIdentity && cb::simulation(cb::kOff) == cb::kIdentity);
    CHECK(cb::screenMatrix(cb::kOff, true) == cb::kIdentity && cb::correction(4) == cb::kIdentity && cb::simulation(-1) == cb::kIdentity);
    for (int k = cb::kProtanopia; k < cb::kKindCount; ++k) {
        const Rgb gs = apply(cb::simulation(k), {0.5f, 0.5f, 0.5f}), gc = apply(cb::correction(k), {0.5f, 0.5f, 0.5f});
        CHECK(near(gs[0], 0.5f) && near(gs[1], 0.5f) && near(gs[2], 0.5f));  // greys stay grey
        CHECK(near(gc[0], 0.5f) && near(gc[1], 0.5f) && near(gc[2], 0.5f));
        CHECK(cb::screenMatrix(k, true) == cb::simulation(k) && cb::screenMatrix(k, false) == cb::correction(k));
    }
    // c + E(c - Sc): red-blind and green-blind keep red as it is and move
    // what they miss into green and blue; blue-blind keeps blue.
    const cb::Matrix p = cb::correction(cb::kProtanopia), d = cb::correction(cb::kDeuteranopia), t = cb::correction(cb::kTritanopia);
    CHECK(near(p[0], 1) && near(p[1], 0) && near(p[2], 0) && near(p[3], 0.478897f) && near(p[4], 0.476911f) && near(p[8], 1.09141f));
    CHECK(near(d[0], 1) && near(d[3], 0.16279f) && near(d[4], 0.725047f) && near(d[6], 0.454695f) && near(d[7], -0.645392f));
    CHECK(near(t[0], 0.741159f) && near(t[1], -0.407208f) && near(t[2], 0.666049f) && near(t[6], 0) && near(t[8], 1));
    // What it is for: red and green, which a green-blind player sees as one
    // yellow, get apart on the blue-yellow axis they do see...
    auto blueShare = [](Rgb c) { return c[2] / (c[0] + c[1] + c[2]); };
    const cb::Matrix sd = cb::simulation(cb::kDeuteranopia);
    const float before = std::fabs(blueShare(apply(sd, {1, 0, 0})) - blueShare(apply(sd, {0, 1, 0})));
    const float after = std::fabs(blueShare(apply(sd, apply(d, {1, 0, 0}))) - blueShare(apply(sd, apply(d, {0, 1, 0}))));
    CHECK(before < 0.05f && after > 0.3f);
    // ...and blue and green, alike to a blue-blind player, on red-green.
    auto redShare = [](Rgb c) { return c[0] / (c[0] + c[1] + c[2]); };
    const cb::Matrix st = cb::simulation(cb::kTritanopia);
    const float tb = std::fabs(redShare(apply(st, {0, 0, 1})) - redShare(apply(st, {0, 1, 0})));
    const float ta = std::fabs(redShare(apply(st, apply(t, {0, 0, 1}))) - redShare(apply(st, apply(t, {0, 1, 0}))));
    CHECK(tb < 0.01f && ta > 0.3f);
}

// Note counts of any size (issue #36): exact, with no top, never wrapping around.
static void testCounts() {
    Count a(UINT64_MAX);
    a += Count(1);
    CHECK(!a.fits64() && a.w[1] == 1 && a.w[0] == 0);
    CHECK(a.str() == "18446744073709551616" && a.grouped() == "18,446,744,073,709,551,616");
    Count top;
    const char* kTop = "115792089237316195423570985008687907853269984665640564039457584007913129639935";  // 2^256 - 1
    CHECK(Count::parse(kTop, top) && top.hi.empty() && top.str() == kTop && top.bits() == 256 && top == Count::allOnes(256));
    Count p256;
    CHECK(Count::parse("115792089237316195423570985008687907853269984665640564039457584007913129639936", p256));  // 2^256
    CHECK(p256 == top + Count(1) && p256.hi.size() == 1 && p256.hi[0] == 1 && p256.bits() == 257 && p256 > top);
    CHECK((p256 - Count(1)) == top && (p256 - top) == Count(1) && (p256 - top).hi.empty());
    CHECK(!Count::parse("12a", top) && !Count::parse("", top));
    // Counts as a person types them: digits with separators, or a power and
    // what is added or taken away (the chart editor, --max-notes --notes).
    Count e;
    CHECK(Count::parseExpr("1,234,567", e) && e == Count(1234567) && Count::parseExpr("1_000 000'000", e) && e == Count(1000000000));
    CHECK(Count::parseExpr("2^65536-1", e) && e == Count::allOnes(65536) && Count::parseExpr("2^256", e) && e == p256);
    CHECK(Count::parseExpr("10^100", e) && e.str() == "1" + std::string(100, '0') && Count::parseExpr("10^3+7", e) && e == Count(1007));
    CHECK(Count::parseExpr("3^40", e) && e.str() == "12157665459056928801" && Count::parseExpr("1^999", e) && e == Count(1) &&
          Count::parseExpr("0^0", e) && e == Count(1) && Count::parseExpr("0^5", e) && e.isZero());
    CHECK(Count::parseExpr("16^3", e) && e == Count(4096) && Count::parseExpr("2^1000000", e) && e.bits() == 1000001);
    CHECK(!Count::parseExpr("2^3-9", e) && !Count::parseExpr("2^", e) && !Count::parseExpr("^5", e) && !Count::parseExpr("x", e) &&
          !Count::parseExpr("5000000000^2", e) && !Count::parseExpr("2^99999999999999999999", e));
    CHECK(!Count::parseExpr("3^10000000", e));  // millions of digits by multiplying: refused, never a long wait
    // No top: 2^65,536 - 1 (the 2.4 charts' count), 19,729 digits, and on past it.
    const Count mx = Count::allOnes(65536);
    CHECK(mx.bits() == 65536 && mx.words() == 1024 && Count::allOnes(0).isZero() && Count::allOnes(70) == Count(1).shiftLeft(70) - Count(1));
    const std::string mxs = mx.str();
    CHECK(mxs.size() == 19729 && mxs.compare(0, 40, "2003529930406846464979072351560255750447") == 0 &&
          mxs.compare(mxs.size() - 20, 20, "45587895905719156735") == 0);
    Count back256;
    CHECK(Count::parse(mxs, back256) && back256 == mx);
    std::string past = mxs;
    past.back() = char(past.back() + 1);  // 2^65,536 (...735 + 1)
    Count p65536;
    CHECK(Count::parse(past, p65536) && p65536 == mx + Count(1) && p65536 == Count(1).shiftLeft(65536) && p65536.bits() == 65537);
    CHECK(mx.times(2) == mx + mx && mx.times(2).bits() == 65537 && Count(1).shiftLeft(1000000).bits() == 1000001 &&
          (Count(1).shiftLeft(1000000) - Count(1)) == Count::allOnes(1000000));
    CHECK(mx.shown() == "2.00353e19728" && Count(1234567).shown() == "1,234,567" && Count().shown() == "0");
    CHECK(top.shown() == top.grouped() && p256.shown().find('e') == std::string::npos);  // 78 digits: every one
    // Counts written for people (issue #104): Conway and Wechsler's -illion names...
    CHECK(illionName(0) == "thousand" && illionName(1) == "million" && illionName(3) == "trillion" && illionName(4) == "quadrillion" &&
          illionName(9) == "nonillion" && illionName(10) == "decillion" && illionName(11) == "undecillion" &&
          illionName(13) == "tredecillion" && illionName(15) == "quinquadecillion" && illionName(16) == "sedecillion" &&
          illionName(17) == "septendecillion" && illionName(19) == "novendecillion" && illionName(20) == "vigintillion" &&
          illionName(21) == "unvigintillion" && illionName(23) == "tresvigintillion" && illionName(26) == "sesvigintillion" &&
          illionName(27) == "septemvigintillion" && illionName(30) == "trigintillion" && illionName(88) == "octooctogintillion" &&
          illionName(100) == "centillion" && illionName(103) == "trescentillion" && illionName(106) == "sexcentillion" &&
          illionName(999) == "novenonagintanongentillion" && illionName(1000) == "millinillion" &&
          illionName(1001) == "millimillion" && illionName(1010) == "millidecillion" && illionName(1000000) == "millinillinillion" &&
          illionName(2000) == "billinillion");
    {  // ...the styles and the delimiter (the game's setting put back after)
        CountFormat& cf = countFormat();
        const CountFormat saved = cf;
        cf = CountFormat{};
        const Count trillion = Count(1000000000000ull), q = Count(1560000000000000ull);
        CHECK(fmtCount(Count(879871)) == "879,871" && fmtCount(Count(0)) == "0" && fmtCount(Count(999)) == "999");
        CHECK(fmtCount(Count(999999999999ull)) == "999,999,999,999" && fmtCount(trillion) == "1 trillion" &&
              fmtCount(q) == "1.56 quadrillion" && fmtCount(Count(5340000000000000000ull).times(1000000000)) == "5.34 octillion");
        CHECK(fmtCount(Count(1999999999999999ull)) == "1.99 quadrillion");  // cut, never rounded up to 2
        CHECK(fmtCount(mx) == "2 sextilliquinquaseptuagintaquingentillion");  // 10^19,728
        CHECK(fmtCount(Count(1).shiftLeft(10)) == "1,024" && fmtCount(Count(12345), false) == "12345");
        cf.fromThousand = true;
        CHECK(fmtCount(Count(1340)) == "1.34 thousand" && fmtCount(Count(7450000000ull)) == "7.45 billion" &&
              fmtCount(Count(999)) == "999" && fmtCount(Count(879871)) == "879.87 thousand" && fmtCount(Count(1000)) == "1 thousand");
        cf.fromThousand = false;
        cf.style = CountFormat::kScientific;
        CHECK(fmtCount(q) == "1.56e15" && fmtCount(Count(5300000000000ull)) == "5.3e12" && fmtCount(Count(879871)) == "879,871" &&
              fmtCount(mx) == "2e19728");
        cf.style = CountFormat::kFull;
        // Full: every digit however many (#104: never a power of ten), the same text when written again (kept).
        const std::string mxAll = fmtCount(mx);
        CHECK(fmtCount(q) == "1,560,000,000,000,000" && mxAll == mx.grouped() && mxAll.size() == 26305 &&
              mxAll.rfind("2,003,529,930,406,846,464,979,072,351,560,255,750,447,825,47", 0) == 0 &&
              fmtCount(mx) == mxAll && fmtCount(mx, false) == mx.str() && fmtCount(p256).find('e') == std::string::npos);
        for (int k = 0; k < 40; ++k) CHECK(fmtCount(mx - Count(uint64_t(k))) == (mx - Count(uint64_t(k))).grouped());  // past what is kept
        cf.grouped = false;
        CHECK(fmtCount(q) == "1560000000000000" && fmtInt(-1234567) == "-1234567");
        cf = CountFormat{};
        ScoreCount sc;
        sc.add(Count(1234567));
        CHECK(fmtScore(sc) == "1,234,567" && fmtInt(-1234567) == "-1,234,567" && fmtCountLL(-1500) == "-1,500" &&
              fmtScore(-25) == "-25" && fmtScore(LLONG_MIN) == "-9.22 quintillion");
        cf.groupedScore = false;
        CHECK(fmtScore(sc) == "1234567" && fmtScore(1234567LL) == "1234567" && fmtCount(Count(1234567)) == "1,234,567");
        sc.sub(Count(2234567));
        CHECK(fmtScore(sc) == "-1000000");
        cf = CountFormat{};
        // The numbers in what scripts write: counts grouped, the rest let be.
        CHECK(groupNumbersInText("Notes: 1839929 / 2000") == "Notes: 1,839,929 / 2,000" &&
              groupNumbersInText("pi 3.14159, 1080p, v2048, 0x1F40, #FF0000") == "pi 3.14159, 1080p, v2048, 0x1F40, #FF0000" &&
              groupNumbersInText("x1000 combo, 12345.678") == "x1,000 combo, 12,345.678" &&
              groupNumbersInText("1,234,567 already") == "1,234,567 already" && groupNumbersInText("-98765") == "-98,765" &&
              groupNumbersInText("abc 123") == "abc 123" && groupNumbersInText("") == "");
        // JS Engine's and flixel's functions for scripts.
        CHECK(flxFormatMoney(1234567.891) == "1,234,567.89" && flxFormatMoney(1234567.891, false) == "1,234,567" &&
              flxFormatMoney(1234567.5, true, false) == "1.234.567,50" && flxFormatMoney(-5) == "-5.00" && flxFormatMoney(0, false) == "0");
        CHECK(flxFormatTime(67) == "1:07" && flxFormatTime(67.25, true) == "1:07.25" && flxFormatTime(-3) == "0:00");
        CHECK(compactNumber(999.567) == "999.56" && compactNumber(1340) == "1.34 thousand" && compactNumber(1.56e15) == "1.56 quadrillion" &&
              compactNumber(12) == "12");
        CHECK(scriptFormatNumber(1234567.9) == "1,234,567" && scriptFormatNumber(-2500) == "-2,500" &&
              scriptFormatNumber(1.56e15) == "1.56 quadrillion");
        cf = saved;
    }
    // Sums and products carry through every word, and back.
    Count big = Count(1).shiftLeft(5000);  // 2^5000
    CHECK(big.bits() == 5001 && (big - Count(1)).bits() == 5000 && (big - Count(1)) + Count(1) == big);
    CHECK(big.times(3) == big + big + big && big.times(3).divSmall(3) == 0);
    Count third = big.times(3);
    third.divSmall(3);
    CHECK(third == big);
    Count acc;
    acc.addTimes(big, 350);
    CHECK(acc == big.times(350) && acc > big && Count(5) < big && !(big < big));
    CHECK((Count(5) - Count(7)).isZero() && Count(7) - Count(5) == Count(2) && (Count(3) - big).isZero());
    CHECK(Count(3560023825730ull).times(350).str() == "1246008339005500");
    Count p128;
    p128.w[2] = 1;  // 2^128
    CHECK(p128.str() == "340282366920938463463374607431768211456");
    CHECK((p128 - Count(1)).str() == "340282366920938463463374607431768211455");
    CHECK(Count(10) < p128 && p128 > Count(UINT64_MAX) && Count(4) <= Count(4));
    CHECK(near(Count(1000).toDouble(), 1000.0) && near(p128.toDouble() / 3.4028236692093846e38, 1.0));
    CHECK(near(Count(1).shiftLeft(1000).toDouble() / std::ldexp(1.0, 1000), 1.0) && mx.toDouble() == DBL_MAX);
    CHECK(Count::fromDouble(1e30).str().size() == 31 && Count::fromDouble(-5).isZero() &&
          Count::fromDouble(1e300).bits() == 997 && near(Count::fromDouble(1e300).toDouble() / 1e300, 1.0));
    // Ratios and powers of ten at any size (accuracy, the screen).
    CHECK(near(Count::ratio(Count(1), Count(4)), 0.25) && near(Count::ratio(mx, mx), 1.0) &&
          near(Count::ratio(big, big.times(4)), 0.25) && Count::ratio(Count(), Count()) == 0.0);
    CHECK(near(mx.log10(), 19728.30179583467, 1e-8) && near(Count(1000).log10(), 3.0));
    // Variable-length numbers of any size: 2^65,536 - 1 takes 9,363 bytes, and 2^65,536 one more bit.
    std::string v;
    mx.appendVarint(v);
    CHECK(v.size() == 9363 && uint8_t(v.back()) == 0x03);
    const unsigned char* q = reinterpret_cast<const unsigned char*>(v.data());
    Count back;
    CHECK(Count::readVarint(q, q + v.size(), back) == Count::Read::Ok && back == mx && q == reinterpret_cast<const unsigned char*>(v.data()) + v.size());
    std::string over(9362, char(0x80));
    over += char(0x04);  // bit 65,536
    q = reinterpret_cast<const unsigned char*>(over.data());
    CHECK(Count::readVarint(q, q + over.size(), back) == Count::Read::Ok && back == p65536 && q == reinterpret_cast<const unsigned char*>(over.data()) + over.size());
    std::string v256;
    top.appendVarint(v256);
    q = reinterpret_cast<const unsigned char*>(v256.data());
    CHECK(v256.size() == 37 && Count::readVarint(q, q + v256.size(), back) == Count::Read::Ok && back == top);
    std::string cut = v.substr(0, 10);
    q = reinterpret_cast<const unsigned char*>(cut.data());
    CHECK(Count::readVarint(q, q + cut.size(), back) == Count::Read::Truncated);
    std::string small;
    Count(300).appendVarint(small);
    CHECK(small == std::string("\xAC\x02", 2));  // LEB128, as iutk and protobuf write it
    std::string zeros("\x80\x80\x00", 3);  // a long way of writing 0
    q = reinterpret_cast<const unsigned char*>(zeros.data());
    CHECK(Count::readVarint(q, q + zeros.size(), back) == Count::Read::Ok && back.isZero() && back.hi.empty());
    // A table keeps each different count once.
    CountTable table;
    const uint32_t i0 = table.intern(big), i1 = table.intern(mx), i2 = table.intern(Count(1).shiftLeft(5000));
    CHECK(i0 == 0 && i1 == 1 && i2 == 0 && table.size() == 2 && table[1] == mx);
    // Counts added up many at a time (issue #123): the same as one by one,
    // past a machine word of small ones and past the big ones kept apart.
    {
        std::vector<Count> bigs;
        for (int k = 0; k < 12; ++k) bigs.push_back(Count(1).shiftLeft(size_t(3000 + 97 * k)) + Count(uint64_t(k)));
        CountTally tally;
        Count direct;
        for (int i = 0; i < 5000; ++i) {
            const Count& b = bigs[size_t((i * 7) % 12)];
            tally.addBig(b);
            direct += b;
            const uint64_t small = i % 3 ? UINT64_MAX / 3 : uint64_t(i);
            tally.add(small);
            direct += Count(small);
        }
        CHECK(tally.total() == direct);
        Count onTop(5);
        tally.addTo(onTop);
        CHECK(onTop == direct + Count(5));
    }
    // A score below zero.
    ScoreCount sc;
    sc.add(5);
    sc.sub(15);
    CHECK(sc.negative() && sc.str() == "-10" && sc.satLL() == -10);
    sc.set(1234.0);
    CHECK(!sc.negative() && sc.grouped() == "1,234");

    // A note that counts for more notes than fit in it, and stacks adding up past 32 bits.
    Chart c;
    c.keys = 4;
    Note n;
    n.time = 100;
    n.side = 1;
    c.notes.push_back(n);
    c.setCount(c.notes.back(), Count(5000000000ull));
    c.notes.push_back(n);  // stacked on it: one more
    n.time = 400;
    c.notes.push_back(n);
    c.setCount(c.notes.back(), p128);
    c.finalize(120);
    CHECK(c.notes.size() == 2 && (c.notes[0].flags & kFlagBigCount) && c.countOf(c.notes[0]) == Count(5000000001ull));
    CHECK(c.countOf(c.notes[1]) == p128 && c.playerNotes == p128 + Count(5000000001ull));
    Session s;
    SessionConfig bot;
    bot.botplay = true;
    s.init(c, bot);
    for (double t = 0; t <= 1000; t += 16) s.update(t);
    CHECK(s.totalPlayerNotes == c.playerNotes && s.judged() == c.playerNotes && s.counts[kDivine] == c.playerNotes);
    CHECK(s.score.gained == c.playerNotes.times(350) && s.combo == c.playerNotes && s.misses.isZero());
    // Missed, they count as misses in full.
    s.init(c, SessionConfig{});
    s.update(2000);
    CHECK(s.misses == c.playerNotes && s.score.negative() && s.score.magnitude() == c.playerNotes.times(10));
    // WR mode (issues #48 and #51): a chart with compressed spam (a note of
    // the file worth more than one: iutk's counts, .raid's stacks, God's
    // Hand's count files before 2.5.0) or with note multiplier events is not
    // for world records; notes listed one by one, stacked or not, are.
    {
        CHECK(wrModeRefusal(c) == WrRefusal::kWrPlayable);  // c's counts: notes listed, as the game stacks them
        Chart spam = c;
        spam.compressedSpam = true;
        CHECK(wrModeRefusal(spam) == WrRefusal::kCompressedSpam);
        Chart plain = simpleChart();
        CHECK(wrModeRefusal(plain) == WrRefusal::kWrPlayable);
        plain.events.push_back({50, "Change Note Multiplier", "1000", ""});
        CHECK(wrModeRefusal(plain) == WrRefusal::kMultipliers);
    }

    // Counts past every machine number: a stack of 2^65,535 and 2^65,535 - 1
    // is exactly 2^65,536 - 1, and the totals go on past it (no top); the
    // stack's sums along the way are not kept, and equal counts share one copy.
    const Count half = Count(1).shiftLeft(65535);
    Chart h;
    h.keys = 4;
    Note hn;
    hn.side = 1;
    hn.time = 100;
    h.notes.push_back(hn);
    h.setCount(h.notes.back(), half);
    hn.time = 100.5;
    h.notes.push_back(hn);
    h.setCount(h.notes.back(), half - Count(1));
    hn.time = 400;
    h.notes.push_back(hn);
    h.setCount(h.notes.back(), half);
    CHECK(h.bigCounts.size() == 2 && h.notes[2].count32() == h.notes[0].count32());
    h.finalize(120);
    const Count all = mx + half;  // 2^65,536 - 1 + 2^65,535: past 2.4's top
    CHECK(h.notes.size() == 2 && h.countOf(h.notes[0]) == mx && h.countOf(h.notes[1]) == half && h.playerNotes == all &&
          h.bigCounts.size() == 3);
    s.init(h, bot);
    for (double t = 0; t <= 1000; t += 16) s.update(t);
    CHECK(s.totalPlayerNotes == all && s.judged() == all && s.combo == all && s.maxCombo == all && s.score.gained == all.times(350) &&
          near(s.accuracy(), 1.0) && s.rank() == "S+");
    s.init(h, SessionConfig{});
    s.update(2000);
    CHECK(s.misses == all && near(s.accuracy(), 0.0) && s.score.negative() && s.score.magnitude() == all.times(10));
}

static void testSession() {
    Chart c = simpleChart();
    Session s;
    s.init(c, SessionConfig{});
    CHECK(s.totalPlayerNotes == 5);
    s.update(900);
    s.press(0, 1000);             // perfect
    s.release(0, 1050);
    s.update(1100);
    CHECK(s.counts[kDivine] == 1);
    bool oppHit = false;
    for (auto& e : s.events) oppHit |= e.type == GameEvent::OpponentHit;
    CHECK(oppHit);
    s.events.clear();
    s.press(1, 1600);             // 100 ms late -> Mortal
    s.release(1, 1650);
    CHECK(s.counts[kMortal] == 1);
    s.press(2, 1990);             // hold start
    s.update(2500);
    CHECK(s.isHolding(1, 2));
    s.release(2, 2500);           // released 500 ms early -> dropped
    CHECK(s.misses == 1 && s.combo == 0);
    s.update(4300);               // lane 3 note at 4000 passes -> miss
    CHECK(s.misses == 2);
    s.press(0, 5000);             // mine
    s.release(0, 5010);
    CHECK(s.health < 1.0);
    s.update(7000);               // last note missed
    CHECK(s.misses == 3);
    CHECK(s.allResolved());
    CHECK(s.accuracy() < 1.0 && s.rank() != "S+");

    // Ghost tapping off punishes empty presses.
    SessionConfig strict;
    strict.ghostTapping = false;
    s.init(c, strict);
    s.press(3, 100);
    CHECK(s.misses == 1);

    // Botplay clears everything perfectly.
    SessionConfig bot;
    bot.botplay = true;
    s.init(c, bot);
    for (double t = 0; t <= 8000; t += 16.6) s.update(t);
    CHECK(s.misses == 0 && s.counts[kDivine] == 5);
    CHECK(near(s.accuracy(), 1.0));
    CHECK(s.rank() == "S+" && s.clearLabel() == "SFC");

    // Hold auto hits (issue #242). Hold 1 arrow: a held key hits its own
    // lane's notes as they come, on time; a mine passes; the other lanes are
    // pressed as ever.
    SessionConfig holdOne;
    holdOne.holdAutoHits = 2;
    s.init(c, holdOne);
    s.press(0, 700);  // nothing in reach yet: a ghost tap
    for (double t = 700; t <= 8000; t += 16.6) s.update(t);
    CHECK(s.counts[kDivine] == 1 && s.misses == 4);  // lane 0's note; lanes 1 to 3 missed
    // Hold all arrows: nothing while a key is up; then every lane's notes,
    // the held note held to its end.
    SessionConfig holdAll;
    holdAll.holdAutoHits = 1;
    s.init(c, holdAll);
    for (int l = 0; l < 3; ++l) s.press(l, 500);
    for (double t = 500; t <= 1700; t += 16.6) s.update(t);
    CHECK(s.counts[kDivine] == 0 && s.misses == 2);  // 1000 and 1500 missed: lane 3 was up
    s.press(3, 1700);
    for (double t = 1700; t <= 8000; t += 16.6) s.update(t);
    CHECK(s.counts[kDivine] == 3 && s.misses == 2 && s.allResolved());
    // ... and a key let go stops it for every lane.
    s.init(c, holdAll);
    for (int l = 0; l < 4; ++l) s.press(l, 500);
    for (double t = 500; t <= 1100; t += 16.6) s.update(t);
    CHECK(s.counts[kDivine] == 1);
    s.release(3, 1100);
    for (double t = 1100; t <= 1800; t += 16.6) s.update(t);
    CHECK(s.counts[kDivine] == 1 && s.misses == 1);  // lane 1 held, its note at 1500 missed
    // Off, as before: a held key hits nothing.
    s.init(c, SessionConfig{});
    s.press(0, 700);
    for (double t = 700; t <= 1300; t += 16.6) s.update(t);
    CHECK(s.counts[kDivine] == 0 && s.misses == 1);

    // GHX7BIG1 arbitrary-precision BigInt nested Zstd container (> 2^64 notes)
    {
        const std::filesystem::path dir = std::filesystem::temp_directory_path() / "gh7_big_test";
        std::filesystem::remove_all(dir);
        std::filesystem::create_directories(dir);
        auto zpack = [](const std::string& raw, int lvl) -> std::string {
            std::string out(ZSTD_compressBound(raw.size()) + 64, '\0');
            size_t n = ZSTD_compress(out.data(), out.size(), raw.data(), raw.size(), lvl);
            CHECK(!ZSTD_isError(n));
            out.resize(n);
            return out;
        };
        auto mkRec = [](double t, uint8_t lane, float hold = 0.0f) {
            std::string r(16, '\0');
            std::memcpy(r.data(), &t, 8);
            r[8] = char(lane);
            std::memcpy(r.data() + 9, &hold, 4);
            return r;
        };
        const int leafBits = 12, fanBits = 8, depth = 8; // 2^12 leaf, 2^76 top block capacity
        const size_t leafCap = size_t(1) << leafBits;
        const size_t fanout = size_t(1) << fanBits;
        Count totalSpam(1);
        totalSpam.shiftLeft(76); // 75,557,863,725,914,323,419,136 (> 2^64)
        const Count expectedTotal = Count(3) + totalSpam;

        const std::string recA = mkRec(100.0, 0);
        const std::string recB = mkRec(200.0, 1);
        const std::string recC = mkRec(300.0, 2);
        const std::string recSpam = mkRec(500.0, 4);

        // Leaf 0: [3 explicit notes in section 0, leafCap-3 copies of spam note in section 1]
        std::string raw0;
        raw0.reserve(leafCap * 16);
        raw0 += recA + recB + recC;
        for (size_t i = 3; i < leafCap; ++i) raw0 += recSpam;
        const std::string zLeaf0 = zpack(raw0, 3);

        // Uniform spam leaf (leafCap copies of recSpam) and pure uniform internal frames u[0..7]
        std::string rawSpam;
        rawSpam.reserve(leafCap * 16);
        for (size_t i = 0; i < leafCap; ++i) rawSpam += recSpam;
        std::vector<std::string> u(depth + 1);
        u[0] = zpack(rawSpam, 3);
        for (int d = 1; d <= depth; ++d) {
            std::string inner;
            inner.reserve(fanout * u[d - 1].size());
            for (size_t k = 0; k < fanout; ++k) inner += u[d - 1];
            u[d] = zpack(inner, 3);
        }
        // Build leading mixed branch [leaf0, (fanout-1) * u] up to depth
        std::string lead = zLeaf0;
        for (int d = 1; d <= depth; ++d) {
            std::string inner = lead;
            for (size_t k = 1; k < fanout; ++k) inner += u[d - 1];
            lead = zpack(inner, 3);
        }
        // Block 1 has count = totalSpam (1 uniform u[depth]) except offset by 3 -> 2 top blocks:
        // Block 0 covers [0, 2^76): lead
        // Block 1 covers [2^76, 2^76 + 3): just 3 notes in trailing partial leaf
        std::string rawTail = recSpam + recSpam + recSpam;
        std::string tail = zpack(rawTail, 3);
        for (int d = 1; d <= depth; ++d) tail = zpack(tail, 3);

        const std::string metaJson =
            std::string(R"({"song":{"song":"BigTest","bpm":120,"speed":4,"needsVoices":false},)") +
            R"("types":[],"stage":{"player1":"bf","player2":"dad","gfVersion":"gf","stage":"stage"},)" +
            R"("events":[],"sections":[{"lengthInSteps":16,"mustHitSection":true},)" +
            R"({"lengthInSteps":16,"mustHitSection":false,"changeBPM":true,"bpm":120000,"sectionBeats":4000}],)" +
            R"("starts":["0","3",")" + expectedTotal.str() + R"("]})";
        const std::string metaZ = zpack(metaJson, 3);

        auto writeGhx7File = [&](const std::filesystem::path& p, const std::string& b0, const std::string& b1, uint32_t tailTerm) {
            std::ofstream f(p, std::ios::binary);
            f.write("GHX7BIG1", 8);
            const uint8_t hdr[4] = {uint8_t(leafBits), uint8_t(fanBits), uint8_t(depth), 0};
            f.write(reinterpret_cast<const char*>(hdr), 4);
            auto w32 = [&](uint32_t v) { f.write(reinterpret_cast<const char*>(&v), 4); };
            w32(uint32_t(metaZ.size()));
            f.write(metaZ.data(), metaZ.size());
            w32(uint32_t(b0.size()));
            f.write(b0.data(), b0.size());
            w32(uint32_t(b1.size()));
            f.write(b1.data(), b1.size());
            w32(tailTerm);
        };

        const std::filesystem::path okPath = dir / "big7.ghx";
        writeGhx7File(okPath, lead, tail, 0);
        CHECK(isSplitGhxFile(okPath.string()));
        CHECK(isGhxChart(okPath.string()));
        SplitGhxInfo binfo;
        std::string berr;
        CHECK(readSplitGhxInfo(okPath.string(), binfo, berr) && binfo.version == 7 && binfo.notes == expectedTotal);

        std::string bsk;
        StreamedNotes bsn;
        bool bListed = false;
        CHECK(readSplitGhx(okPath.string(), bsk, bsn, berr, nullptr, &bListed, 1000, 1000) && bListed);
        CHECK(streamedTotal(bsn) == expectedTotal);

        Chart bigChart;
        CHECK(loadChartFile(okPath.string(), "Normal", bigChart, berr));
        CHECK((bigChart.playerNotes + bigChart.opponentNotes) == expectedTotal);
        CHECK(!bigChart.compressedSpam && bigChart.notes.size() == 4);

        Session bigSess;
        bigSess.init(bigChart, SessionConfig{});
        bigSess.setCpu(true, -1e9);
        for (double t = 0; t <= 1000; t += 16.6) bigSess.update(t);
        CHECK((bigSess.judged() + bigSess.opponentHits) == expectedTotal && bigSess.misses == 0);

        // Tamper checks: corrupt block 1 count mismatch and trailing non-zero terminator must be rejected
        const std::filesystem::path badPath1 = dir / "bad1.ghx";
        writeGhx7File(badPath1, lead, zpack(recSpam, 3), 0);
        CHECK(!readSplitGhx(badPath1.string(), bsk, bsn, berr, nullptr, &bListed, 1000, 1000));
        const std::filesystem::path badPath2 = dir / "bad2.ghx";
        writeGhx7File(badPath2, lead, tail, 1);
        CHECK(!readSplitGhxInfo(badPath2.string(), binfo, berr));
        std::filesystem::remove_all(dir);
    }
    // Split JSON charts (issue #285): <base>.json + <base>-1.json + <base>-2.json
    {
        const std::filesystem::path dir = std::filesystem::temp_directory_path() / "gh_split_json_test";
        std::filesystem::remove_all(dir);
        std::filesystem::create_directories(dir);
        auto writeF = [&](const char* name, const char* body) {
            std::ofstream f(dir / name);
            f << body;
        };
        writeF("Chart.json", R"({"song":{"song":"Split","bpm":120,"speed":2,"notes":[{"mustHitSection":true,"sectionNotes":[[100,0,0]]}]}})");
        writeF("Chart-1.json", R"({"song":{"song":"Split","bpm":120,"speed":2,"notes":[{"mustHitSection":true,"sectionNotes":[[200,1,0]]}]}})");
        writeF("Chart-2.json", R"({"song":{"song":"Split","bpm":120,"speed":2,"notes":[{"mustHitSection":true,"sectionNotes":[[300,2,0]]}]}})");
        Chart sc;
        std::string serr;
        CHECK(loadChartFile((dir / "Chart.json").string(), "Normal", sc, serr));
        CHECK(sc.notes.size() == 3);
        std::filesystem::remove_all(dir);
    }
    // CPU control (issue #243): the CPU plays every note on time, as the
    // bot; a key pressed meanwhile (the mine at 5000) presses nothing.
    s.init(c, SessionConfig{});
    s.setCpu(true, -1e9);
    CHECK(s.cpu() && !s.botplay());
    s.press(0, 5000);
    s.release(0, 5010);
    for (double t = 0; t <= 8000; t += 16.6) s.update(t);
    CHECK(s.misses == 0 && s.counts[kDivine] == 5 && s.allResolved() && s.health > 1.0);  // the mine passed
    {
        // CPU timing: up to 40 ms early or late, each note the same way every
        // play whatever the frames - still Sick!s in a 45 ms window.
        SessionConfig spread;
        spread.cpuSpreadMs = 40;
        s.init(c, spread);
        s.setCpu(true, -1e9);
        for (double t = 0; t <= 8000; t += 16.6) s.update(t);
        CHECK(s.misses == 0 && s.counts[kDivine] == 5);
        const std::vector<Session::HitError> errs = s.hitErrors;
        bool off = false, within = errs.size() == 5;
        for (const Session::HitError& h : errs) {
            off |= std::fabs(h.err) > 0.5f;
            within &= std::fabs(h.err) <= 40.01f;
        }
        CHECK(off && within);
        s.init(c, spread);
        s.setCpu(true, -1e9);
        for (double t = 0; t <= 8000; t += 7.3) s.update(t);
        bool same = s.hitErrors.size() == errs.size();
        for (size_t i = 0; same && i < errs.size(); ++i) same = s.hitErrors[i].err == errs[i].err;
        CHECK(same);
    }
    // On at 1200: the note at 1000 was the player's (missed). Off at 2500:
    // the hold the CPU kept at 2000 goes, no key holding it; the rest are the player's.
    s.init(c, SessionConfig{});
    for (double t = 0; t < 1200; t += 16.6) s.update(t);
    CHECK(s.misses == 1);
    s.setCpu(true, 1200);
    for (double t = 1200; t < 2500; t += 16.6) s.update(t);
    CHECK(s.counts[kDivine] == 2 && s.isHolding(1, 2));
    s.setCpu(false, 2500);
    CHECK(!s.cpu() && !s.isHolding(1, 2) && s.misses == 2);
    s.press(3, 4000);
    s.release(3, 4050);
    for (double t = 2500; t <= 8000; t += 16.6) s.update(t);
    CHECK(s.counts[kDivine] == 3 && s.misses == 3 && s.allResolved());
    // ... while a key held on it keeps the hold going.
    s.init(c, SessionConfig{});
    s.setCpu(true, -1e9);
    s.press(2, 1900);
    for (double t = 0; t < 2500; t += 16.6) s.update(t);
    s.setCpu(false, 2500);
    CHECK(s.isHolding(1, 2));
    for (double t = 2500; t <= 3100; t += 16.6) s.update(t);
    CHECK(!s.isHolding(1, 2) && s.misses == 0);

    // Playback rate widens windows in song time (constant in real time).
    SessionConfig fast;
    fast.rate = 1.5;
    s.init(c, fast);
    s.press(0, 1060);  // 60 ms song time = 40 ms real -> Divine
    CHECK(s.counts[kDivine] == 1);

    // Psych's options: hit windows, Rating Offset and Safe Frames.
    SessionConfig tight;
    tight.windows[kDivine] = 15;  // Sick! window 15 ms: 20 ms late is a Good
    s.init(c, tight);
    s.press(0, 1020);
    CHECK(s.counts[kGrace] == 1 && s.counts[kDivine] == 0);
    SessionConfig late;
    late.windows[kDivine] = 15;
    late.ratingOffset = 20;  // "you have to hit later": 20 ms late is on time
    s.init(c, late);
    s.press(0, 1020);
    CHECK(s.counts[kDivine] == 1);
    SessionConfig safe;
    safe.windows[kSinful] = 2.0 / 60.0 * 1000.0;  // Safe Frames 2: 33 ms either side
    s.init(c, safe);
    s.press(0, 1040);  // too late to hit
    s.release(0, 1050);
    CHECK(s.counts[kDivine] + s.counts[kGrace] + s.counts[kMortal] + s.counts[kSinful] == 0);
    s.update(1100);
    CHECK(s.misses == 1);

    // The chart editor's preview starting part-way (issue #36): the notes
    // before that point pass by, neither hit nor missed, and botplay plays on.
    s.init(c, bot);
    s.skipTo(1800);
    for (double t = 1800; t <= 8000; t += 16.6) s.update(t);
    CHECK(s.misses == 0);
    CHECK(s.counts[kDivine] == 3);  // the player's notes at 1000 and 1500 were before it
    CHECK(s.allResolved());

    // A note on a key whose sustain is still going (issue #36): the sustain
    // goes on to its own end, for the bot and for the opponent, whichever of
    // two overlapping holds ends first.
    {
        Chart o;
        o.keys = 4;
        auto add = [&](double t, float len, int side) {
            Note n;
            n.time = t;
            n.length = len;
            n.lane = 0;
            n.side = uint8_t(side);
            o.notes.push_back(n);
        };
        for (int side = 0; side < 2; ++side) {
            add(0, 1000, side);   // A: a long hold
            add(500, 0, side);    // B: a tap in the middle of it
            add(600, 100, side);  // C: a short hold inside it
        }
        o.finalize(120);
        Session ov;
        ov.init(o, bot);
        auto state = [&](int side, size_t i) { return ov.lane(side, 0)[i].state; };
        for (double t = 0; t <= 650; t += 10) ov.update(t);
        for (int side = 0; side < 2; ++side) {
            CHECK(state(side, 0) == kHolding);  // A still held after B and C were hit
            CHECK(state(side, 1) == kHit);
            CHECK(state(side, 2) == kHolding);
            CHECK(ov.isHolding(side, 0) && ov.activeHold(side, 0) == 0);  // A ends last: the lane's hold
        }
        for (double t = 660; t <= 800; t += 10) ov.update(t);
        for (int side = 0; side < 2; ++side) CHECK(state(side, 2) == kHeldDone && state(side, 0) == kHolding);
        CHECK(!ov.allResolved());
        for (double t = 810; t <= 1100; t += 10) ov.update(t);
        for (int side = 0; side < 2; ++side) CHECK(state(side, 0) == kHeldDone && !ov.isHolding(side, 0));
        CHECK(ov.allResolved() && ov.misses == 0);
        // A player letting go of the key lets go of every hold of the lane.
        SessionConfig human;
        ov.init(o, human);
        ov.press(0, 0);
        ov.update(300);
        CHECK(state(1, 0) == kHolding);
        ov.release(0, 300);
        CHECK(state(1, 0) == kDropped && ov.misses == 1);
    }

    // JS Engine's More Spammable Inputs (issue #65): a press with more than
    // two of its lane's notes in reach hits all of them; with two, only one.
    {
        Chart sp;
        sp.keys = 4;
        auto add = [&](double t, int lane) {
            Note n;
            n.time = t;
            n.lane = uint8_t(lane);
            n.side = 1;
            sp.notes.push_back(n);
        };
        for (int i = 0; i < 4; ++i) add(1000 + i * 10, 0);
        add(3000, 1);
        add(3010, 1);
        sp.finalize(120);
        Session e;
        e.init(sp, SessionConfig{});
        e.press(0, 1015);
        CHECK(e.judged() == 1);
        SessionConfig spam;
        spam.ezSpam = true;
        e.init(sp, spam);
        e.press(0, 1015);
        CHECK(e.judged() == 4 && e.combo == 4 && e.misses == 0);
        e.press(1, 3005);
        CHECK(e.judged() == 5);
        // Issue #134: notes come in reach as in JS Engine, half the window
        // early, so a key mashed through a stream hits each one near its time
        // instead of 166 ms early as a WACK taking health (a full combo with
        // no misses used to die).
        Chart st;
        st.keys = 4;
        for (int i = 0; i < 400; ++i) {
            Note n;
            n.time = 2000 + i * 5;
            n.side = 1;
            st.notes.push_back(n);
        }
        st.finalize(120);
        e.init(st, spam);
        for (double t = 1500; t < 4500; t += 50) {
            e.press(0, t);
            e.release(0, t + 25);
            e.update(t + 25);
        }
        CHECK(e.misses == 0 && e.combo == 400 && e.counts[kSinful] == 0 && e.counts[kMortal] == 0 && !e.dead &&
              e.health > 1.9);
        e.init(st, spam);
        e.press(0, 2000 - 120);  // 120 ms early: out of reach with the option
        CHECK(e.judged() == 0);
        e.init(st, SessionConfig{});
        e.press(0, 2000 - 120);  // in reach without it, as before
        CHECK(e.judged() == 1);
    }

    // JS Engine's health drain (issues #59 and #65): each note the opponent
    // hits takes its share while the health is above the floor (whatever it
    // is, when asked); a negative share gives health; the bar's top can be
    // raised (changeMaxHealth).
    {
        Chart d;
        d.keys = 4;
        for (int i = 0; i < 10; ++i) {
            Note n;
            n.time = 1000 + i * 100;
            n.side = 0;
            d.notes.push_back(n);
        }
        d.finalize(120);
        Session e;
        SessionConfig cfg;
        cfg.drain = 0.023;
        cfg.drainFloor = 0.9;
        e.init(d, cfg);
        e.update(1000);
        CHECK(near(e.health, 1.0 - 0.023));
        for (double t = 1100; t <= 2000; t += 100) e.update(t);
        CHECK(e.health > 0.9 - 0.023 && e.health <= 0.9 + 1e-9 && !e.dead);  // it stops once past the floor
        cfg.drainAlways = true;
        e.init(d, cfg);
        for (double t = 1000; t <= 2000; t += 100) e.update(t);
        CHECK(near(e.health, 1.0 - 10 * 0.023));
        cfg.drain = -0.05;
        cfg.drainAlways = false;
        e.init(d, cfg);
        for (double t = 1000; t <= 2000; t += 100) e.update(t);
        CHECK(near(e.health, 1.5));
        e.setHealth(5);
        CHECK(near(e.health, 2.0));
        e.maxHealth = 3;
        e.setHealth(5);
        CHECK(near(e.health, 3.0));
        e.setDrain(0, 0.1, false);  // a new opponent without health_drain
        e.init(d, SessionConfig{});
        for (double t = 1000; t <= 2000; t += 100) e.update(t);
        CHECK(near(e.health, 1.0));
    }
}

// Freeplay's Game Modifiers of issue #104: Play Both Sides, Jack Amount,
// Notes per hit, Health Gain/Loss and Instakill on Miss.
// The time bar's texts of issue #104 (JS Engine's types, decimals), the song percentage and
// the audio visualizer's time (#217).
static void testTimeTexts() {
    // Issue #241: H-Slice+JS's camera, sqrt(BPM / 120) times Psych's speed (a step of 15000 / BPM ms).
    CHECK(std::fabs(camBpmFactor(15000.0 / 120) - 1.0) < 1e-12 && std::fabs(camBpmFactor(15000.0 / 480) - 2.0) < 1e-12 &&
          std::fabs(camBpmFactor(15000.0 / 30) - 0.5) < 1e-12 && camBpmFactor(0) == 1.0 && camBpmFactor(-5) == 1.0 &&
          camBpmFactor(std::numeric_limits<double>::infinity()) == 1.0);
    // Issue #236: Showcase Mode's outline goes white around dark colours only.
    CHECK(darkTextColour(0, 0, 0) && darkTextColour(0x40, 0x10, 0x60) && darkTextColour(0x80, 0, 0) && darkTextColour(0x60, 0x60, 0x60) &&
          darkTextColour(0xA5, 0x00, 0x4D));
    CHECK(!darkTextColour(255, 255, 255) && !darkTextColour(0x31, 0xB0, 0xD1) && !darkTextColour(255, 0, 0) && !darkTextColour(0x80, 0x80, 0x80));
    CHECK(fmtTimeDec(67.29, 0) == "1:07" && fmtTimeDec(67.29, 1) == "1:07.2" && fmtTimeDec(67.3, 1) == "1:07.3");
    CHECK(fmtTimeDec(67.3, 2) == "1:07.30" && fmtTimeDec(5.005, 3) == "0:05.005" && fmtTimeDec(-3, 2) == "0:00.00");
    CHECK(fmtTimeDec(3725.5, 1) == "62:05.5" && fmtDurationDec(3725.5, 1) == "1:02:05.5" && fmtDurationDec(65.25, 2) == "1:05.25");
    CHECK(fmtDurationDec(65.25, 0) == "1:05");
    CHECK(timeBarText(kTimeLeft, "Song", 12.4, 67.9, 0) == "0:55" && timeBarText(kTimeElapsed, "Song", 12.4, 67.9, 0) == "0:12");
    CHECK(timeBarText(kTimeSongName, "Song", 12.4, 67.9, 0) == "Song" && timeBarText(kTimeOff, "Song", 1, 2, 0).empty());
    CHECK(timeBarText(kTimeModern, "Song", 12.4, 67.9, 0) == "0:12 / 1:07");
    CHECK(timeBarText(kTimeModernNoBar, "Song", 12.4, 67.9, 1) == "0:12.4 / 1:07.9");
    CHECK(timeBarText(kTimeNameAndTime, "Milf", 12.4, 67.9, 0) == "Milf (0:12 / 1:07)");
    CHECK(timeBarText(kTimeLeftNoBar, "Song", 70, 67.9, 0) == "0:00" && timeBarText(kTimeElapsedNoBar, "Song", 12.4, 67.9, 0) == "0:12");
    CHECK(songPercentText(0.42571, 0) == "42%" && songPercentText(0.42571, 2) == "42.57%" && songPercentText(0.42571, 3) == "42.571%");
    CHECK(songPercentText(1.5, 1) == "100.0%" && songPercentText(-1, 0) == "0%" && songPercentText(0.425, 1) == "42.5%");
    // Issue #217: the audio visualizer's time with Visualizer time precision's decimals.
    CHECK(visualizerTimeText(67.29, 220.0, 0) == "1:07 / 3:40" && visualizerTimeText(67.29, 220.0, 2) == "1:07.29 / 3:40.00");
    CHECK(visualizerTimeText(-2, 220.5, 1) == "0:00.0 / 3:40.5" && visualizerTimeText(300, 220.5, 3) == "3:40.500 / 3:40.500");
    CHECK(visualizerTimeText(5, -1, 1) == "0:00.0 / 0:00.0");
}

static void testGameModifiers() {
    {  // Play Both Sides: the opponent's notes are the player's, sung by the opponent
        Chart c = simpleChart();
        const Count before = c.playerNotes + c.opponentNotes;
        c.playBothSides();
        CHECK(c.opponentNotes.isZero() && c.playerNotes == before);
        bool oppSings = false;
        for (const Note& n : c.notes) {
            CHECK(n.side == 1);
            oppSings |= (n.flags & kFlagOppSings) != 0;
        }
        CHECK(oppSings);
        // The player's and the opponent's notes at 1000 ms on lane 0: one stack of two.
        CHECK(c.notes[0].time == 1000 && c.notes[0].lane == 0 && c.countOf(c.notes[0]) == Count(2));
    }
    {  // Jack Amount: each note again, a step (a quarter beat) later, a tap
        Chart c = simpleChart();
        const size_t n0 = c.notes.size();
        CHECK(c.addJacks(2, 1000000) == 2);
        CHECK(c.notes.size() == n0 * 3);
        CHECK(c.playerNotes == Count(6 * 3) && c.opponentNotes == Count(3));
        bool copyAt = false;
        for (const Note& n : c.notes) copyAt |= n.side == 1 && n.lane == 2 && near(n.time, 2125) && n.length == 0;
        CHECK(copyAt);
        Chart d = simpleChart();
        CHECK(d.addJacks(5, 14) == 1);  // 7 notes: at most 14 in all, one copy each
        CHECK(d.notes.size() == 14);
    }
    {  // Notes per hit: each note that many notes (a stack), every total with it
        Chart c = simpleChart();
        c.multiplyNotes(4);
        CHECK(c.playerNotes == Count(24) && c.opponentNotes == Count(4));
        for (const Note& n : c.notes) CHECK(c.countOf(n) == Count(4));
        Session s;
        SessionConfig bot;
        bot.botplay = true;
        s.init(c, bot);
        CHECK(s.totalPlayerNotes == 20);  // the mine is no note to hit
        for (double t = 0; t <= 8000; t += 16.6) s.update(t);
        CHECK(s.counts[kDivine] == 20 && s.misses == 0);  // the mine's four pass by
        Chart big = simpleChart();
        big.multiplyNotes(5000000000ull);  // past a note's 32 bits: the chart's table of big counts
        CHECK(big.playerNotes == Count(6).times(5000000000ull));
        CHECK(big.countOf(big.notes[0]) == Count(5000000000ull));
        Chart ghx = simpleChart();
        ghx.preserveIndividualNotes = true;
        ghx.multiplyNotes(2);
        CHECK(!ghx.preserveIndividualNotes && ghx.playerNotes == Count(12));
    }
    {  // Health Gain and Health Loss multiply what hits give and misses take
        Chart c = simpleChart();
        Session plain, gain;
        plain.init(c, SessionConfig{});
        SessionConfig g;
        g.healthGain = 3;
        gain.init(c, g);
        plain.health = gain.health = 0.5;
        plain.press(0, 1000);
        gain.press(0, 1000);
        CHECK(gain.health - 0.5 > 2.9 * (plain.health - 0.5) && gain.health - 0.5 < 3.1 * (plain.health - 0.5));
        Session loss;
        SessionConfig l;
        l.healthLoss = 2;
        loss.init(c, l);
        plain.init(c, SessionConfig{});
        loss.health = plain.health = 1.0;
        plain.update(4300);  // every note up to 4000 ms missed
        loss.update(4300);
        CHECK(near(1.0 - loss.health, 2 * (1.0 - plain.health)));
    }
    {  // Instakill on Miss: a miss ends the run, not in practice or botplay
        Chart c = simpleChart();
        Session s;
        SessionConfig k;
        k.instakill = true;
        s.init(c, k);
        s.press(0, 1000);
        CHECK(!s.dead);
        s.update(1800);  // the note at 1500 passes
        CHECK(s.dead);
        k.practice = true;
        s.init(c, k);
        s.update(1800);
        CHECK(!s.dead);
    }
    {  // Over Health (issues #104 and #140, H-Slice's): yours past the bar's top for the frame, then back to it
        Chart c = simpleChart();
        SessionConfig o;
        o.overBf = true;
        Session s, plain;
        s.init(c, o);
        plain.init(c, SessionConfig{});
        s.health = plain.health = 2.0;
        s.press(0, 1000);
        plain.press(0, 1000);
        CHECK(near(s.health, 2.023) && plain.health == 2.0);
        CHECK(near(s.settleOver(), 2.023) && s.health == 2.0);  // the frame's, for the icons; then the top
        CHECK(plain.settleOver() == 2.0 && plain.health == 2.0);
        s.scriptHealth(5);  // a script's too
        s.setMaxHealth(1);  // and a lower top leaves it be to the frame's end
        CHECK(near(s.health, 5));
        CHECK(near(s.settleOver(), 5) && s.health == 1.0);
        plain.setMaxHealth(1);
        CHECK(plain.health == 1.0);
    }
    {  // The opponent's drain empties the bar, never ending the run itself; a miss at 0 does
        Chart c = simpleChart();
        Session s;
        s.init(c, SessionConfig{});
        s.setDrain(0.5, 0, false);
        s.health = 0.3;
        s.update(1001);  // the opponent's note at 1000
        CHECK(s.health == 0.0 && !s.dead);
        s.update(1300);  // yours at 1000 passes
        CHECK(s.dead);
        // A floor still stops it (a character's drain_floor).
        s.init(c, SessionConfig{});
        s.setDrain(0.5, 0.4, false);
        s.health = 0.3;
        s.update(1001);
        CHECK(near(s.health, 0.3));
    }
    {  // The opponent's Over Health: the drain goes on under 0 for the frame; hits climb back, a miss there ends the run
        Chart c = simpleChart();
        SessionConfig o;
        o.overOpp = true;
        Session s;
        s.init(c, o);
        s.setDrain(0.5, 0.1, false);  // past any floor
        s.health = 0.3;
        s.update(1001);
        CHECK(near(s.health, -0.2) && !s.dead);
        s.press(0, 1001);
        CHECK(near(s.health, -0.177) && !s.dead);
        s.scriptHealth(-0.1);  // a script raising it: no end either
        CHECK(near(s.health, -0.1) && !s.dead);
        CHECK(near(s.settleOver(), -0.1) && s.health == 0.0 && !s.dead);  // back to 0 after the frame
        s.update(1800);  // the note at 1500 missed
        CHECK(s.dead);
        Session z;
        z.init(c, SessionConfig{});
        z.setHealth(0);  // Psych's doDeathCheck: a script's 0 ends the run
        CHECK(z.dead);
    }
    {  // Practice (issue #214): with the opponent's Over Health, your misses go under 0 as its drain does, back to 0 after the frame
        Chart c = simpleChart();
        SessionConfig o;
        o.overOpp = true;
        o.practice = true;
        Session s;
        s.init(c, o);
        s.health = 0.02;
        s.update(1300);  // the note at 1000 missed
        CHECK(s.health < 0.0 && !s.dead);
        const double under = s.health;
        CHECK(s.settleOver() == under && s.health == 0.0 && !s.dead);
        SessionConfig p;  // practice without Over Health: the bottom stays 0
        p.practice = true;
        Session q;
        q.init(c, p);
        q.health = 0.02;
        q.update(1300);
        CHECK(q.health == 0.0 && !q.dead);
        SessionConfig r;  // Over Health but not practice: a miss at the bottom still ends the run
        r.overOpp = true;
        Session t;
        t.init(c, r);
        t.health = 0.02;
        t.update(1300);
        CHECK(t.health == 0.0 && t.dead);
    }
    {  // A hit's health counts its note multiplier, as the opponent's drain does
        Chart c = simpleChart();
        Session s;
        s.init(c, SessionConfig{});
        s.setNoteMultiplier(1, 10);
        s.health = 0.5;
        s.press(0, 1000);
        CHECK(near(s.health, 0.73));
    }
    {  // Every note of a stack gives its health and drains (issue #161): Over Health goes on with stacked notes
        Chart c = simpleChart();
        c.multiplyNotes(3);
        SessionConfig o;
        o.overBf = true;
        Session s;
        s.init(c, o);
        s.health = 2.0;
        s.press(0, 1000);
        CHECK(near(s.health, 2.0 + 3 * 0.023));
        Session d;
        d.init(c, SessionConfig{});
        d.setDrain(0.1, 0, false);
        d.health = 1.0;
        d.update(1001);  // the opponent's stack of three at 1000
        CHECK(near(d.health, 0.7));
        Chart huge = simpleChart();
        huge.multiplyNotes(5000000000ull);  // a big count stays finite
        Session h;
        h.init(huge, o);
        h.health = 1.0;
        h.press(0, 1000);
        CHECK(std::isfinite(h.health) && h.health > 1e6);
        CHECK(h.settleOver() > 1e6 && h.health == 2.0);
    }
    {  // Held notes (issue #104): Psych 0.6.3's sustain pieces, a step apart - floor(1000 / 125) + 1 of
       // them at 120 BPM, each a note's 0.023 - and none with Act as one hit for holds
        Chart c = simpleChart();
        SessionConfig o;
        o.stepMsAt = [&c](double ms) { return c.stepMs(ms); };
        Session s, one;
        s.init(c, o);
        o.holdsOneHit = true;
        one.init(c, o);
        s.health = one.health = 1.0;
        s.press(2, 2000);
        one.press(2, 2000);
        CHECK(near(s.health, 1.023) && near(one.health, 1.023));  // the hit alone, at first
        s.update(2400);  // the pieces at 2000, 2125, 2250 and 2375
        one.update(2400);
        CHECK(near(s.health - one.health, 4 * 0.023));
        s.update(3100);  // held to its end: all nine
        one.update(3100);
        CHECK(near(s.health - one.health, 9 * 0.023));
        // Let go of early: the pieces held up to then (and the drop's miss, either way)
        Session drop, dropOne;
        o.holdsOneHit = false;
        drop.init(c, o);
        o.holdsOneHit = true;
        dropOne.init(c, o);
        for (Session* p : {&drop, &dropOne}) {
            p->health = 1.0;
            p->press(2, 2000);
            p->update(2300);  // the pieces at 2000, 2125 and 2250
            p->release(2, 2300);
            p->update(3100);
        }
        CHECK(near(drop.health - dropOne.health, 3 * 0.023) && drop.misses == dropOne.misses);
        // Times the note multiplier, and in step with the song's tempo (180 BPM: steps of 83.3 ms)
        o.holdsOneHit = false;
        Chart fast = simpleChart();
        fast.tempo.clear();
        fast.finalize(180);
        o.stepMsAt = [&fast](double ms) { return fast.stepMs(ms); };
        Session m, mo;
        m.init(fast, o);
        o.holdsOneHit = true;
        mo.init(fast, o);
        m.setNoteMultiplier(1, 2);
        mo.setNoteMultiplier(1, 2);
        m.health = mo.health = 0.5;
        m.press(2, 2000);
        mo.press(2, 2000);
        m.update(3100);
        mo.update(3100);
        CHECK(near(m.health - mo.health, 2 * 13 * 0.023));  // floor(1000 / 83.3) + 1 = 13, each twice
    }
    {  // Issue #143: the opponent's held notes drain piece by piece as yours give health (Act as one hit for holds off)
        Chart c;
        c.keys = 4;
        Note h;
        h.time = 1000;
        h.lane = 0;
        h.side = 0;
        h.length = 1000;
        c.notes.push_back(h);
        c.finalize(120);
        SessionConfig o;
        o.stepMsAt = [&c](double ms) { return c.stepMs(ms); };
        Session s, one;
        s.init(c, o);
        o.holdsOneHit = true;
        one.init(c, o);
        for (Session* p : {&s, &one}) {
            p->setDrain(0.01, 0.1, false);
            p->health = 1.5;
        }
        s.update(1001);  // the head, and the piece at 1000
        one.update(1001);
        CHECK(near(one.health, 1.49) && near(s.health, 1.48));
        s.update(1400);  // the pieces at 1125, 1250 and 1375
        CHECK(near(s.health, 1.45));
        s.update(2100);  // held to its end: all nine
        one.update(2100);
        CHECK(near(s.health, 1.5 - 0.01 - 9 * 0.01) && near(one.health, 1.49));
        // The drain's floor stops the pieces too, and the note multiplier counts each.
        o.holdsOneHit = false;
        Session f;
        f.init(c, o);
        f.setDrain(0.01, 0.1, false);
        f.setNoteMultiplier(0, 10);
        f.health = 1.15;
        f.update(2100);
        CHECK(near(f.health, 1.15 - 2 * 0.1));  // over 1.0 twice (the head and one piece), then stopped
    }
}

static void testComposer(bool audio, const char* wavDir) {
    for (const SongDef& def : builtinSongs()) {
        auto t0 = std::chrono::steady_clock::now();
        auto comp = compose(def, audio);
        auto t1 = std::chrono::steady_clock::now();
        auto again = compose(def, false);
        CHECK(comp->melody.size() == again->melody.size());
        CHECK(!comp->melody.empty());
        size_t prev = 0;
        for (const std::string& d : def.diffs) {
            Chart c;
            CHECK(buildChart(def, *comp, d, c));
            CHECK(c.playerNotes > 20 && c.opponentNotes > 20);
            CHECK(c.lengthMs < comp->lengthSec * 1000.0);
            CHECK(c.notes.size() >= prev);
            prev = c.notes.size();
            bool sorted = true;
            for (size_t i = 1; i < c.notes.size(); ++i) sorted &= c.notes[i - 1].time <= c.notes[i].time;
            CHECK(sorted);
            Session s;
            SessionConfig bot;
            bot.botplay = true;
            s.init(c, bot);
            for (double t = -1000; t <= c.lengthMs + 1000; t += 8.0) s.update(t);
            CHECK(s.misses == 0 && s.allResolved());
            std::printf("  %-13s %-9s notes P%5s O%5s  len %.1fs\n", def.title.c_str(), d.c_str(), c.playerNotes.str().c_str(),
                        c.opponentNotes.str().c_str(), c.lengthMs / 1000.0);
        }
        if (audio) {
            const double ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
            std::printf("  rendered %s in %.0f ms (%zu frames)\n", def.title.c_str(), ms, comp->inst.size() / 2);
            CHECK(comp->inst.size() > 44100 * 60);
            CHECK(comp->voiceO.size() * 2 == comp->inst.size());
            int peak = 0;
            for (int16_t v : comp->inst) peak = std::max(peak, std::abs(int(v)));
            CHECK(peak > 8000);
            if (wavDir) {
                // Write a mixed WAV for listening/analysis.
                std::string path = std::string(wavDir) + "/" + def.id + ".wav";
                FILE* f = std::fopen(path.c_str(), "wb");
                if (f) {
                    const uint32_t frames = uint32_t(comp->inst.size() / 2), dataBytes = frames * 4;
                    auto w32 = [&](uint32_t v) { std::fwrite(&v, 4, 1, f); };
                    auto w16 = [&](uint16_t v) { std::fwrite(&v, 2, 1, f); };
                    std::fwrite("RIFF", 1, 4, f); w32(36 + dataBytes); std::fwrite("WAVEfmt ", 1, 8, f);
                    w32(16); w16(1); w16(2); w32(44100); w32(44100 * 4); w16(4); w16(16);
                    std::fwrite("data", 1, 4, f); w32(dataBytes);
                    for (uint32_t i = 0; i < frames; ++i) {
                        int vo = comp->voiceO[i], vp = comp->voiceP[i];
                        for (int ch = 0; ch < 2; ++ch) {
                            int v = comp->inst[2 * i + ch] + vo + vp;
                            v = std::max(-32768, std::min(32767, v));
                            int16_t s16 = int16_t(v);
                            std::fwrite(&s16, 2, 1, f);
                        }
                    }
                    std::fclose(f);
                    std::printf("  wrote %s\n", path.c_str());
                }
            }
        }
    }
    auto menu = compose(menuTheme(), audio);
    CHECK(menu->melody.empty());
    if (audio) CHECK(std::fabs(double(menu->inst.size() / 2) - menu->loopSec * 44100.0) < 2.0);
}

// Parses real chart files and plays them with the bot: gh_tests --chart a.json b.json ...
// --keys <charts...>: the key count and note totals of each chart (no gameplay).
static int printKeys(int argc, char** argv, int first) {
    for (int i = first; i < argc; ++i) {
        Chart c;
        std::string err;
        if (!loadChartFile(argv[i], "Hard", c, err)) {
            std::printf("FAILED  %s: %s\n", argv[i], err.c_str());
            continue;
        }
        std::printf("%dK  P%s O%s  %s\n", c.keys, c.playerNotes.str().c_str(), c.opponentNotes.str().c_str(), argv[i]);
    }
    return 0;
}

static int benchCharts(int argc, char** argv, int first) {
    int bad = 0;
    for (int i = first; i < argc; ++i) {
        Chart c;
        std::string err;
        const double sizeMb = double(fileSize(argv[i])) / 1e6;
        auto t0 = std::chrono::steady_clock::now();
        const bool ok = loadChartFile(argv[i], "Hard", c, err);
        auto t1 = std::chrono::steady_clock::now();
        if (!ok) { std::printf("%-48s FAILED: %s\n", argv[i], err.c_str()); ++bad; continue; }
        Session s;
        SessionConfig bot;
        bot.botplay = true;
        s.init(c, bot);
        for (double t = -1000; t <= c.lengthMs + 1000; t += 4.0) { s.update(t); s.events.clear(); }
        auto t2 = std::chrono::steady_clock::now();
        const double pm = std::chrono::duration<double, std::milli>(t1 - t0).count();
        const double sm = std::chrono::duration<double, std::milli>(t2 - t1).count();
        std::printf("%-48s %7.1f MB  %dK  raw %10s  notes P%8s O%8s  bpm %.0f  len %6.1fs  parse %6.0f ms  sim %6.0f ms  %s\n",
                    argv[i], sizeMb, c.keys, c.rawNoteCount.str().c_str(), c.playerNotes.str().c_str(), c.opponentNotes.str().c_str(),
                    c.bpmAt(0), c.lengthMs / 1000.0, pm, sm,
                    (s.misses == 0 && s.allResolved()) ? "ok" : "BOT MISSED");
        if (s.misses != 0) ++bad;
    }
#if defined(__linux__)
    if (FILE* st = std::fopen("/proc/self/status", "r")) {
        char line[256];
        while (std::fgets(line, sizeof line, st))
            if (!std::strncmp(line, "VmHWM:", 6)) std::printf("peak memory %s", line + 6);
        std::fclose(st);
    }
#endif
    return bad == 0 ? 0 : 1;
}

int main(int argc, char** argv) {
    std::setvbuf(stdout,nullptr,_IONBF,0); // keep failure diagnostics if a test aborts
    // The tests of GHX's own records layout as they were: the split layout
    // (3.0.5, the game's default) has tests of its own (ghx_tests.cpp).
    setGhxLayout(GhxLayout::Records);

    bool audio = false, skipScan = false;
    const char* wav = nullptr;
    for(int i=1;i<argc;++i){
        if(!std::strcmp(argv[i],"--no-scan-tests"))skipScan=true;
        if(!std::strcmp(argv[i],"--scan-test")){
            if(i+1>=argc||!runScanTest(argv[i+1])){std::fprintf(stderr,"Unknown or missing scan test\n");return 2;}
            std::printf("%d passed, %d failed\n",g_pass,g_fail);return g_fail?1:0;
        }
    }
    for (int i = 1; i + 1 < argc; ++i)
        if (!std::strcmp(argv[i], "--cache")) setChartCacheDir(argv[i + 1]);  // gh_tests --cache dir --chart files
    for (int i = 1; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--chart")) return benchCharts(argc, argv, i + 1);
        if (!std::strcmp(argv[i], "--convert") && i + 2 < argc) {  // gh_tests --convert chart.json chart.ghc
            ConvertStats st;
            std::string err;
            if (!convertChartToBinary(argv[i + 1], argv[i + 2], err, &st)) {
                std::printf("%s\n", err.c_str());
                return 1;
            }
            std::printf("%llu notes: %.1f MB -> %.1f MB (%.1fx smaller) in %.2f s\n", (unsigned long long)st.notes,
                        double(st.inBytes) / 1e6, double(st.outBytes) / 1e6, double(st.inBytes) / double(std::max<uint64_t>(1, st.outBytes)),
                        st.seconds);
            return 0;
        }
    }
    for (int i = 1; i < argc; ++i)
        if (!std::strcmp(argv[i], "--keys")) return printKeys(argc, argv, i + 1);
    for (int i = 1; i + 1 < argc; ++i)
        if (!std::strcmp(argv[i], "--psych-corpus")) return runPsychCorpus(argv[i + 1]);
    for (int i = 1; i < argc; ++i)
        if (!std::strcmp(argv[i], "--flp")) return printFlp(argc, argv, i + 1);
    for (int i = 1; i < argc; ++i)
        if (!std::strcmp(argv[i], "--raster")) {  // only the note renderer (the Windows CI runs this)
            runRasterTests(true);
            std::printf("%d passed, %d failed\n", g_pass, g_fail);
            return g_fail == 0 ? 0 : 1;
        }
    for (int i = 1; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--audio")) audio = true;
        if (!std::strcmp(argv[i], "--wav") && i + 1 < argc) { wav = argv[++i]; audio = true; }
    }
    testJson();
    testLegacyChart();
    testFarClock();
    testPsychV1AndExtraKeys();
    testExtraKeys18();
    testSpectrum();
    testVSlice();
    testCounts();
    testNoteColors();
    testColorblind();
    testRenderedNotes();
    testNearestNoteEnds();
    testDiscord();
    testSession();
    testGameModifiers();
    testTimeTexts();
    runPsychTests();
    if(!skipScan)runScanTests();
    runUpdateTests();
    runVfsTests();
#ifdef GH_AUDIO_TESTS
    runAudioTests();
#endif
    runExtraTests(audio);
    runRasterTests(false);
    runPacerTests();
    runEditorTests();
    runMediaTests();
    runGhxTests();
    runMpTests();
    testComposer(audio, wav);
    std::printf("%d passed, %d failed\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
