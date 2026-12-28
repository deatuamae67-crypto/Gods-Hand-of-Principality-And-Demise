// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

// Replays: every key press and release of a run, in song time. Judgement is
// deterministic, so feeding the same events back reproduces the run exactly.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace gh {

struct ReplayEvent {
    double t = 0;  // song time (ms), offset already applied
    uint16_t lane = 0;
    bool down = false;
};
// A replay event with this lane turns CPU control on (down) or off at its
// time (issue #243), in its place among the presses.
constexpr uint16_t kReplayCpu = 0xFFFF;
// CPU control's Always: on from before the song's first note.
constexpr double kCpuFromStart = -1e9;

struct Replay {
    std::string songId, diff, title, date;
    double rate = 1.0;
    bool mirror = false, ghostTapping = true;
    int keys = 4;
    // The judgement the run was played with (Psych's hit windows and rating
    // offset); older replays have none and were played with these.
    double windows[4] = {45.0, 90.0, 135.0, 166.0};
    double ratingOffset = 0;
    // JS Engine's More Spammable Inputs and health drain (issue #65), as
    // played; and practice mode (the drain follows it).
    bool ezSpam = false, opponentDrain = false, practice = false;
    double drainLevel = 1.0;
    bool denpaBug = false;  // Denpa Engine's health bug (issue #104): the drain on the bar alone
    // Whether the note multipliers were off (WR mode or the modifier: issues
    // #58 and #68): 1 off, 0 on; -1 in older replays, which play with the
    // options of the time.
    int8_t noMultipliers = -1;
    // How the counts a file saves were counted with them off (Options >
    // Counts saved in a file, 3.0.5: 0 each once, 1 every note); -1 in older
    // replays, which counted every note.
    int8_t wrCounts = -1;
    // The Game Modifiers of issue #104 that change the run: Health Gain and
    // Health Loss, Instakill on Miss, Play Both Sides and Jack Amount (older
    // replays: none of them).
    double healthGain = 1.0, healthLoss = 1.0;
    bool instakill = false, bothSides = false;
    int jacks = 0;
    int notesPerHit = 1;
    int overHealth = 0;  // Options > Over health (kOverHealthNames) as it was played
    bool holdsOneHit = false;  // Options > Act as one hit for holds as it was played
    int holdAutoHits = 0;      // Options > Hold auto hits as it was played (issue #242)
    double cpuSpread = 0;      // Options > CPU timing as it was played (issue #243)
    long long score = 0;
    double acc = 0;
    long long misses = 0;
    std::vector<ReplayEvent> events;

    bool save(const std::string& path) const;
    bool load(const std::string& path);
};

// File name for a song's replay ("<id>-<diff>-last.ghr" / "-best.ghr").
std::string replayFileName(const std::string& songId, const std::string& diff, const char* kind);

// What a run was played with, for the name its best is kept under: the
// modifiers that change the chart always keep bests of their own; Hold auto
// hits (issue #257), CPU control and Spam all keys (issue #262) only when
// their "... scores" option says Their own (the default: the song's own, the
// best Freeplay shows).
struct RunScoreTags {
    bool opponent = false, autoChart = false, bothSides = false, split = false;
    int jacks = 0, notesPerHit = 1;
    int holdAutoHits = 0;  // Options > Hold auto hits as played (0 off)
    bool holdAutoOwn = false;
    bool cpu = false, cpuOwn = false;    // CPU control used, and its bests apart
    bool spam = false, spamOwn = false;  // Spam all keys used, and its bests apart
};
// The song id with the tags its best is kept under ("<id>#opponent#cpu"...).
std::string runScoreId(const std::string& songId, const RunScoreTags& t);

}  // namespace gh
