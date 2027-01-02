// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

#include "settings.hpp"

#include <algorithm>
#include <cmath>
#include "keys.hpp"

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>

#include "common.hpp"
#include "json.hpp"
#include "raylib.h"

namespace gh {

Settings::Settings() {
    const int def[4][2] = {{KEY_D, KEY_LEFT}, {KEY_F, KEY_DOWN}, {KEY_J, KEY_UP}, {KEY_K, KEY_RIGHT}};
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 2; ++j) keys4[i][j] = def[i][j];
    for (int i = 0; i < notecolor::kQuantCount; ++i)
        for (int k = 0; k < 3; ++k) quantColors[i][k] = notecolor::kDefaultQuantColors[i][k];
}

namespace {

// One line of settings.cfg into the setting of forEachExtra() it names.
struct ExtraLoader {
    const std::string& key;
    const std::string& value;
    void operator()(const char* k, bool& f) const {
        if (key == k) f = value == "1" || value == "true";
    }
    void operator()(const char* k, int& f, int lo, int hi) const {
        if (key == k) f = clampv(std::atoi(value.c_str()), lo, hi);
    }
    void operator()(const char* k, float& f, float lo, float hi) const {
        if (key == k) f = clampv(float(std::atof(value.c_str())), lo, hi);
    }
    void operator()(const char* k, std::string& f) const {
        if (key == k) f = value;
    }
};

struct ExtraSaver {
    std::ostream& out;
    void operator()(const char* k, bool f) const { out << k << "=" << f << "\n"; }
    void operator()(const char* k, int f, int, int) const { out << k << "=" << f << "\n"; }
    void operator()(const char* k, float f, float, float) const { out << k << "=" << f << "\n"; }
    void operator()(const char* k, const std::string& f) const { out << k << "=" << f << "\n"; }
};

}  // namespace

std::string renderFpsLine(int text, int videoFps, int realFps, bool showVideo, bool showReal,
                          bool wrMode, bool wrCounts) {
    const std::string v = std::to_string(videoFps), r = std::to_string(realFps);
    const bool both = showVideo && showReal, one = showVideo != showReal;
    const std::string n = showVideo ? v : r;  // the one shown, if one
    std::string line;
    switch (std::clamp(text, 0, kRenderFpsTextCount - 1)) {
        case kRenderFpsRealTime:
            if (both) line = "FPS: " + v + " (" + r + " Real Time) - Rendering Mode - No GC";
            else if (one) line = "FPS: " + n + (showReal ? " Real Time" : "") + " - Rendering Mode - No GC";
            else line = "Rendering Mode - No GC";
            break;
        case kRenderFpsRealFps:
            if (both) line = "FPS: " + v + " - Rendering Mode - Real FPS: " + r;
            else if (showVideo) line = "FPS: " + v + " - Rendering Mode";
            else if (showReal) line = "Rendering Mode - Real FPS: " + r;
            else line = "Rendering Mode";
            break;
        case kRenderFpsBar:
            if (both) line = "FPS: " + v + " (" + r + "|RENDER)";
            else if (showVideo) line = "FPS: " + v + " (RENDER)";
            else if (showReal) line = "(" + r + "|RENDER)";
            else line = "RENDER";
            break;
        case kRenderFpsVideo:
            if (both) line = "FPS: " + v + " | " + r + " - Video";
            else if (showVideo) line = "FPS: " + v + " - Video";
            else if (showReal) line = "Real FPS: " + r + " - Video";
            else line = "Video";
            break;
        case kRenderFpsCaps:
            if (both) line = "RENDER FPS: " + v + " (" + r + ")";
            else if (showVideo) line = "RENDER FPS: " + v;
            else if (showReal) line = "REAL FPS: " + r;
            else line = "RENDER";
            break;
        default:  // kRenderFpsParen: 3.0.3 to 3.0.6's words, the video's frame rate first
            if (both) line = "FPS: " + v + " (" + r + ") - Rendering Mode - No GC";
            else if (one) line = "FPS: " + n + " - Rendering Mode - No GC";
            else line = "Rendering Mode - No GC";
            break;
    }
    if (wrMode) line += wrCounts ? " - WR Mode (counts)" : " - WR Mode";
    return line;
}

bool Settings::load(const std::string& path) {
    std::ifstream f(path);
    if (!f) {
        // Closed between removing the old file and putting the new one in
        // its place (save, on a system that cannot rename over a file).
        std::ifstream t(path + ".tmp");
        if (!t) return false;
        return loadFrom(t);
    }
    return loadFrom(f);
}

