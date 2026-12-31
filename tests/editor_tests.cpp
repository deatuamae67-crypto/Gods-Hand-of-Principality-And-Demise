// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

// The chart editor's note tools and event fields (issue #86 and #87).

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <limits>
#include <set>

#include "chart.hpp"
#include "chart_tools.hpp"
#include "planck_time.hpp"
#include "dialogue.hpp"
#include "weeks.hpp"

using namespace gh;
using namespace gh::edtools;

extern int g_fail, g_pass;
#define CHECK(cond)                                                              \
    do {                                                                         \
        if (cond) ++g_pass;                                                      \
        else { ++g_fail; std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } \
    } while (0)

namespace {

EdNote note(double t, int col, double len = 0) {
    EdNote n;
    n.t = t;
    n.col = uint16_t(col);
    n.len = len;
    return n;
}
bool sorted(const Notes& n) { return std::is_sorted(n.begin(), n.end(), before); }
bool has(const Notes& n, double t, int col) {
    for (const EdNote& e : n)
        if (std::fabs(e.t - t) < 0.01 && e.col == col) return true;
    return false;
}
// Four sections of 4 beats at 120 BPM (a beat 500 ms, a step 125 ms).
Grid grid4() {
    Grid g;
    for (int i = 0; i <= 4; ++i) g.start.push_back(i * 2000.0);
    g.bpm.assign(4, 120.0);
    return g;
}

void testSides() {
    Notes n = {note(0, 0), note(0, 4), note(500, 1), note(500, 5), note(2500, 2)};
    CHECK(clearSide(n, 0, 2000, 4, 0) == 2);
    CHECK(n.size() == 3 && has(n, 0, 4) && has(n, 500, 5) && has(n, 2500, 2));
    n = {note(0, 0), note(0, 4), note(500, 1)};
    CHECK(setSideType(n, 0, 2000, 4, 1, 3) == 1 && n[1].type == 3 && n[0].type == 0);
    // Duet: each note's lane on the other side, once.
    n = {note(0, 0), note(250, 6), note(500, 1), note(500, 5)};
    CHECK(duet(n, 0, 2000, 4) == 2);
    CHECK(n.size() == 6 && sorted(n) && has(n, 0, 4) && has(n, 250, 2));
    CHECK(duet(n, 0, 2000, 4) == 0);
}

void testFlipAndJacks() {
    // A section of 2000 ms (beat 500): notes on eighths flip about the
    // last eighth; a hold ends where it began.
    Notes n = {note(0, 0), note(250, 1), note(1000, 2, 500)};
    CHECK(flip(n, 0, 2000, 500) == 3 && sorted(n));
    CHECK(has(n, 1750, 0) && has(n, 1500, 1) && has(n, 250, 2));
    // Jacks: a step apart, where the lane is free, not past the end.
    n = {note(0, 0), note(250, 0)};
    CHECK(addJacks(n, 0, 2000, 125, 2, 1e9) == 3);  // 125 and 375 (250 is taken)
    CHECK(n.size() == 5 && has(n, 125, 0) && has(n, 375, 0) && sorted(n));
    n = {note(1900, 1)};
    CHECK(addJacks(n, 0, 2000, 125, 4, 2100) == 1);  // 2025; 2150 is past the end
}

void testRandom() {
    // Random lanes: same count, sides kept, jacks kept, no lane twice in a row
    // where there is a choice, duets kept.
    Notes n;
    for (int i = 0; i < 16; ++i) n.push_back(note(i * 125.0, i % 4));
    n.push_back(note(16 * 125.0, 3));  // a jack with the note before it
    const Notes before = n;
    CHECK(randomLanes(n, 0, 1e9, 4, 7) == before.size());
    CHECK(n.size() == before.size() && sorted(n));
    bool sideOk = true, rowOk = true;
    for (const EdNote& e : n) sideOk = sideOk && e.col < 4;
    for (size_t i = 1; i + 1 < n.size(); ++i) rowOk = rowOk && n[i].col != n[i - 1].col;
    CHECK(sideOk);
    CHECK(rowOk);
    CHECK(n[n.size() - 1].col == n[n.size() - 2].col);  // the jack stayed one
    // A duet (both sides the same lanes at the same times) stays a duet.
    Notes d;
    for (int i = 0; i < 8; ++i) {
        d.push_back(note(i * 125.0, (i * 3) % 4));
        d.push_back(note(i * 125.0, 4 + (i * 3) % 4));
    }
    randomLanes(d, 0, 1e9, 4, 99);
    bool duo = true;
    for (size_t i = 0; i + 1 < d.size(); i += 2) duo = duo && d[i].col + 4 == d[i + 1].col && d[i].t == d[i + 1].t;
    CHECK(duo);
    // The same seed, the same lanes.
    Notes x = before, y = before;
    randomLanes(x, 0, 1e9, 4, 5);
    randomLanes(y, 0, 1e9, 4, 5);
    bool same = true;
    for (size_t i = 0; i < x.size(); ++i) same = same && x[i].col == y[i].col;
    CHECK(same);
}

void testSpamTools() {
    const Grid g = grid4();
    // Stretch from each note's section start; holds too.
    Notes n = {note(250, 0, 100), note(2250, 1)};
    CHECK(stretch(n, 0, 1e9, 2, g) == 2);
    CHECK(has(n, 500, 0) && n[0].len == 200 && has(n, 2500, 1));
    // Shift by steps (125 ms at 120 BPM), never before 0.
    n = {note(100, 0), note(1000, 1)};
    shiftSteps(n, 0, 1e9, -1, g);
    CHECK(has(n, 0, 0) && has(n, 875, 1));
    // Lanes: round both sides, or capped to the side.
    n = {note(0, 3), note(10, 7)};
    shiftLanes(n, 0, 1e9, 1, 4, false);
    CHECK(has(n, 0, 4) && has(n, 10, 0));
    n = {note(0, 3), note(10, 7)};
    shiftLanes(n, 0, 1e9, 1, 4, true);
    CHECK(has(n, 0, 0) && has(n, 10, 4));
    // Duplicates: copies steps apart, every note as many, up to maxAdd.
    n = {note(0, 0), note(125, 1)};
    CHECK(duplicate(n, 0, 1e9, 3, 2, g, 1000) == 6 && n.size() == 8 && has(n, 750, 0) && has(n, 875, 1) && sorted(n));
    n = {note(0, 0), note(125, 1)};
    CHECK(duplicate(n, 0, 1e9, 100, 1, g, 7) == 6);  // 3 copies each fit in 7
    // Issue #144: the selected notes alone, wherever they are.
    n = {note(0, 0), note(125, 1), note(5000, 2)};
    n[0].sel = n[2].sel = true;
    CHECK(duplicateSelected(n, 2, 1, g, 1000) == 4 && n.size() == 7 && has(n, 250, 0) && has(n, 5250, 2) && !has(n, 250, 1) &&
          sorted(n));
    n = {note(0, 0)};
    CHECK(duplicateSelected(n, 5, 1, g, 1000) == 0 && n.size() == 1);  // nothing selected: nothing
    // Stacked: notes of a lane within the gap go, stacks become one note.
    n = {note(0, 0), note(0.4, 0), note(5, 0), note(5, 1)};
    n[3].stack = 9;
    const Unstacked u = removeStacked(n, 0, 1e9, 1);
    CHECK(u.removed == 1 && u.flattened == 1 && n.size() == 3 && n[2].stack == 1);
    // Spam tuning (issue #110): A4 is 440 notes a second, C4 261.63.
    CHECK(std::fabs(tuneHz(9, 4) - 440.0) < 1e-9 && std::fabs(tuneHz(0, 4) - 261.6256) < 1e-3 &&
          std::fabs(tuneHz(9, 5) - 880.0) < 1e-9 && tuneName(1, 5) == "C#5" && tuneName(11, 0) == "B0");
    n.clear();
    CHECK(tunedSpam(n, 1000, 1000, 440, 3, 1000000) == 440 && n.size() == 440 && sorted(n) && n.front().t == 1000 &&
          n.back().col == 3 && std::fabs(n[1].t - n[0].t - 1000.0 / 440) < 1e-9);
    n.clear();
    // 4,000 a second: four notes a millisecond, one stack each.
    CHECK(tunedSpam(n, 0, 10, 4000, 0, 1000000) == 40 && n.size() == 10 && n[0].stack == 4);
    CHECK(tunedSpam(n, 0, 1000, 440, 0, 5) == 5 && n.size() == 15);  // at most maxAdd
    CHECK(tunedSpam(n, 0, 0, 440, 0, 5) == 0 && tunedSpam(n, 0, 10, 0, 0, 5) == 0);
}

// Patterns (as in ADR Engine, issue #233).
void testPatterns() {
    SpamPattern p;
    CHECK(setPattern(p, "LDUR") && p.length == 4 && patternText(p) == "L D U R" && patternLetters(p) == "LDUR");
    CHECK(!setPattern(p, "xyz") && p.length == 4);  // nothing fits: it stays
    CHECK(setPattern(p, "l d u r u d") && p.length == 6 && patternLetters(p) == "LDURUD");
    CHECK(setPattern(p, "LDURLDURLDURLDURLDUR") && p.length == 16);  // 16 steps at most
    reversePattern(p);
    CHECK(patternLetters(p) == "RUDLRUDLRUDLRUDL");
    setPattern(p, "LDUR");
    mirrorPattern(p);
    CHECK(patternLetters(p) == "RUDL");
    CHECK(patternPresets().size() >= 2 && std::string(patternPresets().back().steps).empty());
    for (const PatternPreset& pr : patternPresets())
        if (pr.steps[0]) {
            SpamPattern q;
            CHECK(setPattern(q, pr.steps) && patternLetters(q) == pr.steps);
        }
    // Turned to the lane clicked, on its side: 4 keys, lanes 0-3 the
    // opponent's, 4-7 the player's.
    setPattern(p, "LDUR");
    CHECK(patternLane(p, 0, 4, 0) == 0 && patternLane(p, 0, 4, 1) == 1 && patternLane(p, 0, 4, 3) == 3 && patternLane(p, 0, 4, 4) == 0);
    CHECK(patternLane(p, 6, 4, 0) == 6 && patternLane(p, 6, 4, 1) == 7 && patternLane(p, 6, 4, 2) == 4 && patternLane(p, 6, 4, 3) == 5);
    // Even gaps: note k gap * k after the first.
    CHECK(std::fabs(patternTime(p, 8, 10, 3) - 30) < 1e-9);
    // The ramp: the spam ends where it would, the last gap endGap % of the first.
    p.endGapPct = 25;
    const double g0 = patternTime(p, 8, 10, 1), gl = patternTime(p, 8, 10, 8) - patternTime(p, 8, 10, 7);
    CHECK(std::fabs(patternTime(p, 8, 10, 8) - 80) < 1e-9 && std::fabs(gl / g0 - 0.25) < 1e-9 && g0 > 10);
    for (int k = 1; k < 8; ++k) CHECK(patternTime(p, 8, 10, k + 1) - patternTime(p, 8, 10, k) < patternTime(p, 8, 10, k) - patternTime(p, 8, 10, k - 1));
    // Placing: 7 notes after the first, 10 ms apart, on the pattern's lanes.
    p.endGapPct = 0;
    Notes n = {note(1000, 4)};
    const EdNote first = n[0];
    CHECK(patternSpam(n, first, 7, 10, p, 4, 1000, nullptr, nullptr) == 7 && n.size() == 8 && sorted(n));
    CHECK(has(n, 1010, 5) && has(n, 1020, 6) && has(n, 1030, 7) && has(n, 1040, 4) && has(n, 1070, 7));
    // A millisecond of a lane's notes is one stack (a gap of 0.1 ms: 40 a lane
    // a millisecond... every 4th note on a lane, 0.4 ms apart, so 3 a stack).
    n = {note(0, 0)};
    double made = patternSpam(n, n[0], 400, 0.1, p, 4, 100000, nullptr, nullptr);
    double sum = 0;
    for (size_t i = 1; i < n.size(); ++i) sum += n[i].stack;
    CHECK(made == 400 && sum == 400 && n.size() < 401 && sorted(n));
    // The ramp places as many notes, ending where even gaps end.
    p.endGapPct = 10;
    n = {note(0, 0)};
    made = patternSpam(n, n[0], 100, 5, p, 4, 100000, nullptr, nullptr);
    sum = 0;
    double lastT = 0;
    for (size_t i = 1; i < n.size(); ++i) {
        sum += n[i].stack;
        lastT = std::max(lastT, n[i].t);
    }
    CHECK(made == 100 && sum == 100 && lastT <= 500 + 1e-6 && lastT > 499 && sorted(n));
    // At most maxAdd notes of the editor.
    p.endGapPct = 0;
    n = {note(0, 0)};
    bool cut = false;
    patternSpam(n, n[0], 1000, 10, p, 4, 5, nullptr, nullptr, &cut);
    CHECK(cut && n.size() == 6);
    // Erasing along it: the note clicked and those after it on the pattern,
    // for the cycles asked; other notes stay.
    n = {note(1000, 4), note(1015, 6)};
    patternSpam(n, n[0], 7, 10, p, 4, 1000, nullptr, nullptr);
    CHECK(n.size() == 9);
    std::vector<size_t> doomed = patternNotes(n, 0, 7, 10, p, 4, 1);
    CHECK(doomed.size() == 4);
    eraseNotes(n, doomed);
    CHECK(n.size() == 5 && has(n, 1015, 6) && has(n, 1040, 4) && has(n, 1070, 7) && !has(n, 1010, 5) && sorted(n));
    doomed = patternNotes(n, 1, 7, 10, p, 4, 64);  // from 1040 on: the rest of the pattern
    CHECK(doomed.size() == 4 && doomed.front() == 1);
    eraseNotes(n, doomed);
    CHECK(n.size() == 1 && has(n, 1015, 6));
    // The ramp's notes are found where it put them.
    p.endGapPct = 30;
    n = {note(0, 1)};
    patternSpam(n, n[0], 15, 8, p, 4, 1000, nullptr, nullptr);
    CHECK(n.size() == 16);
    doomed = patternNotes(n, 0, 15, 8, p, 4, 4);
    CHECK(doomed.size() == 16);
    eraseNotes(n, doomed);
    CHECK(n.empty());
}

void testRepeat() {
    Grid g = grid4();
    std::vector<EdSection> secs(4);
    secs[0].mustHit = false;
    secs[0].altAnim = true;
    Notes n = {note(0, 0), note(500, 5), note(4000, 2)};
    // Section 0 into sections 1 to 3: what was in section 2 goes.
    CHECK(repeatSections(n, secs, g, 1, 1, 3, 4, false, -1));
    CHECK(n.size() == 8 && sorted(n));
    CHECK(has(n, 2000, 0) && has(n, 4500, 5) && has(n, 6000, 0) && !has(n, 4000, 2));
    CHECK(!secs[3].mustHit && secs[3].altAnim);
    // Swapped sides, forced must hit; the copy follows a faster tempo.
    n = {note(0, 0), note(1000, 1)};
    secs.assign(4, EdSection{});
    g.bpm[1] = 240;  // section 1 is twice as fast: its beats are half as long
    g.start = {0, 2000, 3000, 5000, 7000};
    CHECK(repeatSections(n, secs, g, 1, 1, 1, 4, true, 1));
    CHECK(has(n, 2000, 4) && has(n, 2500, 5) && secs[1].mustHit && !secs[1].gf);
    CHECK(!repeatSections(n, secs, g, 2, 1, 1, 4, false, -1));  // nothing two sections before section 1
}

void testEcho() {
    // A section's pattern (four steps), echoed twice at half the length each time.
    Notes n = {note(0, 0), note(125, 1), note(250, 2), note(375, 3)};
    EchoOptions o;
    o.copies = 2;
    o.ratio = 0.5;
    CHECK(std::fabs(echoLength(n, 0, 2000, 125, 0) - 500) < 1e-9);  // first to last and the smallest gap
    const EchoResult r = echo(n, 0, 2000, 125, 1e9, 4, o, 1000);
    CHECK(r.added == 8 && n.size() == 12 && sorted(n));
    CHECK(has(n, 500, 0) && has(n, 562.5, 1) && has(n, 750, 0) && has(n, 781.25, 1));
    CHECK(std::fabs(r.endMs - 875) < 1e-9);
    // Mirrored lanes, swapped sides; notes there already skipped.
    n = {note(0, 0), note(125, 1)};
    n.push_back(note(250, 7));
    std::sort(n.begin(), n.end(), before);
    EchoOptions m;
    m.copies = 1;
    m.ratio = 1;
    m.lanes = 1;
    m.side = 1;
    m.skipTaken = true;
    m.lengthSteps = 2;
    const EchoResult s = echo(n, 0, 200, 125, 1e9, 4, m, 1000);
    CHECK(s.added == 1 && s.skipped == 1 && has(n, 375, 6));
    // Too many notes for one click: nothing added.
    n = {note(0, 0)};
    EchoOptions big;
    big.copies = 5000;
    CHECK(echo(n, 0, 10, 125, 1e9, 4, big, 100).tooMany && n.size() == 1);
}

// Issue #226: the selected notes alone echoed, wherever they are; the note
// between them that is not selected is not copied, and the copies are not
// selected (the source stays selected for another echo).
void testEchoSelected() {
    Notes n = {note(0, 0), note(1000, 2), note(2000, 1)};
    n[0].sel = n[2].sel = true;
    EchoOptions o;
    o.copies = 1;
    o.ratio = 1;
    CHECK(std::fabs(echoLengthSelected(n, 125, 0) - 4000) < 1e-9);  // first to last selected and the gap between them
    CHECK(std::fabs(echoLengthSelected(n, 125, 8) - 1000) < 1e-9);  // a length in steps as given
    const EchoResult r = echoSelected(n, 125, 1e9, 4, o, 1000);
    CHECK(r.source == 2 && r.added == 2 && n.size() == 5 && sorted(n));
    CHECK(has(n, 4000, 0) && has(n, 6000, 1) && !has(n, 5000, 2));
    size_t selected = 0;
    for (const EdNote& e : n) selected += e.sel ? 1 : 0;
    CHECK(selected == 2 && n[0].sel && n[2].sel);
    // Half the length each copy, and the song's end stops it.
    n = {note(0, 0), note(500, 1)};
    n[0].sel = n[1].sel = true;
    o.copies = 3;
    o.ratio = 0.5;
    const EchoResult h = echoSelected(n, 125, 1600, 4, o, 1000);
    CHECK(h.added == 3 && h.hitEnd && has(n, 1000, 0) && has(n, 1250, 1) && has(n, 1500, 0) && !has(n, 1625, 1));
    // Nothing selected: nothing to echo.
    n = {note(0, 0), note(125, 1)};
    CHECK(echoSelected(n, 125, 1e9, 4, o, 1000).source == 0 && n.size() == 2);
    // Too many notes for one click: nothing added.
    n = {note(0, 0)};
    n[0].sel = true;
    EchoOptions big;
    big.copies = 5000;
    CHECK(echoSelected(n, 125, 1e9, 4, big, 100).tooMany && n.size() == 1);
}

void testEventFields() {
    size_t count = 0;
    const EventField* f = eventFields("Screen Shake", count);
    CHECK(f && count == 4);
    std::string v1 = "1, 0.05", v2;
    CHECK(fieldText(f[0], v1, v2) == "1" && fieldText(f[1], v1, v2) == "0.05" && fieldText(f[2], v1, v2).empty());
    setFieldText(f[0], v1, v2, "2.5");
    setFieldText(f[3], v1, v2, "0.01");
    CHECK(v1 == "2.5, 0.05" && v2 == ", 0.01");
    CHECK(durationField("Screen Shake") == &f[0]);
    CHECK(durationField("Change Scroll Speed") && durationField("Rainbow Eyesore")->kind == FieldKind::EndStep);
    CHECK(!durationField("Set Property") && eventFields("My Custom Event", count) == nullptr);
    CHECK(eventFields("Kill Henchmen", count) != nullptr && count == 0);
    // Choices: labels shown, values written.
    const EventField* hey = eventFields("Hey!", count);
    CHECK(fieldChoices(hey[0]).size() == 3 && fieldChoices(hey[0])[0] == "Both" && choiceValue(hey[0], 0).empty());
    CHECK(choiceIndex(hey[0], "gf") == 2 && choiceIndex(hey[0], "") == 0 && choiceIndex(hey[0], "nobody") == -1);
    const EventField* tw = eventFields("Tween Camera Zoom", count);
    CHECK(fieldChoices(tw[2]).size() == easeNames().size() && choiceIndex(tw[2], "sineInOut") >= 0);
    std::string a = "", b = "";
    setFieldText(tw[2], a, b, "quadOut");
    setFieldText(tw[1], a, b, "1.5");
    CHECK(b == "1.5, quadOut");
    setFieldText(tw[2], a, b, "");
    CHECK(b == "1.5");
    CHECK(hasPosition("Camera Follow Pos") && !hasPosition("Hey!"));
    CHECK(valuePart("a, b ,c", 1) == "b" && valuePart("a", 3).empty() && valuePart("  x ", -1) == "x");
}

void testExtras() {
    Extras x = {{"gameOverChar", "\"bf-dead\""}, {"disableNoteRGB", "false"}, {"offset", "12.5"}, {"event7", "\"Game Over\""}};
    CHECK(extraText(x, "gameOverChar") == "bf-dead" && extraText(x, "nothing").empty() && extraText(x, "offset") == "12.5");
    CHECK(!extraBool(x, "disableNoteRGB") && extraNum(x, "offset") == 12.5 && extraNum(x, "event7", 3) == 3);
    setExtraText(x, "gameOverChar", "pico \"dead\"");
    CHECK(x[0].second == "\"pico \\\"dead\\\"\"" && extraText(x, "gameOverChar") == "pico \"dead\"");
    setExtraBool(x, "disableNoteRGB", true);
    setExtraNum(x, "offset", 0);  // the default: the key goes
    setExtraText(x, "event7", "");
    setExtraText(x, "windowName", "Hi");
    CHECK(x.size() == 3 && extraBool(x, "disableNoteRGB") && extraNum(x, "offset", -1) == -1 && x.back().first == "windowName");
    // A section's flags, its other keys kept.
    std::string sec = "\"crossFade\": false, \"typeOfSection\": 0";
    CHECK(!sectionFlag(sec, "crossFade"));
    setSectionFlag(sec, "crossFade", true);
    CHECK(sectionFlag(sec, "crossFade") && sec.find("\"typeOfSection\": 0") != std::string::npos);
    setSectionFlag(sec, "crossFade", false);
    CHECK(sec == "\"typeOfSection\": 0");
    std::string none;
    setSectionFlag(none, "crossFade", true);
    CHECK(none == "\"crossFade\": true");
}

// Issue #102: the lengths custom events' descriptions give, the chart's
// own choice of them, and when the song's scripts run.
void testLengths() {
    // As custom_events/*.txt of JS Engine mods put them.
    CHECK(describedLength("Tweens HUD zoom addition\n\nValue 1: Zoom Addition\n\nValue 2: Duration\n\nValue 3 (split in value 2): Tween") ==
          "v2s");
    CHECK(describedLength("Value 1: How long it takes to fade.\nValue 2: Alpha to fade to.") == "v1s");
    CHECK(describedLength("jumpscares the player with a flash!\n\nValue 1: duration of the flash\n\nValue 2: Color") == "v1s");
    CHECK(describedLength("Value 1 - Seconds the apple stays\nValue 2: colour") == "v1s");
    CHECK(describedLength("v2: duration in steps") == "v2t" && describedLength("Value 2: Length in seconds (steps ignored)") == "v2s");
    // Not lengths: a type and "a length of that type", the duration on the next line, value 10.
    CHECK(describedLength("Value 1: Type (step, beat, measure), Length of that type, Intensity\nValue 2: Values to trigger").empty());
    CHECK(describedLength("Changes the Tweens -\n Value 1:\n   Set 'ease' type OR Set 'ease, duration' type\n Value 2:\n   Set 'duration'").empty());
    CHECK(describedLength("Value 10: duration").empty() && describedLength("").empty());
    // The chart's choice, per event name, kept beside the song's other keys.
    Extras x = {{"offset", "12"}};
    CHECK(eventLengthCode(x, "Hud Fade").empty());
    setEventLengthCode(x, "Hud Fade", "v2t");
    setEventLengthCode(x, "Flash \"Camera\"", "-");
    setEventLengthCode(x, "Bad", "v3s");  // not a length code: nothing written
    CHECK(eventLengthCode(x, "Hud Fade") == "v2t" && eventLengthCode(x, "Flash \"Camera\"") == "-" && eventLengthCode(x, "Bad").empty());
    CHECK(x.size() == 2 && x[0].first == "offset" && x[1].first == "ghEventLengths");
    setEventLengthCode(x, "Hud Fade", "v1s");
    CHECK(eventLengthCode(x, "Hud Fade") == "v1s");
    setEventLengthCode(x, "Hud Fade", "");
    setEventLengthCode(x, "Flash \"Camera\"", "");
    CHECK(x.size() == 1 && eventLengthCode(x, "Hud Fade").empty());  // none left: the key goes
    // When scripts run: those running all song long are not written.
    std::vector<ScriptWindow> w = {{"intro.lua", 0, 5000.5}, {"drop.hx", 12000, -1}, {"always.lua", 0, -1}};
    setScriptWindows(x, w);
    const std::vector<ScriptWindow> r = scriptWindows(x);
    CHECK(r.size() == 2 && r[0].file == "intro.lua" && r[0].startMs == 0 && r[0].endMs == 5000.5);
    CHECK(r[1].file == "drop.hx" && r[1].startMs == 12000 && r[1].endMs == -1);
    Extras bad = {{"ghScriptTimes", "{\"a.lua\": [-50, -3], \"b.lua\": \"x\", \"c.lua\": [100]}"}};
    const std::vector<ScriptWindow> rb = scriptWindows(bad);
    CHECK(rb.size() == 2 && rb[0].file == "a.lua" && rb[0].startMs == 0 && rb[0].endMs == -1 && rb[1].file == "c.lua" &&
          rb[1].startMs == 100 && rb[1].endMs == -1);
    setScriptWindows(x, {});
    CHECK(x.size() == 1 && scriptWindows(x).empty());
}

void testViews() {
    // NPS: 10 player notes in the first second, a stack of 5 opponent notes.
    Notes n;
    for (int i = 0; i < 10; ++i) n.push_back(note(i * 100.0, 4));
    n.push_back(note(500, 0));
    n.back().stack = 5;
    const NpsGraph g = npsGraph(n, 4, 3000, 50);
    CHECK(g.player.size() == 61 && std::fabs(g.player[19] - 10) < 1e-3 && std::fabs(g.opponent[19] - 5) < 1e-3);
    CHECK(std::fabs(g.player[60]) < 1e-3 && std::fabs(g.peak - 15) < 1e-3);
    // A stack past 4,294,967,295 notes (stack 0) counts as `big` says, else as
    // 2^32 (issue #251: 10^306 notes a second), and the notes after it count
    // as they are once it is out of the second (3 from 1,050 to 2,050 ms).
    {
        Notes b;
        b.push_back(note(500, 4));
        b.back().stack = 0;
        for (int i = 0; i < 3; ++i) b.push_back(note(1100 + i * 100.0, 4));
        const NpsGraph huge = npsGraph(b, 4, 3000, 50, [](const EdNote&) { return 1e306; });
        CHECK(huge.peak == 1e306 && std::fabs(huge.player[40] - 3) < 1e-9 && std::fabs(huge.peakMs - 550) < 1e-9);
        const NpsGraph plain = npsGraph(b, 4, 3000, 50);
        CHECK(plain.peak == 4294967296.0 + 3);
        // Two stacks of 2^1024 notes and more in a second (each the largest
        // double): the peak is held to the largest double, never infinity.
        b.push_back(note(600, 0));
        b.back().stack = 0;
        const NpsGraph top = npsGraph(b, 4, 3000, 50, [](const EdNote&) { return std::numeric_limits<double>::max(); });
        CHECK(top.peak == std::numeric_limits<double>::max() && std::isfinite(top.player[20]) && std::isfinite(top.opponent[20]));
        CHECK(std::fabs(top.player[40] - 3) < 1e-9 && top.opponent[40] == 0);
    }
    // Peaks: each bin's lowest and highest sample.
    const int16_t pcm[] = {0, 0, 1000, -2000, 32767, -32768, 5, 5};  // 4 stereo frames
    const Peaks p = makePeaks(pcm, 4, 2, 2);
    CHECK(p.lo.size() == 2 && p.lo[0] == -7 && p.hi[0] == 3 && p.lo[1] == -127 && p.hi[1] == 127);
}

void testVSlice() {
    // A chart out to V-Slice and read back: notes (the player's lanes
    // first), tempo, the sections' camera and the characters.
    Notes n = {note(0, 0), note(500, 5, 250), note(1000, 7)};
    n[1].type = 1;
    std::vector<std::string> types = {"", "Alt Animation"};
    std::vector<EdSection> secs(2);
    secs[0].mustHit = false;
    Grid g;
    g.start = {0, 2000, 4000};
    g.bpm = {120, 120};
    std::vector<psych::ChartEvent> ev(2);
    ev[0].timeMs = 250, ev[0].name = "Play Animation", ev[0].v1 = "hey", ev[0].v2 = "bf";
    ev[1].timeMs = 300, ev[1].name = "My Script Event";
    VSliceSong s;
    s.title = "Test";
    s.player = "bf", s.opponent = "dad", s.stage = "stage", s.difficulty = "Hard";
    s.speed = 2.5;
    const VSliceOut v = vslice(s, n, types, secs, g, ev);
    CHECK(v.error.empty() && v.notes == 3 && v.dropped == 1 && v.events == 3);
    Chart c;
    std::string err;
    CHECK(parseChart(v.chart, "hard", c, err, v.metadata));
    CHECK(c.notes.size() == 3 && c.speed == 2.5 && c.title == "Test" && c.opponent == "dad" && c.stage == "stage");
    bool ok = false;
    for (const Note& x : c.notes)
        if (x.time == 500 && x.side == 1 && x.lane == 1 && x.length == 250) ok = true;
    CHECK(ok);
    CHECK(c.focusAt(1) == 0 && c.focusAt(2001) == 1);
    bool anim = false;
    for (const psych::ChartEvent& e : c.events) anim = anim || (e.name == "Play Animation" && e.v1 == "hey" && e.v2 == "bf");
    CHECK(anim);
    VSliceSong six = s;
    six.keys = 6;
    CHECK(!vslice(six, n, types, secs, g, ev).error.empty());
}

// Issue #113: a note is clicked where it is drawn - in Psych's grid a square
// from its time down (the latest one on top wins), on lines a square around
// its time - so a note off the snap (a 1/32 at 1/16) is found too.
void testNoteAt() {
    const Notes n = {note(0, 0), note(100, 0), note(150, 0), note(1050, 3), note(1100, 6)};
    const double box = 106.0;  // a lane of 48 px at 0.45 px a ms
    CHECK(noteAt(n, 0, 50, box, true) == 0);    // inside the first note's square only
    CHECK(noteAt(n, 0, 120, box, true) == 1);   // 0's square ends at 106: the note at 100
    CHECK(noteAt(n, 0, 160, box, true) == 2);   // 100 and 150 both hold it: the later, drawn on top
    CHECK(noteAt(n, 0, -1, box, true) == -1);   // above the first one: nothing
    CHECK(noteAt(n, 0, 256, box, true) == -1);  // 150 + 106 = 256: its square has ended
    CHECK(noteAt(n, 3, 1060, box, true) == 3);  // off the snap: still found
    CHECK(noteAt(n, 3, 1100, box, true) == 3);
    CHECK(noteAt(n, 6, 1060, box, true) == -1); // other column's note: not this one
    // Lines: around the time, the nearest.
    CHECK(noteAt(n, 0, 130, box, false) == 2);
    CHECK(noteAt(n, 0, 110, box, false) == 1);
    CHECK(noteAt(n, 3, 1000, box, false) == 3);
    CHECK(noteAt(n, 3, 990, box, false) == -1);
    // Exact placement: that very cell only.
    CHECK(noteAt(n, 0, 120, box, true, 100, 200) == 1);  // both in the cell: the nearer
    CHECK(noteAt(n, 0, 210, box, true, 200, 300) == -1);
    CHECK(noteAt(n, 0, 20, box, true, 0, 100) == 0);
    CHECK(noteAt({}, 0, 20, box, true) == -1);
}

}  // namespace

