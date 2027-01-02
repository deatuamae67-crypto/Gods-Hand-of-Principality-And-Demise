// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

// Persistent options, key bindings and best scores (plain text files).
#pragma once

#include <cctype>
#include <cstdint>
#include <iosfwd>
#include <map>
#include <string>
#include <vector>

#include "note_colors.hpp"

namespace gh {

constexpr int kPadBase = 1000;  // gamepad buttons are mapped to codes 1000+button

// JS Engine's Icon Bounce types (issue #65), in its order.
enum IconBounce : int {
    kBounceSwing, kBounceDaveBambi, kBounceOldPsych, kBounceNewPsych, kBounceVsSteve, kBouncePlank, kBounceStrident, kBounceNone,
    // Issue #104: H-Slice's Icon Bop Types and Golden Apple's (after None, so saved settings keep theirs).
    kBounceHSlice, kBounceHorizontal, kBounceVertical, kBounceDrill, kBounceHrk, kBounceGoldenApple,
    kIconBounceCount
};
inline constexpr const char* kIconBounceNames[kIconBounceCount] = {
    "Swing", "Dave and Bambi", "Old Psych", "New Psych", "VS Steve", "Plank Engine", "Strident Crisis", "None",
    "H-Slice", "Horizontal", "Vertical", "Drill", "HRK Style", "Golden Apple"};

// Options > Time bar: Psych's types, then JS Engine's of issue #104, in the
// settings' numbering (Disabled stays 3, as before them).
enum TimeBarType : int {
    kTimeLeft, kTimeElapsed, kTimeSongName, kTimeOff,
    kTimeModern, kTimeNameAndTime, kTimeLeftNoBar, kTimeElapsedNoBar, kTimeModernNoBar,
    kTimeBarTypeCount
};
inline constexpr const char* kTimeBarTypeNames[kTimeBarTypeCount] = {
    "Time Left", "Time Elapsed", "Song Name", "Disabled", "Modern Time", "Song Name + Time",
    "Time Left (No Bar)", "Time Elapsed (No Bar)", "Modern Time (No Bar)"};
// Whether a type draws the bar (the No Bar ones write the time alone).
inline constexpr bool timeBarHasBar(int t) { return t == kTimeLeft || t == kTimeElapsed || t == kTimeSongName || t == kTimeModern || t == kTimeNameAndTime; }
// Whether its text is the song's name alone, or begins with it (Psych's smaller letters).
inline constexpr bool timeBarNamed(int t) { return t == kTimeSongName || t == kTimeNameAndTime; }
// Options > Song percentage (issue #104): where it is written.
enum SongPercentPlace : int { kPercentOff, kPercentLeft, kPercentMiddle, kPercentRight, kPercentCustom, kPercentPlaceCount };

// Options > Pop-up speed (issue #104): how long the rating and combo popups
// last - a beat (the rating) and two (the digits), as Psych's, or the whole
// fall, or set times.
enum PopupSpeed : int { kPopupBpm, kPopupFull, kPopupSlow, kPopupMedium, kPopupFast, kPopupSpeedCount };
// Options > YT watermark place (issue #104): where the player's own text goes.
// Bouncing: across the screen and off its edges (the mm2oe3s showcase's floating text).
enum YtPlace : int {
    kYtBottomRight, kYtTopRight, kYtTopLeft, kYtBottomLeft, kYtMiddle, kYtTopMiddle, kYtBottomMiddle, kYtBouncing, kYtPlaceCount
};
inline constexpr const char* kYtPlaceNames[kYtPlaceCount] = {"Bottom right", "Top right", "Top left", "Bottom left",
                                                             "Middle", "Top middle", "Bottom middle", "Bouncing"};
// Options > Talk key (issue #206): push-to-talk's key, and its name.
inline constexpr int kVoiceKeyCount = 6;
inline constexpr int kVoiceKeys[kVoiceKeyCount] = {86 /*V*/, 66 /*B*/, 84 /*T*/, 342 /*left alt*/, 346 /*right alt*/, 345 /*right ctrl*/};
inline constexpr const char* kVoiceKeyNames[kVoiceKeyCount] = {"V", "B", "T", "Left Alt", "Right Alt", "Right Ctrl"};
// The YT watermark's text as kept: no line breaks or other control
// characters (settings.cfg keeps one a line), at most 80 bytes, whole letters.
inline std::string ytWatermarkClean(const std::string& in) {
    std::string out;
    for (unsigned char c : in)
        if (c >= 32 && c != 127) out += char(c);
    if (out.size() > 80) {
        out.resize(80);
        // The last letter, when the cut left it without all its bytes, goes.
        size_t lead = out.size();
        while (lead > 0 && (static_cast<unsigned char>(out[lead - 1]) & 0xC0) == 0x80) --lead;
        if (lead > 0) {
            const unsigned char b = static_cast<unsigned char>(out[lead - 1]);
            const size_t need = b >= 0xF0 ? 4 : b >= 0xE0 ? 3 : b >= 0xC0 ? 2 : 1;
            if (out.size() - (lead - 1) < need) out.resize(lead - 1);
        }
    }
    return out;
}
// Options > Your name (issue #206): the name rooms show - no control
// characters, 24 bytes at most, whole letters, no spaces at its ends.
inline std::string mpNameClean(const std::string& in) {
    std::string out = ytWatermarkClean(in);
    if (out.size() > 24) {
        out.resize(24);
        size_t lead = out.size();
        while (lead > 0 && (static_cast<unsigned char>(out[lead - 1]) & 0xC0) == 0x80) --lead;
        if (lead > 0) {
            const unsigned char b = static_cast<unsigned char>(out[lead - 1]);
            const size_t need = b >= 0xF0 ? 4 : b >= 0xE0 ? 3 : b >= 0xC0 ? 2 : 1;
            if (out.size() - (lead - 1) < need) out.resize(lead - 1);
        }
    }
    while (!out.empty() && out.back() == ' ') out.pop_back();
    while (!out.empty() && out.front() == ' ') out.erase(out.begin());
    return out;
}
// Options > Export name (issue #154): a file name for saves/<name>.json -
// letters, digits, spaces, '-', '_', '.' and '(' ')' (other characters go),
// 60 bytes at most, never empty ("settings") or starting with a dot.
inline std::string exportNameClean(const std::string& in) {
    std::string out;
    for (unsigned char c : in)
        if (std::isalnum(c) || c == ' ' || c == '-' || c == '_' || c == '.' || c == '(' || c == ')') out += char(c);
    while (!out.empty() && (out.front() == '.' || out.front() == ' ')) out.erase(out.begin());
    if (out.size() > 60) out.resize(60);
    while (!out.empty() && (out.back() == ' ' || out.back() == '.')) out.pop_back();
    if (out.size() > 5 && out.compare(out.size() - 5, 5, ".json") == 0) out.resize(out.size() - 5);
    return out;
}
// The time a popup's rating stays before fading (its digits twice that), at `bpm`.
inline constexpr float popupBeat(int speed, double bpm) {
    switch (speed) {
        case kPopupFull: return 1.6f;  // Psych's fall takes it off the screen first
        case kPopupSlow: return 1.0f;
        case kPopupMedium: return 0.5f;
        case kPopupFast: return 0.25f;
        default: return float(60.0 / (bpm > 1.0 ? bpm : 1.0));
    }
}

// How note splashes look (issue #76): Auto is Psych 0.6.3's or 0.7.3's with
// the Psych interface when their pictures are found, God's Hand's otherwise.
enum SplashStyle : int { kSplashAuto, kSplashGodsHand, kSplashPsych063, kSplashPsych073, kSplashStyleCount };
inline constexpr const char* kSplashStyleNames[kSplashStyleCount] = {"Auto", "Pulseforge Rewrite", "Psych 0.6.3", "Psych 0.7.3+"};

// Showcase Mode (issues #69 and #85): the song plays itself for videos, each
// preset with its own look - AMZ the notes alone; JS (V1) the hits and notes
// per second where BOTPLAY goes, never fading; JS (V2) each side's under its
// receptors, in its health bar colour, and both together in the middle;
// HaxePixel's Version a row of boxes along the top, over the whole picture
// as the watermark (issue #96); JS (V2 White Text) JS (V2) in white (issue
// #98) - last, so the numbers saved before it stay the same presets.
// Issue #109 added Notes Only, Notes and Time Only, MegaOllz's Version (and
// its White Text), H-Slice+JS Version (and Colored) and JS (V1) Colored -
// after the others, so settings.cfg's numbers keep their presets. Then the
// box HUDs' (kBoxHud...): HUD.lua's and ADR Engine's Andre's HUD.
enum Showcase : int {
    kShowcaseOff,
    kShowcaseAmz,
    kShowcaseJsV1,
    kShowcaseJsV2,
    kShowcaseHaxePixel,
    kShowcaseJsV2White,
    kShowcaseNotesOnly,
    kShowcaseNotesTime,
    kShowcaseMegaOllz,
    kShowcaseMegaOllzWhite,
    kShowcaseHSlice,
    kShowcaseHSliceColored,
    kShowcaseJsV1Colored,
    kShowcaseHudLua,
    kShowcaseAndre,
    kShowcaseThreadV1, kShowcaseThreadV2,
    kShowcaseCount
};
// Options > Box HUD: the HUD.lua script's row of boxes (LostAm's HaxePixel
// HUD in the health bar's colours) or ADR Engine's Andre's HUD, drawn by the
// game (PlayState::drawBoxHud); the Showcase presets of the same names too.
enum BoxHud : int { kBoxHudOff, kBoxHudLua, kBoxHudAndre, kBoxHudCount };
// Options > Over health (issue #104): which side's health may pass the bar's end.
enum OverHealth : int { kOverHealthOff, kOverHealthBf, kOverHealthOpp, kOverHealthBoth };
inline constexpr const char* kOverHealthNames[4] = {"Off", "BF Only", "Opponent Only", "Both"};
enum FpsLook : int { kFpsLookOwn, kFpsLookPsych, kFpsLookHSlice, kFpsLookJs };
inline constexpr const char* kFpsLookNames[4] = {"Pulseforge", "Psych", "H-Slice", "JS Engine"};
// Rendering Mode's text in the FPS counter (issue #263): the video's frame
// rate (Render FPS Show: 60, 120... as the video has it) and the frames made
// each real second (Real Time FPS Show), put as each of these puts them.
enum RenderFpsText : int { kRenderFpsParen, kRenderFpsRealTime, kRenderFpsRealFps, kRenderFpsBar, kRenderFpsVideo, kRenderFpsCaps,
                           kRenderFpsTextCount };
inline constexpr const char* kRenderFpsTextNames[kRenderFpsTextCount] = {
    "FPS: 60 (43) - Rendering Mode - No GC", "FPS: 60 (43 Real Time) - Rendering Mode - No GC",
    "FPS: 60 - Rendering Mode - Real FPS: 43", "FPS: 60 (43|RENDER)", "FPS: 60 | 43 - Video", "RENDER FPS: 60 (43)"};
// That text with these frame rates, either left out when its Show is off
// (both off: the words alone), and optional WR mode tag (issue #296).
std::string renderFpsLine(int text, int videoFps, int realFps, bool showVideo, bool showReal,
                          bool wrMode = false, bool wrCounts = false);
inline constexpr const char* kShowcaseNames[kShowcaseCount] = {"Off",
                                                               "AMZ",
                                                               "JS (V1)",
                                                               "JS (V2)",
                                                               "HaxePixel's Version",
                                                               "JS (V2 White Text)",
                                                               "Notes Only",
                                                               "Notes and Time Only",
                                                               "MegaOllz's Version",
                                                               "MegaOllz's Version (White Text)",
                                                               "H-Slice+JS Version",
                                                               "H-Slice+JS Version Colored",
                                                               "JS (V1) Colored",
                                                               "HUD.lua",
                                                               "Andre's HUD", "Threadripper V1", "Threadripper V2"};

// JS Engine's CrossFade modes (issue #74), in its order: how the faded
// copies a Cross Fade section or note leaves of its singer move.
enum CrossFadeMode : int { kCrossFadeMasses, kCrossFadeStatic, kCrossFadeEccentric, kCrossFadeOff, kCrossFadeModeCount };
inline constexpr const char* kCrossFadeNames[kCrossFadeModeCount] = {"Mid-Fight Masses", "Static", "Eccentric", "Off"};


// Show Info's choices (issue #220), in Options' order.
enum ShowInfo : int {
    kShowInfoNone = 0,
    kShowInfoSplashes,   // Note Splash Counter
    kShowInfoSpawn,      // Note Spawn Time
    kShowInfoVideo,      // Video Info
    kShowInfoNotes,      // Note Info
    kShowInfoStrums,     // Strums Info
    kShowInfoSong,       // Song Info
    kShowInfoSync,       // Music Sync Info
    kShowInfoDebug,      // Debug Info (pages)
    kShowInfoEvery,      // Every Info: all of them
    kShowInfoCount
};

struct Settings {
    int keys4[4][2];  // two bindings per lane for 4-key charts
    // The other key counts (1 to 18): a key per lane chosen in Options > Key
    // bindings (0: the default key of that lane).
    std::map<int, std::vector<int>> laneBinds;
    bool downscroll = false;
    bool middlescroll = false;
    bool ghostTapping = true;
    bool noteSplashes = true;
    bool flashing = true;
    bool camZoom = true;
    // After the last note (issue #224): the beat's bops on to the song's end
    // (as Psych), or none once every note has been played.
    bool camBopAfterNotes = true;
    // Camera movement (issue #241): 1 H-Slice+JS's - the camera follows the
    // characters and its zoom goes back faster with a higher BPM
    // (sqrt(BPM / 120) times Psych's speed); 0 Psych's, the same speed
    // whatever the song.
    int cameraMovement = 1;
    // The chart editor's type (issue #238): 0 Psych Engine's (as before), 1
    // the Rust Editor's - its tabs (with Optimiser and Controls), its keys
    // (E/P, N/M, J/L, I/K, R), its spamming and section tools, its blue
    // divider, a click on a note selecting it - and, with it, its note
    // opacity (0 to 100) and low-latency grid. rustEditorPath: the Rust
    // Editor itself, run from the editors (desktop; "" = asked for once).
    int editorType = 0;
    std::string rustEditorPath;
    // Options > Hold auto hits (issue #242): 0 off, 1 Hold all arrows (every
    // key held: each note is hit as it comes), 2 Hold 1 arrow (a key held:
    // its lane's notes are).
    int holdAutoHits = 0;
    // Options > Hold auto hits scores (issue #257): where their runs are
    // saved - 0 the song's own score (the best Freeplay shows), 1 bests of
    // their own apart from the song's (3.0.2 to 3.0.4).
    int holdAutoScores = 0;
    // Options > CPU control (issue #243): a silent botplay whose run keeps
    // its score. 0 off; 1 cpuKey (a CPU button on a touchscreen) turns it on
    // and off during a song; 2 on from the start. cpuText: 0 nothing shown,
    // 1 "CPU", 2 "BOTPLAY"; cpuSpread: how far, at most, it hits early or
    // late (ms, 0: always on time). Key codes are raylib's.
    int cpuControl = 0, cpuKey = 290 /* F1 */, cpuText = 0, cpuSpread = 0;
    // Options > CPU control scores (issue #262): where its runs are saved -
    // 0 the song's own score (the best Freeplay shows), 1 bests of their own
    // apart from the song's (3.0.3 to 3.0.4).
    int cpuScores = 0;
    // Options > Spam all keys (issue #245): 0 off; 1 spamKey (an ALL button
    // on a touchscreen) presses every lane while it is held; 2 the same,
    // pressed again spamRate times a second while held (a held note stays held).
    int spamAll = 0, spamKey = 66 /* B */, spamRate = 20;
    // Options > Spam all keys scores (issue #262): as cpuScores, for its runs.
    int spamScores = 0;
    // SNIFF's OPTIONS (issue #235, after MegaOllz's MIDI-to-chart converter),
    // each 0 SNIFF's own way: instrument lanes (1 balanced), lanes a side,
    // instrument holds (1 each note its length, 2 none), stacks (1 spread
    // inside their tick), the velocity cutoff (0 none), the offset in ms, an
    // empty section's camera (1 where it was), the files' roles (1 a side a
    // file), and FL Studio playlist playback (1 muted skipped, overlaps cut).
    int sniffLanes = 0, sniffKeys = 4, sniffHolds = 0, sniffStacks = 0, sniffVelocity = 0, sniffOffsetMs = 0, sniffCamera = 0,
        sniffRoles = 0, sniffAccurate = 0;
    int editorNoteOpacity = 100;
    bool editorLowLatency = false;
    // CTRL+SHIFT+Z redoes as well (issue #229, as patch.aul's redo.shift), in
    // the chart editor and its advanced editor; off, CTRL+Y alone.
    bool editorShiftRedo = true;
    // The advanced editor's tracks (issue #229, as patch.aul's layer sizes):
    // 0 small (22 px), 1 normal (24), 2 large (31); its console's lines with
    // their times.
    int editorTrackHeight = 1;
    bool editorConsoleTimes = true;
    bool showFps = true;  // on from 2.4.0 (issue #36): the plain counter, no extras
    // More in the FPS counter (JS Engine's RAM and debug info, and more):
    bool fpsMemory = false;      // the game's memory and its peak
    bool fpsFrameTimes = false;  // update, draw and worst frame times, with a graph
    bool fpsUsage = false;       // processor and graphics card use, the system's and the card's memory
    bool fpsHardware = false;    // processor, graphics card, OpenGL and system names
    bool lowDetail = false;
    bool vsync = false;
    // With V-sync: no frames queued, each drawn just before its refresh
    // (frame_pacer.hpp). OFF: the driver's own queue.
    bool lowLatency = true;
    // The audio device's buffer: 0 lowest (3 ms x 2), 1 low (5 ms x 3),
    // 2 normal (10 ms x 3, miniaudio's own), 3 safe (20 ms x 3). Next start.
    int audioLatency = 1;
    bool shaders = true;       // mod shaders and screen effects
    // Spam charts: 0 adaptive (notes stacked closer than a few pixels are drawn
    // once while the frame rate is under its target; all are still played),
    // 1 full (issue #202, the default from 2.9.2: every note a pixel of the
    // screen or more from the one drawn before it is drawn, whatever it costs).
    int noteDetail = 1;
    int noteRenderer = 3;  // 0 GPU, 1 CPU with x86-64 assembly, 2 CPU with C++, 3 Auto
    int motionBlur = 0;    // songs: 0 off, 1 light, 2 medium, 3 strong (frames blended; recording: 2/4/8 subframes a frame)
    bool luaNoteCallbacks = true;  // goodNoteHit, opponentNoteHit, noteMiss... (OFF: faster spam charts)
    // Rendering mode (desktop): songs play by themselves and are recorded to a
    // video with ffmpeg, frame by frame (render_mode.hpp).
    bool renderMode = false;
    int renderSize = 0;       // 0 1280x720, 1 1920x1080, 2 2560x1440, 3 3840x2160, 4 Custom (issue #185)
    int renderWidth = 1080;   // Custom's size: even, 16 to kRenderSideMax (1080x1920: upright)
    int renderHeight = 1920;
    // Custom picture (issue #188), for a Custom size of another shape than
    // 16:9: 0 stretched over all of it, 1 filling it (edges cut), 2 in whole on
    // a blurred copy of itself, 3 in whole with black bars (2.9.1's).
    int renderFit = 0;
    static constexpr int kRenderSideMax = 7680;
    int renderFps = 60;
    int renderEncoder = 7;    // renderEncoders(); 7: Auto (the graphics card's encoder when it works, else x264)
    int renderBitrate = 20;   // Mbps; 0 lossless (issue #94)
    int renderSpeed = 1;      // Options > Encoding speed: RenderSpeed (Faster, Balanced, Smaller files)
    bool renderAudio = true;
    bool extraKeys = true;     // OFF: every chart has 4 keys, like Psych and JS Engine
    int noteCounter = 1;       // HUD note counter: 0 off, 1 your side, 2 both sides
    bool noteTotals = true;    // the counter shows "/ the chart's total" (issue #70: OFF hides it)
    // JS Engine (issue #65): More Spammable Inputs (a key hits every note of
    // its lane in reach, when there are more than two), and the health icons'
    // bounce (kIconBounceNames: New Psych by default).
    bool ezSpam = false;
    int iconBounce = kBounceNewPsych;
    // Showcase Mode (kShowcaseNames) and its green screen: JS Engine's
    // showcase with Characters and BG off - a green screen in place of the
    // stage and the characters, with the hit counts on the left.
    int showcase = kShowcaseOff;
    bool showcaseGreen = false;
    // Options > Box HUD (kBoxHud...): while you play (a Showcase preset has
    // its own look; HUD.lua and Andre's HUD are presets too).
    int boxHud = kBoxHudOff;
    // HaxePixel's boxes (#104): each as wide as its count, growing and
    // shrinking smoothly (0) or at once (1).
    int showcaseBoxes = 0;
    // HaxePixel's boxes' letters (#139): "" its 8x8 pixel ones, "vcr" Psych's
    // VCR, "ui" and "title" the game's two fonts, or a .ttf / .otf file (a
    // path under the game's folder, or a whole one).
    std::string showcaseFont;
    // The FPS counter's letters (issue #104): "" the game's (Rajdhani),
    // "vcr" Psych's, "title", "pixel", or a .ttf/.otf (under the game's
    // folder when it is there).
    std::string fpsFont;
    std::string textFont;  // Options > Text font (issue #271): "" the game's, "vcr", "title", "pixel" or a font file
    // The FPS counter's size (issue #178): its letters, lines, box and graph,
    // in % of their own size (50 to 300).
    int fpsSize = 100;
    // A box behind the FPS counter when it shows the frame rate alone (issue
    // #179); with more lines in it, it has one anyway.
    bool fpsBox = false;
    // The FPS counter says how frames are paced (issue #203): 0 not, 1 "No
    // V-Sync" when V-Sync is off, 2 "V-Sync" or "No V-Sync".
    int fpsVsync = 1;
    // The FPS counter's look (issue #214, kFpsLookNames): the game's own, or
    // as Psych Engine's, H-Slice's or JS Engine's counters show it - their
    // words, letters, colours and box.
    int fpsLook = 0;
    // The FPS counter in Render Mode (issue #247): 0 the REC line, the
    // video's size and frame rate (as up to 3.0.2); 1 JS Engine's and
    // H-Slice's "FPS: 37 - Rendering Mode - No GC", 37 the video frames made
    // each real second; 2 the counter in its look with that speed. 1 and 2
    // show whether Show FPS is on or not.
    bool resultsFps = true;
    int uiTypeface = 0;
    int fpsRender = 1;
    // What Rendering Mode's text and Render speed show (issue #263): the
    // video's frame rate, constant (Render FPS Show), and the frames made
    // each real second (Real Time FPS Show) - while the song loads, the
    // game's own frame rate - put as kRenderFpsTextNames says.
    bool renderFpsShow = true;
    bool removeNoGc = false, renderVsyncLabel = false, npsText = true;
    bool multikeySkin = false;
    int noteMotion = 0;
    float invisibleOverlap = 0;  // physical pixels, display only
    bool realFpsShow = true;
    bool renderFpsAfter = true;
    bool renderFpsInVideo = false;  // draw the FPS panel inside the rendered video (issue #283)  // keep the last render's FPS in the counter after rendering (issue #270)
    int renderFpsText = kRenderFpsParen;
    // Options > RENDER MODE VIDEOS (issue #263): Rendering Mode records every
    // song started from Freeplay or Story Mode to a video, as RENDER MODE on
    // the main menu does (not the chart editor's tries, a room's songs or
    // replays); Render Mode on the main menu shows that entry or not.
    bool renderingMode = false;
    bool renderMenu = true;
    // GODS HAND OPTIMIZATION > Pre-draw notes (issue #263): while a song
    // loads, every picture its notes use - the notes, holds, hold ends and
    // strums of each lane - is drawn once out of sight, so the graphics card
    // has each of them in its memory, ready, before the first note comes.
    bool preDrawNotes = true;
    // The audio visualizer's decibels (issue #201): 0 none, 1 the peak, 2 the
    // RMS level (as a VU meter), 3 both - of the song as it is mixed, dBFS.
    int visualizerDb = 1;
    // Issue #193 (computers): texts typed in a window of the system's
    // (Windows', or zenity's or kdialog's on Linux), not in the game's box.
    bool systemTextBox = false;
    // Issue #197: the mouse pointer hidden - 0 never, 1 while a song is
    // played, 2 always (but in the editors, which need it).
    int hideCursor = 0;
    // Issue #198 (Windows 10 and 11): the window's title bar 0 light, 1 dark.
    int titleBar = 0;
    // Issue #199: the screen kept from sleeping - 0 never (the system's own
    // time), 1 while a song is played, 2 while the game is open (as before
    // on phones).
    int keepScreenOn = 2;
    // MegaOllz's Version (#109): the rendered notes line in its top block
    // (true), or in its own place over the health bar as without it.
    bool showcaseRendered = true;
    // JS (V2) (#104): both sides' counts in the middle get smaller letters to
    // fit between the receptors (true), or keep their size whatever the counts.
    bool showcaseShrink = true;
    // JS (V2) (#104): each side's counts follow its receptors where scripts
    // move them (true), or stay where the receptors start (false).
    bool showcaseFollow = true;
    // Showcase Mode's counts in a side's colour (issue #236): 0 a white
    // outline around dark colours, black around the others (as JS Engine's
    // showcase videos); 1 always black (as before).
    int showcaseOutline = 0;
    // Showcase Mode's hidden HUD (issue #244): 0 kept hidden the whole song,
    // whatever a script or an event shows again (a mod's "show the HUD"
    // event...); 1 hidden from the start, a script can show it again (as JS
    // Engine, and the game up to 3.0.2).
    int showcaseHudLock = 0;
    // Freeplay (issue #104): the song chosen plays by itself (off: SPACE, or
    // LISTEN, plays it), and from its start instead of its middle.
    bool autoListen = true;
    bool listenFromStart = false;
    // H-Slice+JS's Sort Notes (#104): the order each lane's notes are drawn
    // in. 0 Normal (the farthest first, the nearer ones over them), 1 Reversed
    // (the nearest first), 2 Chaotic (the two in turn, a frame each), 3 Shuffle
    // (every frame an order of its own), 4 Random (Normal or Reversed, at
    // random each frame).
    int sortNotes = 0;
    // H-Slice+JS's and JS Engine's Max Notes Shown (#104): at most this many
    // of the notes still to play are drawn, the nearest ones over every lane
    // (0: no limit). Every note is still played and counted.
    int maxNotesShown = 0;
    // Render mode videos (#104): the video's sound kept under full scale by a
    // limiter (off: what goes past it is cut off), and the countdown's sounds
    // (the mod's or the Psych copy's own when it has them) in it.
    bool renderLimiter = true;
    // Render: Adjust Delay (issue #231): the audio offset in the video...
    bool renderAdjustDelay = false;
    // ...and what it moves (kRenderDelayNotes...): 0 the notes, as in a song
    // played with it (issue #260: at +200 the notes, the events and the hit
    // sounds 200 ms after the song's sound); 1 the picture with the sound,
    // the whole video moved in sync (issue #256); 2 only the sound, 200 ms
    // later than the picture at +200 (3.0.2 to 3.0.4).
    int renderDelayMoves = 0;
    // Android (issue #223): back from the background mid-recording, the
    // pause menu (as before) - off, the recording goes on by itself.
    bool renderPauseOnResume = false;
    // The limiter's own settings (issue #166): its ceiling (dB under full
    // scale), the gain the sound gets on its way in (dB: what gets louder than
    // the ceiling is held down to it), how fast the sound comes back after a
    // peak (release, ms), how early it sees a peak coming and starts lowering
    // (look-ahead, ms), and whether the wave between the samples is held
    // under the ceiling too (true peak) or the samples alone.
    float renderLimitCeiling = -1.0f, renderLimitGain = 0, renderLimitRelease = 100, renderLimitLook = 3;
    bool renderLimitTruePeak = true;
    // Disable loudness (issue #173): the loudness held under renderLimitLufs
    // (BS.1770 over 400 ms) too, and nothing made louder.
    bool renderLimitNoLoudness = false;
    float renderLimitLufs = -14.0f;
    // Limiter style (issue #176): 1 Shotcut's Limiter filter, with its own
    // Input gain (dB), Limit (dB) and Release (s), Shotcut's defaults; 0 the
    // game's own, with the settings above; 2 (issue #189, the default from
    // 2.9.2) a brickwall limiter: its type (LimiterSettings::BrickType: hard
    // or soft limit, soft or hard clip), Input gain (dB), Limit (dB, the true
    // peak), Hold and Release (ms) and Make-up gain.
    int renderLimitStyle = 2;
    float renderShotcutGain = 0, renderShotcutLimit = 0, renderShotcutRelease = 0.51f;
    int renderBrickType = 0;
    float renderBrickGain = 0, renderBrickLimit = -1.0f, renderBrickHold = 10, renderBrickRelease = 50;
    bool renderBrickMakeup = false;
    // The game's own sound limited as it plays (issue #209), with the limiter
    // settings above (not Disable loudness): Mixer::SongLimit - 0 off (only
    // the videos), 1 the whole sound, 2 each track (the instrumental, the
    // voices, the hit sounds) and then the whole.
    int songLimiter = 0;
    bool renderCountdown = true;
    // JS Engine's Characters and BG (#104, #107): off, songs draw no stage, no
    // characters and no background video - the notes and the HUD over black
    // (Showcase's green screen keeps its green).
    bool charsAndBg = true;
    // JS Engine's afterimages of the singers (issue #74). Double Note Ghosts
    // (VS Impostor's, in JS Engine until 2024): a singer hitting two or more
    // notes at once takes the first one's pose while a copy of it, in its
    // health bar colour, sings another and fades; with doubleGhostZoom the
    // camera bumps in a little each time. CrossFade (JS Engine 2026): each hit
    // in a Cross Fade section, or of a Cross Fade note, leaves a faded copy of
    // the singer (kCrossFadeNames), at most crossFadeLimitBf of yours and
    // crossFadeLimitOpp of the opponent's (and of GF's) at once. Double Note
    // Ghosts are off until chosen (issue #74: JS Engine players asked for it).
    bool doubleGhost = false;
    bool doubleGhostZoom = true;
    int crossFadeMode = kCrossFadeMasses;
    int crossFadeLimitBf = 1, crossFadeLimitOpp = 4;
    // Mod script errors and warnings on screen: 0 always, 1 only for scripts
    // that set luaDebugMode (as in Psych), 2 never.
    int luaErrors = 0;
    int luaWarnings = 1;
    bool psychUi = true;       // "Psych Engine interface": songs' HUD from the Psych / JS Engine copy found (the default, issue #36)
    // Its "Psych menus": the menus laid out as Psych's too. Off (the default
    // from 2.8.0, issue #114): PulseForge's look, the engine's own now (with
    // its menu music from a PulseForge copy or its GitHub page).
    bool psychMenus = false;
    // Note color preset (issue #50): 0 Normal (Note Colors), 1 Char-Based,
    // 2 Quant-Based, 3 Grayscale, 4 Rainbow (see note_colors.hpp).
    int notePreset = 0;
    // JS Engine's "Enable Note Colors" (issue #53): OFF, notes keep the note
    // skin's own colours - Psych's, not Note Colors' - and no preset.
    bool noteColorsOn = true;
    int colorPreset() const { return noteColorsOn ? notePreset : 0; }
    // Rainbow's shift speed (issue #57, JS Engine's "Rainbow Note Shift
    // Speed"): the seconds the hue takes to go once round, 0 to 100; 0: once a beat.
    float rainbowTime = 5.0f;
    // How receptors light up on the opponent's and the bot's hits (issue #54,
    // JS Engine's "Strum Light Up Style"): 0 BPM-Based (1.25 steps of the
    // song's tempo, as Psych), 1 Full-Anim (the whole hit animation, however
    // fast the song).
    int strumLitStyle = 0;
    // Your receptors lighting up on your hits and on the bot's (issue #93,
    // JS Engine's "Light Player Strums" and "Light Botplay Strums").
    bool playerStrums = true;
    bool botStrums = true;
    // Held notes (issue #99): 0 the singer's pose and the receptor's hit
    // start over at each step of the hold, as Psych (JS Engine's "Old
    // Sustain Note Style"); 1 they play once and stay until the note ends,
    // as JS Engine.
    int sustainAnim = 0;
    // How long a singer keeps its pose after a note (#104, Threadripper's Sing
    // Pose Length), yours and the opponent's: 0 BPM-Based (Psych's steps x
    // 0.0011 x sing duration), 1 Full-Animation (and to the end of its
    // animation), 2 Slow (as at 100 BPM, Threadripper's Fixed), 3 Medium (150
    // BPM), 4 Fast (250 BPM).
    int poseLengthBf = 0, poseLengthOpp = 0;
    // Held notes' trails (issue #91): whole instead of Psych's 60%, and
    // under the receptors (the receptor drawn over its hold).
    bool holdsOpaque = false;
    bool holdsUnder = false;
    std::string pulseForgeFolder;  // the PulseForge copy whose menu music plays (empty: looked for)
    // PulseForge's menu music fetched from its GitHub repository when no copy
    // has it (issue #64; about 46 MB, once, into the data folder's pulseforge/).
    bool pulseForgeDownload = true;
    // God's Hand's own menu song while no PulseForge track is here (OFF: the
    // menus are silent until PulseForge's tracks are in; issue #207).
    bool godsHandMenuSong = false;
    int downloadStreams = 8;  // connections a big download uses at once, 1-16 (issue #205)
    // Multiplayer and voice chat (issue #206).
    std::string mpName;         // the name the rooms show (empty: "Player")
    std::string mpLastRoom;     // the code or address joined last
    int voiceMode = 1;          // 0 off, 1 push-to-talk, 2 open mic
    int voiceKey = 0;           // push-to-talk's key: kVoiceKeys
    int voiceSensitivity = 6;   // open mic, 1-10 (10: the quietest voice is sent)
    int voiceVolume = 100;      // the others' voices, 0-200 %
    bool mpScoreboard = true;   // a room's song: everyone's scores beside it, live
    bool hitPopups = true;     // rating pictures and combo numbers on each hit
    int timeBar = 0;           // TimeBarType: 0 time left, 1 time elapsed, 2 song name, 3 off (as in Psych), 4-8 JS Engine's
    float healthBarAlpha = 1.0f;
    // Psych Engine's own options (Visuals and UI, Gameplay).
    bool hideHud = false;       // health bar, icons, score line and ratings hidden
    bool watermark = true;      // "Pulseforge Rewrite Engine v.(version) (system) Edition" in the bottom-left corner of songs
    bool menuBlur = false;      // the menus' background blurred
    bool autoChart = false;     // AUTOCHART on the main menu (issue #36: shown only when turned on)
    bool autoChartTrained = true;  // AutoChart charts with what it learned from the mods' charts (when it was trained)
    bool jsonMerging = false;   // JSON MERGING on the main menu (the same)
    // Play split charts together (Threadripper's Run Split Charts): every
    // chart of the song - each of its difficulties, the parts of a chart split
    // in files - played at once, layered (Library::prepare).
    bool splitCharts = false;
    // Options > Rating names: the score line's word for how a song is going.
    // "" Auto (Psych's with its interface, the game's ranks otherwise),
    // "Psych", "Ranks", the game's own lists (rating_names.cpp) or a mod's
    // data/ratingQuotes/ list by its name.
    std::string ratingNames;
    // Threadripper Lite's mod files: the loading screen's tips (0 off, 1 the
    // game's, 2 the song's mod's data/funnyTips.txt too) and the window's
    // name during a mod's songs (data/windowTitleBase.txt).
    int loadingTips = 2;
    // GHX notes check (issue #228): the SHA-256 of each copy of each note of
    // a chart listing trillions of them (minutes to work out). 0 the first
    // time a file is read (then known by its own bytes), 1 every time, 2 never.
    int ghxCheck = 0;
    // GHX layout (3.0.5, the owner's design): how .ghx and .ghx.zst charts
    // are written. 1 split (ghx_split.hpp: the notes in a file of their own,
    // a bit or a record each, beside the song's, background's, sections' and
    // events' files), 0 records (GHX's own, as up to 3.0.4). Both read.
    int ghxLayout = 1;
    // GHX compression (3.0.5): how a split .ghx is packed (ghx_split.hpp,
    // GhxSplitCodec). 1 Maximum (version 3: the engine's own context
    // mixing), 0 Zstandard (version 1 or 2: each file's frames packed with
    // Zstandard), 2 None (version 1 or 2 unpacked: every note's bit or record
    // as it is). All read; every note a bit or a record of its own in each.
    int ghxCompression = 1;
    // GHX notes (3.0.5): how a split .ghx keeps its notes (GhxSplitNotes).
    // 0 Bits (version 1: the notes as a matrix of 0s and 1s, a bit a note),
    // 1 Records (version 2: a record a note). Both read; Maximum packs either
    // into the same file.
    int ghxNotes = 0;
    bool modWindowTitle = true;
    bool sniffMenu = true;      // SNIFF on the main menu: charts from FL Studio projects and MIDI files, as SNIFF makes them
    bool autoUpdate = true;     // looks for a newer release and for mod pack changes at start (updater.hpp, mod_sync.hpp)
    bool visualizer = true;     // the audio visualizer in the top-right corner of songs
    // Its look (issue #108): the bars' (0 Modern, 1 HaxePixel's, 2 VLC's
    // Spectrometer), VLC's Scope under them, and the song's time (#104).
    int visualizerStyle = 0;
    bool visualizerScope = false;
    bool visualizerTime = true;
    int visualizerTimeDecimals = 0;  // Visualizer time precision: 0 to 3 decimals of the seconds (issue #217)
    bool scoreZoom = true;      // the score line grows a little on each note you hit
    bool botplayText = true;    // BOTPLAY (or REPLAY) on screen while the game plays by itself
    // The notes coming on screen (JS Engine, H-Slice; issue #104): 0 off, 1 in
    // the note counter (now/most), 2 a line of their own over the health bar
    // (JS Engine's), 3 there with the notes skipped (H-Slice's Rendered/Skipped).
    int renderedNotes = 1;
    // Show Info (H-Slice's, issue #220): a line of what the game is doing,
    // over the health bar (past the rendered notes' line): kShowInfo...
    int showInfo = 0;
    // Touchscreens' hitboxes (issue #221), as JS Engine Mobile's and the
    // mobile ports' options: how they look (kHitbox...), how strongly, their
    // colours (0 the arrows', 1 Note colors', 2 white), a strip that holds
    // SPACE for mods that dodge with it (0 none, 1 at the bottom, 2 at the
    // top), and the buttons' (PAUSE, the arrows, OK...) strength.
    int hitboxStyle = 0;
    int hitboxAlpha = 100;  // percent
    int hitboxColors = 0;
    int hitboxSpace = 0;
    int touchButtonsAlpha = 100;  // percent
    // Issue #239: a song's buttons (PAUSE, CHART, BOT...) down the black bar
    // on the game picture's left when the screen has one (true), or in a row
    // along its top (false, as before).
    bool touchButtonsInBars = true;
    // WR mode (world-record runs, issues #48, #51 and #68): every chart plays,
    // as if it had no note multipliers or compressed spam - Change Note
    // Multiplier events do nothing, and a note of the file worth more than
    // itself counts once.
    bool wrMode = false;
    // Counts saved in a file (3.0.5): how WR mode and Note multipliers OFF
    // count the runs a .ghc, .ghn or .ghb of 2.5.0 to 2.8.x saves as counts -
    // 0 each once (compressed spam to record lists), 1 every note of them
    // (as 2.8.0 to 3.0.4, issue #124; WR mode then says "WR Mode (counts)").
    int wrCounts = 0;
    bool discord = true;        // Discord status: what you play, on your Discord profile (computers)
    std::string language = "auto";  // "auto": the device's; else "en", "pt", "es", "fr", "de", "it"
    bool comboStacking = true;  // ratings and combo numbers pile up (OFF: only the latest)
    bool opponentNotes = true;  // OFF: the opponent's receptors and notes are hidden
    int pauseMusic = 2;         // Psych interface's pause menu song: 0 none, 1 Breakfast, 2 Tea Time
    // Psych's judgement options (Gameplay): hit windows (ms), Safe Frames
    // (the furthest a note can be hit: frames of 1/60 s) and Rating Offset.
    float sickWindow = 45, goodWindow = 90, badWindow = 135;
    float safeFrames = 10;
    float ratingOffset = 0;
    bool autoPause = true;      // the song pauses when the window loses focus
    bool noReset = false;       // Psych's "Disable Reset Button" (R kills you during a song)
    bool antialiasing = true;   // smooth scaling of mod pictures (OFF: sharp pixels, as Psych's option)
    float splashAlpha = 0.6f;   // note splash opacity
    int splashStyle = kSplashAuto;
    // Psych 0.7.3's "Note Splashes" skin: images/noteSplashes/noteSplashes-<skin>.png ("" = Psych's own)
    std::string splashSkin;
    // Psych's "Adjust Delay and Combo": rating x/y, combo digits x/y (pixels; y up).
    float comboOffset[4] = {0, 0, 0, 0};
    std::string noteSkin;       // Psych interface: images/noteSkins/NOTE_assets-<skin>.png ("" = default)
    // Psych interface's note colours (colour-template skins): per direction
    // (left, down, up, right) the main colour, the highlight and the outline.
    uint32_t noteColors[4][3] = {{0xC24B99, 0xFFFFFF, 0x3C1F56},
                                 {0x00FFFF, 0xFFFFFF, 0x1542B7},
                                 {0x12FA05, 0xFFFFFF, 0x0A4447},
                                 {0xF9393F, 0xFFFFFF, 0x651038}};
    // Psych 0.6.3's Note Colors (issue #150): for a note skin with colours
    // of its own (0.6.3's NOTE_assets), each direction's hue (-180 to 180),
    // saturation and brightness (-100 to 100) shifts, as its arrowHSV. The
    // colours above are for colour-template skins (0.7.3 and later).
    int noteHsv[4][3] = {};
    // The Quant-Based preset's colours (issue #104, JS Engine's quantRGB):
    // for each beat division, 4th to 6144th, the main colour, the highlight
    // and the outline (notecolor::kDefaultQuantColors until changed).
    uint32_t quantColors[notecolor::kQuantCount][3] = {};
    // Note colors' saved presets (Save/Load), in the order they were saved.
    static constexpr size_t kMostColorPresets = 1000;
    std::vector<notecolor::SavedPreset> colorPresets;
    std::string psychFolder;   // a Psych Engine / JS Engine copy to take that interface from
    bool fullscreen = false;
    bool showTimings = true;
    bool opponentStrums = true;
    int fpsCap = 240;          // 0 = unlimited
    float offsetMs = 0;        // audio/visual offset (positive = audio heard late)
    float scrollSpeed = 0;     // 0 = use chart speed
    float masterVol = 0.8f, musicVol = 1.0f, sfxVol = 0.7f, hitsoundVol = 0.0f;
    int hitsoundMode = 0;  // Mixer::HitMode: 0 limiter, 1 unlimited, 2 one at a time (each cuts the last)
    // The chart editor's preview window (issue #36): 0 hidden, 1 the notes,
    // 2 the song as it plays (stage, characters, scripts, events); its
    // downscroll; where it is and its size, title bar included (canvas pixels).
    int editorPreview = 2;  // the chart editor's preview: 0 off, 1 notes, 2 as the game shows it (issue #114)
    bool editorPreviewDown = false;
    float editorPreviewBox[4] = {12, 478, 228, 230};
    // The chart editor's own settings (issue #86): autosave (on, every so
    // many minutes, how many kept), the theme (0 Default, 1 Light, 2 Dark,
    // 3 Custom, 4 Psych) and its colours (lanes, camera side, background), the View
    // options (snap lines 1, note type names 2, NPS graph 4, Lil' Buddies 8,
    // events lane locked 16, Vortex 32), the waveform (0 none, 1 the
    // instrumental, 2 the player's voices, 3 the opponent's), the wheel off
    // the snap, no unsaved-changes warning, undo steps, the metronome.
    bool editorAutosave = true;
    int editorAutosaveMin = 2, editorAutosaveMax = 10;
    int editorTheme = 4;  // 0 Default, 1 Light, 2 Dark, 3 Custom, 4 Psych's (2.8.0's default), 5 Graphite (the Rust Editor's, issue #238)
    unsigned editorCustom[3] = {0x1C1628, 0x2C2242, 0x0E0A16};
    unsigned editorView = 15;
    int editorWave = 0;
    bool editorFreeScroll = false, editorNoWarn = false;
    int editorUndo = 100;
    float editorMetroVol = 0.5f, editorMetroOffset = 0;
    bool muted = false;  // the 0 key (the volume keys bring the sound back)
    // Freeplay's modifiers (TAB) and the song last picked, kept like the rest.
    float modRate = 1.0f;
    bool modBotplay = false, modPractice = false, modMirror = false;
    bool modNoMultipliers = false;  // Freeplay's Note multipliers OFF (issue #58)
    bool modOpponentDrain = false;  // and JS Engine's Opponent Health Drain, Health Drain Level (issue #65)
    float modDrainLevel = 1.0f;
    int modScrollType = 0;  // 0 the chart's, 1 multiplied, 2 constant
    float modScrollValue = 1.0f;
    std::string freeplaySong;  // its id
    int freeplayDiff = 1;