bool Settings::loadFrom(std::istream& f) {
    colorPresets.clear();  // the file's own list
    std::string line;
    bool hasPsychMenus = false;  // written by 2.1.0 or later
    bool hasComboPopups = false;  // written by 2.9.0 or later
    bool hasRenderedNotes = false;  // written by 2.4.0 or later
    bool hasEditorGrid = false;     // written by 2.8.0 or later
    bool hasPreviewFull = false;    // written by 2.9.0 or later
    bool hasShaderAuto = false;     // written since Shader resolution has Auto
    bool hasNoteDetailFull = false;  // written by 2.9.2 or later
    while (std::getline(f, line)) {
        const size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        const std::string k = trim(line.substr(0, eq)), v = trim(line.substr(eq + 1));
        const double d = std::atof(v.c_str());
        const bool b = v == "1" || v == "true";
        if (k.rfind("key", 0) == 0 && k.size() == 5) {
            const int lane = k[3] - '0', slot = k[4] - '0';
            if (lane >= 0 && lane < 4 && slot >= 0 && slot < 2) keys4[lane][slot] = int(d);
        } else if (k.rfind("lanes", 0) == 0 && k.size() > 5) {  // lanes9=65,83,...
            const int count = std::atoi(k.c_str() + 5);
            if (count >= 1 && count <= ek::kTableKeys && count != 4) {
                std::vector<int> codes;
                size_t p = 0;
                while (p <= v.size() && int(codes.size()) < count) {
                    const size_t c = v.find(',', p);
                    codes.push_back(std::atoi(v.substr(p, c == std::string::npos ? std::string::npos : c - p).c_str()));
                    if (c == std::string::npos) break;
                    p = c + 1;
                }
                codes.resize(size_t(count), 0);
                laneBinds[count] = codes;
            }
        } else if (k == "downscroll") downscroll = b;
        else if (k == "middlescroll") middlescroll = b;
        else if (k == "ghostTapping") ghostTapping = b;
        else if (k == "noteSplashes") noteSplashes = b;
        else if (k == "flashing") flashing = b;
        else if (k == "camZoom") camZoom = b;
        else if (k == "showFps") showFps = b;
        else if (k == "fpsMemory") fpsMemory = b;
        else if (k == "fpsFrameTimes") fpsFrameTimes = b;
        else if (k == "fpsUsage") fpsUsage = b;
        else if (k == "fpsHardware") fpsHardware = b;
        else if (k == "lowDetail") lowDetail = b;
        else if (k == "vsync") vsync = b;
        else if (k == "lowLatency") lowLatency = b;
        else if (k == "audioLatency") audioLatency = clampv(int(d), 0, 3);
        else if (k == "shaders") shaders = b;
        else if (k == "noteDetail") noteDetail = clampv(int(d), 0, 1);
        else if (k == "noteRenderer") noteRenderer = clampv(int(d), 0, 3);
        else if (k == "motionBlur") motionBlur = clampv(int(d), 0, 3);
        else if (k == "luaNoteCallbacks") luaNoteCallbacks = b;
        else if (k == "renderMode") renderMode = b;
        else if (k == "renderSize") renderSize = clampv(int(d), 0, 4);
        else if (k == "renderFps") renderFps = clampv(int(d), 1, 1000);
        else if (k == "renderEncoder") renderEncoder = clampv(int(d), 0, 7);
        else if (k == "renderBitrate") renderBitrate = clampv(int(d), 0, 500);
        else if (k == "renderAudio") renderAudio = b;
        else if (k == "extraKeys") extraKeys = b;
        else if (k == "noteCounter") noteCounter = clampv(int(d), 0, 2);
        else if (k == "noteTotals") noteTotals = b;
        else if (k == "ezSpam") ezSpam = b;
        else if (k == "iconBounce") iconBounce = clampv(int(d), 0, kIconBounceCount - 1);
        else if (k == "showcase") showcase = clampv(int(d), 0, kShowcaseCount - 1);
        else if (k == "showcaseGreen") showcaseGreen = b;
        else if (k == "doubleGhost") doubleGhost = b;
        else if (k == "doubleGhostZoom") doubleGhostZoom = b;
        else if (k == "crossFadeMode") crossFadeMode = clampv(int(d), 0, kCrossFadeModeCount - 1);
        else if (k == "crossFadeLimitBf") crossFadeLimitBf = clampv(int(d), 1, 10);
        else if (k == "crossFadeLimitOpp") crossFadeLimitOpp = clampv(int(d), 1, 10);
        else if (k == "splashStyle") splashStyle = clampv(int(d), 0, kSplashStyleCount - 1);
        else if (k == "splashSkin") splashSkin = v;
        else if (k == "luaErrors") luaErrors = clampv(int(d), 0, 2);
        else if (k == "luaWarnings") luaWarnings = clampv(int(d), 0, 2);
        else if (k == "psychUi") psychUi = b;
        else if (k == "psychMenus") { psychMenus = b; hasPsychMenus = true; }
        else if (k == "notePreset") notePreset = clampv(int(d), 0, 4);
        else if (k == "noteColorsOn") noteColorsOn = d != 0;
        else if (k == "rainbowTime") rainbowTime = std::isfinite(d) ? clampv(float(d), 0.0f, 100.0f) : 5.0f;
        else if (k == "strumLitStyle") strumLitStyle = clampv(int(d), 0, 1);
        else if (k == "playerStrums") playerStrums = b;
        else if (k == "botStrums") botStrums = b;
        else if (k == "sustainAnim") sustainAnim = clampv(int(d), 0, 1);
        else if (k == "holdsOpaque") holdsOpaque = b;
        else if (k == "holdsUnder") holdsUnder = b;
        else if (k == "pulseForgeFolder") pulseForgeFolder = v;
        else if (k == "pulseForgeDownload") pulseForgeDownload = b;
        else if (k == "godsHandMenuSong") godsHandMenuSong = b;
        else if (k == "downloadStreams") downloadStreams = clampv(int(d), 1, 16);
        else if (k == "mpName") mpName = mpNameClean(v);
        else if (k == "mpLastRoom") mpLastRoom = ytWatermarkClean(v);
        else if (k == "voiceMode") voiceMode = clampv(int(d), 0, 2);
        else if (k == "voiceKey") voiceKey = clampv(int(d), 0, kVoiceKeyCount - 1);
        else if (k == "voiceSensitivity") voiceSensitivity = clampv(int(d), 1, 10);
        else if (k == "voiceVolume") voiceVolume = clampv(int(d), 0, 200);
        else if (k == "mpScoreboard") mpScoreboard = b;
        else if (k == "hitPopups") hitPopups = b;
        else if (k == "timeBar") timeBar = clampv(int(d), 0, kTimeBarTypeCount - 1);
        else if (k == "healthBarAlpha") healthBarAlpha = clampv(float(d), 0.0f, 1.0f);
        else if (k == "hideHud") hideHud = b;
        else if (k == "watermark") watermark = b;
        else if (k == "menuBlur") menuBlur = b;
        else if (k == "autoChart") autoChart = b;
        else if (k == "sniffMenu") sniffMenu = b;
        else if (k == "autoChartTrained") autoChartTrained = b;
        else if (k == "jsonMerging") jsonMerging = b;
        else if (k == "autoUpdate") autoUpdate = b;
        else if (k == "visualizer") visualizer = b;
        else if (k == "scoreZoom") scoreZoom = b;
        else if (k == "botplayText") botplayText = b;
        // Two chains, not one: Visual C++ stops at 128 nested blocks and every
        // "else if" is one more (each key matches one name only, so splitting
        // changes nothing).
        if (k == "renderedNotes") {  // on/off before 2.8.0: on is the note counter's
            renderedNotes = v == "true" ? 1 : clampv(int(d), 0, 3);
            hasRenderedNotes = true;
        }
        else if (k == "wrMode") wrMode = b;
        else if (k == "discord") discord = b;
        else if (k == "language") language = v.empty() ? "auto" : v;
        else if (k == "comboStacking") comboStacking = b;
        else if (k == "opponentNotes") opponentNotes = b;
        else if (k == "pauseMusic") pauseMusic = clampv(int(d), 0, 2);
        else if (k == "sickWindow") sickWindow = clampv(float(d), 15.0f, 45.0f);
        else if (k == "goodWindow") goodWindow = clampv(float(d), 15.0f, 90.0f);
        else if (k == "badWindow") badWindow = clampv(float(d), 15.0f, 135.0f);
        else if (k == "safeFrames") safeFrames = clampv(float(d), 2.0f, 10.0f);
        else if (k == "ratingOffset") ratingOffset = clampv(float(d), -30.0f, 30.0f);
        else if (k == "autoPause") autoPause = b;
        else if (k == "noReset") noReset = b;
        else if (k == "antialiasing") antialiasing = b;
        else if (k == "splashAlpha") splashAlpha = clampv(float(d), 0.0f, 1.0f);
        else if (k == "comboOffset") std::sscanf(v.c_str(), "%f,%f,%f,%f", &comboOffset[0], &comboOffset[1], &comboOffset[2], &comboOffset[3]);
        else if (k == "noteSkin") noteSkin = (v == "Default" || v == "default") ? "" : v;
        else if (k == "quantColors") {
            std::vector<uint32_t> c;
            if (notecolor::parseHexColors(v, c) && c.size() == size_t(notecolor::kQuantCount * 3))
                for (int i = 0; i < notecolor::kQuantCount * 3; ++i) quantColors[i / 3][i % 3] = c[size_t(i)];
        }
        else if (k == "colorPreset") {
            notecolor::SavedPreset p;
            if (notecolor::parsePreset(v, p) && colorPresets.size() < kMostColorPresets) colorPresets.push_back(std::move(p));
        }
        else if (k == "noteColors") {
            unsigned c[12] = {};
            if (std::sscanf(v.c_str(), "%x,%x,%x,%x,%x,%x,%x,%x,%x,%x,%x,%x", &c[0], &c[1], &c[2], &c[3], &c[4], &c[5], &c[6], &c[7], &c[8],
                            &c[9], &c[10], &c[11]) == 12)
                for (int i = 0; i < 12; ++i) noteColors[i / 3][i % 3] = c[i] & 0xFFFFFFu;
        }
        else if (k == "noteHsv") {
            int c[12] = {};
            if (std::sscanf(v.c_str(), "%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d", &c[0], &c[1], &c[2], &c[3], &c[4], &c[5], &c[6], &c[7], &c[8],
                            &c[9], &c[10], &c[11]) == 12)
                for (int i = 0; i < 12; ++i) noteHsv[i / 3][i % 3] = clampv(c[i], i % 3 ? -100 : -180, i % 3 ? 100 : 180);
        }
        else if (k == "psychFolder") psychFolder = v;
        else if (k == "fullscreen") fullscreen = b;
        else if (k == "showTimings") showTimings = b;
        else if (k == "opponentStrums") opponentStrums = b;
        else if (k == "fpsCap") fpsCap = clampv(int(d), 0, 1000);
        else if (k == "offsetMs") offsetMs = clampv(float(d), -1000.0f, 1000.0f);
        else if (k == "scrollSpeed") scrollSpeed = clampv(float(d), 0.0f, 10.0f);
        else if (k == "masterVol") masterVol = clampv(float(d), 0.0f, 1.0f);
        else if (k == "musicVol") musicVol = clampv(float(d), 0.0f, 1.0f);
        else if (k == "sfxVol") sfxVol = clampv(float(d), 0.0f, 1.0f);
        else if (k == "hitsoundVol") hitsoundVol = clampv(float(d), 0.0f, 1.0f);
        else if (k == "hitsoundMode") hitsoundMode = clampv(int(d), 0, 2);
        else if (k == "editorPreview") editorPreview = clampv(int(d), 0, 2);
        else if (k == "editorPreviewDown") editorPreviewDown = b;
        else if (k == "editorPreviewBox")
            std::sscanf(v.c_str(), "%f,%f,%f,%f", &editorPreviewBox[0], &editorPreviewBox[1], &editorPreviewBox[2], &editorPreviewBox[3]);
        else if (k == "editorAutosave") editorAutosave = b;
        else if (k == "editorAutosaveMin") editorAutosaveMin = clampv(int(d), 1, 120);
        else if (k == "editorAutosaveMax") editorAutosaveMax = clampv(int(d), 1, 100);
        else if (k == "editorTheme") editorTheme = clampv(int(d), 0, 5);
        else if (k == "editorCustom") {
            unsigned cc[3] = {};
            if (std::sscanf(v.c_str(), "%x,%x,%x", &cc[0], &cc[1], &cc[2]) == 3)
                for (int i = 0; i < 3; ++i) editorCustom[i] = cc[i] & 0xFFFFFFu;
        }
        else if (k == "editorView") editorView = unsigned(clampv(int(d), 0, 255));
        else if (k == "editorWave") editorWave = clampv(int(d), 0, 3);
        else if (k == "editorFreeScroll") editorFreeScroll = b;
        else if (k == "editorNoWarn") editorNoWarn = b;
        else if (k == "editorUndo") editorUndo = clampv(int(d), 1, 10000);
        else if (k == "editorMetroVol") editorMetroVol = clampv(float(d), 0.0f, 1.0f);
        else if (k == "editorMetroOffset") editorMetroOffset = clampv(float(d), -1000.0f, 1000.0f);
        else if (k == "muted") muted = b;
        else if (k == "modRate") modRate = clampv(float(d), 0.05f, 1000.0f);
        else if (k == "modBotplay") modBotplay = b;
        else if (k == "modPractice") modPractice = b;
        else if (k == "modMirror") modMirror = b;
        else if (k == "modNoMultipliers") modNoMultipliers = b;
        else if (k == "modOpponentDrain") modOpponentDrain = b;
        else if (k == "modDrainLevel") modDrainLevel = clampv(float(d), -1.0f, 10.0f);
        else if (k == "modScrollType") modScrollType = clampv(int(d), 0, 2);
        else if (k == "modScrollValue") modScrollValue = clampv(float(d), 0.05f, 10000.0f);
        else if (k == "freeplaySong") freeplaySong = v;
        else if (k == "freeplayDiff") freeplayDiff = std::max(0, int(d));
        forEachExtra(ExtraLoader{k, v});
        if (k == "editorGrid") hasEditorGrid = true;
        if (k == "editorPreviewFull") hasPreviewFull = true;
        if (k == "shaderResAuto") hasShaderAuto = true;
        if (k == "noteDetailFull") hasNoteDetailFull = true;
        if (k == "comboPopups") hasComboPopups = true;
    }
    // 2.9.0: the chart editor's preview shows the song as the game does -
    // stage, characters, events and scripts - by default (issue #114): once
    // for settings saved with the notes-only preview, the default before.
    if (!hasPreviewFull && editorPreview == 1) editorPreview = 2;
    // 2.9.0: Shader resolution's Auto, the new default, once for settings
    // saved with 720p, the default before (Auto is 720p until the game lags).
    if (!hasShaderAuto && shaderRes == 1) shaderRes = 3;
    // 2.9.2: Note detail "Full", the new default (issue #202: no notes hidden
    // that could be told apart), once for settings saved with "Adaptive".
    if (!hasNoteDetailFull && noteDetail == 0) noteDetail = 1;
    // Before 2.9.0 "Hit popups" was the combo's too (issue #104 parts them).
    if (!hasComboPopups) comboPopups = hitPopups;
    // 2.8.0's chart editor looks as Psych's (issue #114): the default theme
    // becomes Psych's grey grid, once; another theme chosen stays.
    if (!hasEditorGrid && editorTheme == 0) editorTheme = 4;
    // Settings from before 2.1.0: the Psych Engine interface is the default
    // (issue #36), once; turning it off again is kept.
    if (!hasPsychMenus) psychUi = true;
    // From 2.8.0 the menus have PulseForge's look, the engine's own (issue
    // #114): once for settings saved before it; Psych menus chosen again stay.
    if (!hasEditorGrid) psychMenus = false;
    // 2.4.0 turns the FPS counter (with no extras) on by default: on once for
    // settings saved before it; turning it off afterwards stays.
    if (!hasRenderedNotes) showFps = true;
    return true;
}