// Sections that start after the song does (a SNIFF .ghn): sections at the
// tempo in force before them, so their times and that tempo stay (#120).
void testSectionsOf() {
    Chart c;
    c.tempo = {{0, 346.320346, 0}, {11088, 346, 64}};
    c.focus = {{0, 1}, {11088, 0}};
    for (int i = 0; i < 3; ++i) c.sections.push_back({11088 + i * 4 * 60000.0 / 346, i != 1, false, false, 4, 346, {}});
    std::vector<EdSection> s = sectionsOf(c, 20000);
    CHECK(s.size() == 19);
    double t = 0;
    for (int i = 0; i < 16 && i < int(s.size()); ++i) {
        CHECK(std::fabs(s[size_t(i)].bpm - 346.320346) < 1e-9 && std::fabs(s[size_t(i)].beats - 4) < 1e-6 && s[size_t(i)].mustHit);
        t += s[size_t(i)].beats * 60000.0 / s[size_t(i)].bpm;
    }
    CHECK(std::fabs(t - 11088) < 1e-3);  // the chart's own start where they did
    CHECK(s.size() == 19 && s[16].bpm == 346 && s[16].mustHit && !s[17].mustHit && s[18].mustHit);
    // A tempo change inside that time ends a section there.
    c.tempo = {{0, 120, 0}, {1000, 60, 2}};
    c.sections = {{3000, true, false, false, 4, 60, {}}};
    s = sectionsOf(c, 8000);
    CHECK(s.size() == 3 && std::fabs(s[0].beats - 2) < 1e-9 && s[0].bpm == 120 && std::fabs(s[1].beats - 2) < 1e-9 &&
          s[1].bpm == 60 && s[2].bpm == 60);
    // Sections from the start: only the chart's own.
    c.sections = {{0, true, false, false, 4, 120, {}}, {2000, false, false, false, 3, 60, {}}};
    s = sectionsOf(c, 8000);
    CHECK(s.size() == 2 && s[1].beats == 3 && !s[1].mustHit);
    // No sections: four beats each at the tempo in force.
    c.sections.clear();
    c.tempo = {{0, 120, 0}};
    s = sectionsOf(c, 8000);
    CHECK(s.size() == 4 && s[3].bpm == 120);
}