    // --- 2.8.0 (issue #104 and after): kept in one list, forEachExtra(), for loading and saving ---
    // Numbers: Three digit delimiter ("1,839,929") on counts, on the score
    // (its own switch), on what scripts write; the count style past a trillion
    // (CountFormat: 0 every digit, 1 scientific "5.3e15", 2 the -illion's name
    // "5.3 quadrillion") and, for those two, the same from a thousand on.
    bool digitGroups = true;
    bool digitGroupsScore = true;
    int countStyle = 2;
    bool countFromThousand = false;
    int comboComma = 0;  // the combo numbers' comma: 0 drawn like the digits (H-Slice+JS), 1 a plain one
    // The chart editor's grid (issues #113, #114): 0 Psych's - cells, a note
    // in the cell clicked, a click on a note deletes it - or 1 lines (notes on
    // the snap lines, as God's Hand's editor was before 2.8.0).
    int editorGrid = 0;
    // The editors' buttons, fields, boxes and tabs (issue #114): 0 Psych
    // Engine 1.0's PsychUI (as H-Slice's), 1 the game's own (PulseForge's).
    int editorLook = 0;
    // Options > Colorblind filter (colorblind::Kind: 0 off, 1 protanopia, 2
    // deuteranopia, 3 tritanopia): the screen's colours corrected for it, or
    // (colorblindSimulate) shown as a player with it sees them.
    int colorblind = 0;
    bool colorblindSimulate = false;
    // Combo stack method (with Combo stacking): 0 BPM Based - hits less than
    // 30 ms apart share a popup, each lasting its beats - or 1 No Limit, a
    // popup a hit as Psych's popUpScore (H-Slice+JS's No Limit method).
    int comboStackMethod = 0;
    // Options > Characters... (issues #107, #115): who stands on the game's
    // own stage in songs without characters of their own. A character's file
    // name (characters/<name>.json in the Psych copy or a mod), or one of the
    // game's own figures as @herald, @principality, @hand or @demise.
    // playerChar "": Auto - the Psych copy's BF with the Psych Engine
    // interface on, else Hype; opponentChar "": each song's own.
    std::string playerChar;
    std::string opponentChar;
    // Freeplay's Game Modifiers of issue #104 (Modifiers), as they were left.
    float modHealthGain = 1.0f, modHealthLoss = 1.0f;
    bool modInstakill = false, modBothSides = false, modNoSpeedChanges = false;
    bool modDenpaBug = false;  // Denpa Engine's health bug (with Opponent health drain)
    int modJacks = 0;
    int modNotesPerHit = 1;
    // Options > Gameplay > Over health (issue #104, H-Slice+JS's): health
    // past the bar's ends is kept - yours over its top (BF Only), the
    // opponent's drain under its bottom without ending the run (Opponent
    // Only), or both. kOverHealthNames.
    int overHealth = 0;
    // Options > Gameplay > Act as one hit for holds (issue #104, Psych 1.0's
    // Sustains as One Note): a held note gives health only when hit. Off:
    // Psych 0.6.3's, a little more each step it is held.
    bool holdsOneHit = false;
    // The time bar (issue #104): decimals of the time text and of the render
    // time (0 to 3), the song percentage (SongPercentPlace; Custom at
    // songPercentX/Y, its middle, in the 1280x720 screen) and its decimals,
    // and the time text's bounce on each beat.
    int timeDecimals = 0;
    int songPercent = 0;
    int songPercentDecimals = 0;
    float songPercentX = 640, songPercentY = 60;
    bool timeBounce = false;
    // Hit popups (issue #104, H-Slice+JS's and JS Engine's): the combo number
    // popup apart from the rating one (hitPopups), simple ones (the rating's
    // name and the combo as text, in its colour), the Perfect judgement (a
    // Sick hit within perfectWindow ms says "Perfect!!"), Combo <-> Notes
    // (the popups count both sides' notes, and the opponent's hits pop up
    // too) and how long they last (PopupSpeed).
    bool comboPopups = true;
    bool simplePopups = false;
    bool perfectJudge = false;
    float perfectWindow = 15;
    bool comboNotes = false;
    int popupSpeed = 0;
    // Note splashes (issue #104, H-Slice+JS's): over the notes (JS Engine's
    // layers; Psych draws them under), the opponent's hits splash too, a
    // splash on held notes while they are held and when they end (each side
    // its own), and how many splashes a receptor shows at once (0: no limit).
    bool splashesOverNotes = true;
    // The rating and combo pop-ups over the notes, as H-Slice draws them;
    // off, under them as Psych and JS Engine do (issue #230).
    bool popupsOverNotes = false;
    bool opponentSplashes = false;
    bool holdSplashes = true;
    bool opponentHoldSplashes = false;
    int splashCount = 0;
    // Health and icons (issue #104): the health bar eases to the health
    // (JS Engine's Health Tweening; off: where it is each frame), the icons'
    // bounce follows the health (H-Slice's Icon Strength on HP), the
    // characters taunt on the countdown's "Go!" (JS Engine's Taunt on 'GO'),
    // and hold trails go over the notes (they show where notes hide them).
    bool smoothHealth = true;
    bool iconStrength = false;
    // Icon strength in the game's own look (issue #168): on, the icons bounce
    // as Icon bounce says, as strong as the health, and grow away from the
    // split as Psych's; off, that look's own small pulse, as before.
    bool iconStrengthOwn = true;
    bool tauntOnGo = false;
    bool holdsOverNotes = false;
    // Options > Holds in front of spam (issue #214): held notes - their
    // heads and their trails - drawn after the other notes of their lane, so
    // a hold is never hidden under spam notes (as H-Slice's showcases).
    bool holdsFront = false;
    // Multi-color health bar (issue #104): a side where more characters sing
    // (Girlfriend's notes, characters scripts made) has its part of the bar
    // striped in each one's health bar colour.
    bool multiColorBar = true;
    // YT watermark (issue #104): a text of the player's own (their channel)
    // over songs and the videos Render Mode records - where (YtPlace), how
    // big (letters' height in the 1280x720 screen) and how opaque.
    bool ytWatermark = false;
    std::string ytWatermarkText = "YT: @YourChannel";
    // Options > Shader resolution (issue #149): the cameras with shaders drawn
    // at 0 the screen's resolution, 1 the game's 1280x720 at most, 2 half that,
    // 3 Auto: 1280x720 at most, fewer pixels while the shaders make the game
    // lag (AutoShaderRes).
    int shaderRes = 3;
    // The media player (issue #114): its volume (0-100), shuffle, repeat
    // (0 off, 1 the list, 2 the track), and a video's picture in the corner
    // while the player is hidden.
    int mediaVolume = 70;
    bool mediaShuffle = false;
    int mediaRepeat = 1;
    bool mediaCorner = true;
    // Psych's pixel notes on pixel stages (#104, Thorns).
    bool pixelNotes = true;
    // Options > Export name (issue #154): Export settings writes
    // saves/<exportName>.json, so several presets can be kept side by side.
    std::string exportName = "settings";
    int ytWatermarkPlace = 0;
    float ytWatermarkSize = 28.0f;
    float ytWatermarkAlpha = 0.6f;