static std::string editorCustomText(const Settings& s) {
    char b[32];
    std::snprintf(b, sizeof b, "%06X,%06X,%06X", s.editorCustom[0] & 0xFFFFFFu, s.editorCustom[1] & 0xFFFFFFu, s.editorCustom[2] & 0xFFFFFFu);
    return b;
}

static std::string noteHsvText(const Settings& s) {
    std::string out;
    for (int i = 0; i < 12; ++i) out += (i ? "," : "") + std::to_string(s.noteHsv[i / 3][i % 3]);
    return out;
}

static std::string noteColorText(const Settings& s) {
    std::string out;
    char b[8];
    for (int i = 0; i < 12; ++i) {
        std::snprintf(b, sizeof b, "%06X", unsigned(s.noteColors[i / 3][i % 3] & 0xFFFFFFu));
        out += (i ? "," : "") + std::string(b);
    }
    return out;
}

bool Settings::save(const std::string& path) const {
    // Written beside it, then put in its place (2.9.2): the game closed while
    // saving leaves the old settings, never half of them.
    const std::string tmp = path + ".tmp";
    {
        std::ofstream f(std::filesystem::path(std::u8string(tmp.begin(), tmp.end())), std::ios::binary);
        if (!f) return false;
        writeTo(f);
        f.flush();
        if (!f) return false;
    }
    std::error_code ec;
    const std::filesystem::path from(std::u8string(tmp.begin(), tmp.end())), to(std::u8string(path.begin(), path.end()));
    std::filesystem::rename(from, to, ec);
    if (ec) {  // a system that cannot rename over a file: the old one first
        std::filesystem::remove(to, ec);
        ec.clear();
        std::filesystem::rename(from, to, ec);
    }
    if (ec) std::filesystem::remove(from, ec);
    return !ec;
}