// Psych's dialogue files and Alphabet's rows (issue #104).
void testDialogueFiles() {
    namespace dl = gh::dialogue;
    dl::File f;
    CHECK(dl::parse(R"({"dialogue":[{"expression":"talk","text":"Hey","boxState":"normal","speed":0.05,"portrait":"bf"},)"
                    R"({"portrait":"gf","expression":"angry","text":"Beep \"you\"!\nOk","boxState":"angry","speed":0.1,"sound":"beep"},3,{}]})",
                    f));
    CHECK(f.lines.size() == 3);
    if (f.lines.size() == 3) {
        CHECK(f.lines[0].portrait == "bf" && f.lines[0].text == "Hey" && f.lines[0].sound.empty());
        CHECK(f.lines[1].portrait == "gf" && f.lines[1].boxState == "angry" && f.lines[1].speed == 0.1 && f.lines[1].sound == "beep" &&
              f.lines[1].text == "Beep \"you\"!\nOk");
        // An empty line takes Psych's defaults.
        CHECK(f.lines[2].portrait == "bf" && f.lines[2].expression == "talk" && f.lines[2].boxState == "normal" && f.lines[2].speed == 0.05);
    }
    dl::File back;
    CHECK(dl::parse(dl::write(f), back) && back.lines.size() == f.lines.size());
    for (size_t i = 0; i < back.lines.size() && i < f.lines.size(); ++i)
        CHECK(back.lines[i].portrait == f.lines[i].portrait && back.lines[i].expression == f.lines[i].expression &&
              back.lines[i].text == f.lines[i].text && back.lines[i].boxState == f.lines[i].boxState &&
              back.lines[i].speed == f.lines[i].speed && back.lines[i].sound == f.lines[i].sound);
    CHECK(dl::parse(dl::write(dl::File{}), back) && back.lines.empty());
    CHECK(!dl::parse("[]", back) && !dl::parse(R"({"lines":[]})", back) && !dl::parse("{", back));

    dl::Character c;
    CHECK(dl::parseCharacter(R"({"animations":[{"anim":"talk","loop_name":"BF Talk","loop_offsets":[0,0],"idle_name":"BF Idle","idle_offsets":[5,-3]},)"
                             R"({"loop_name":"no name"}],"no_antialiasing":true,"image":"GF_Dialogue","position":[10,20.5],"dialogue_pos":"right",)"
                             R"("scale":0.9,"modder":{"a":[1,2]}})",
                             c));
    CHECK(c.image == "GF_Dialogue" && c.pos == "right" && c.noAntialiasing && c.x == 10 && c.y == 20.5f && std::fabs(c.scale - 0.9f) < 1e-6f);
    CHECK(c.anims.size() == 1 && c.anims[0].loopName == "BF Talk" && c.anims[0].idleX == 5 && c.anims[0].idleY == -3);
    const std::string saved = dl::writeCharacter(c, R"({"image":"old","modder":{"a":[1,2]}})");
    CHECK(saved.find("\"modder\"") != std::string::npos && saved.find("\"old\"") == std::string::npos);
    dl::Character c2;
    CHECK(dl::parseCharacter(saved, c2) && c2.image == c.image && c2.pos == c.pos && c2.anims.size() == 1 && c2.anims[0].idleY == -3 &&
          c2.y == 20.5f && c2.noAntialiasing);
    CHECK(dl::parseCharacter("{}", c2) && c2.image == "BF_Dialogue" && c2.pos == "left" && c2.scale == 1 && c2.anims.empty());

    // Rows: a word that would start at 65% of the screen (832 pixels) or
    // past it goes to the next row; '\n' starts one.
    auto w = [](const std::string& s) { return 20.0f * float(s.size()); };
    std::string text;
    for (int i = 0; i < 20; ++i) text += i ? " ab" : "ab";
    std::vector<std::string> rows = dl::wrapRows(text, 1, w);
    CHECK(rows.size() == 2 && rows[0].size() == 13 * 3 - 1 && rows[1].size() == 7 * 3 - 1);
    rows = dl::wrapRows("a\n\nb\n", 1, w);
    CHECK(rows.size() == 3 && rows[0] == "a" && rows[1].empty() && rows[2] == "b");
    CHECK(dl::wrapRows("", 1, w).size() == 1);
    CHECK(dl::letterCount("Hey you!") == 7 && dl::letterCount("can\xc3\xa7\xc3\xa3o") == 6 && dl::letterCount(" \n") == 0);
}