    // Calls f(key, field) for each setting of the list; numbers also get
    // their least and greatest values: f(key, field, lo, hi).
    template <class F>
    void forEachExtra(F&& f) {
        f("digitGroups", digitGroups);
        f("digitGroupsScore", digitGroupsScore);
        f("countStyle", countStyle, 0, 2);
        f("countFromThousand", countFromThousand);
        f("comboComma", comboComma, 0, 1);
        f("editorGrid", editorGrid, 0, 1);
        f("editorLook", editorLook, 0, 1);
        f("charsAndBg", charsAndBg);
        f("colorblind", colorblind, 0, 3);
        f("colorblindSimulate", colorblindSimulate);
        f("comboStackMethod", comboStackMethod, 0, 1);
        f("showcaseBoxes", showcaseBoxes, 0, 1);
        f("boxHud", boxHud, 0, kBoxHudCount - 1);
        f("showcaseFont", showcaseFont);
        f("fpsFont", fpsFont);
        f("textFont", textFont);
        f("fpsSize", fpsSize, 50, 300);
        f("fpsBox", fpsBox);
        f("fpsVsync", fpsVsync, 0, 2);
        f("fpsLook", fpsLook, 0, 3);
        f("resultsFps", resultsFps);
        f("uiTypeface", uiTypeface, 0, 2);
        f("fpsRender", fpsRender, 0, 2);
        f("renderFpsShow", renderFpsShow);
        f("removeNoGc", removeNoGc);
        f("renderVsyncLabel", renderVsyncLabel);
        f("noteMotion", noteMotion, 0, 2);
        f("multikeySkin", multikeySkin);
        f("npsText", npsText);
        f("invisibleOverlap", invisibleOverlap, 0.0f, 256.0f);
        f("realFpsShow", realFpsShow);
        f("renderFpsAfter", renderFpsAfter);
        f("renderFpsInVideo", renderFpsInVideo);
        f("renderFpsText", renderFpsText, 0, kRenderFpsTextCount - 1);
        f("renderingMode", renderingMode);
        f("renderMenu", renderMenu);
        f("preDrawNotes", preDrawNotes);
        f("visualizerDb", visualizerDb, 0, 3);
        f("systemTextBox", systemTextBox);
        f("hideCursor", hideCursor, 0, 2);
        f("titleBar", titleBar, 0, 1);
        f("keepScreenOn", keepScreenOn, 0, 2);
        f("showcaseRendered", showcaseRendered);
        f("showcaseShrink", showcaseShrink);
        f("showcaseFollow", showcaseFollow);
        f("showcaseOutline", showcaseOutline, 0, 1);
        f("showcaseHudLock", showcaseHudLock, 0, 1);
        f("playerChar", playerChar);
        f("opponentChar", opponentChar);
        f("modHealthGain", modHealthGain, 0.1f, 100.0f);
        f("modHealthLoss", modHealthLoss, 0.1f, 100.0f);
        f("modInstakill", modInstakill);
        f("modDenpaBug", modDenpaBug);
        f("modBothSides", modBothSides);
        f("modNoSpeedChanges", modNoSpeedChanges);
        f("modJacks", modJacks, 0, 100);
        f("modNotesPerHit", modNotesPerHit, 1, 1000000000);
        f("overHealth", overHealth, 0, 3);
        f("holdsOneHit", holdsOneHit);
        f("visualizerStyle", visualizerStyle, 0, 2);
        f("visualizerScope", visualizerScope);
        f("visualizerTime", visualizerTime);
        f("visualizerTimeDecimals", visualizerTimeDecimals, 0, 3);
        f("showInfo", showInfo, 0, 9);
        f("hitboxStyle", hitboxStyle, 0, 3);
        f("hitboxAlpha", hitboxAlpha, 0, 100);
        f("hitboxColors", hitboxColors, 0, 2);
        f("hitboxSpace", hitboxSpace, 0, 2);
        f("touchButtonsAlpha", touchButtonsAlpha, 10, 100);
        f("touchButtonsInBars", touchButtonsInBars);
        f("timeDecimals", timeDecimals, 0, 3);
        f("songPercent", songPercent, 0, kPercentPlaceCount - 1);
        f("songPercentDecimals", songPercentDecimals, 0, 3);
        f("songPercentX", songPercentX, 0.0f, 1280.0f);
        f("songPercentY", songPercentY, 0.0f, 720.0f);
        f("timeBounce", timeBounce);
        f("comboPopups", comboPopups);
        f("simplePopups", simplePopups);
        f("perfectJudge", perfectJudge);
        f("perfectWindow", perfectWindow, 1.0f, 45.0f);
        f("comboNotes", comboNotes);
        f("popupSpeed", popupSpeed, 0, kPopupSpeedCount - 1);
        f("splashesOverNotes", splashesOverNotes);
        f("popupsOverNotes", popupsOverNotes);
        f("camBopAfterNotes", camBopAfterNotes);
        f("cameraMovement", cameraMovement, 0, 1);
        f("editorType", editorType, 0, 1);
        f("holdAutoHits", holdAutoHits, 0, 3);
        f("holdAutoScores", holdAutoScores, 0, 1);
        f("cpuControl", cpuControl, 0, 2);
        f("cpuKey", cpuKey, 1, 511);
        f("cpuText", cpuText, 0, 2);
        f("cpuSpread", cpuSpread, 0, 160);
        f("cpuScores", cpuScores, 0, 1);
        f("wrCounts", wrCounts, 0, 1);
        f("spamAll", spamAll, 0, 2);
        f("spamKey", spamKey, 1, 511);
        f("spamRate", spamRate, 2, 60);
        f("spamScores", spamScores, 0, 1);
        f("sniffLanes", sniffLanes, 0, 1);
        f("sniffKeys", sniffKeys, 1, 1024);
        f("sniffHolds", sniffHolds, 0, 2);
        f("sniffStacks", sniffStacks, 0, 1);
        f("sniffVelocity", sniffVelocity, 0, 127);
        f("sniffOffsetMs", sniffOffsetMs, -60000, 60000);
        f("sniffCamera", sniffCamera, 0, 1);
        f("sniffRoles", sniffRoles, 0, 1);
        f("sniffAccurate", sniffAccurate, 0, 1);
        f("rustEditorPath", rustEditorPath);
        f("editorNoteOpacity", editorNoteOpacity, 0, 100);
        f("editorLowLatency", editorLowLatency);
        f("editorShiftRedo", editorShiftRedo);
        f("editorTrackHeight", editorTrackHeight, 0, 2);
        f("editorConsoleTimes", editorConsoleTimes);
        f("opponentSplashes", opponentSplashes);
        f("holdSplashes", holdSplashes);
        f("opponentHoldSplashes", opponentHoldSplashes);
        f("splashCount", splashCount, 0, 15);
        f("smoothHealth", smoothHealth);
        f("multiColorBar", multiColorBar);
        f("ytWatermark", ytWatermark);
        f("ytWatermarkText", ytWatermarkText);
        f("ytWatermarkPlace", ytWatermarkPlace, 0, kYtPlaceCount - 1);
        f("ytWatermarkSize", ytWatermarkSize, 12.0f, 96.0f);
        f("ytWatermarkAlpha", ytWatermarkAlpha, 0.1f, 1.0f);
        f("iconStrength", iconStrength);
        f("iconStrengthOwn", iconStrengthOwn);
        f("tauntOnGo", tauntOnGo);
        f("holdsOverNotes", holdsOverNotes);
        f("holdsFront", holdsFront);
        f("autoListen", autoListen);
        f("listenFromStart", listenFromStart);
        f("sortNotes", sortNotes, 0, 4);
        f("maxNotesShown", maxNotesShown, 0, 20000);
        f("renderLimiter", renderLimiter);
        f("renderAdjustDelay", renderAdjustDelay);
        f("renderDelayMoves", renderDelayMoves, 0, 2);
        f("renderPauseOnResume", renderPauseOnResume);
        f("songLimiter", songLimiter, 0, 2);
        f("splitCharts", splitCharts);
        f("renderSpeed", renderSpeed, 0, 2);
        f("ratingNames", ratingNames);
        f("loadingTips", loadingTips, 0, 2);
        f("ghxCheck", ghxCheck, 0, 2);
        f("ghxLayout", ghxLayout, 0, 1);
        f("ghxCompression", ghxCompression, 0, 2);
        f("ghxNotes", ghxNotes, 0, 1);
        f("modWindowTitle", modWindowTitle);
        f("renderLimitCeiling", renderLimitCeiling, -12.0f, 0.0f);
        f("renderLimitGain", renderLimitGain, -12.0f, 24.0f);
        f("renderLimitRelease", renderLimitRelease, 5.0f, 2000.0f);
        f("renderLimitLook", renderLimitLook, 0.5f, 20.0f);
        f("renderLimitTruePeak", renderLimitTruePeak);
        f("renderLimitNoLoudness", renderLimitNoLoudness);
        f("renderLimitLufs", renderLimitLufs, -40.0f, -5.0f);
        f("renderLimitStyle", renderLimitStyle, 0, 2);
        f("renderBrickType", renderBrickType, 0, 3);
        f("renderBrickGain", renderBrickGain, -20.0f, 20.0f);
        f("renderBrickLimit", renderBrickLimit, -20.0f, 0.0f);
        f("renderBrickHold", renderBrickHold, 0.0f, 50.0f);
        f("renderBrickRelease", renderBrickRelease, 1.0f, 1000.0f);
        f("renderBrickMakeup", renderBrickMakeup);
        f("renderShotcutGain", renderShotcutGain, -20.0f, 20.0f);
        f("renderShotcutLimit", renderShotcutLimit, -20.0f, 0.0f);
        f("renderShotcutRelease", renderShotcutRelease, 0.01f, 2.0f);
        f("renderCountdown", renderCountdown);
        f("renderWidth", renderWidth, 16, kRenderSideMax);
        f("renderHeight", renderHeight, 16, kRenderSideMax);
        f("renderFit", renderFit, 0, 4);
        f("poseLengthBf", poseLengthBf, 0, 4);
        f("poseLengthOpp", poseLengthOpp, 0, 4);
        f("exportName", exportName);
        f("shaderRes", shaderRes, 0, 3);
        f("mediaVolume", mediaVolume, 0, 100);
        f("mediaShuffle", mediaShuffle);
        f("mediaRepeat", mediaRepeat, 0, 2);
        f("mediaCorner", mediaCorner);
        f("pixelNotes", pixelNotes);
    }

    Settings();
    bool load(const std::string& path);
    bool save(const std::string& path) const;
    bool loadFrom(std::istream& in);
    void writeTo(std::ostream& out) const;
    // Every setting as JSON (Options > Export settings, issue #104: the
    // saves folder), and read back over the settings as they are.
    bool exportJson(const std::string& path, const std::string& version) const;
    bool importJson(const std::string& path, std::string* err);
    // Key codes for each lane of a K-key chart (4K uses keys4, others presets).
    std::vector<std::vector<int>> laneKeys(int keys) const;
    static std::vector<std::vector<int>> defaultLaneKeys(int keys);  // the keys before any rebinding
};

const char* keyName(int code);

struct ScoreEntry {
    long long score = 0;
    double acc = 0;
    long long misses = 0;
    std::string rank, clear;
};

class Scores {
public:
    void load(const std::string& path);
    void save() const;
    const ScoreEntry* get(const std::string& key) const;
    bool submit(const std::string& key, const ScoreEntry& e);  // true if new best
    static std::string key(const std::string& songId, const std::string& diff) { return songId + "|" + diff; }

private:
    std::map<std::string, ScoreEntry> map_;
    std::string path_;
};

}  // namespace gh