void Settings::writeTo(std::ostream& f) const {
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 2; ++j) f << "key" << i << j << "=" << keys4[i][j] << "\n";
    for (const auto& [count, codes] : laneBinds) {
        if (std::all_of(codes.begin(), codes.end(), [](int c) { return c == 0; })) continue;
        f << "lanes" << count << "=";
        for (size_t i = 0; i < codes.size(); ++i) f << (i ? "," : "") << codes[i];
        f << "\n";
    }
    f << "downscroll=" << downscroll << "\nmiddlescroll=" << middlescroll << "\nghostTapping=" << ghostTapping
      << "\nnoteSplashes=" << noteSplashes << "\nflashing=" << flashing << "\ncamZoom=" << camZoom
      << "\nshowFps=" << showFps << "\nfpsMemory=" << fpsMemory << "\nfpsFrameTimes=" << fpsFrameTimes << "\nfpsUsage=" << fpsUsage
      << "\nfpsHardware=" << fpsHardware << "\nlowDetail=" << lowDetail << "\nvsync=" << vsync << "\nlowLatency=" << lowLatency << "\naudioLatency=" << audioLatency << "\nshaders=" << shaders << "\nextraKeys=" << extraKeys << "\nnoteCounter=" << noteCounter
      << "\nnoteDetail=" << noteDetail << "\nnoteRenderer=" << noteRenderer << "\nmotionBlur=" << motionBlur << "\nluaNoteCallbacks=" << luaNoteCallbacks
      << "\nrenderMode=" << renderMode << "\nrenderSize=" << renderSize << "\nrenderFps=" << renderFps
      << "\nrenderEncoder=" << renderEncoder << "\nrenderBitrate=" << renderBitrate << "\nrenderAudio=" << renderAudio
      << "\nluaErrors=" << luaErrors << "\nluaWarnings=" << luaWarnings << "\nhitPopups=" << hitPopups
      << "\ntimeBar=" << timeBar << "\nhealthBarAlpha=" << healthBarAlpha << "\nhideHud=" << hideHud << "\nwatermark=" << watermark  << "\nmenuBlur=" << menuBlur << "\nautoChart=" << autoChart << "\nautoChartTrained=" << autoChartTrained << "\njsonMerging=" << jsonMerging << "\nautoUpdate=" << autoUpdate << "\nvisualizer=" << visualizer << "\nscoreZoom=" << scoreZoom
      << "\nbotplayText=" << botplayText << "\nrenderedNotes=" << renderedNotes << "\nwrMode=" << wrMode << "\ndiscord=" << discord  << "\nlanguage=" << language << "\ncomboStacking=" << comboStacking << "\nopponentNotes=" << opponentNotes
      << "\npauseMusic=" << pauseMusic << "\nsickWindow=" << sickWindow << "\ngoodWindow=" << goodWindow << "\nbadWindow=" << badWindow
      << "\nsafeFrames=" << safeFrames << "\nratingOffset=" << ratingOffset << "\nautoPause=" << autoPause << "\nnoReset=" << noReset
      << "\nantialiasing=" << antialiasing << "\nsplashAlpha=" << splashAlpha << "\ncomboOffset=" << comboOffset[0] << "," << comboOffset[1]
      << "," << comboOffset[2] << "," << comboOffset[3] << "\nnoteSkin=" << noteSkin << "\nnoteColors=" << noteColorText(*this) << "\nnoteHsv=" << noteHsvText(*this)
      << "\nquantColors=" << notecolor::hexText(&quantColors[0][0], notecolor::kQuantCount * 3)
      << "\nfullscreen=" << fullscreen << "\nshowTimings=" << showTimings << "\nopponentStrums=" << opponentStrums 
      << "\nfpsCap=" << fpsCap << "\noffsetMs=" << offsetMs << "\nscrollSpeed=" << scrollSpeed
      << "\nmasterVol=" << masterVol << "\nmusicVol=" << musicVol << "\nsfxVol=" << sfxVol
      << "\nhitsoundVol=" << hitsoundVol << "\nhitsoundMode=" << hitsoundMode << "\neditorPreview=" << editorPreview << "\neditorPreviewFull=1\nshaderResAuto=1\nnoteDetailFull=1\neditorPreviewDown=" << editorPreviewDown
      << "\neditorPreviewBox=" << editorPreviewBox[0] << "," << editorPreviewBox[1] << "," << editorPreviewBox[2] << "," << editorPreviewBox[3] << "\neditorAutosave=" << editorAutosave << "\neditorAutosaveMin=" << editorAutosaveMin
      << "\neditorAutosaveMax=" << editorAutosaveMax << "\neditorTheme=" << editorTheme << "\neditorCustom=" << editorCustomText(*this)
      << "\neditorView=" << editorView << "\neditorWave=" << editorWave << "\neditorFreeScroll=" << editorFreeScroll
      << "\neditorNoWarn=" << editorNoWarn << "\neditorUndo=" << editorUndo << "\neditorMetroVol=" << editorMetroVol
      << "\neditorMetroOffset=" << editorMetroOffset << "\nmuted=" << muted << "\nmodRate=" << modRate << "\nmodBotplay=" << modBotplay << "\nmodPractice=" << modPractice
      << "\nmodMirror=" << modMirror << "\nmodNoMultipliers=" << modNoMultipliers << "\nmodScrollType=" << modScrollType << "\nmodScrollValue=" << modScrollValue
      << "\nfreeplaySong=" << freeplaySong << "\nfreeplayDiff=" << freeplayDiff << "\npsychUi=" << psychUi << "\npsychMenus=" << psychMenus << "\npsychFolder=" << psychFolder
      << "\npulseForgeFolder=" << pulseForgeFolder << "\npulseForgeDownload=" << pulseForgeDownload << "\ngodsHandMenuSong=" << godsHandMenuSong
      << "\ndownloadStreams=" << downloadStreams << "\nmpName=" << mpName << "\nmpLastRoom=" << mpLastRoom << "\nvoiceMode=" << voiceMode
      << "\nvoiceKey=" << voiceKey << "\nvoiceSensitivity=" << voiceSensitivity << "\nvoiceVolume=" << voiceVolume
      << "\nmpScoreboard=" << mpScoreboard << "\nnotePreset=" << notePreset
      << "\nnoteColorsOn=" << noteColorsOn << "\nrainbowTime=" << rainbowTime << "\nstrumLitStyle=" << strumLitStyle << "\nplayerStrums=" << playerStrums << "\nbotStrums=" << botStrums << "\nsustainAnim=" << sustainAnim << "\nholdsOpaque=" << holdsOpaque << "\nholdsUnder=" << holdsUnder << "\nsniffMenu=" << sniffMenu << "\nnoteTotals=" << noteTotals
      << "\nezSpam=" << ezSpam << "\niconBounce=" << iconBounce << "\nmodOpponentDrain=" << modOpponentDrain << "\nmodDrainLevel=" << modDrainLevel
      << "\nshowcase=" << showcase << "\nshowcaseGreen=" << showcaseGreen << "\nsplashStyle=" << splashStyle << "\nsplashSkin=" << splashSkin
      << "\ndoubleGhost=" << doubleGhost << "\ndoubleGhostZoom=" << doubleGhostZoom << "\ncrossFadeMode=" << crossFadeMode
      << "\ncrossFadeLimitBf=" << crossFadeLimitBf << "\ncrossFadeLimitOpp=" << crossFadeLimitOpp
      << "\n";
    const_cast<Settings*>(this)->forEachExtra(ExtraSaver{f});
    for (const notecolor::SavedPreset& p : colorPresets) f << "colorPreset=" << notecolor::presetText(p) << "\n";
}