// Psych's weeks: the files, the difficulties and the scan's order (issue #104).
void testWeekFiles() {
    namespace wk = gh::weeks;
    wk::Week w;
    w.file = "week1";
    CHECK(wk::parse(R"({"songs":[["Bopeebo","dad",[146,113,253]],["Fresh","dad"],"Dad Battle",7,["Pico","pico",[300,-5,"x"]]],)"
                    R"("weekCharacters":["dad","bf"],"weekBackground":"stage","weekBefore":"tutorial","storyName":"DADDY DEAREST",)"
                    R"("weekName":"Week 1","startUnlocked":false,"hideFreeplay":true,"difficulties":" Easy ,, Erect,","modder":[1]})",
                    w));
    CHECK(w.file == "week1" && w.songs.size() == 4 && w.storyName == "DADDY DEAREST" && !w.startUnlocked && w.hideFreeplay && !w.hideStoryMode);
    if (w.songs.size() == 4) {
        CHECK(w.songs[0].name == "Bopeebo" && w.songs[0].icon == "dad" && w.songs[0].color == 0x9271FD);
        CHECK(w.songs[1].icon == "dad" && w.songs[2].name == "Dad Battle" && w.songs[2].icon == "face");
        CHECK(w.songs[3].color == 0xFF71FD);  // 300 is 255, -5 and "x" keep the default's parts
    }
    CHECK(w.chars[0] == "dad" && w.chars[1] == "bf" && w.chars[2].empty());
    const std::vector<std::string> diffs = wk::difficultiesOf(w);
    CHECK(diffs.size() == 2 && diffs[0] == "Easy" && diffs[1] == "Erect");
    wk::Week none;
    CHECK(wk::difficultiesOf(none).size() == 3 && wk::difficultiesOf(none)[2] == "Hard");
    const std::string saved = wk::write(w, R"({"songs":[],"modder":[1]})");
    CHECK(saved.find("\"modder\": [1]") != std::string::npos);
    wk::Week back;
    CHECK(wk::parse(saved, back) && back.songs.size() == 4 && back.songs[3].color == 0xFF71FD && back.chars[2].empty() &&
          back.difficulties == w.difficulties && !back.startUnlocked && back.weekName == "Week 1");
    CHECK(!wk::parse("[1]", back) && !wk::parse("", back));
    wk::Week fresh;
    CHECK(wk::parse("{}", fresh) && fresh.songs.size() == 3 && fresh.chars[0] == "dad" && fresh.startUnlocked);
    CHECK(wk::songPath("Dad Battle") == "dad-battle" && wk::songPath("Who's There?!") == "whos-there" && wk::songPath("a:b#c") == "a-b-c");
    CHECK(wk::songKey("Dad_Battle") == wk::songKey("dad-battle") && wk::songKey("Dad Battle") == "dadbattle");
    wk::MenuCharacter mc;
    CHECK(wk::parseMenuCharacter(R"({"image":"Menu_BF","scale":1.1,"position":[15,-40],"idle_anim":"M BF Idle","confirm_anim":"M bf HEY","flipX":true})", mc));
    CHECK(mc.image == "Menu_BF" && mc.x == 15 && mc.y == -40 && mc.flipX && mc.confirmAnim == "M bf HEY" && std::fabs(mc.scale - 1.1f) < 1e-6f);
    CHECK(!wk::parseMenuCharacter(R"({"scale":1})", mc));

    // The scan: weekList.txt's order first, then the rest by name.
    namespace fs = std::filesystem;
    const fs::path root = fs::temp_directory_path() / "gh_weeks_test";
    std::error_code ec;
    fs::remove_all(root, ec);
    fs::create_directories(root / "a" / "weeks", ec);
    fs::create_directories(root / "b" / "weeks", ec);
    auto put = [](const fs::path& p, const std::string& t) { std::ofstream(p, std::ios::binary) << t; };
    put(root / "a" / "weeks" / "zeta.json", R"({"storyName":"Z"})");
    put(root / "a" / "weeks" / "Alpha.json", R"({"storyName":"A"})");
    put(root / "a" / "weeks" / "mid.json", R"({"storyName":"M"})");
    put(root / "a" / "weeks" / "broken.json", "{");
    put(root / "a" / "weeks" / "weekList.txt", "zeta\r\n\r\nnothing\nMID\n");
    put(root / "b" / "weeks" / "alpha.json", R"({"storyName":"B"})");
    std::vector<std::string> bad;
    const std::string ra = (root / "a").string(), rb = (root / "b").string();
    std::vector<wk::Week> found = wk::scan({{ra, "modA"}, {ra, "modA"}, {rb, "modB"}, {rb, "modB"}}, &bad);
    CHECK(found.size() == 4 && bad.size() == 1);
    if (found.size() == 4) {
        CHECK(found[0].storyName == "Z" && found[1].storyName == "M" && found[2].storyName == "A" && found[3].storyName == "B");
        CHECK(found[0].pack == "modA" && found[3].pack == "modB" && found[3].id() == "modB/alpha" && found[2].file == "Alpha");
    }
    fs::remove_all(root, ec);
}

// Issue #114: "Allow a precision of planck time" - note times held exactly
// to 10^-47 ms, a Planck time (5.391247e-44 s) being 5,391,247 of those units.
void testPreciseTime() {
    PreciseTime a;
    CHECK(PreciseTime::parse("1000", a) && a.str() == "1000" && a.toMs() == 1000.0);
    CHECK(PreciseTime::parse("-12.5", a) && a.str() == "-12.5" && a.negative());
    CHECK(PreciseTime::parse("  0.000  ", a) && a.str() == "0" && a.isZero() && !a.negative());
    CHECK(PreciseTime::parse("-0", a) && a.str() == "0" && !a.negative());
    CHECK(PreciseTime::parse("1.5e3", a) && a.str() == "1500");
    CHECK(PreciseTime::parse("5.391247e-41", a) && a == PreciseTime::planck());
    CHECK(PreciseTime::planck().str() == "0.00000000000000000000000000000000000000005391247");
    // One Planck time past a second: every digit kept, the game playing the nearest double.
    PreciseTime b;
    CHECK(PreciseTime::parse("1000", b));
    const PreciseTime c = b + PreciseTime::planck();
    CHECK(c.str() == "1000.00000000000000000000000000000000000000005391247");
    CHECK(c.toMs() == 1000.0 && c != b && c > b && b < c);
    CHECK(c - PreciseTime::planck() == b);
    PreciseTime back;
    CHECK(PreciseTime::parse(c.str(), back) && back == c);
    // Past the 47th decimal: rounded half away from zero; past the range: refused.
    CHECK(PreciseTime::parse("0.000000000000000000000000000000000000000000000004", a) && a.isZero());
    CHECK(PreciseTime::parse("0.000000000000000000000000000000000000000000000005", a) && a.str() == "0.00000000000000000000000000000000000000000000001");
    CHECK(PreciseTime::parse("-0.000000000000000000000000000000000000000000000005", a) && a.str() == "-0.00000000000000000000000000000000000000000000001");
    CHECK(!PreciseTime::parse("1e40", a) && !PreciseTime::parse("abc", a) && !PreciseTime::parse("1.2.3", a) && !PreciseTime::parse("", a) &&
          !PreciseTime::parse("1e", a) && !PreciseTime::parse("--1", a));
    CHECK(PreciseTime::parse("1e28", a) && a.str() == "10000000000000000000000000000");
    // A double as a JSON writer writes it (its shortest digits), exactly.
    CHECK(PreciseTime::fromDouble(0.1).str() == "0.1");
    CHECK(PreciseTime::fromDouble(1234.567891).str() == "1234.567891");
    CHECK(PreciseTime::fromDouble(-2.5).str() == "-2.5");
    CHECK(PreciseTime::fromDouble(1e-300).isZero());
    for (double d : {0.0, 1.0, 0.1, 1234.567891, 99999.999999, 1.0 / 3.0, 6000000.125}) CHECK(PreciseTime::fromDouble(d).toMs() == d);
    // Steps from a millisecond down to a quectosecond, and multiples.
    CHECK(PreciseTime::pow10ms(0).str() == "1" && PreciseTime::pow10ms(-3).str() == "0.001");
    CHECK(PreciseTime::pow10ms(-27).str() == "0.000000000000000000000000001");
    bool ok = false;
    CHECK(PreciseTime::planck().times(-3, &ok).str() == "-0.00000000000000000000000000000000000000016173741" && ok);
    PreciseTime huge;
    CHECK(PreciseTime::parse("10000000000000000000000000000", huge));
    huge.times(1000000000, &ok);
    CHECK(!ok);
    // The nearest multiple of a step (ties away from zero).
    PreciseTime r;
    CHECK(PreciseTime::parse("1000.00000000000000000000000000000000000000008", r));
    CHECK(r.roundTo(PreciseTime::planck()).str() == "1000.00000000000000000000000000000000000000008177814");  // the nearest whole number of Planck times
    CHECK(PreciseTime::parse("7.5", r) && r.roundTo(PreciseTime::pow10ms(0)).str() == "8");
    CHECK(PreciseTime::parse("-7.5", r) && r.roundTo(PreciseTime::pow10ms(0)).str() == "-8");
    CHECK(PreciseTime::parse("7.4", r) && r.roundTo(PreciseTime::pow10ms(0)).str() == "7");
    // Order across signs.
    PreciseTime n1, n2;
    CHECK(PreciseTime::parse("-1", n1) && PreciseTime::parse("0.5", n2) && n1 < n2 && -n1 > n2);
}