// ------------------------------------------------- export and import (JSON) --
// Issue #104: Options > Export settings writes saves/settings.json - each
// line of settings.cfg as "name": value (numbers as numbers, the rest as
// text, the saved colour presets as a list) - and Import settings reads one
// back over the settings as they are (names it does not have stay).

namespace {
std::vector<std::pair<std::string, std::string>> settingLines(const Settings& s) {
    std::ostringstream o;
    s.writeTo(o);
    std::istringstream in(o.str());
    std::vector<std::pair<std::string, std::string>> out;
    std::string line;
    while (std::getline(in, line)) {
        const size_t eq = line.find('=');
        if (eq != std::string::npos) out.push_back({line.substr(0, eq), line.substr(eq + 1)});
    }
    return out;
}
// A number as JSON writes one: -?(0|[1-9][0-9]*)(.[0-9]+)?([eE][+-]?[0-9]+)?
bool jsonNumber(const std::string& v) {
    size_t i = 0;
    const size_t n = v.size();
    auto digits = [&] {
        const size_t from = i;
        while (i < n && v[i] >= '0' && v[i] <= '9') ++i;
        return i > from;
    };
    if (i < n && v[i] == '-') ++i;
    if (i < n && v[i] == '0') ++i;
    else if (!digits()) return false;
    if (i < n && v[i] == '.') {
        ++i;
        if (!digits()) return false;
    }
    if (i < n && (v[i] == 'e' || v[i] == 'E')) {
        ++i;
        if (i < n && (v[i] == '+' || v[i] == '-')) ++i;
        if (!digits()) return false;
    }
    return i == n && n > 0;
}
}  // namespace

bool Settings::exportJson(const std::string& path, const std::string& version) const {
    const auto lines = settingLines(*this);
    std::string out = "{\n\t\"game\": \"Pulseforge Rewrite\",\n\t\"version\": ";
    json::Document::dumpString(version, out);
    out += ",\n\t\"settings\": {";
    bool first = true;
    std::vector<std::string> presets;
    for (const auto& [k, v] : lines) {
        if (k == "colorPreset") {
            presets.push_back(v);
            continue;
        }
        out += first ? "\n\t\t" : ",\n\t\t";
        first = false;
        json::Document::dumpString(k, out);
        out += ": ";
        if (jsonNumber(v)) out += v;
        else json::Document::dumpString(v, out);
    }
    if (!presets.empty()) {
        out += first ? "\n\t\t\"colorPreset\": [" : ",\n\t\t\"colorPreset\": [";
        for (size_t i = 0; i < presets.size(); ++i) {
            out += i ? ",\n\t\t\t" : "\n\t\t\t";
            json::Document::dumpString(presets[i], out);
        }
        out += "\n\t\t]";
    }
    out += "\n\t}\n}\n";
    std::ofstream f(path, std::ios::binary);
    if (!f) return false;
    f << out;
    return bool(f);
}

bool Settings::importJson(const std::string& path, std::string* err) {
    std::ifstream f(path, std::ios::binary);
    if (!f) {
        if (err) *err = "no such file";
        return false;
    }
    std::ostringstream text;
    text << f.rdbuf();
    json::Document doc;
    std::string perr;
    if (!doc.parse(text.str(), &perr)) {
        if (err) *err = "not JSON: " + perr;
        return false;
    }
    const json::Value* set = &doc.root();
    if (set->type == json::Type::Object)
        if (const json::Value* inner = doc.get(*set, "settings"); inner && inner->type == json::Type::Object) set = inner;
    if (set->type != json::Type::Object) {
        if (err) *err = "no settings in it";
        return false;
    }
    // The file's values as settings.cfg lines, after the settings as they are
    // (a later line wins); the file's colour presets replace the ones kept.
    std::vector<std::pair<std::string, std::string>> given;
    auto scalar = [&](const json::Value& v, std::string& out) {
        switch (v.type) {
            case json::Type::Bool: out = v.b ? "1" : "0"; return true;
            case json::Type::Number: out.clear(); json::Document::dumpNumber(v.num, out); return true;
            case json::Type::String: out = std::string(doc.str(v)); return out.find('\n') == std::string::npos;
            default: return false;
        }
    };
    for (size_t i = 0; i < doc.size(*set); ++i) {
        const std::string k(doc.keyAt(*set, i));
        if (k.empty() || k.find('=') != std::string::npos || k.find('\n') != std::string::npos) continue;
        const json::Value& v = doc.valAt(*set, i);
        std::string s;
        if (v.type == json::Type::Array) {
            for (size_t j = 0; j < doc.size(v); ++j)
                if (scalar(doc.at(v, j), s)) given.push_back({k, s});
        } else if (scalar(v, s)) {
            given.push_back({k, s});
        }
    }
    if (given.empty()) {
        if (err) *err = "no settings in it";
        return false;
    }
    std::set<std::string> named;
    for (const auto& kv : given) named.insert(kv.first);
    std::string merged;
    for (const auto& [k, v] : settingLines(*this))
        if (!named.count(k)) merged += k + "=" + v + "\n";
    for (const auto& [k, v] : given) merged += k + "=" + v + "\n";
    std::istringstream in(merged);
    return loadFrom(in);
}