// The editor's exact times (issue #114): kept beside the notes, written as
// the song's "exactTimes" and put back on the notes read again.
void testExactTimes() {
    ExactTimes ex;
    Notes ns = {note(500, 1), note(1000, 0), note(1000, 5), note(2000, 3)};
    PreciseTime p, q, r, later;
    CHECK(PreciseTime::parse("1000.00000000000000000000000000000000000000005391247", p));
    CHECK(ex.set(ns[2], p) && ex.has(ns[2]) && ns[2].t == 1000.0 && ex.of(ns[2]) == p && ex.size() == 1);
    // Six decimals or fewer: the chart holds them as they are, no entry.
    CHECK(PreciseTime::parse("2000.125", q) && ex.set(ns[3], q) && !ex.has(ns[3]) && ns[3].t == 2000.125 && ex.size() == 1);
    // A double finer than the chart's six decimals: kept too.
    CHECK(PreciseTime::parse("500.0000001", r) && ex.set(ns[0], r) && ex.has(ns[0]) && ns[0].t == 500.0000001);
    // A note moved some other way: its double again.
    EdNote moved = ns[2];
    moved.t = 1250;
    CHECK(!ex.has(moved) && ex.of(moved).str() == "1250");
    const std::string list = exactTimesJson(ns, ex);
    CHECK(list == "[[1, \"500.0000001\"], [5, \"1000.00000000000000000000000000000000000000005391247\"]]");
    // Read back on the chart as it was written (six decimals).
    Notes back = {note(500.0, 1), note(1000, 0), note(1000, 5), note(2000.125, 3)};
    ExactTimes ex2;
    CHECK(restoreExactTimes(list, back, ex2) == 2);
    CHECK(ex2.of(back[0]) == r && ex2.of(back[2]) == p && !ex2.has(back[1]) && !ex2.has(back[3]) && sorted(back));
    CHECK(exactTimesJson(back, ex2) == list);
    // A list that does not fit the notes (moved, other columns) puts nothing back.
    Notes other = {note(700, 1), note(1000, 4)};
    ExactTimes ex3;
    CHECK(restoreExactTimes(list, other, ex3) == 0 && ex3.size() == 0 && exactTimesJson(other, ex3).empty());
    CHECK(restoreExactTimes("not json", other, ex3) == 0 && restoreExactTimes("{}", other, ex3) == 0);
    // Entries are never taken away: an undo step's copy keeps its time.
    const EdNote copy = ns[2];
    CHECK(PreciseTime::parse("3000.5", later) && ex.set(ns[2], later));
    CHECK(ex.of(copy) == p && ns[2].t == 3000.5 && !ex.has(ns[2]));
    // Through the chart reader: the song's "exactTimes" kept as written, every digit.
    const std::string json = std::string("{\"song\": {\"song\": \"t\", \"bpm\": 120, \"speed\": 1, \"player1\": \"bf\", \"player2\": \"dad\", ") +
                             "\"notes\": [{\"sectionBeats\": 4, \"mustHitSection\": true, \"sectionNotes\": [[500.0, 1, 0], [1000.0, 0, 0], [1000.0, 5, 0]]}], " +
                             "\"exactTimes\": " + list + "}}";
    Chart c;
    std::string err;
    CHECK(parseChart(json, "normal", c, err));
    bool found = false;
    for (const auto& [k, v] : c.songExtras)
        if (k == "exactTimes") {
            found = true;
            Notes fromChart = {note(500.0, 1), note(1000, 0), note(1000, 5)};
            ExactTimes ex4;
            CHECK(restoreExactTimes(v, fromChart, ex4) == 2 && ex4.of(fromChart[2]) == p);
        }
    CHECK(found);
}

void testEventSpam() {
    std::vector<psych::ChartEvent> evs;
    const size_t added = gh::edtools::spamEvents(evs, 1000.0, "Add Camera Zoom", "0.05", "0.02", 3.0, 2.0, 125.0, 1000);
    CHECK(added == 6 && evs.size() == 6);
    CHECK(evs[0].timeMs == 1000.0 && evs[1].timeMs == 1062.5 && evs[5].timeMs == 1312.5);
    CHECK(evs[0].name == "Add Camera Zoom" && evs[0].v1 == "0.05" && evs[0].v2 == "0.02");
}

void runEditorTests() {
    testPreciseTime();
    testExactTimes();
    testWeekFiles();
    testDialogueFiles();
    testNoteAt();
    testSectionsOf();
    testSides();
    testFlipAndJacks();
    testRandom();
    testSpamTools();
    testPatterns();
    testRepeat();
    testEcho();
    testEchoSelected();
    testEventFields();
    testExtras();
    testLengths();
    testViews();
    testVSlice();
    testEventSpam();
}