std::vector<std::vector<int>> Settings::laneKeys(int keys) const {
    if (keys != 4) {
        std::vector<std::vector<int>> r = defaultLaneKeys(keys);
        auto it = laneBinds.find(keys);
        if (it != laneBinds.end())
            for (size_t l = 0; l < r.size() && l < it->second.size(); ++l)
                if (it->second[l] > 0) r[l] = {it->second[l]};
        return r;
    }
    std::vector<std::vector<int>> r;
    {
        for (int i = 0; i < 4; ++i) r.push_back({keys4[i][0], keys4[i][1]});
        // Gamepad: d-pad and face buttons.
        r[0].push_back(kPadBase + GAMEPAD_BUTTON_LEFT_FACE_LEFT);
        r[0].push_back(kPadBase + GAMEPAD_BUTTON_RIGHT_FACE_LEFT);
        r[1].push_back(kPadBase + GAMEPAD_BUTTON_LEFT_FACE_DOWN);
        r[1].push_back(kPadBase + GAMEPAD_BUTTON_RIGHT_FACE_DOWN);
        r[2].push_back(kPadBase + GAMEPAD_BUTTON_LEFT_FACE_UP);
        r[2].push_back(kPadBase + GAMEPAD_BUTTON_RIGHT_FACE_UP);
        r[3].push_back(kPadBase + GAMEPAD_BUTTON_LEFT_FACE_RIGHT);
        r[3].push_back(kPadBase + GAMEPAD_BUTTON_RIGHT_FACE_RIGHT);
        return r;
    }
}

std::vector<std::vector<int>> Settings::defaultLaneKeys(int keys) {
    std::vector<std::vector<int>> r;
    if (keys == 4) {
        for (int k : {KEY_D, KEY_F, KEY_J, KEY_K}) r.push_back({k});
        return r;
    }
    static const std::vector<std::vector<int>> presets = {
        {KEY_SPACE},
        {KEY_D, KEY_K},
        {KEY_D, KEY_SPACE, KEY_K},
        {},
        {KEY_D, KEY_F, KEY_SPACE, KEY_J, KEY_K},
        {KEY_S, KEY_D, KEY_F, KEY_J, KEY_K, KEY_L},
        {KEY_S, KEY_D, KEY_F, KEY_SPACE, KEY_J, KEY_K, KEY_L},
        {KEY_A, KEY_S, KEY_D, KEY_F, KEY_H, KEY_J, KEY_K, KEY_L},
        {KEY_A, KEY_S, KEY_D, KEY_F, KEY_SPACE, KEY_H, KEY_J, KEY_K, KEY_L},
    };
    if (keys > ek::kTableKeys) {  // the keyboard's rows; lanes past them have no key
        for (int l = 0; l < std::min(keys, kMaxKeys); ++l)
            r.push_back(l < int(sizeof(ek::kManyControls)) - 1 ? std::vector<int>{int((unsigned char)ek::kManyControls[l])}
                                                                : std::vector<int>{});
        return r;
    }
    if (keys > 9) {  // the extra keys scripts' keys: two rows of the keyboard
        for (const char* k = ek::kControls[clampv(keys, 10, ek::kTableKeys) - 10]; *k; ++k) r.push_back({int((unsigned char)*k)});
        return r;
    }
    const auto& p = presets[size_t(clampv(keys, 1, 9) - 1)];
    for (int k : p) r.push_back({k});
    return r;
}

const char* keyName(int code) {
    static char buf[32];
    if (code >= kPadBase) {
        switch (code - kPadBase) {
            case GAMEPAD_BUTTON_LEFT_FACE_UP: return "Pad Up";
            case GAMEPAD_BUTTON_LEFT_FACE_DOWN: return "Pad Down";
            case GAMEPAD_BUTTON_LEFT_FACE_LEFT: return "Pad Left";
            case GAMEPAD_BUTTON_LEFT_FACE_RIGHT: return "Pad Right";
            case GAMEPAD_BUTTON_RIGHT_FACE_DOWN: return "Pad A";
            case GAMEPAD_BUTTON_RIGHT_FACE_RIGHT: return "Pad B";
            case GAMEPAD_BUTTON_RIGHT_FACE_LEFT: return "Pad X";
            case GAMEPAD_BUTTON_RIGHT_FACE_UP: return "Pad Y";
            default: std::snprintf(buf, sizeof buf, "Pad %d", code - kPadBase); return buf;
        }
    }
    if (code >= KEY_A && code <= KEY_Z) { buf[0] = char(code); buf[1] = 0; return buf; }
    if (code >= KEY_ZERO && code <= KEY_NINE) { buf[0] = char(code); buf[1] = 0; return buf; }
    switch (code) {
        case 0: return "---";
        case KEY_LEFT: return "Left";
        case KEY_RIGHT: return "Right";
        case KEY_UP: return "Up";
        case KEY_DOWN: return "Down";
        case KEY_SPACE: return "Space";
        case KEY_ENTER: return "Enter";
        case KEY_ESCAPE: return "Esc";
        case KEY_TAB: return "Tab";
        case KEY_BACKSPACE: return "Backspace";
        case KEY_LEFT_SHIFT: return "LShift";
        case KEY_RIGHT_SHIFT: return "RShift";
        case KEY_LEFT_CONTROL: return "LCtrl";
        case KEY_RIGHT_CONTROL: return "RCtrl";
        case KEY_LEFT_ALT: return "LAlt";
        case KEY_RIGHT_ALT: return "RAlt";
        case KEY_SEMICOLON: return ";";
        case KEY_COMMA: return ",";
        case KEY_PERIOD: return ".";
        case KEY_SLASH: return "/";
        case KEY_APOSTROPHE: return "'";
        case KEY_LEFT_BRACKET: return "[";
        case KEY_RIGHT_BRACKET: return "]";
        case KEY_MINUS: return "-";
        case KEY_EQUAL: return "=";
        case KEY_BACKSLASH: return "\\";
        case KEY_GRAVE: return "`";
        default: break;
    }
    if (code >= KEY_KP_0 && code <= KEY_KP_9) { std::snprintf(buf, sizeof buf, "Num%d", code - KEY_KP_0); return buf; }
    if (code >= KEY_F1 && code <= KEY_F12) { std::snprintf(buf, sizeof buf, "F%d", code - KEY_F1 + 1); return buf; }
    std::snprintf(buf, sizeof buf, "Key %d", code);
    return buf;
}

void Scores::load(const std::string& path) {
    path_ = path;
    map_.clear();
    std::ifstream f(path);
    std::string line;
    while (std::getline(f, line)) {
        std::istringstream ss(line);
        std::string key, score, acc, misses, rank, clear;
        if (!std::getline(ss, key, '\t') || !std::getline(ss, score, '\t') || !std::getline(ss, acc, '\t') ||
            !std::getline(ss, misses, '\t'))
            continue;
        std::getline(ss, rank, '\t');
        std::getline(ss, clear, '\t');
        ScoreEntry e;
        e.score = std::atoll(score.c_str());
        e.acc = std::atof(acc.c_str());
        e.misses = std::atoll(misses.c_str());
        e.rank = rank;
        e.clear = clear;
        map_[key] = e;
    }
}

void Scores::save() const {
    if (path_.empty()) return;
    std::ofstream f(path_);
    for (const auto& [k, e] : map_)
        f << k << '\t' << e.score << '\t' << e.acc << '\t' << e.misses << '\t' << e.rank << '\t' << e.clear << '\n';
}

const ScoreEntry* Scores::get(const std::string& key) const {
    auto it = map_.find(key);
    return it == map_.end() ? nullptr : &it->second;
}

bool Scores::submit(const std::string& key, const ScoreEntry& e) {
    auto it = map_.find(key);
    if (it != map_.end() && it->second.score >= e.score) return false;
    map_[key] = e;
    save();
    return true;
}

}  // namespace gh
