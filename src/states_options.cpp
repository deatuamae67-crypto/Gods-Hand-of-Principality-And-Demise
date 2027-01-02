// Pulseforge Rewrite. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

// Options menu and audio offset calibration.
#include <algorithm>
#include <array>
#include <cctype>
#include <climits>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <set>

#include "rating_names.hpp"
#include "app.hpp"
#include "autochart.hpp"
#include "editor_ui.hpp"
#include "characters.hpp"
#include "common.hpp"
#include "display_version.hpp"
#include "gfx.hpp"
#include "i18n.hpp"
#include "line_edit.hpp"
#include "note_raster.hpp"
#include "note_colors.hpp"
#include "note_splash.hpp"
#include "platform.hpp"
#include "psych_menus.hpp"
#include "pulseforge_ui.hpp"
#include "psych_ui.hpp"
#include "raylib.h"
#include "rlgl.h"
#include "synth.hpp"

namespace gh {

using gfx::Align;
using gfx::FontId;
using gfx::fade;

namespace {
const Color kGold{118, 241, 255, 255};  // the accent: PulseForge's cyan, the engine's look (issue #114)
const Color kIvory{224, 216, 239, 255};  // text: PulseForge's lavender white

struct Row {
    enum Kind { Header, Bool, Number, Choice, Action, Key } kind;
    std::string label, help;
    bool* b = nullptr;
    float* f = nullptr;
    float mn = 0, mx = 1, step = 0.1f;
    int* i = nullptr;
    std::vector<int> choices;
    std::vector<std::string> names;  // shown for each choice (default: frames per second)
    std::function<std::string(float)> fmt;
    std::function<void()> action;
    std::function<std::string()> value;  // Action rows: shown before the arrow
    int lane = 0;
};
// Options > Download PulseForge music (its row also says how the tracks are: refreshFolderHelp).
constexpr const char* kForgeHelp =
    "With no PulseForge copy: PulseForge's menu tracks are fetched into the game's data folder, once (about 46 MB), from the "
    "mods list's PulseForge pack (else from PulseForge's GitHub page). OFF: they are not fetched.";
// The row Options was on, to come back to it from a screen it opened.
std::string gLastOptionsRow;
// A screen opened from Options (note skins, key bindings...): back in
// Options, Psych's look opens that row's category again.
bool gOptionsSubScreen = false;

// The words of s on as many lines as it takes to stay within `width`.
std::vector<std::string> wrapWidth(FontId f, const std::string& s0, float size, float width) {
    const std::string s = i18n::trText(s0);  // cut into lines in the player's language
    std::vector<std::string> lines;
    std::string cur;
    size_t i = 0;
    while (i < s.size()) {
        const size_t sp = s.find(' ', i);
        const std::string word = s.substr(i, sp == std::string::npos ? std::string::npos : sp - i);
        i = sp == std::string::npos ? s.size() : sp + 1;
        if (word.empty()) continue;
        const std::string longer = cur.empty() ? word : cur + " " + word;
        if (!cur.empty() && gfx::measure(f, longer, size).x > width) {
            lines.push_back(cur);
            cur = word;
        } else {
            cur = longer;
        }
    }
    if (!cur.empty()) lines.push_back(cur);
    return lines;
}
}  // namespace

class OptionsState : public State {
public:
    bool wheelMoves() const override { return true; }  // the wheel moves the selection (issue #104)
    bool wide() const override { return true; }         // across the whole window (issue #200)
    void enter() override {
        Settings& s = app().settings;
        auto pct = [](float v) { return std::string(TextFormat("%d%%", int(std::lround(v * 100)))); };
        langIndex_ = 0;
        for (size_t k = 0; k < i18n::languages().size(); ++k)
            if (s.language == i18n::languages()[k].code) langIndex_ = int(k + 1);
        findSplashSkins();
        findShowcaseFonts();
        findRatingNames();
        rows_ = {
            {Row::Header, "GAMEPLAY", ""},
            {Row::Bool, "Downscroll", "Notes fall from the top towards receptors at the bottom.", &s.downscroll},
            {Row::Bool, "Middlescroll", "Centre your lanes and dim the opponent's.", &s.middlescroll},
            {Row::Bool, "Ghost tapping", "When ON, pressing with no note to hit is not punished.", &s.ghostTapping},
            {Row::Choice, "Hold auto hits", "Hold all arrows: while every one of your keys is held, each note is hit as it "
             "comes, on time. Hold 1 arrow: a key held hits its own lane's notes as they come. The press still judges the note it "
             "hits; mines pass. Hold auto hits scores says where its runs are saved. Off: every note is pressed.", nullptr,
             nullptr, 0, 0, 0, &s.holdAutoHits, {0, 1, 2, 3}, {"Off", "Hold all arrows", "Hold 1 arrow", "One sustain hits all lanes"}},
            {Row::Choice, "  Hold auto hits scores", "Where a run with Hold auto hits is saved. The song's: as the song's "
             "score, the best Freeplay shows. Their own: bests of their own, apart from the song's, as in 3.0.2 to 3.0.4.",
             nullptr, nullptr, 0, 0, 0, &s.holdAutoScores, {0, 1}, {"The song's", "Their own"}},
            {Row::Choice, "CPU control", "A silent botplay that keeps your score: the CPU plays your notes, BOTPLAY stays "
             "hidden and the run is saved, with its replay (CPU control scores says where). Key: the CPU key (the CPU "
             "button on a touchscreen) turns it on and off during a song; Always: on from the start. Not in Story Mode or "
             "multiplayer rooms.", nullptr, nullptr, 0, 0, 0, &s.cpuControl, {0, 1, 2}, {"Off", "Key", "Always"}},
            {Row::Choice, "  CPU control scores", "Where a run the CPU played in is saved. The song's: as the song's score, the "
             "best Freeplay shows. Their own: bests of their own, apart from the song's, as in 3.0.3 and 3.0.4.", nullptr,
             nullptr, 0, 0, 0, &s.cpuScores, {0, 1}, {"The song's", "Their own"}},
            {Row::Choice, "  CPU key", "The key that turns CPU control on and off during a song (a key your lanes use stays "
             "a lane).", nullptr, nullptr, 0, 0, 0, &s.cpuKey, extraKeyCodes(), extraKeyNames()},
            {Row::Choice, "  CPU text", "What shows while the CPU plays: nothing (Silent), CPU, or BOTPLAY in its place.", nullptr,
             nullptr, 0, 0, 0, &s.cpuText, {0, 1, 2}, {"Silent", "CPU", "BOTPLAY"}},
            {Row::Choice, "  CPU timing", "How far, at most, the CPU hits a note early or late (0 ms: always on time, every "
             "note a Sick!). Each note is hit the same way every play.", nullptr, nullptr, 0, 0, 0, &s.cpuSpread,
             stepChoices(0, 160, 5), unitNames(0, 160, 5, " ms")},
            {Row::Choice, "Spam all keys", "Press: the spam key (the ALL button on a touchscreen) presses every one of your lanes "
             "while it is held. Hold to spam: the same, pressed again and again while it is held (a held note stays held). Spam "
             "all keys scores says where its runs are saved.", nullptr, nullptr, 0, 0, 0, &s.spamAll, {0, 1, 2},
             {"Off", "Press", "Hold to spam"}},
            {Row::Choice, "  Spam all keys scores", "Where a run the spam key was used in is saved. The song's: as the song's "
             "score, the best Freeplay shows. Their own: bests of their own, apart from the song's, as in 3.0.3 and 3.0.4.",
             nullptr, nullptr, 0, 0, 0, &s.spamScores, {0, 1}, {"The song's", "Their own"}},
            {Row::Choice, "  Spam key", "The key that presses every lane (a key your lanes use stays a lane).", nullptr, nullptr, 0,
             0, 0, &s.spamKey, extraKeyCodes(), extraKeyNames()},
            {Row::Choice, "  Spam speed", "Hold to spam: the presses a second while the spam key is held.", nullptr, nullptr, 0, 0,
             0, &s.spamRate, rangeChoices(2, 60), unitNames(2, 60, 1, "/s")},
            {Row::Bool, "Auto pause", "The song pauses when the game's window loses focus (Psych's Auto Pause).", &s.autoPause},
            {Row::Bool, "Disable reset button", "OFF: R during a song makes you lose at once, as in Psych.", &s.noReset},
            {Row::Choice, "Over health", "As H-Slice+JS's: health goes past the bar's ends for a frame, taking the icons past "
             "them, then comes back to the end. BF Only: what your hits give past the top. Opponent Only: what the opponent's "
             "drain takes past an empty bar (the drain never ends the run; a miss there does). Both: the two.", nullptr,
             nullptr, 0, 0, 0, &s.overHealth, {0, 1, 2, 3}, {"Off", "BF Only", "Opponent Only", "Both"}},
            {Row::Bool, "Act as one hit for holds", "As Psych 1.0's Sustains as One Note: a held note gives health only when "
             "hit. OFF: as Psych 0.6.3, a little more for each step it is held (0.023 a step, times the health gain).",
             &s.holdsOneHit},
            {Row::Bool, "More spammable inputs", "As JS Engine's: a key pressed with more than two of its lane's notes in reach "
             "hits all of them, not only the first. Notes come in reach half the window early, as in JS Engine, so "
             "mashing never takes health with early WACKs. Off in WR mode.", &s.ezSpam},
            {Row::Number, "Rating offset", "How late or early you hit for a Sick!. Higher: you have to hit later (Psych's Rating Offset).",
             nullptr, &s.ratingOffset, -30, 30, 1},
            {Row::Number, "Sick! hit window", "The time you have for the best rating (SICK!), either side of the note.", nullptr,
             &s.sickWindow, 15, 45, 1},
            {Row::Number, "Good hit window", "The time you have for a GOOD.", nullptr, &s.goodWindow, 15, 90, 1},
            {Row::Number, "Bad hit window", "The time you have for a BAD.", nullptr, &s.badWindow, 15, 135, 1},
            {Row::Number, "Safe frames", "How many frames (of 1/60 s) early or late a note can still be hit (Psych's Safe Frames).",
             nullptr, &s.safeFrames, 2, 10, 0.1f},
            {Row::Number, "Scroll speed", "0 = use each chart's own speed.", nullptr, &s.scrollSpeed, 0, 6, 0.1f},
            // The audio offset itself is set in Adjust Delay and Combo (issue #232: one place for it).
            {Row::Action, "Calibrate offset...", "Tap along to a metronome to measure your offset (Adjust Delay and Combo "
             "sets it by hand)."},
            {Row::Choice, "Audio latency", "The sound card's buffer: smaller is heard sooner (hit sounds, the song). Raise it "
             "if the sound crackles. Applied the next time the game starts.", nullptr, nullptr, 0, 0, 0, &s.audioLatency,
             {0, 1, 2, 3}, {"Lowest (6 ms)", "Low (15 ms)", "Normal (30 ms)", "Safe (60 ms)"}},
            {Row::Bool, "Show timing (ms)", "Shows how early or late each hit was.", &s.showTimings},
            {Row::Bool, "Perfect judgement", "JS Engine's: a Sick hit within the Perfect window says \"Perfect!!!\" (in the simple "
             "popups too; a mod's or the Psych copy's perfect.png when there is one). It scores as a Sick.", &s.perfectJudge},
            {Row::Number, "  Perfect window", "How close to the note a Sick is a Perfect (JS Engine: 15 ms).", nullptr, &s.perfectWindow,
             1, 45, 1},
            {Row::Bool, "Opponent notes", "OFF hides the opponent's receptors and notes, as Psych's Opponent Notes.", &s.opponentNotes},
            {Row::Bool, "Opponent strums", "Light up the opponent's receptors when they sing.", &s.opponentStrums},
            {Row::Bool, "Player strums", "Light up your receptors when you hit a note, as JS Engine's Light Player Strums.",
             &s.playerStrums},
            {Row::Bool, "Botplay strums", "Light up your receptors when the bot hits a note, as JS Engine's Light Botplay Strums.",
             &s.botStrums},
            {Row::Choice, "Strum light up style", "How receptors light up when the opponent or the bot hits a note, as JS "
             "Engine's Strum Light Up Style. BPM-Based: for a step and a quarter of the song's tempo, as Psych (a fast song shows "
             "only the start of the animation). Full-Anim: the whole hit animation plays, however fast the song.", nullptr,
             nullptr, 0, 0, 0, &s.strumLitStyle, {0, 1}, {"BPM-Based", "Full-Anim"}},
            {Row::Choice, "Sustain animation", "How the singer and the receptor move while a note is held. Every step: the pose "
             "and the receptor's hit start over at each step of the hold, as Psych (JS Engine's Old Sustain Note Style). Once: "
             "they play once and stay until the note ends, as JS Engine.", nullptr, nullptr, 0, 0, 0, &s.sustainAnim, {0, 1},
             {"Every step", "Once"}},
            {Row::Choice, "Sing pose length (yours)", "How long your character keeps its pose after a note, as Threadripper's "
             "Sing Pose Length. BPM-Based: Psych's, a few steps of the song (a fast song's poses are short). Full Animation: "
             "that long and to the end of the pose's animation too. Slow, Medium and Fast: as long as at 100, 150 and 250 BPM, "
             "whatever the song's tempo (Slow is Threadripper's Fixed).", nullptr, nullptr, 0, 0, 0, &s.poseLengthBf,
             {0, 1, 2, 3, 4}, {"BPM-Based", "Full Animation", "Slow", "Medium", "Fast"}},
            {Row::Choice, "Sing pose length (opponent)", "The same for the opponent's characters (and the others singing).",
             nullptr, nullptr, 0, 0, 0, &s.poseLengthOpp, {0, 1, 2, 3, 4}, {"BPM-Based", "Full Animation", "Slow", "Medium", "Fast"}},
            {Row::Bool, "Pixel notes", "Pixel stages (Thorns, Senpai...) use Psych's pixel notes and receptors, as Psych.",
             &s.pixelNotes},
            {Row::Bool, "Play split charts together", "Every chart of the song played at once, on top of each other, as "
             "Threadripper's Run Split Charts: for a chart split into files (part 1, part 2...) to get past an engine's limit, "
             "each listed as a difficulty. The one you pick comes first (its speed and characters); all of them are put "
             "together once, as a .ghx kept in the game's cache, so the next time it starts at once. OFF: only the one picked.",
             &s.splitCharts},
            {Row::Bool, "Note splashes", "Bursts of light on SICK! hits.", &s.noteSplashes},
            {Row::Choice, "  Splash style", "How the splashes look. Auto: Psych Engine's with the Psych interface (0.6.3's when "
             "the song's mod has only the old picture), Pulseforge Rewrite's bursts otherwise. Psych 0.6.3 and Psych 0.7.3+: those "
             "versions' pictures, frame rates, places and colours, from the song's mod, the other mods or your Psych copy; the "
             "splashes scripts give note types (Hurt Note's electric one) too.", nullptr, nullptr, 0, 0, 0, &s.splashStyle,
             {0, 1, 2, 3}, {"Auto", "Pulseforge Rewrite", "Psych 0.6.3", "Psych 0.7.3+"}},
            {Row::Bool, "  Splashes over notes", "The splashes in front of the notes, as JS Engine draws them. OFF: under the "
             "notes, as Psych.", &s.splashesOverNotes},
            {Row::Bool, "  Opponent note splashes", "The opponent's hits splash on its receptors too, as H-Slice+JS's Opponent "
             "Note Splash.", &s.opponentSplashes},
            {Row::Bool, "  Hold note splashes", "A splash on the receptor while you hold a note, and a burst when the hold ends, "
             "as H-Slice+JS's Hold Splashes: Psych's hold splash picture (noteSplashes/holdSplashes) or H-Slice's holdCover when "
             "your Psych copy or the mod has one.", &s.holdSplashes},
            {Row::Bool, "  Opponent hold splashes", "The same on the opponent's receptors while it holds its notes.",
             &s.opponentHoldSplashes},
            {Row::Choice, "  Splash count", "How many splashes a receptor shows at once (No limit: every one). A skin's splash "
             "takes the oldest one's place; the game's own bursts wait for room (spam stays light).", nullptr, nullptr, 0, 0, 0, &s.splashCount, {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15},
             {"No limit", "1", "2", "3", "4", "5", "6", "7", "8", "9", "10", "11", "12", "13", "14", "15"}},
            {Row::Bool, "Extra keys", "Charts made for 1 to 18 keys keep them, as in Psych Extra Keys. OFF: every chart has 4 keys, like Psych and JS Engine.",
             &s.extraKeys},
            {Row::Header, "CONTROLS  (4 KEYS)", ""},
            {Row::Key, "Left lane", "ENTER to rebind, LEFT/RIGHT to pick a slot, BACKSPACE to clear."},
            {Row::Key, "Down lane", "ENTER to rebind, LEFT/RIGHT to pick a slot, BACKSPACE to clear."},
            {Row::Key, "Up lane", "ENTER to rebind, LEFT/RIGHT to pick a slot, BACKSPACE to clear."},
            {Row::Key, "Right lane", "ENTER to rebind, LEFT/RIGHT to pick a slot, BACKSPACE to clear."},
            {Row::Action, "Reset controls", "Restore D F J K and the arrow keys."},
            {Row::Action, "Key bindings (1 to 18 keys)...", "The key of every lane for charts of 1 to 18 keys, as their arrows show "
             "in a song. Works with a Bluetooth keyboard on Android too."},
            {Row::Header, "ADJUST DELAY AND COMBO", ""},
            {Row::Action, "Adjust Delay and Combo...", "Psych's: drag the rating and the combo's digits where songs pop them up (or move "
             "them with the arrows and W A S D), and set the audio offset against a metronome (TAB)."},
            {Row::Header, "GRAPHICS", ""},
            {Row::Bool, "Fullscreen", "Borderless fullscreen (F11 works anywhere).", &s.fullscreen},
            {Row::Choice, "Title bar", "The window's title bar, as JS Engine's: Light mode or Dark mode (Windows 10 and 11).", nullptr, nullptr, 0,
             0, 0, &s.titleBar, {0, 1}, {"Light mode", "Dark mode"}},
            {Row::Choice, "Hide the cursor", "The mouse pointer. During a song: hidden while a song is played (it comes back in the "
             "pause menu). Always: hidden everywhere but the editors, which need it.", nullptr, nullptr, 0, 0, 0, &s.hideCursor,
             {0, 1, 2}, {"Never", "During a song", "Always"}},
            {Row::Choice, "Keep the screen on", "The screen kept from going to sleep: while the game is open (Always), only while a "
             "song is played, or never (the system's own time).", nullptr, nullptr, 0, 0, 0, &s.keepScreenOn, {0, 1, 2},
             {"Off", "During a song", "Always"}},
            {Row::Bool, "System text box", "Texts (searches, names, values) typed in a window of the system's - with its own "
             "keys, selection and paste - instead of the game's box. Windows; Linux with zenity or kdialog.", &s.systemTextBox},
            {Row::Bool, "VSync", "Waits for the screen's refresh. OFF: the frame limit below decides (most precise input).", &s.vsync},
            {Row::Bool, "Low latency", "With VSync: no frames waiting in the driver, and each one drawn just before the screen "
             "shows it while the keys are read every millisecond. What you press shows a refresh or more sooner.",
             &s.lowLatency},
            {Row::Choice, "Frame limit", "Higher limits make notes smoother. Input is polled at ~1000 Hz regardless. 1 to 1000 "
             "FPS, or Unlimited: LEFT/RIGHT (SHIFT: 10 at a time), or ENTER to type it.",
             nullptr, nullptr, 0, 0, 0, &s.fpsCap, fpsChoices(true)},
            {Row::Bool, "Show FPS", "The frame rate at the top left.", &s.showFps},
            {Row::Choice, "FPS look", "How the FPS counter looks: the game's own, or as Psych Engine's (\"FPS: 60\", red under "
             "half the frame limit), H-Slice's (\"FPS: 60 - No VSync\" on a dark box, red to yellow to white as the frame rate "
             "climbs) or JS Engine's (VCR letters with an outline, red, orange and yellow as the frame rate drops). The memory "
             "and system lines in their words too.", nullptr, nullptr, 0, 0, 0, &s.fpsLook, {0, 1, 2, 3},
             {kFpsLookNames[0], kFpsLookNames[1], kFpsLookNames[2], kFpsLookNames[3]}},
            {Row::Bool, "Render FPS on results", "Show video FPS and average rendering speed after recording.", &s.resultsFps},
            {Row::Choice, "UI text font", "Choose the typeface for standard UI text.", nullptr, nullptr, 0, 0, 0, &s.uiTypeface, {0,1,2}, {"Default","Title","Pixel"}},
            {Row::Choice, "FPS while rendering", "In Render Mode: Rendering Mode, JS Engine's and H-Slice's \"FPS: 60 (43) - "
             "Rendering Mode - No GC\" (the game has no garbage collector to stop), with the video's frame rate and the video "
             "frames made each real second - the rendering speed, red as it drops under the video's frame rate; Render speed, "
             "the FPS counter in its look with them. Both show whether Show FPS is on or not, and while the song loads too (the "
             "game's own frame rate as the real one then). REC line: the video's size and frame rate, as before. What they show: "
             "RENDER MODE VIDEOS > Render FPS Show and Real Time FPS Show.", nullptr,
             nullptr, 0, 0, 0, &s.fpsRender, {1, 2, 0}, {"Rendering Mode", "Render speed", "REC line"}},
            {Row::Choice, "Text font", "The game's text (the HUD, the menus, the results): the game's letters, Psych's VCR, the \
game's title letters, HaxePixel's pixel ones, or any .ttf or .otf put in the game's fonts/ folder, the Psych copy's \
assets/fonts/ or a mod's fonts/. The FPS counter has its own: FPS font.", nullptr, nullptr, 0, 0, 0, &textFontIdx_,
             indexChoices(fpsFonts_.size()), fpsFontNames_},
            {Row::Choice, "FPS font", "The FPS counter's letters: the game's, Psych's VCR, the game's title letters, "
             "HaxePixel's pixel ones, or any .ttf or .otf put in the game's fonts/ folder, the Psych copy's assets/fonts/ or a "
             "mod's fonts/.", nullptr, nullptr, 0, 0, 0, &fpsFontIdx_, indexChoices(fpsFonts_.size()), fpsFontNames_},
            {Row::Choice, "FPS size", "The FPS counter's size: its letters, lines, box and graph, from 50% to 300% of their own.",
             nullptr, nullptr, 0, 0, 0, &s.fpsSize, stepChoices(50, 300, 10), percentNames(50, 300, 10)},
            {Row::Bool, "FPS box", "A box behind the FPS counter when it shows the frame rate alone (with more lines in it, it "
             "has one anyway).", &s.fpsBox},
            {Row::Choice, "FPS: V-Sync", "After the frame rate: \"No V-Sync\" while VSync is off, \"V-Sync\" or \"No V-Sync\" "
             "always, or nothing.", nullptr, nullptr, 0, 0, 0, &s.fpsVsync, {0, 1, 2}, {"Off", "When it is off", "Always"}},
            {Row::Bool, "FPS: memory", "Under the frame rate: the memory the game uses, and the most it has used.", &s.fpsMemory},
            {Row::Bool, "FPS: frame times", "How long updating and drawing take, the slowest frame of the last second, and a graph.",
             &s.fpsFrameTimes},
            {Row::Bool, "FPS: CPU, GPU and RAM", "How much of the processor the game uses, how busy the graphics card is and its memory, and the system's memory in use.", &s.fpsUsage},
            {Row::Bool, "FPS: hardware", "The processor, graphics card, OpenGL version and system the game runs on.", &s.fpsHardware},
            {Row::Bool, "Low detail", "Fewer particles and effects for slower machines.", &s.lowDetail},
            {Row::Bool, "Characters and BG", "OFF: songs draw no stage, no characters and no background video - the notes and "
             "the HUD over black, as JS Engine's Characters and BG (lighter on slow machines; scripts still run).", &s.charsAndBg},
            {Row::Bool, "Taunt on 'Go'", "The characters cheer on the countdown's \"Go!\" (their hey or cheer animation, else "
             "their up pose), as JS Engine's Taunt on 'GO'.", &s.tauntOnGo},
            {Row::Action, "Characters...", "Choose player (bf) and opponent (dad) from installed character files."},
            {Row::Bool, "Flashing lights", "Screen flashes on some beats.", &s.flashing},
            {Row::Choice, "Colorblind filter", "For colour blindness: the whole screen's colours shifted so those you mix up "
             "can be told apart - red and green for Protanopia (red-blind) and Deuteranopia (green-blind), blue and yellow for "
             "Tritanopia (blue-blind). Videos Render Mode records keep their own colours.", nullptr, nullptr, 0, 0, 0,
             &s.colorblind, {0, 1, 2, 3}, {"Off", "Protanopia", "Deuteranopia", "Tritanopia"}},
            {Row::Bool, "  Simulate it", "With a Colorblind filter: the screen as a player with that colour blindness sees "
             "it, instead of corrected - to check a mod's colours.", &s.colorblindSimulate},
            {Row::Bool, "Camera zoom on beat", "Only the beat bops: zoom events from charts and scripts always work.", &s.camZoom},
            {Row::Bool, "  After the last note", "The beat bops go on to the song's end, as in Psych. OFF: they stop once every "
             "note has been played.", &s.camBopAfterNotes},
            {Row::Choice, "Camera movement", "How fast the camera goes from one character to the other and its zoom back "
             "after a bop. H-Slice+JS: faster as the song's BPM is higher, as H-Slice+JS moves it (the square root of BPM / "
             "120 times Psych's speed: the same at 120 BPM, twice at 480, half at 30). Psych: the same speed whatever the "
             "song.", nullptr, nullptr, 0, 0, 0, &s.cameraMovement, {1, 0}, {"H-Slice+JS", "Psych"}},
            {Row::Bool, "Double note ghosts", "When a singer hits two notes or more at once, it takes the first one's pose while a "
             "copy of it in its health bar colour sings another and fades, as JS Engine's Double Note Ghosts (VS Impostor's).",
             &s.doubleGhost},
            {Row::Bool, "  Ghost camera zoom", "With Double note ghosts and Camera zoom on beat: the camera bumps in a little with "
             "each ghost, as in JS Engine.", &s.doubleGhostZoom},
            {Row::Choice, "CrossFade mode", "Charts' Cross Fade sections and notes (JS Engine): each hit leaves a faded copy of "
             "the singer. Mid-Fight Masses: a little to the side, drifting off; Static: in one place; Eccentric: further and "
             "faster; Off: none.", nullptr, nullptr, 0, 0, 0, &s.crossFadeMode, {0, 1, 2, 3},
             {"Mid-Fight Masses", "Static", "Eccentric", "Off"}},
            {Row::Choice, "  Your CrossFade limit", "How many CrossFade copies of your singer can show at once (JS Engine's BF "
             "CrossFade Limit).", nullptr, nullptr, 0, 0, 0, &s.crossFadeLimitBf, {1, 2, 3, 4, 5, 6, 7, 8, 9, 10}},
            {Row::Choice, "  Opponent CrossFade limit", "How many CrossFade copies of the opponent, and of GF, can show at once.",
             nullptr, nullptr, 0, 0, 0, &s.crossFadeLimitOpp, {1, 2, 3, 4, 5, 6, 7, 8, 9, 10}},
            {Row::Bool, "Shaders", "Mod shaders and screen effects. OFF is faster on weak devices.", &s.shaders},
            {Row::Choice, "  Shader resolution", "How many pixels the screen's shaders (a camera's) work on. Screen: every pixel "
             "of the screen. 720p: the game's 1280x720 at most, drawn back over the whole screen - a big phone screen's "
             "shaders cost a fraction (videos being recorded keep every pixel). Half: 640x360, the fastest. Auto: 720p, "
             "and fewer pixels while the shaders make the game lag (the cameras with shaders on their sprites too), "
             "back up once it keeps its frame rate.", nullptr, nullptr,
             0, 0, 0, &s.shaderRes, {3, 0, 1, 2}, {"Auto", "Screen", "720p", "Half"}},
            {Row::Bool, "Anti-aliasing", "Smooth scaling of mod pictures. OFF: sharp pixels and a little faster (Psych's Anti-Aliasing).",
             &s.antialiasing},
            {Row::Choice, "Motion blur", "Songs: each frame keeps a little of the ones before, so fast notes leave a trail and "
             "high scroll speeds look smoother (the same at any frame rate). Rendering mode: real motion blur, each video frame "
             "the average of 2, 4 or 8 drawn between it and the next (that many times slower to record).",
             nullptr, nullptr, 0, 0, 0, &s.motionBlur, {0, 1, 2, 3}, {"Off", "Light", "Medium", "Strong"}},
            {Row::Choice, "Note motion", "Trail leaves spaced echoes. Blur blends close samples along the direction of travel. Works with the selected skin and video recording.", nullptr, nullptr, 0, 0, 0, &s.noteMotion, {0, 1, 2}, {"Off", "Trail", "Blur"}},
            {Row::Bool, "Multikey skin", "Repeat the selected skin's four directions across extra lanes, including center lanes. Does not change bindings.", &s.multikeySkin},
            {Row::Number, "Invisible Overlapped Notes", "Hide matching tap heads closer than this many screen pixels in a lane. 0 disables extra filtering. Up to 256 px. Scoring is unchanged.", nullptr, &s.invisibleOverlap, 0, 256, 1},
            {Row::Choice, "Note detail", "Spam charts. Full: every note as dense as the chart has it, whatever it costs - only a note "
             "less than a pixel of the screen from the one drawn is left out, as the two look the same, at any scroll speed. "
             "Adaptive: notes stacked a few pixels apart are drawn once while the frame rate is under 60. Every note is played "
             "either way.", nullptr, nullptr, 0, 0, 0, &s.noteDetail, {0, 1}, {"Adaptive", "Full"}},
            {Row::Choice, "Sort notes", "The order each lane's notes are drawn in (H-Slice+JS's Sort Notes). Normal: the farthest "
             "first, the nearer ones over them. Reversed: the nearest first. Chaotic: the two in turn, a frame each. Shuffle: "
             "every frame an order of its own. Random: Normal or Reversed, at random each frame.", nullptr, nullptr, 0, 0, 0,
             &s.sortNotes, {0, 1, 2, 3, 4}, {"Normal", "Reversed", "Chaotic", "Shuffle", "Random"}},
            {Row::Choice, "Max notes shown", "At most this many notes on screen, the nearest ones still to play over every lane "
             "(H-Slice+JS's and JS Engine's Max Notes Shown); the next ones come on as these go. Every note is still played and "
             "counted. No limit, or 1 to 20,000: LEFT/RIGHT (SHIFT: 10 at a time), or ENTER to type it.", nullptr, nullptr, 0, 0,
             0, &s.maxNotesShown, rangeChoices(0, 20000), {},
             [](float v) { return v <= 0 ? std::string("No limit") : fmtCountLL((long long)v); }},
            {Row::Choice, "Note renderer", "What draws the notes. Auto: the graphics card, or the processor's assembly when "
             "OpenGL itself runs on the processor (llvmpipe, SwiftShader...), where that is faster. GPU: the graphics card. "
             "CPU (ASM): the processor, with assembly (SSE2 on x86-64, NEON on ARM64 phones and Macs; the same instructions "
             "from C++ in 32-bit and universal builds, C++ alone on other processors). CPU (C++): the processor, in C++. "
             "Turned notes and mines stay on the GPU. F3 in a song shows the time it takes.", nullptr, nullptr, 0, 0, 0, &s.noteRenderer, {3, 0, 1, 2},
             {"Auto", "GPU", std::string("CPU (") + (raster::haveAsm() ? (std::string(raster::asmName()).rfind("ARM64", 0) == 0 ? "ARM64" : std::string(raster::asmName()).rfind("ARM", 0) == 0 ? "ARM" : "x86") : "no") + " ASM)",
              "CPU (C++)"}},
            {Row::Header, "INTERFACE", ""},
            {Row::Choice, "Language", "The game's language. Auto: the device's own (English when the game does not speak it).",
             nullptr, nullptr, 0, 0, 0, &langIndex_, langChoices(), langNames()},
            {Row::Bool, "NPS Text", "Show current and peak notes per second in counters and showcase layouts.", &s.npsText},
            {Row::Choice, "Note counter", "Notes hit so far, under the score: your side only, or both sides added up.", nullptr,
             nullptr, 0, 0, 0, &s.noteCounter, {0, 1, 2}, {"Off", "Your side", "Both sides"}},
            {Row::Choice, "  Rendered notes", "The notes coming on screen, every note of a stack times the note multiplier, as H-Slice "
             "and JS Engine count them. Note counter: now/most, in the note counter. Rendered/Max: the same in a line of its own over "
             "the health bar (JS Engine's). Rendered/Skipped: there, with the notes hit without being drawn (a spam chart's) and the "
             "most of each (H-Slice's). Each ends with the note multipliers (NM) when a song sets them and [WR Mode] in WR mode.",
             nullptr, nullptr, 0, 0, 0, &s.renderedNotes, {0, 1, 2, 3}, {"Off", "Note counter", "Rendered/Max", "Rendered/Skipped"}},
            {Row::Bool, "  Note totals", "With the note counter and Showcase Mode: the chart's total after the notes hit (\"/ 12,345\"). OFF: the count alone.",
             &s.noteTotals},
            {Row::Choice, "Show Info", "What the game is doing, in a line over the health bar (over the rendered notes' line "
             "when it is there), as H-Slice shows it - mainly to find what goes wrong. Note Splash Counter: the splashes on "
             "each receptor. Note Spawn Time: how long before its hit a note comes on screen. Video Info: the frame's time "
             "and the frames so far. Note Info: the notes drawn and the receptors' places. Strums Info: each receptor "
             "(0 still, 1 pressed, 2 hit). Song Info: BPM, section, beat and step. Music Sync Info: how far the song's clock "
             "is from the sound. Debug Info: pages of the game's insides (PAGE UP/PAGE DOWN, or UP/DOWN while the bot "
             "plays). Every Info: all of them.", nullptr, nullptr, 0, 0, 0, &s.showInfo, {0, 1, 2, 3, 4, 5, 6, 7, 8, 9},
             {"None", "Note Splash Counter", "Note Spawn Time", "Video Info", "Note Info", "Strums Info", "Song Info",
              "Music Sync Info", "Debug Info", "Every Info"}},
            {Row::Choice, "Rating names", "The word on the score line for how the song is going, as Threadripper Lite's and "
             "Table Engine's rating quotes. Auto: Psych's (Sick!, Great...) with the Psych interface, the game's ranks (S+, S, "
             "A...) otherwise. Psych and Ranks: those everywhere. Letters, Words and Forge: the game's own lists. Then the mods' "
             "lists: their data/ratingQuotes/ folder, a line \"Name, 0.9\" for each name (shown below that accuracy, the last at "
             "100%) and list.txt naming the lists - put your own in the game's data/ratingQuotes/ too. Scripts that write the "
             "rating go first.",
             nullptr, nullptr, 0, 0, 0, &ratingNameIdx_, indexChoices(ratingNameList_.size()), ratingNameList_},
            {Row::Choice, "Loading tips", "Tips under the song's name while it loads, a new one every 3 seconds. The game's: about "
             "what Pulseforge Rewrite can do. The mod's too: with the song's mod's own, from its data/funnyTips.txt (a tip a line, "
             "as Threadripper Lite and Table Engine read it).",
             nullptr, nullptr, 0, 0, 0, &s.loadingTips, {0, 1, 2}, {"Off", "The game's", "The mod's too"}},
            {Row::Choice, "GHX notes check", "A .ghx listing trillions of notes (every note) is checked note by note as it "
             "loads: the SHA-256 of each copy, minutes for the biggest. First time: once, then the file is known by its own "
             "bytes (changed in any way, it is checked again). Every time: at each load. Never: only the rest of its checks.",
             nullptr, nullptr, 0, 0, 0, &s.ghxCheck, {0, 1, 2}, {"First time", "Every time", "Never"}},
            {Row::Choice, "GHX layout", "How the game writes .ghx and .ghx.zst charts (the chart editor, the converter, SNIFF). "
             "Split: the chart in files of its own inside it - one with the notes alone, each note a bit or a record of its "
             "own (GHX notes), and others with the song, its background (stage and characters), sections, events and note "
             "types. Records: GHX's own layout, as up to 3.0.4. Both are read.",
             nullptr, nullptr, 0, 0, 0, &s.ghxLayout, {1, 0}, {"Split", "Records"}},
            {Row::Choice, "GHX compression", "How a split .ghx is packed; every note stays a bit or a record of its own, and "
             "unpacking gives each one back (lossless, as the charts lists allow). Maximum: the engine's own context mixing, "
             "the smallest. Zstandard: each part packed as zstd -19 packs it. None: nothing packed, every note's bit or "
             "record as it is (to check a chart by). All are read.",
             nullptr, nullptr, 0, 0, 0, &s.ghxCompression, {1, 0, 2}, {"Maximum", "Zstandard", "None"}},
            {Row::Choice, "GHX notes", "How a split .ghx keeps its notes, each one an entry of its own at its time and lane. "
             "Bits: the notes as a matrix of 0s and 1s - the times by the kinds of note, a 1 for each note (each note of a "
             "stack a 1 of its own) - about a bit a note. Records: each note a record with its kind and its time, about a "
             "byte. Maximum packs either into the same file; Zstandard and None keep the form chosen. Both are read.",
             nullptr, nullptr, 0, 0, 0, &s.ghxNotes, {0, 1}, {"Bits", "Records"}},
            {Row::Bool, "Mod window titles", "During a mod's songs, the window named as the mod asks, from its "
             "data/windowTitleBase.txt (as Threadripper Lite and Table Engine read it), with the song's name after it. A chart's "
             "own window name (JS Engine's windowName) goes first. OFF: the game's own name.", &s.modWindowTitle},
            {Row::Bool, "Three digit delimiter", "A comma every three digits of a number (1,839,929): note counts, combo numbers, the "
             "showcase, the chart editor, what scripts write. OFF: the digits alone (1839929).", &s.digitGroups},
            {Row::Bool, "  On the score", "With the delimiter: the score too. OFF: the score's digits alone.", &s.digitGroupsScore},
            {Row::Choice, "  Combo commas", "The comma between the combo numbers: drawn like the numbers (as H-Slice+JS) or a plain one.",
             nullptr, nullptr, 0, 0, 0, &s.comboComma, {0, 1}, {"Like the numbers", "Plain"}},
            {Row::Choice, "Count style", "Counts above a trillion: their name (1.56 quadrillion, 5.34 octillion, and on as far as "
             "the count goes), the power of ten (1.56e15), or every digit.", nullptr, nullptr, 0, 0, 0, &s.countStyle, {2, 1, 0},
             {"Names", "Scientific", "Full"}},
            {Row::Bool, "  From a thousand", "With Names or Scientific: note counts shortened from a thousand on (1.34 thousand, "
             "7.45 billion) instead of from a trillion.", &s.countFromThousand},
            {Row::Bool, "Psych Engine interface", "Psych's notes, ratings, health and time bars, fonts, pause menu and sounds, from your own copy.",
             &s.psychUi},
            {Row::Bool, "  Psych menus", "With the Psych Engine interface: the title, main menu, Freeplay, Story Mode, Options and "
             "Credits laid out as Psych's too, with your copy's pictures (drawn by the game where it has none). OFF: Pulseforge "
             "Rewrite's own look, PulseForge's indigo panels, rails and 8x8 letters, with its menu music.", &s.psychMenus},
            {Row::Choice, "Editor look", "The editors' buttons, fields, boxes and tabs: Psych Engine's, as Psych 1.0 and H-Slice "
             "draw them (grey buttons going white under the mouse, white fields, black boxes, the tab chosen white), or "
             "Pulseforge Rewrite's own purple ones.", nullptr, nullptr, 0, 0, 0, &s.editorLook, {0, 1}, {"Psych Engine", "PulseForge"}},
            {Row::Choice, "Chart editor type", "The chart editor as Psych Engine's (its tabs and keys, a click on a note deleting it) or "
             "as the Rust Editor's: its tabs with Optimiser and Controls, E/P longer holds, N/M lane zoom, J/L lanes over, I/K a row, "
             "R swaps the section's sides, its spamming and section tools, a click on a note selecting it, its graphite theme.",
             nullptr, nullptr, 0, 0, 0, &s.editorType, {0, 1}, {"Psych Engine", "Rust Editor"}},
            {Row::Bool, "  Ctrl+Shift+Z redoes", "In the chart editor and its advanced editor, Ctrl+Shift+Z redoes as Ctrl+Y does "
             "(as patch.aul's). OFF: Ctrl+Y alone redoes.", &s.editorShiftRedo},
            {Row::Bool, "  Download PulseForge music", kForgeHelp, &s.pulseForgeDownload},
            {Row::Bool, "  God's Hand menu song", "God's Hand's own menu song plays while no PulseForge track is here (none "
             "found, or not downloaded yet). OFF: the menus stay silent until PulseForge's tracks are in.",
             &s.godsHandMenuSong},
            {Row::Bool, "Show rating pop-up", "The rating (Sick!!, Good...) that pops up on each hit, as H-Slice+JS's.", &s.hitPopups},
            {Row::Bool, "Show combo number pop-up", "The combo's digits that pop up on each hit, as H-Slice+JS's.", &s.comboPopups},
            {Row::Bool, "Pop-ups over notes", "The rating and combo pop-ups in front of the notes and their splashes, as H-Slice "
             "draws them. OFF: under the notes, as Psych, JS Engine and H-Slice+JS do.", &s.popupsOverNotes},
            {Row::Bool, "  Simple rating popups", "JS Engine's: the rating's name and the combo as text in the rating's colour "
             "(\"Sick!!\" over \"21\") in place of the pictures, the newest alone.", &s.simplePopups},
            {Row::Choice, "  Pop-up speed", "How long the rating and combo popups stay: BPM-Based, as Psych's (the rating a beat, "
             "the digits two); Full Animation, their whole fall off the screen; or Slow, Medium and Fast (1, 0.5 and 0.25 seconds).",
             nullptr, nullptr, 0, 0, 0, &s.popupSpeed, {0, 1, 2, 3, 4}, {"BPM-Based", "Full Animation", "Slow", "Medium", "Fast"}},
            {Row::Bool, "  Combo <-> Notes", "H-Slice+JS's: the popups count the notes both sides have hit instead of the combo, and "
             "the opponent's hits pop up too.", &s.comboNotes},
            {Row::Choice, "Time bar", "The bar at the top of the screen, as in Psych, and JS Engine's: Modern Time (\"0:12 / 1:07\"), "
             "Song Name + Time (\"Song (0:12 / 1:07)\") and the No Bar ones, the time without the bar.", nullptr, nullptr, 0, 0, 0, &s.timeBar,
             {0, 1, 2, 4, 5, 6, 7, 8, 3},
             {"Time left", "Time elapsed", "Song name", "Modern Time", "Song Name + Time", "Time left (no bar)", "Time elapsed (no bar)",
              "Modern Time (no bar)", "Off"}},
            {Row::Choice, "  Time text precision", "Decimals of the seconds in the time bar's time and in the render time (while "
             "recording and on the results screen).", nullptr, nullptr, 0, 0, 0, &s.timeDecimals, {0, 1, 2, 3},
             {"0:12", "0:12.3", "0:12.34", "0:12.345"}},
            {Row::Bool, "  Time text bounce", "The time bar's time bounces on each beat of the song.", &s.timeBounce},
            {Row::Choice, "Song percentage", "How far the song is, in percent: left or right of the time bar, in the middle under its "
             "time (over it in downscroll), or where Percentage X and Y put it. Not with the time bar off.", nullptr, nullptr, 0, 0, 0, &s.songPercent, {0, 1, 2, 3, 4},
             {"Off", "Left", "Middle", "Right", "Custom"}},
            {Row::Choice, "  Percentage decimals", "", nullptr, nullptr, 0, 0, 0, &s.songPercentDecimals, {0, 1, 2, 3},
             {"42%", "42.5%", "42.57%", "42.571%"}},
            {Row::Number, "  Percentage X", "Custom: the middle of the percentage, from the left of the screen (1280 wide).", nullptr,
             &s.songPercentX, 0, 1280, 10},
            {Row::Number, "  Percentage Y", "Custom: from the top of the screen (720 high).", nullptr, &s.songPercentY, 0, 720, 10},
            {Row::Number, "Health bar opacity", "The health bar and the icons.", nullptr, &s.healthBarAlpha, 0, 1, 0.1f},
            {Row::Choice, "Icon bounce", "How the health icons bounce on each beat, as JS Engine's Icon Bounce: New Psych is "
             "Psych's own; the others are older engines' and mods' (Dave and Bambi squash them by your health, Plank Engine "
             "and Strident Crisis turn them too); H-Slice's grow them (Horizontal and Vertical squash them, Drill and HRK Style "
             "turn them); Golden Apple's stretch them by your health.", nullptr, nullptr, 0, 0, 0, &s.iconBounce,
             {0, 1, 2, 3, 4, 5, 6, 8, 9, 10, 11, 12, 13, 7},
             {"Swing", "Dave and Bambi", "Old Psych", "New Psych", "VS Steve", "Plank Engine", "Strident Crisis", "H-Slice",
              "Horizontal", "Vertical", "Drill", "HRK Style", "Golden Apple", "None"}},
            {Row::Bool, "  Icon strength", "The icons bounce by the health, as H-Slice+JS's Icon Strength on HP: yours more "
             "the more health you have, the opponent's the less. With Over health, by as much as the health goes past the "
             "bar, so an icon pushed off the screen grows back over it.", &s.iconStrength},
            {Row::Bool, "    In the game's own look", "Icon strength in the game's own look (without the Psych Engine interface). "
             "ON: the icons bounce as Icon bounce says, as strong as the health, and grow away from the split, as Psych's, so "
             "with Over health an icon pushed off the screen grows back over it. OFF: that look's own small pulse, as before.",
             &s.iconStrengthOwn},
            {Row::Bool, "Smooth health bar", "The health bar eases to the health, as JS Engine's Health Tweening. OFF: it goes "
             "where the health is at once, each frame.", &s.smoothHealth},
            {Row::Bool, "Multi-color health bar", "Songs where more characters sing on a side (Girlfriend's notes, characters "
             "the song's scripts made): that side's part of the bar striped in each one's colour. OFF: the side's own.",
             &s.multiColorBar},
            {Row::Bool, "Hide HUD", "Hides the health bar, the icons, the score line and the ratings, as Psych's Hide HUD.", &s.hideHud},
            {Row::Choice, "Box HUD", "In place of the score line, the boxes of the HUD.lua script (LostAm's HaxePixel HUD in the "
             "health bar's colours) or of ADR Engine's Andre's HUD, drawn by the game: five along the top - the opponent's notes "
             "per second / its most, its combo, both combos, your combo, your notes per second / your most - the opponent's in its "
             "health bar colour, yours in blue (in upscroll they take the time bar's place). Andre's HUD shows them in botplay; "
             "while you play, one box near the bottom with your score, misses and accuracy. Showcase Mode has both as presets.",
             nullptr, nullptr, 0, 0, 0, &s.boxHud, {0, 1, 2}, {"Off", "HUD.lua", "Andre's HUD"}},
            {Row::Choice, "Showcase mode", "The song plays by itself, for videos, as JS Engine's Showcase Mode: AMZ shows the "
             "notes and the health bar; JS (V1) both sides' hits and notes per second where BOTPLAY goes, never fading (Colored: "
             "each side's in its health bar colour); JS (V2) each side's hits and notes per second under its receptors, in its "
             "health bar colour, and both sides' together in the middle; JS (V2 White Text) the same, all in white; HaxePixel's "
             "Version a row of boxes along the top (the left side's notes per second, its hits, all hits, the right side's hits, "
             "its notes per second); Notes Only the notes alone, Notes and Time Only the time bar too; MegaOllz's Version all "
             "notes over the receptors and each side's in its top corner, in italics and its colour (White Text: in white); "
             "H-Slice+JS Version the time bar, each side's and all notes per second over the health bar and \"Notes: opponent's "
             "+ yours = all | HP\" under it (Colored: each side's in its colour); HUD.lua and Andre's HUD the health bar and "
             "those HUDs' five boxes along the top (as Box HUD draws them). HaxePixel's, MegaOllz's and the box HUDs go over the "
             "whole picture as the watermark: fades and HUD zooms leave them be. Scores are not saved.", nullptr, nullptr, 0, 0, 0,
             &s.showcase, {0, 1, 2, 12, 3, 5, 4, 13, 14, 6, 7, 8, 9, 10, 11, 15, 16},
             {"Off", "AMZ", "JS (V1)", "JS (V1) Colored", "JS (V2)", "JS (V2 White Text)", "HaxePixel's Version", "HUD.lua",
              "Andre's HUD", "Notes Only", "Notes and Time Only", "MegaOllz's Version", "MegaOllz's Version (White Text)",
              "H-Slice+JS Version", "H-Slice+JS Version Colored", "Threadripper V1", "Threadripper V2"}},
            {Row::Bool, "  Showcase green screen", "In Showcase Mode: a green screen in place of the stage and the characters, with "
             "the notes hit, the notes per second and the video speed-up on the left (with every preset: Notes Only and Notes "
             "and Time Only show them only here), as JS Engine's showcase with Characters and BG off - to key the notes over a "
             "video.", &s.showcaseGreen},
            {Row::Choice, "  Showcase outlines", "In Showcase Mode, the counts drawn in a side's health bar colour (JS (V1) "
             "Colored, JS (V2), MegaOllz's Version, H-Slice+JS Version Colored): White on dark colours, a white outline around "
             "a colour too dark to stand out with a black one (a dark health bar on a dark stage), as in JS Engine's showcase "
             "videos, and a black one around the others; Black, always black.", nullptr, nullptr, 0, 0, 0, &s.showcaseOutline,
             {0, 1}, {"White on dark colours", "Black"}},
            {Row::Choice, "  Showcase hidden HUD", "In Showcase Mode, what the preset hides (the score text, BOTPLAY, the "
             "health bar, the time bar...): Always hidden, the whole song, whatever a mod's script or event shows again (a "
             "\"show the HUD\" event...); Until a script shows it, hidden from the start only, as JS Engine.", nullptr, nullptr,
             0, 0, 0, &s.showcaseHudLock, {0, 1}, {"Always hidden", "Until a script shows it"}},
            {Row::Choice, "  HaxePixel's boxes", "In HaxePixel's Version: each box as wide as its count, the middle one (all "
             "hits) held in the middle of the screen and the others beside it, as in HaxePixel's videos (the audio visualizer "
             "goes to the bottom-right corner) - growing and shrinking smoothly, or at once.", nullptr, nullptr, 0, 0, 0,
             &s.showcaseBoxes, {0, 1}, {"Smooth", "Instant"}},
            {Row::Choice, "  HaxePixel's font", "In HaxePixel's Version: the boxes' letters - HaxePixel's pixel ones, Psych's "
             "VCR, the game's own two fonts, or any .ttf or .otf font in the game's fonts folder, your Psych copy's "
             "assets/fonts or a mod's fonts folder (put one there and it is listed).", nullptr, nullptr, 0, 0, 0,
             &showcaseFontIdx_, indexChoices(showcaseFonts_.size()), showcaseFontNames_},
            {Row::Bool, "  MegaOllz's rendered line", "In MegaOllz's Version: ON, the rendered notes line (Show rendered notes) "
             "is the last line of its top block, as in MegaOllz's videos; OFF, it goes back to its usual place over the health "
             "bar.", &s.showcaseRendered},
            {Row::Bool, "  JS (V2)'s middle shrinks", "In JS (V2) and JS (V2 White Text): ON, both sides' counts in the middle "
             "get smaller letters (down to half their size) where they would cover receptors; OFF, they keep their size however "
             "big the counts and the notes per second get.", &s.showcaseShrink},
            {Row::Bool, "  JS (V2)'s counts follow notes", "In JS (V2) and JS (V2 White Text): ON, each side's counts move "
             "with its receptors when a song's scripts move them (a modchart), as in JS Engine; OFF, they stay at their fixed "
             "place, where the receptors start, whatever the receptors do.", &s.showcaseFollow},
            {Row::Bool, "Watermark", "\"Pulseforge Rewrite Engine v.(version) (system) Edition\" in the bottom-left corner of songs, as JS Engine shows its own.",
             &s.watermark},
            {Row::Bool, "YT watermark", "A text of your own - your channel's name - over songs and the videos Render Mode records, "
             "as on YouTube videos. Its text, place, size and opacity are under it.", &s.ytWatermark},
            {Row::Action, "  YT watermark text...", "ENTER to type the watermark's text (up to 80 letters), ENTER again to keep it, "
             "ESC to leave it as it was."},
            {Row::Choice, "  YT watermark place", "Where the text goes: a corner, the middle of the screen, or the middle of its top or "
             "bottom. Bouncing: across the screen and off its edges, a new colour at each bounce, as a DVD player's logo (the "
             "mm2oe3s showcase's floating text) - in step with the song, in Render mode's videos too.", nullptr, nullptr, 0, 0, 0,
             &s.ytWatermarkPlace, {0, 1, 2, 3, 4, 5, 6, 7},
             {"Bottom right", "Top right", "Top left", "Bottom left", "Middle", "Top middle", "Bottom middle", "Bouncing"}},
            {Row::Number, "  YT watermark size", "How tall its letters are, in the 1280x720 screen.", nullptr, &s.ytWatermarkSize, 12,
             96, 2},
            {Row::Number, "  YT watermark opacity", "How much it shows: 10% (faint) to 100%.", nullptr, &s.ytWatermarkAlpha, 0.1f, 1.0f,
             0.05f},
            {Row::Bool, "Menu background blur", "Blurs the background of the main menu, Freeplay and the other menus.", &s.menuBlur},
            {Row::Bool, "AutoChart", "AUTOCHART on the main menu: songs played with a chart the game makes from their audio. "
             "Its charts carry a shame watermark and play only in Pulseforge Rewrite. OFF: it is not on the menu.", &s.autoChart},
            {Row::Bool, "  AutoChart training", "AutoChart places notes where the charts of your mods put them for sounds like "
             "those (train it on the AUTOCHART screen: TRAIN). OFF, or before it is trained: it follows the beat and the "
             "loudest sounds.", &s.autoChartTrained},
            {Row::Bool, "SNIFF", "SNIFF on the main menu: a song's FL Studio projects and MIDI files made into its chart as "
             "SNIFF makes them, on a screen laid out as FL Studio - each channel the player's, the opponent's, SNIFF's own "
             "keys (C3-D#3 and C4-D#4, with the camera and alt marks) or off - saved beside the song's charts as Psych's JSON "
             "or .ghx. OFF: it is not on the menu.",
             &s.sniffMenu},
            {Row::Bool, "JSON merging", "JSON MERGING on the main menu: a chart split into parts (as players do to get past JS "
             "Engine's 16-million-note limit) merged back into one, with no limit on its notes. OFF: it is not on the menu.",
             &s.jsonMerging},
            {Row::Bool, "Auto-update", "At start, the game looks on GitHub for a newer version: it downloads it, checks it and "
             "installs it the next time the game starts (UPDATE on the main menu restarts it now; on Android, UPDATE opens the new "
             "version's download in the browser, to install from there). "
             "It also looks for changes in the mod packs you installed: MOD PACKS shows them, to install or remove. Your "
             "settings, scores and mods stay. OFF: it never looks.",
             &s.autoUpdate},
            {Row::Choice, "Download connections", "How many connections a big download (mod packs, updates, PulseForge's "
             "tracks) uses at once, each fetching its own part of the file: more takes more of the Wi-Fi or mobile data's "
             "speed. A connection that is lost is tried again from where it stopped, for up to 3 minutes.", nullptr, nullptr, 0,
             0, 0, &s.downloadStreams, {1, 2, 4, 8, 16}, {"1", "2", "4", "8", "16"}},
            {Row::Bool, "Audio visualizer",
             "Bars in the top-right corner of songs that move with the music. Their colour follows the chart: whose turn it "
             "is, how thick the notes are, your hits and misses, and your health.",
             &s.visualizer},
            {Row::Choice, "  Visualizer bars", "The audio visualizer's bars: Modern (glassy, glowing, with a reflection), "
             "HaxePixel's (thin flat bars with sharp edges in a dark box, as in HaxePixel's showcase videos) or VLC's "
             "Spectrometer (bands of lit blocks, green to yellow to red, their peaks hanging over them).", nullptr, nullptr, 0, 0, 0,
             &s.visualizerStyle, {0, 1, 2}, {"Modern", "HaxePixel", "VLC Spectrometer"}},
            {Row::Bool, "  Visualizer scope", "VLC's Scope under the audio visualizer's bars: the wave of what you hear now.",
             &s.visualizerScope},
            {Row::Bool, "  Visualizer time", "The song's time and its length (\"1:07 / 3:40\") in the audio visualizer's corner.",
             &s.visualizerTime},
            {Row::Choice, "  Visualizer time precision", "Decimals of the seconds in the audio visualizer's time, as Time text "
             "precision gives the time bar's.", nullptr, nullptr, 0, 0, 0, &s.visualizerTimeDecimals, {0, 1, 2, 3},
             {"1:07", "1:07.2", "1:07.25", "1:07.250"}},
            {Row::Choice, "  Visualizer decibels", "How loud the song is, in decibels of full scale, in the audio visualizer's corner: "
             "its peak (each sound's top), its RMS level (as a VU meter shows it), or both. Over 0 dB it is red.", nullptr, nullptr,
             0, 0, 0, &s.visualizerDb, {0, 1, 2, 3}, {"Off", "Peak", "RMS", "Peak and RMS"}},
            {Row::Bool, "Score text zoom on hit", "The score line grows a little on each note hit, as in Psych, BOTPLAY's too.", &s.scoreZoom},
            {Row::Bool, "Botplay text", "BOTPLAY (or REPLAY) on screen while the game plays by itself.", &s.botplayText},
            {Row::Bool, "Discord status", "What you play, on your Discord profile, while Discord runs on this computer (as PulseForge "
                                          "and Psych Engine show it).",
             &s.discord},
            {Row::Bool, "WR mode", "For world-record runs: every chart plays as if it had no note multipliers or compressed spam - "
                                   "Change Note Multiplier events do nothing, and a note worth more than one (iutk .bin's cells, "
                                   ".raid's stacks, the runs a .ghc, .ghn or .ghb of 2.5.0 to 2.8.x saves as counts: Counts saved "
                                   "in a file) counts once - and More spammable inputs is off. WR shows by the watermark.",
             &s.wrMode},
            {Row::Choice, "  Counts saved in a file", "How WR mode and Note multipliers OFF count a run of the same note that "
             "a file saves as one note with how many (the .ghc, .ghn and .ghb of 2.5.0 to 2.8.x, the light charts of Fast "
             "boot and Abode of the Dead, and each place of more than 2^20 notes in a Maximum .ghx of 3.0.5 and 3.0.6): not "
             "every note saved one by one, which record lists take as compressed spam. Each "
             "once: each such note counts once (a .ghx of the chart lists every note, and counts every one). Every note: all "
             "the notes of the run, as in 2.8.0 to 3.0.4; WR mode then says WR Mode (counts).", nullptr, nullptr,
             0, 0, 0, &s.wrCounts, {0, 1}, {"Each once", "Every note"}},
            {Row::Bool, "Combo stacking", "Ratings and combo numbers pile up. OFF: only the latest one, easier to read.",
             &s.comboStacking},
            {Row::Choice, "  Combo stack method", "With Combo stacking. BPM Based: hits less than 30 ms apart share one "
             "rating and combo popup, each lasting its beats, so spam stays light. No Limit: every hit its own, as Psych's "
             "- on spam, a pile of them (120 new ones a second at most, which looks the same, drawn together in one go).",
             nullptr, nullptr, 0, 0, 0, &s.comboStackMethod, {0, 1}, {"BPM Based", "No Limit"}},
            {Row::Number, "Note splash opacity", "How see-through the bursts on your best hits are.", nullptr, &s.splashAlpha, 0, 1, 0.1f},
            {Row::Choice, "  Note splash skin", "Psych 0.7.3's Note Splashes skin: Psych's own, or the noteSplashes-(name) "
             "pictures of your Psych copy and the mods (Vanilla, Diamond, Electric, Sparkles...). A chart's own splashSkin goes first.",
             nullptr, nullptr, 0, 0, 0, &splashSkinIdx_, splashSkinChoices(), splashSkins_},
            {Row::Action, "Note skin...", "The note skin, with its notes on show: Default, the game's own (Bubble, Sharp, Outline, Circles, "
             "Bars, Diamonds, Pixel) and the noteSkins/ pictures of your Psych copy and of every installed mod. With or without the "
             "Psych interface."},
            {Row::Action, "Note colors...", "The Psych interface's note colours, as in Psych's Note Colors menu, and JS Engine's quant "
             "colours (TAB): copy and paste them, type them in hex, pick them from a palette and keep them as presets. A note skin "
             "with colours of its own (Psych 0.6.3's) takes 0.6.3's hue, saturation and brightness instead (the 0.6.3 tab, "
             "opened first while such a skin is in use)."},
            {Row::Bool, "Full opacity holds", "Held notes' trails drawn whole instead of Psych's 60%.", &s.holdsOpaque},
            {Row::Bool, "Show holds behind notes", "Held notes' trails drawn over the notes of their lane: the notes go "
             "behind the holds. OFF: the notes over the trails, as Psych.", &s.holdsOverNotes},
            {Row::Bool, "Holds in front of spam", "Held notes - their heads and their trails - drawn over every other note of "
             "their lane, so a hold is never hidden under spam notes (as H-Slice's showcases). OFF: each in its place.",
             &s.holdsFront},
            {Row::Bool, "Holds under receptors", "Held notes' trails go under the receptors, which are drawn over them (hold "
             "overlap) instead of Psych's trails over the receptors.", &s.holdsUnder},
            {Row::Bool, "  Enable note colors", "JS Engine's Enable Note Colors. OFF: notes keep the note skin's own colours - "
             "Psych's, not those of Note colors... - and no note color preset.", &s.noteColorsOn},
            {Row::Choice, "Note color preset", "How notes are coloured in songs; receptors and splashes light up in the colour of the "
             "note hit. Normal: each direction's colours (Note colors...). Char-Based: the singer's health bar colour. Quant-Based: "
             "the beat division a note falls on (4th red, 8th blue, 12th purple, 16th yellow...). Grayscale: grey. Rainbow: a hue "
             "turning with the song (Rainbow shift speed). A Psych 0.6.3 note skin (colours of its own) is drawn as JS Engine 0.6.3 "
             "draws it: every lane from the red arrow, turned, in these colours.", nullptr, nullptr, 0, 0, 0,
             &s.notePreset, {0, 1, 2, 3, 4}, {"Normal", "Char-Based", "Quant-Based", "Grayscale", "Rainbow"}},
            {Row::Number, "  Rainbow shift speed", "With the Rainbow preset: the seconds the colours take to go once round "
             "(JS Engine's Rainbow Note Shift Speed). 0: once a beat. Hold SHIFT for steps of a second.", nullptr,
             &s.rainbowTime, 0, 100, 0.1f},
            {Row::Choice, "Pause screen song", "The pause menu's music with the Psych Engine interface.", nullptr, nullptr, 0, 0, 0,
             &s.pauseMusic, {0, 1, 2}, {"None", "Breakfast", "Tea Time"}},
            {Row::Header, "RENDER MODE VIDEOS", ""},
            {Row::Bool, "Rendering Mode", "ON: every song you start from Freeplay or Story Mode plays by itself and is recorded to "
             "a video, as RENDER MODE on the main menu does (not the chart editor's tries, a room's songs or replays). OFF: songs "
             "play as always; RENDER MODE on the main menu still records the one you choose there.", &s.renderingMode},
            {Row::Bool, "Render Mode on the main menu", "RENDER MODE on the main menu, beside STORY MODE and FREEPLAY. OFF: "
             "left out - Rendering Mode above records the songs instead.", &s.renderMenu},
            {Row::Bool, "Remove No GC", "Hide the No GC suffix in the render FPS display.", &s.removeNoGc},
            {Row::Bool, "Render FPS V-Sync", "Append V-Sync or No V-Sync to the rendering overlay using the current display setting.", &s.renderVsyncLabel},
            {Row::Bool, "Render FPS Show", "While a song is recorded (and while it loads): the video's frame rate in the FPS "
             "counter - 60, 120... as the video has it, the same all along. Rendering Mode's text shows it first.",
             &s.renderFpsShow},
            {Row::Bool, "Real Time FPS Show", "While a song is recorded: the video frames made each real second, the rendering "
             "speed (43 when 60 frames of video take 1.4 seconds); while it loads, the game's own frame rate.",
             &s.realFpsShow},
            {Row::Bool, "Render FPS after rendering", "After a song is recorded: the video's frame rate and the rendering speed \
stay in the FPS counter (even with Show FPS off) until the next song is recorded.", &s.renderFpsAfter},
            {Row::Bool, "Show FPS in rendered video", "Include the FPS counter inside the rendered video itself.", &s.renderFpsInVideo},
            {Row::Choice, "Rendering Mode text", "How FPS while rendering > Rendering Mode puts the video's frame rate (60) and "
             "the real one (43); with one of them off, the other alone.", nullptr, nullptr, 0, 0, 0, &s.renderFpsText,
             {kRenderFpsParen, kRenderFpsRealTime, kRenderFpsRealFps, kRenderFpsBar, kRenderFpsVideo, kRenderFpsCaps},
             {kRenderFpsTextNames[0], kRenderFpsTextNames[1], kRenderFpsTextNames[2], kRenderFpsTextNames[3],
              kRenderFpsTextNames[4], kRenderFpsTextNames[5]}},
            {Row::Choice, "Video size", "For RENDER MODE on the main menu: the song plays by itself and is recorded to a video in "
             "renders/, frame by frame, smooth even if the device cannot keep up. On a computer it needs ffmpeg (next to the game "
             "or installed); on Android the phone's own encoder makes it and it goes to Movies/GodsHand. Custom: the Custom "
             "width and height below.", nullptr, nullptr, 0, 0, 0,
             &s.renderSize, {0, 1, 2, 3, 4},
             {"1280x720", "1920x1080", "2560x1440", "3840x2160", "Custom"}},
            {Row::Choice, "  Custom width", "Video size Custom's width in pixels, an even number from 16 to 7680: LEFT/RIGHT "
             "(SHIFT: 20 pixels at a time), or ENTER to type it. Any shape - 1080x1920 upright, 1080x1080 square: Custom picture "
             "says how the game's 16:9 picture fills it. Over 4096, Auto encodes with x264 (the graphics cards' H.264 encoders "
             "stop there).", nullptr, nullptr, 0, 0, 0, &s.renderWidth,
             stepChoices(16, Settings::kRenderSideMax, 2), {}, [](float v) { return std::to_string(int(v)) + " px"; }},
            {Row::Choice, "  Custom height", "Video size Custom's height in pixels, an even number from 16 to 7680: LEFT/RIGHT "
             "(SHIFT: 20 pixels at a time), or ENTER to type it.", nullptr, nullptr, 0, 0, 0, &s.renderHeight,
             stepChoices(16, Settings::kRenderSideMax, 2), {}, [](float v) { return std::to_string(int(v)) + " px"; }},
            {Row::Choice, "  Custom picture", "How the game's 16:9 picture fills a Custom size of another shape. Stretch: all of "
             "it, stretched to the video's shape - no bars, nothing cut. Fill: it covers the whole video, its edges cut where "
             "the shapes differ. Blurred bars: all of it, the rest of the video a blurred, darker copy of it. Black bars: all of "
             "it, with black bars where the shapes differ. Fit: the game in the video's own shape - all of the HUD, nothing "
             "stretched or cut, and more of the stage where the bars would be.", nullptr, nullptr, 0, 0, 0, &s.renderFit,
             {0, 1, 2, 3, 4}, {"Stretch", "Fill", "Blurred bars", "Black bars", "Fit"}},
            {Row::Choice, "Video frame rate", "The videos' frames each second, 1 to 1000 as JS Engine's and H-Slice+JS's: "
             "LEFT/RIGHT (SHIFT: 10 at a time), or ENTER to type it.", nullptr, nullptr, 0, 0, 0, &s.renderFps, fpsChoices(false)},
            {Row::Choice, "Video encoder", "Auto: the graphics card's own encoder when this computer has one that works (much faster), "
             "else x264. x264 and x265 use the processor; the NVIDIA, AMD and Intel ones the graphics card.", nullptr, nullptr, 0, 0, 0,
             &s.renderEncoder, {7, 0, 1, 2, 3, 4, 5, 6},
             {"Auto", "H.264 (x264)", "H.265 (x265)", "VP9 (WebM)", "H.264 NVIDIA", "H.265 NVIDIA", "H.264 AMD", "H.264 Intel"}},
            {Row::Choice, "Video bitrate", "Higher is sharper and bigger. Spam charts move a lot: 20 Mbps or more. Lossless: every "
             "frame exactly as drawn and the sound in Apple Lossless, by the processor (files many times bigger; VLC, mpv and "
             "YouTube take them, some players and editors do not). Android has no lossless encoder: its sharpest instead.",
             nullptr, nullptr, 0, 0, 0, &s.renderBitrate, {5, 10, 20, 40, 80, 100, 0},
             {"5 Mbps", "10 Mbps", "20 Mbps", "40 Mbps", "80 Mbps", "100 Mbps", "Lossless"}},
            {Row::Choice, "Encoding speed", "How hard the encoder works on each frame. "
             "Faster: the video is made sooner, a bigger file or a little less sharp at the same bitrate. Smaller files: slower, "
             "sharper for its size (a lossless video comes out smaller). Balanced: in between, as before. Android's encoder "
             "has no such choice.", nullptr, nullptr, 0, 0, 0, &s.renderSpeed, {0, 1, 2}, {"Faster", "Balanced", "Smaller files"}},
            {Row::Bool, "Video audio", "The song (instrumental and voices) in the video.", &s.renderAudio},
            {Row::Bool, "  Adjust Delay", "The audio offset of Adjust Delay and Combo in the video, as Adjust Delay "
             "moves says: at +200 ms, the notes 200 ms after the song's sound, as in a song you play with it. OFF: as the "
             "game records it, the notes in time with the song's sound.", &s.renderAdjustDelay},
            {Row::Choice, "    Adjust Delay moves", "The notes: as in a song you play with that offset - the notes, the "
             "events, the camera and the hit sounds at +200 ms 200 ms after the song's sound, at -100 ms 100 ms before it; the "
             "sound and the video's length as they are. Picture and sound: the whole video moved, in sync as without Adjust "
             "Delay - at +200 ms its first frame held 200 ms (silence with it), at -100 ms its first 100 ms left out. The "
             "sound: only the sound moves, heard 200 ms after the picture at +200 ms, as in 3.0.2 to 3.0.4.", nullptr, nullptr,
             0, 0, 0, &s.renderDelayMoves, {0, 1, 2}, {"The notes", "Picture and sound", "The sound"}},
            {Row::Bool, "Pause when the app returns", "Android: back from the background (another app, the notifications) "
             "while recording, the pause menu opens, as before. OFF: the recording goes on by itself - it waited, frame by "
             "frame, while the game was away.", &s.renderPauseOnResume},
            {Row::Bool, "  Limiter audio", "The video's sound held under full scale by a limiter: where the song and the "
             "hit sounds together would go past it (or the song's own files do, as songs mastered too loud), the sound is "
             "brought down smoothly for a moment instead of being cut off (crackling), the wave between the samples too. "
             "OFF: as it is mixed.", &s.renderLimiter},
            {Row::Choice, "    Limiter style", "Brickwall (the default): a brickwall limiter - nothing goes past its Limit, the wave between the samples "
             "neither - with four types and its own rows (the Brickwall rows below). Shotcut: as the Limiter filter of "
             "the Shotcut video editor - its Input gain, Limit and Release (the three Shotcut rows), a look-ahead of 5 "
             "ms, the samples' peaks held under the Limit and the wave between them under -1 dB (the room the video's "
             "encoder needs), and the sound coming back as Shotcut's does: what is left of the lowering shrinks to "
             "about a third every Release, so the echo after a loud part is held down with it. Pulseforge: the game's "
             "own limiter, with the Ceiling, Input gain, Release, Look-ahead and True peak rows.", nullptr, nullptr, 0, 0,
             0, &s.renderLimitStyle, {2, 1, 0}, {"Brickwall", "Shotcut", "Pulseforge"}},
            {Row::Choice, "    Brickwall type", "How the Brickwall style keeps the sound under its Limit. Hard limit: the sound lowered just before each "
             "peak (5 ms ahead), kept down for the Hold, then back over the Release - the peaks held, the rest as it "
             "was. Soft limit: the same, starting gently 6 dB under the Limit and lowering more and more toward it. "
             "Soft clip: no lowering - each sample past half the Limit is bent smoothly toward it: louder, with some "
             "grit on the peaks. Hard clip: each sample past the Limit cut off at it: the loudest, and harsh. In all "
             "four the wave between the samples stays under -1 dB, the room the video's encoder needs.", nullptr, nullptr, 0, 0,
             0, &s.renderBrickType, {0, 1, 2, 3}, {"Hard limit", "Soft limit", "Soft clip", "Hard clip"}},
            {Row::Number, "    Brickwall input gain", "The sound made louder or quieter on its way into the Brickwall limiter, from -20 to +20 dB: louder "
             "pushes more of it against the Limit (a louder, flatter video). 0 dB: as it is mixed.", nullptr, &s.renderBrickGain, -20, 20, 0.1f},
            {Row::Number, "    Brickwall limit", "The loudest the video's sound goes with the Brickwall style, from -20 to 0 dB: with Hard or Soft limit "
             "its true peak (the wave between the samples too), with Soft or Hard clip its samples. -1 dB, the "
             "default, leaves room for the video's encoder.", nullptr, &s.renderBrickLimit, -20, 0, 0.1f},
            {Row::Number, "    Brickwall hold", "With Hard or Soft limit: how long the sound stays lowered after a peak before it comes back, from 0 to "
             "50 ms (default 10 ms). Longer keeps low notes from crackling; shorter is louder.", nullptr, &s.renderBrickHold, 0, 50, 1},
            {Row::Number, "    Brickwall release", "With Hard or Soft limit: how fast the sound comes back after the Hold, from 1 to 1000 ms (default 50 "
             "ms). Short keeps the song loud between the hits; long is smoother but holds the sound after a loud part "
             "down with it.", nullptr, &s.renderBrickRelease, 1, 1000, 1},
            {Row::Bool, "    Brickwall make-up gain", "ON: after limiting, the sound is raised by as much as the Limit is under 0 dB, so it peaks near full "
             "scale (the wave between the samples still under -1 dB): the loudest video. OFF: it peaks at the Limit.", &s.renderBrickMakeup},
            {Row::Number, "    Shotcut input gain", "Shotcut's Input gain: the sound made louder or quieter on its way into the "
             "limiter, from -20 to +20 dB (Shotcut's default: 0 dB).", nullptr, &s.renderShotcutGain, -20, 20, 0.1f},
            {Row::Number, "    Shotcut limit", "Shotcut's Limit: the loudest the video's sound goes, from -20 to 0 dB (Shotcut's "
             "default: 0 dB, up to full scale). The wave between the samples stays under -1 dB as well, so the video's "
             "encoder has room and does not crackle.", nullptr, &s.renderShotcutLimit, -20, 0, 0.1f},
            {Row::Number, "    Shotcut release", "Shotcut's Release: how long the sound takes to come back after the limiter "
             "lowered it, from 0.01 to 2 s (Shotcut's default: 0.51 s): every Release, what is left of the lowering shrinks to "
             "about a third, as in Shotcut. Short is louder but can pump; long holds a loud part's echo down with it.", nullptr,
             &s.renderShotcutRelease, 0.01f, 2.0f, 0.01f},
            {Row::Number, "    Ceiling", "The loudest the video's sound goes, in dB under full scale (its true peak with True peak on): -1 dB, the "
             "default, leaves room for the encoder; nearer 0 is louder, lower is quieter.", nullptr, &s.renderLimitCeiling, -12, 0, 0.1f},
            {Row::Number, "    Input gain", "The sound made louder (or quieter) on its way into the limiter: what goes past the ceiling is held down "
             "to it, so the video sounds louder without crackling. 0 dB: as it is mixed.", nullptr, &s.renderLimitGain, -12, 24, 0.5f},
            {Row::Number, "    Release", "How fast the sound comes back to its level after the limiter lowered it: shorter is louder but can pump, "
             "longer is smoother.", nullptr, &s.renderLimitRelease, 5, 2000, 5},
            {Row::Number, "    Look-ahead", "How early the limiter sees a peak coming and starts lowering the sound: longer is gentler, shorter keeps "
             "the hits' punch. The sound stays in its place in the video either way.", nullptr, &s.renderLimitLook, 0.5f, 20, 0.5f},
            {Row::Bool, "    True peak", "ON: the wave between the samples is held under the ceiling too, as a decoder rebuilds it, so the encoded "
             "video does not crackle either. OFF: only the samples.", &s.renderLimitTruePeak},
            {Row::Bool, "    Disable loudness", "ON: the video is never loud: no 400 ms of its sound goes past the Loudness limit "
             "(-14 LUFS, the level YouTube plays videos at), its loud parts brought down as a whole - smoothly, from a moment "
             "before they start - not only their peaks, and nothing is made louder (an input gain over 0 dB is not applied). "
             "OFF: only the peaks are held.", &s.renderLimitNoLoudness},
            {Row::Number, "    Loudness limit", "The loudest the video's sound can be with Disable loudness on, in LUFS over 400 ms "
             "(ITU-R BS.1770, as YouTube and streaming services measure it): -14, YouTube's level, by default; -23 is "
             "television's; lower is quieter.", nullptr, &s.renderLimitLufs, -40, -5, 0.5f},
            {Row::Bool, "  Include countdown audio", "The countdown's \"3, 2, 1, Go!\" in the video, on its beats: the mod's "
             "own sounds or the Psych copy's when they have them. A song whose script skips the countdown (skipCountdown) "
             "has none.", &s.renderCountdown},
            {Row::Header, "GODS HAND OPTIMIZATION", ""},
            {Row::Bool, "Pre-draw notes", "ON: while a song loads, every picture its notes use - the notes, receptors, holds "
             "and splashes of each lane, in each skin and colour shader the song takes - is drawn once out of sight, so the "
             "graphics card has them ready before the first note (or the first spam) comes, instead of making a picture "
             "ready the first time it is drawn, which can cost a frame. OFF: each is made ready when it first shows.",
             &s.preDrawNotes},
            {Row::Header, "AUDIO", ""},
            {Row::Action, "Media player", "Your own songs and videos while you play, chart or look around (CTRL+M anywhere): "
             "the media folder's, or a file downloaded from its direct link. YouTube Music cannot play here: its music plays "
             "only in YouTube's own apps."},
            {Row::Number, "Master volume", "", nullptr, &s.masterVol, 0, 1, 0.05f},
            {Row::Number, "Music volume", "", nullptr, &s.musicVol, 0, 1, 0.05f},
            {Row::Number, "Sound effects", "", nullptr, &s.sfxVol, 0, 1, 0.05f},
            {Row::Number, "Hit sounds", "A tick on every note you hit, on the note's own sample of the song.", nullptr,
             &s.hitsoundVol, 0, 1, 0.05f},
            {Row::Choice, "Hit sound polyphony",
             "Limiter: every hit plays to its end over the others, and notes on the same tick add up (louder), held under a "
             "limiter. Unlimited: the same with no limiter. One at a time: each hit cuts the last (a fast spam becomes a tone).",
             nullptr, nullptr, 0, 0, 0, &s.hitsoundMode, {0, 1, 2}, {"Limiter", "Unlimited", "One at a time"}},
            {Row::Choice, "Limit the song's sound", "The song's own sound - the instrumental, the voices and the hit sounds - "
             "kept under the limit as it plays: what you hear, a screen recording and Render mode's videos alike. Each track: "
             "each of them through a limiter of its own, so a loud one does not pull the others down, then all of them "
             "together through one more, so they never go past the limit either. Whole sound: all of it together through "
             "one limiter. Its settings are Render mode's Limiter audio ones (style, type, gain, limit, hold, release; "
             "Disable loudness stays the videos'). It holds the sound back a few milliseconds, and the song follows it. "
             "Off: only the videos are limited.", nullptr, nullptr, 0, 0, 0, &s.songLimiter, {0, 2, 1},
             {"Off", "Each track", "Whole sound"}},
            {Row::Bool, "Auto listen song", "Freeplay plays the song chosen by itself. OFF: it plays only when you press SPACE "
             "(LISTEN on phones and tablets). SPACE opens the listening: SPACE pause, LEFT/RIGHT go back or on, UP/DOWN its "
             "speed, R from the start at 1x, ESC stop.", &s.autoListen},
            {Row::Bool, "Listen from the start", "Freeplay plays the song from its start, not from its middle: the song chosen "
             "and the one listened to (SPACE).", &s.listenFromStart},
            {Row::Header, "MOBILE CONTROLS", ""},
            {Row::Choice, "Hitbox style", "Touchscreens: the lanes you tap in a song, each a column of the screen. Gradient: "
             "a glow rises in the lane you hold. No gradient: the lane lit all over. Outline: each lane a frame, lit while "
             "held. Hidden: nothing drawn (the lanes still work).", nullptr, nullptr, 0, 0, 0, &s.hitboxStyle, {0, 1, 2, 3},
             {"Gradient", "No gradient", "Outline", "Hidden"}},
            {Row::Choice, "  Hitbox opacity", "How strongly the hitboxes are drawn, from none at all to fully.", nullptr,
             nullptr, 0, 0, 0, &s.hitboxAlpha, stepChoices(0, 100, 5), percentNames(0, 100, 5)},
            {Row::Choice, "  Hitbox colors", "The hitboxes' colours: the arrows' own, the ones Note colors gives each "
             "direction, or white.", nullptr, nullptr, 0, 0, 0, &s.hitboxColors, {0, 1, 2}, {"Arrows", "Note colors", "White"}},
            {Row::Choice, "  Space hitbox", "A strip across the screen that holds SPACE, for mods that dodge or attack with "
             "it: at the bottom or the top of the screen, the lanes above or under it. Off: the lanes take the whole screen.",
             nullptr, nullptr, 0, 0, 0, &s.hitboxSpace, {0, 1, 2}, {"Off", "Bottom", "Top"}},
            {Row::Choice, "Buttons opacity", "Touchscreens: how strongly PAUSE, the arrows, OK, BACK and the other buttons are "
             "drawn.", nullptr, nullptr, 0, 0, 0, &s.touchButtonsAlpha, stepChoices(10, 100, 5), percentNames(10, 100, 5)},
            {Row::Bool, "  Buttons in the black bars", "Touchscreens: a song's buttons (PAUSE, CHART, BOT, SKIP, STOP) go down "
             "the black bar on the left of the game picture, one under the other, when the screen is wider than the picture "
             "(most phones): they cover nothing of the game and leave its corner to the FPS counter. OFF: in a row along the "
             "top, as before.", &s.touchButtonsInBars},
            {Row::Header, "MULTIPLAYER AND VOICE CHAT", ""},
            {Row::Action, "Your name", "The name the rooms show for you (ENTER to type it)."},
            {Row::Choice, "Voice chat", "Off: no microphone, and the others' voices are not played. Push-to-talk: your voice "
             "goes to the room while you hold the talk key (TALK on phones and tablets). Open mic: whatever is louder than "
             "the sensitivity goes by itself. The microphone opens only in a room.", nullptr, nullptr, 0, 0, 0, &s.voiceMode,
             {0, 1, 2}, {"Off", "Push-to-talk", "Open mic"}},
            {Row::Choice, "  Talk key", "The key held to talk with Push-to-talk. Pick one your notes do not use: it talks "
             "during songs too.", nullptr, nullptr, 0, 0, 0, &s.voiceKey, {0, 1, 2, 3, 4, 5},
             {"V", "B", "T", "Left Alt", "Right Alt", "Right Ctrl"}},
            {Row::Choice, "  Mic sensitivity", "Open mic: how quiet a voice can be and still go to the room (10: the quietest). "
             "Lower it if the room hears your keyboard, fan or music.", nullptr, nullptr, 0, 0, 0, &s.voiceSensitivity,
             {1, 2, 3, 4, 5, 6, 7, 8, 9, 10}, {"1", "2", "3", "4", "5", "6", "7", "8", "9", "10"}},
            {Row::Choice, "  Voice volume", "How loud the others' voices are (each player's own volume is set in the room).",
             nullptr, nullptr, 0, 0, 0, &s.voiceVolume, {0, 25, 50, 75, 100, 125, 150, 175, 200},
             {"0%", "25%", "50%", "75%", "100%", "125%", "150%", "175%", "200%"}},
            {Row::Bool, "Room scoreboard", "While a room's song plays: everyone's score, accuracy and misses at its side, as "
             "they play.", &s.mpScoreboard},
            {Row::Header, "DEBUG", ""},
            {Row::Choice, "Lua errors", "Errors of mod scripts on screen. Psych shows them only for scripts that set luaDebugMode.",
             nullptr, nullptr, 0, 0, 0, &s.luaErrors, {0, 1, 2}, {"Always", "luaDebugMode", "Off"}},
            {Row::Choice, "Lua warnings", "Missing images, sounds and objects that mods ask for. Psych: only with luaDebugMode.",
             nullptr, nullptr, 0, 0, 0, &s.luaWarnings, {0, 1, 2}, {"Always", "luaDebugMode", "Off"}},
            {Row::Bool, "Lua note callbacks", "Scripts hear every hit and miss (goodNoteHit, noteMiss...). OFF is faster on spam "
             "charts: plain notes are not passed on, but notes with a note type always are.", &s.luaNoteCallbacks},
            {Row::Header, "SETTINGS FILE", ""},
            {Row::Action, "  Export name...", "The name Export settings gives its file in the saves folder (ENTER to type it), "
             "so several presets can be kept side by side: settings, android, recording..."},
            {Row::Action, "Export settings", "Writes every setting to a JSON file of that name in the saves folder, to keep them "
             "or to take them to another device."},
            {Row::Action, "Import settings...", "Lists the presets in the saves folder (the JSON files Export settings wrote, here "
             "or on another device): the one you choose becomes your settings."},
            {Row::Action, "Storage type", "Where the game keeps its folders (mods, songs, saves...). Data: the app's own folder "
             "(Android/data). External: .PulseforgeRewrite in the phone's own storage, where any file manager reaches it "
             "(Android asks for All files access). From the next start; the settings and saves come along, the mods and "
             "songs stay where they were."},
        };
        for (Row& r : rows_) {
            if (r.label == "Scroll speed") r.fmt = [](float v) { return v <= 0.001f ? std::string("Chart") : std::string(TextFormat("%.1f", v)); };
            else if (r.label == "Rating offset")
                r.fmt = [](float v) { return std::string(TextFormat("%+d ms", int(std::lround(v)))); };
            else if (r.label.find("hit window") != std::string::npos || r.label == "  Perfect window")
                r.fmt = [](float v) { return std::string(TextFormat("%d ms", int(std::lround(v)))); };
            else if (r.label == "Safe frames") r.fmt = [](float v) { return std::string(TextFormat("%.1f", v)); };
            else if (r.label == "    Ceiling") r.fmt = [](float v) { return std::string(TextFormat("%.1f dB", v)); };
            else if (r.label == "    Input gain") r.fmt = [](float v) { return std::string(TextFormat("%+.1f dB", v)); };
            else if (r.label == "    Release") r.fmt = [](float v) { return std::string(TextFormat("%d ms", int(std::lround(v)))); };
            else if (r.label == "    Look-ahead") r.fmt = [](float v) { return std::string(TextFormat("%.1f ms", v)); };
            else if (r.label == "    Brickwall input gain") r.fmt = [](float v) { return std::string(TextFormat("%+.1f dB", v)); };
            else if (r.label == "    Brickwall limit") r.fmt = [](float v) { return std::string(TextFormat("%.1f dB", v)); };
            else if (r.label == "    Brickwall hold" || r.label == "    Brickwall release")
                r.fmt = [](float v) { return std::string(TextFormat("%d ms", int(std::lround(v)))); };
            else if (r.label == "    Shotcut input gain") r.fmt = [](float v) { return std::string(TextFormat("%+.1f dB", v)); };
            else if (r.label == "    Shotcut limit") r.fmt = [](float v) { return std::string(TextFormat("%.1f dB", v)); };
            else if (r.label == "    Shotcut release") r.fmt = [](float v) { return std::string(TextFormat("%.2f s", v)); };
            else if (r.label == "    Loudness limit") r.fmt = [](float v) { return std::string(TextFormat("%.1f LUFS", v)); };
            else if (r.label == "  Percentage X" || r.label == "  Percentage Y")
                r.fmt = [](float v) { return std::string(TextFormat("%d", int(std::lround(v)))); };
            else if (r.label == "  Rainbow shift speed")
                r.fmt = [](float v) { return v <= 0.001f ? std::string(i18n::tr("A beat")) : std::string(TextFormat("%.1f s", v)); };
            else if (r.label.find("position") != std::string::npos)
                r.fmt = [](float v) { return std::string(TextFormat("%+d", int(std::lround(v)))); };
            else if (r.kind == Row::Number) r.fmt = pct;
            if (r.label == "  YT watermark size") r.fmt = [](float v) { return std::string(TextFormat("%d", int(std::lround(v)))); };
            if (r.label == "  YT watermark text...") {
                r.action = [this, &s] {
                    gOptionsSubScreen = false;  // typed here, no screen opened
                    textTarget_ = &s.ytWatermarkText;
                    textClean_ = ytWatermarkClean;
                    textBuf_ = s.ytWatermarkText;
                    if (platform::textBoxes() && platform::askText(std::string(i18n::tr("YT watermark")), textBuf_)) {
                        askingText_ = true;
                    } else {
                        typingText_ = true;
                        textEdit_.set(textBuf_);
                    }
                };
                r.value = [&s] { return s.ytWatermarkText.empty() ? std::string("-") : s.ytWatermarkText; };  // typed in its window (#192)
            }
            if (r.label == "Calibrate offset...") r.action = [] { app().change(makeCalibration()); };
            if (r.label == "Adjust Delay and Combo...") r.action = [] { app().change(makeAdjustCombo()); };
            if (r.label == "Note colors...") r.action = [] { app().change(psychUi().fixedColours() ? makeNoteColors063() : makeNoteColors()); };
            if (r.label == "Key bindings (1 to 18 keys)...") r.action = [] { app().change(makeKeyBindings()); };
            if (r.label == "Characters...") {
                r.action = [] { app().change(makeCharacters()); };
                r.value = [&s] {
                    auto name = [](const std::string& v, const char* none) {
                        if (v.empty()) return std::string(i18n::tr(none));
                        if (v[0] == '@') return std::string(charDisplayName(charFromName(v.substr(1))));
                        return v;
                    };
                    return name(s.playerChar, "Auto") + " / " + name(s.opponentChar, "The song's own");
                };
            }
            if (r.label == "Note skin...") {
                r.action = [] { app().change(makeNoteSkins()); };
        r.value = [&s] { return s.noteSkin.empty() ? std::string("Classic (FNF)") : s.noteSkin; };
            }
            if (r.label == "Media player") {
                r.value = [] { return std::string("CTRL+M"); };
                r.action = [] { app().media.show(true); };
            }
            if (r.label == "Export settings") {
                r.value = [] { return "saves/" + exportFileName(); };
                r.action = [] { exportSettings(); };
            }
            if (r.label == "Import settings...") {
                r.value = [] { return std::string("saves/"); };
                r.action = [] { app().change(makeSettingsPresets()); };
            }
            if (r.label == "Your name") {  // issue #206
                r.action = [this, &s] {
                    gOptionsSubScreen = false;
                    textTarget_ = &s.mpName;
                    textClean_ = mpNameClean;
                    textBuf_ = s.mpName;
                    if (platform::textBoxes() && platform::askText(std::string(i18n::tr("Your name")), textBuf_)) {
                        askingText_ = true;
                    } else {
                        typingText_ = true;
                        textEdit_.set(textBuf_);
                    }
                };
                r.value = [&s] { return s.mpName.empty() ? std::string("Player") : s.mpName; };
            }
            if (r.label == "  Export name...") {
                r.action = [this, &s] {
                    gOptionsSubScreen = false;  // typed here, no screen opened
                    textTarget_ = &s.exportName;
                    textClean_ = exportNameClean;
                    textBuf_ = s.exportName;
                    if (platform::textBoxes() && platform::askText(std::string(i18n::tr("Export name")), textBuf_)) {
                        askingText_ = true;
                    } else {
                        typingText_ = true;
                        textEdit_.set(textBuf_);
                    }
                };
                r.value = [] { return exportFileName(); };  // typed in its window (#192)
            }
            if (r.label == "Storage type") {  // Android (#104)
                static int chosen = -1;
                r.value = [] {
                    if (chosen < 0) chosen = platform::storageChoice();
                    std::string v(i18n::tr(chosen == 1 ? "External" : "Data"));
                    if (chosen != platform::storageType()) v += " " + std::string(i18n::tr("(next start)"));
                    return v;
                };
                r.action = [] {
                    gOptionsSubScreen = false;  // no screen opened
                    App& a = app();
                    if (chosen < 0) chosen = platform::storageChoice();
                    const int next = 1 - chosen;
                    if (next == 1 && !platform::storageAccess()) platform::askStorageAccess();
                    if (!platform::setStorageChoice(next)) {
                        a.notify(std::string(i18n::tr("Could not keep the storage type")));
                        return;
                    }
                    chosen = next;
                    const std::string where = next == 1 ? platform::displayPath(platform::externalStorageDir())
                                                        : std::string(i18n::tr("Data"));
                    a.notify(TextFormat(i18n::trf("Storage type: %s from the next start"), where.c_str()));
                };
            }
            if (r.label == "Reset controls")
                r.action = [&s] {
                    const Settings d;
                    for (int l = 0; l < 4; ++l)
                        for (int k = 0; k < 2; ++k) s.keys4[l][k] = d.keys4[l][k];
                    app().saveSettings();
                };
        }
        int lane = 0;
        for (Row& r : rows_)
            if (r.kind == Row::Key) r.lane = lane++;
        if (!kAutoChartOpen) {  // AutoChart is closed for now (issue #114): its options with it
            std::vector<Row> kept;
            for (Row& r : rows_)
                if (r.label != "AutoChart" && r.label != "  AutoChart training") kept.push_back(std::move(r));
            rows_ = std::move(kept);
        }
        {
            // What each system has (issues #193, #197, #198 and #199): the
            // title bar's colour is Windows'; a phone has no pointer and
            // types in its own box; macOS keeps its own text boxes and sleep.
#if defined(_WIN32)
            constexpr bool windows = true, mac = false;
#elif defined(__APPLE__)
            constexpr bool windows = false, mac = !platform::kIOS;
#else
            constexpr bool windows = false, mac = false;
#endif
            std::vector<Row> kept;
            for (Row& r : rows_) {
                if (r.label == "Title bar" && !windows) continue;
                if (r.label == "Hide the cursor" && platform::kMobile) continue;
                if (r.label == "System text box" && (platform::kMobile || mac)) continue;
                if (r.label == "Keep the screen on" && (mac || platform::kIOS)) continue;
                kept.push_back(std::move(r));
            }
            rows_ = std::move(kept);
        }
        if (platform::kAndroid) {
            // No window to resize, the lanes are the screen itself, and Render
            // Mode uses the phone's own H.264 encoder: no encoder to pick. The
            // key bindings stay, for a Bluetooth keyboard.
            std::vector<Row> kept;
            for (Row& r : rows_) {
                if (r.label == "Fullscreen" || r.label == "Video encoder") continue;
                kept.push_back(std::move(r));
            }
            rows_ = std::move(kept);
        } else {  // the storage type is Android's alone
            std::vector<Row> kept;
            for (Row& r : rows_)
                if (r.label != "Storage type") kept.push_back(std::move(r));
            rows_ = std::move(kept);
        }
        sel_ = 1;
        for (int i = 0; i < int(rows_.size()); ++i)
            if (rows_[size_t(i)].kind != Row::Header && rows_[size_t(i)].label == gLastOptionsRow) sel_ = i;
        anim_ = float(sel_);
        // Psych's look: the categories first, or the one a sub-screen came from.
        cat_ = -1;
        catSel_ = 0;
        const std::vector<int> h = headers();
        for (int k = 0; k < int(h.size()); ++k)
            if (h[size_t(k)] < sel_) catSel_ = k;
        if (gOptionsSubScreen && !h.empty()) {
            const int c = h[size_t(catSel_)];
            // A category of one screen (Adjust Delay and Combo): back to the categories, as Psych's.
            if (!(categoryEnd(c) == c + 2 && rows_[size_t(c + 1)].kind == Row::Action)) cat_ = c;
        }
        gOptionsSubScreen = false;
        rowAnim_ = float(sel_);
        changedAt_.assign(rows_.size(), -10.0);
        all_ = rows_;  // the search (issue #104) shows some of them
        search_.clear();
        searching_ = askingSearch_ = false;
    }

    void update(double dt) override {
        App& a = app();
        Input& in = a.input;
        if (reload_) {  // settings imported: every row as it is now
            reload_ = false;
            gLastOptionsRow = "Import settings...";
            enter();
        }
        anim_ = approach(anim_, float(sel_), 12.0f, float(dt));
        // A folder dropped on the window, or the Android picker finishing.
        if (IsFileDropped()) {
            FilePathList dropped = LoadDroppedFiles();
            if (dropped.count > 0 && DirectoryExists(dropped.paths[0])) {
                setFolder(dropped.paths[0]);
            }
            UnloadDroppedFiles(dropped);
        }
        if (pickingFolder_) {
            int n = 0;
            const platform::Import st = platform::importStatus(&n);
            if (st == platform::Import::Done || st == platform::Import::Nothing) {
                pickingFolder_ = false;
                platform::resetImport();
                if (st == platform::Import::Done) setFolder(platform::dataDir() + "psych-ui/");
                else if (a.settings.psychFolder.empty()) a.settings.psychUi = false;
            }
        }
        refreshFolderHelp();
        Row& r = rows_[size_t(sel_)];
        // The YT watermark's text (issue #104) and the export name (issue
        // #154): typed here, or in the system's text box on phones and tablets.
        if (askingText_) {
            std::string text;
            const platform::TextAsk st = platform::textStatus(&text);
            if (st == platform::TextAsk::Done || st == platform::TextAsk::Cancelled) {
                askingText_ = false;
                platform::resetText();
                if (st == platform::TextAsk::Done && textTarget_) {
                    *textTarget_ = textClean_ ? textClean_(text) : text;
                    a.saveSettings();
                }
            }
            return;
        }
        if (typingText_) {
            // The cursor, the selection, the clipboard (issues #192 and #194):
            // the watermark takes any letter, 80 bytes; the export name those
            // a file name can have, 60 (cleaned once typed).
            const bool yt = textClean_ == ytWatermarkClean, name = textClean_ == mpNameClean;  // name: Your name (issue #206), 24
            textEdit_.keys(in, yt || name ? LineEdit::Accept{} : LineEdit::Accept{[](char32_t c) {
                return c < 128 && (std::isalnum(int(c)) || c == ' ' || c == '-' || c == '_' || c == '.' || c == '(' || c == ')');
            }}, yt ? 80 : name ? 24 : 60);
            textEdit_.mouseDrawn(in);
            textBuf_ = textEdit_.text;
            if (in.pressed(KEY_ESCAPE)) {
                typingText_ = false;
                sfxPlay(Sfx::Cancel);
            } else if (in.pressed(KEY_ENTER) || in.pressed(KEY_KP_ENTER)) {
                typingText_ = false;
                if (textTarget_) *textTarget_ = textClean_ ? textClean_(textBuf_) : textBuf_;
                a.saveSettings();
                sfxPlay(Sfx::Confirm);
            }
            return;
        }
        // The search (issue #104, as JS Engine's options): typed here, or in
        // the system's text box on phones and tablets; the list shows the
        // options whose names have it as it is typed.
        if (askingSearch_) {
            std::string text;
            const platform::TextAsk st = platform::textStatus(&text);
            if (st == platform::TextAsk::Done || st == platform::TextAsk::Cancelled) {
                askingSearch_ = false;
                platform::resetText();
                if (st == platform::TextAsk::Done) setSearch(text);
            }
            return;
        }
        if (searching_) {
            // The cursor, the selection and the clipboard (issue #194); words
            // that find nothing are not taken (the list stays as it was).
            const LineEdit before = searchEdit_;
            searchEdit_.keys(in, {}, 40);
            searchEdit_.mouseDrawn(in);
            const std::string q = searchEdit_.text;
            if (in.pressed(KEY_ESCAPE)) {
                searching_ = false;
                setSearch("");
                sfxPlay(Sfx::Cancel);
                return;
            }
            if (in.pressed(KEY_ENTER) || in.pressed(KEY_KP_ENTER)) {  // done: this ENTER does not change the option too
                searching_ = false;
                sfxPlay(Sfx::Confirm);
                if (q != search_) setSearch(q);
                return;
            }
            if (q != search_) {
                setSearch(q);
                if (search_ != q) searchEdit_ = before;  // found nothing: as it was
            }
            if (searching_) {
                if (in.pressed(KEY_UP)) move(-1);  // the arrows still choose among the ones found
                if (in.pressed(KEY_DOWN)) move(1);
                return;
            }
        }
        if (!waiting_ && !typingText_ && !typingNumber_ && (in.pressed(KEY_F) || (in.mousePressed(MOUSE_BUTTON_LEFT) &&
                                                                                 CheckCollisionPointRec(gfx::toCanvas(GetMousePosition()), searchBox())))) {
            sfxPlay(Sfx::Scroll);
            if (platform::textBoxes() && platform::askText(std::string(i18n::tr("Search")), search_)) {
                askingSearch_ = true;
            } else {
                searching_ = true;
                searchEdit_.set(search_);
            }
            return;
        }
        // A frame rate typed (issue #104): 1 to 1000, empty or 0 for Unlimited where the row has it.
        if (askingNumber_) {
            std::string text;
            const platform::TextAsk st = platform::textStatus(&text);
            if (st == platform::TextAsk::Done || st == platform::TextAsk::Cancelled) {
                askingNumber_ = false;
                platform::resetText();
                if (st == platform::TextAsk::Done) setTypedFps(r, text);
            }
            return;
        }
        if (typingNumber_) {
            textEdit_.keys(in, [](char32_t c) { return c >= '0' && c <= '9'; }, 7);  // the cursor and the clipboard too (issue #194)
            textBuf_ = textEdit_.text;
            if (in.pressed(KEY_ESCAPE)) {
                typingNumber_ = false;
                sfxPlay(Sfx::Cancel);
            } else if (in.pressed(KEY_ENTER) || in.pressed(KEY_KP_ENTER)) {
                typingNumber_ = false;
                setTypedFps(r, textBuf_);
            }
            return;
        }
        if (waiting_) {
            const int code = in.firstPressed();
            if (code == KEY_ESCAPE) { waiting_ = false; sfxPlay(Sfx::Cancel); }
            else if (code != 0) {
                a.settings.keys4[r.lane][slot_] = code == KEY_BACKSPACE ? 0 : code;
                waiting_ = false;
                sfxPlay(Sfx::Confirm);
                a.saveSettings();
            }
            return;
        }
        if (pm::on()) {
            rowAnim_ = approach(rowAnim_, float(sel_), 9.6f, float(dt));  // Psych's Alphabet glide
            catAnim_ = approach(catAnim_, float(catSel_), 9.6f, float(dt));
            if (cat_ < 0) {  // Psych's OptionsState: the list of categories
                const std::vector<int> h = headers();
                const int n = int(h.size());
                if (in.up()) { catSel_ = (catSel_ + n - 1) % n; sfxPlay(Sfx::Scroll); }
                if (in.down()) { catSel_ = (catSel_ + 1) % n; sfxPlay(Sfx::Scroll); }
                if (in.accept() && n > 0) {
                    const int c = h[size_t(catSel_)];
                    // A category of one screen (Adjust Delay and Combo, as Psych's): that screen at once.
                    if (categoryEnd(c) == c + 2 && rows_[size_t(c + 1)].kind == Row::Action && rows_[size_t(c + 1)].action) {
                        gLastOptionsRow = rows_[size_t(c + 1)].label;
                        sfxPlay(Sfx::Confirm);
                        rows_[size_t(c + 1)].action();
                        return;
                    }
                    cat_ = c;
                    sel_ = cat_ + 1;
                    rowAnim_ = float(sel_);
                    gLastOptionsRow = rows_[size_t(sel_)].label;
                    sfxPlay(Sfx::Scroll);
                }
                if (in.back() && !in.pressed(KEY_BACKSPACE)) leave();
                return;
            }
            if (in.up()) moveInCategory(-1);
            if (in.down()) moveInCategory(1);
        } else {
            if (in.up()) move(-1);
            if (in.down()) move(1);
        }
        const int dir = in.left() ? -1 : (in.right() ? 1 : 0);
        const bool shift = in.isDown(KEY_LEFT_SHIFT) || in.isDown(KEY_RIGHT_SHIFT);
        bool changed = false;
        switch (r.kind) {
            case Row::Bool:
                if (dir || in.accept()) {
                    if (r.label == "Fullscreen") a.toggleFullscreen();
                    else *r.b = !*r.b;
                    if (r.label == "VSync") platform::setVsync(a.settings.vsync);
                    if (r.b == &a.settings.antialiasing) psychUi().setSmooth(a.settings.antialiasing);  // the loaded pictures too
                    if (r.label == "Psych Engine interface") a.applyPsychUi();  // the best copy found among the mods
                    if (r.b == &a.settings.noteColorsOn) a.applyNotePalette();
                    if (r.label == "  Psych menus") a.chooseMenuMusic();
                    changed = true;
                    changedAt_[size_t(sel_)] = a.now;  // Psych's checkbox animates
                }
                break;
            case Row::Number:
                if (dir) {
                    *r.f = clampv(*r.f + dir * r.step * (shift ? 10.0f : 1.0f), r.mn, r.mx);
                    if (r.step < 1) *r.f = std::round(*r.f / r.step) * r.step;
                    changed = true;
                }
                break;
            case Row::Choice:
                if (fpsRow(r) && in.accept()) {  // typed (issue #104)
                    textBuf_.clear();
                    if (platform::textBoxes() && platform::askText(i18n::trText(r.label), textBuf_)) {
                        askingNumber_ = true;
                    } else {
                        typingNumber_ = true;
                        textEdit_.set("");
                    }
                    sfxPlay(Sfx::Scroll);
                    break;
                }
                if (dir) {
                    // From the value's place in the list, or the nearest one (an
                    // odd Custom width from settings.cfg: the even one under it).
                    size_t idx = 0;
                    long long near = LLONG_MAX;
                    for (size_t k = 0; k < r.choices.size(); ++k) {
                        const long long d = std::llabs((long long)r.choices[k] - *r.i);
                        if (d < near) near = d, idx = k;
                    }
                    // Long lists (1 to 1000 FPS) go 10 at a time with SHIFT.
                    const size_t n = r.choices.size(), by = shift && n > 30 ? 10 : 1;
                    idx = (idx + n * by + size_t(dir) * by) % n;  // dir -1: back `by` (mod n)
                    *r.i = r.choices[idx];
                    if (r.i == &a.settings.notePreset) a.applyNotePalette();  // Quant-Based's own colours on or off
                    changed = true;
                }
                break;
            case Row::Action:
                if (in.accept()) {
                    sfxPlay(Sfx::Confirm);
                    gOptionsSubScreen = true;
                    r.action();
                }
                break;
            case Row::Key:
                if (dir) { slot_ = 1 - slot_; sfxPlay(Sfx::Scroll); }
                if (in.pressed(KEY_BACKSPACE)) { a.settings.keys4[r.lane][slot_] = 0; a.saveSettings(); }
                else if (in.accept()) { waiting_ = true; sfxPlay(Sfx::Scroll); }
                break;
            default: break;
        }
        // PulseForge's music, or what plays without it (fetched once turned on: issue #64).
        if (changed && (r.label == "Menu style" || r.label == "  Download PulseForge music")) a.chooseMenuMusic();
        if (changed) {
            sfxPlay(Sfx::Scroll);
            const auto& langs = i18n::languages();
            a.settings.language = langIndex_ <= 0 || size_t(langIndex_) > langs.size() ? "auto" : langs[size_t(langIndex_ - 1)].code;
            a.settings.splashSkin = splashSkinIdx_ <= 0 || size_t(splashSkinIdx_) >= splashSkins_.size() ? std::string()
                                                                                                        : splashSkins_[size_t(splashSkinIdx_)];
            a.settings.ratingNames = ratingNameIdx_ <= 0 || size_t(ratingNameIdx_) >= ratingNameList_.size()
                                         ? std::string()
                                         : ratingNameList_[size_t(ratingNameIdx_)];
            if (showcaseFontIdx_ >= 0 && size_t(showcaseFontIdx_) < showcaseFonts_.size())
                a.settings.showcaseFont = showcaseFonts_[size_t(showcaseFontIdx_)];
            if (textFontIdx_ >= 0 && size_t(textFontIdx_) < fpsFonts_.size()) a.settings.textFont = fpsFonts_[size_t(textFontIdx_)];
            if (fpsFontIdx_ >= 0 && size_t(fpsFontIdx_) < fpsFonts_.size()) a.settings.fpsFont = fpsFonts_[size_t(fpsFontIdx_)];
            a.applyLanguage();
            a.applyVolumes();
            a.saveSettings();
        }
        if (in.back() && !in.pressed(KEY_BACKSPACE) && !search_.empty()) {  // the search goes first
            setSearch("");
            sfxPlay(Sfx::Cancel);
            return;
        }
        if (in.back() && !in.pressed(KEY_BACKSPACE)) {
            if (pm::on() && cat_ >= 0) {  // Psych: back to the categories
                a.saveSettings();
                sfxPlay(Sfx::Cancel);
                cat_ = -1;
                return;
            }
            leave();
        }
    }
    void leave() {
        App& a = app();
        a.saveSettings();
        sfxPlay(Sfx::Cancel);
        if (a.optionsReturn) {  // opened from a song's pause menu: back to that song
            const PlayRequest req = *a.optionsReturn;
            a.optionsReturn.reset();
            a.change(makePlay(req));
        } else {
            a.change(makeMainMenu());
        }
    }

    void draw() override {
        if (pm::on()) drawPsych();
        else drawForge();  // the engine's own look (issue #114)
    }

private:
    std::vector<int> headers() const {
        std::vector<int> h;
        for (int i = 0; i < int(rows_.size()); ++i)
            if (rows_[size_t(i)].kind == Row::Header) h.push_back(i);
        return h;
    }
    // A category's name as Psych's menu has it.
    static std::string catName(const std::string& header) {
        if (header.rfind("CONTROLS", 0) == 0) return "Controls";
        if (header == "INTERFACE") return "Visuals and UI";
        if (header == "RENDER MODE VIDEOS") return "Render Mode";
        if (header == "GODS HAND OPTIMIZATION") return "Gods Hand Optimization";
        if (header == "ADJUST DELAY AND COMBO") return "Adjust Delay and Combo";
        std::string s = header;
        for (size_t i = 1; i < s.size(); ++i) s[i] = char(std::tolower((unsigned char)s[i]));
        return s;
    }
    int categoryEnd(int header) const {
        int e = header + 1;
        while (e < int(rows_.size()) && rows_[size_t(e)].kind != Row::Header) ++e;
        return e;
    }
    void moveInCategory(int d) {
        const int first = cat_ + 1, end = categoryEnd(cat_), n = end - first;
        if (n <= 0) return;
        sel_ = first + ((sel_ - first + d) % n + n) % n;
        gLastOptionsRow = rows_[size_t(sel_)].label;
        sfxPlay(Sfx::Scroll);
    }
    // PulseForge's configuration screen: every option a row, its setting at
    // the right, the sections' names between; what the chosen one does in the
    // band along the bottom, on more lines upwards when it is long.
    void drawForge() {
        App& a = app();
        const double now = a.now;
        const pf::Palette p = pf::palette();
        gfx::beginCanvas();
        pf::background(now);
        // Issue #200: across the whole window - the title and the keys from
        // its left edge, the volume and the rails at its edges, the panel and
        // the band as wide as it.
        const float left = gfx::visibleLeft(), right = gfx::visibleRight(), extra = std::max(0.0f, right - left - gfx::W);
        pf::surface(pf::Surface::Options, now, pf::kAccent, left, right - gfx::W);
        rlPushMatrix();
        rlTranslatef(left, 0, 0);
        pf::title("OPTIONS");
        if (!a.touchMode) pf::hint("UP/DOWN select   LEFT/RIGHT change   ENTER toggle   F search   ESC save and back");
        rlPopMatrix();
        rlPushMatrix();
        rlTranslatef(right - gfx::W, 0, 0);
        pf::volume();
        rlPopMatrix();
        const Row& cur = rows_[size_t(sel_)];
        const std::vector<std::string> help = pf::wrap(cur.help, 1.15f, right - left - 84);
        const float helpH = 14.0f * float(std::max<size_t>(1, help.size()) - 1);
        const float bottom = 664 - helpH;
        const Rectangle panel{left + 150, 118, right - left - 300, bottom - 118};
        pf::panel(panel);
        pf::rows(int(rows_.size()), [&](int i) {
            const Row& r = rows_[size_t(i)];
            pf::Row out;
            out.header = r.kind == Row::Header;
            out.text = std::string(i18n::trText(r.label));
            if (out.header) return out;
            std::string v = r.kind == Row::Bool ? std::string((r.label == "Fullscreen" ? a.settings.fullscreen : *r.b) ? "ON" : "OFF")
                                                : valueText(r);
            // A long value (a typed text: issue #192) cut where it would pass the panel.
            if (r.kind == Row::Action) v = v.empty() ? ">" : pf::fit(i18n::trText(v), 1.15f, 560 + extra * 0.5f) + "  >";
            else v = pf::fit(i18n::trText(v), 1.15f, 560 + extra * 0.5f);
            if (i == sel_ && r.kind != Row::Action && r.kind != Row::Header) v = "<  " + v + "  >";
            out.value = v;
            return out;
        }, sel_, panel, 30, 1.15f, now);
        DrawRectangleRec({left, 672 - helpH, right - left, 48 + helpH}, p.header);
        i18n::Untranslated already;
        for (size_t k = 0; k < help.size(); ++k) pf::text(help[k], left + 42, 689 - helpH + 14.0f * float(k), 1.15f, pf::kGood);
        drawSearch();
        drawTextWindow();
        gfx::endCanvas();
    }

    std::string valueText(const Row& r) const {
        const App& a = app();
        switch (r.kind) {
            case Row::Number: return r.fmt(*r.f);
            case Row::Choice:
                if (typingNumber_ && &rows_[size_t(sel_)] == &r) {  // the digits typed, the cursor among them, [the selection]
                    const std::string& t = textEdit_.text;
                    const std::string caret = std::fmod(a.now, 1.0) < 0.5 ? "|" : " ";
                    if (!textEdit_.hasSelection())
                        return t.substr(0, textEdit_.cursor()) + caret + t.substr(textEdit_.cursor());
                    return t.substr(0, textEdit_.selStart()) + "[" + t.substr(textEdit_.selStart(), textEdit_.selEnd() - textEdit_.selStart()) + "]" +
                           t.substr(textEdit_.selEnd());
                }
                if (!r.names.empty()) {
                    for (size_t k = 0; k < r.choices.size() && k < r.names.size(); ++k)
                        if (r.choices[k] == *r.i) return r.names[k];
                    return "";
                }
                if (r.fmt) return r.fmt(float(*r.i));
                return *r.i == 0 ? std::string("Unlimited") : std::string(TextFormat("%d FPS", *r.i));
            case Row::Action: return r.value ? r.value() : std::string();
            case Row::Key: {
                std::string k0 = keyName(a.settings.keys4[r.lane][0]), k1 = keyName(a.settings.keys4[r.lane][1]);
                if (waiting_ && rows_[size_t(sel_)].lane == r.lane && &rows_[size_t(sel_)] == &r) (slot_ ? k1 : k0) = "...";
                return std::string(i18n::tr(k0)) + " / " + std::string(i18n::tr(k1));  // "Left", "Space"... in the language
            }
            default: return "";
        }
    }
    // Psych's OptionsState (the categories: bold letters, centred, 92 pixels
    // apart, between > and <) and BaseOptionsMenu (the options in the plain
    // letters, a checkbox before the switches, the value after the others, and
    // the description in a dark box at the bottom), over menuDesat in pink.
    void drawPsych() {
        App& a = app();
        gfx::beginCanvas();
        const auto bg = [&] { pm::background(pm::kDesat, Color{0xEA, 0x71, 0xFD, 255}); };
        if (a.settings.menuBlur) gfx::drawBlurred(bg);
        else bg();
        const std::vector<int> h = headers();
        if (cat_ < 0) {
            // Psych's 92 pixels apart in letters 68 tall - smaller and closer
            // when there are more than fit, so that every one is on the
            // screen (issue #200: the first and the last were cut off).
            const int n = int(h.size());
            constexpr float kMargin = 14.0f;
            const float step = std::min(92.0f, (gfx::H - 2.0f * kMargin) / (float(std::max(1, n - 1)) + 68.0f / 92.0f));
            const float size = 68.0f * step / 92.0f;
            for (int i = 0; i < n; ++i) {
                const std::string name = catName(rows_[size_t(h[size_t(i)])].label);
                const float w = pm::boldWidth(name, size), x = (gfx::W - w) * 0.5f;
                const float y = (gfx::H - size) * 0.5f + step * (float(i) - float(n - 1) / 2.0f);
                pm::bold(name, x, y, size);
                if (i == catSel_) {
                    pm::bold(">", x - 63.0f * size / 68.0f, y, size);
                    pm::bold("<", x + w + 15.0f * size / 68.0f, y, size);
                }
            }
            drawSearch();
            gfx::endCanvas();
            return;
        }
        // Issue #200: across the whole window, its left edge to its right.
        const float left = gfx::visibleLeft(), right = gfx::visibleRight();
        pm::bold(catName(rows_[size_t(cat_)].label), left + 75, 45, 68 * 0.6f, 0.4f);
        const int first = cat_ + 1, end = categoryEnd(cat_);
        for (int i = first; i < end; ++i) {
            const Row& r = rows_[size_t(i)];
            const float target = float(i) - rowAnim_;
            const bool isBool = r.kind == Row::Bool;
            const float x = left + (isBool ? 220.0f : 140.0f) + 20.0f * target, y = 260.0f + 156.0f * target;
            if (y < -160 || y > gfx::H + 40) continue;
            const float alpha = i == sel_ ? 1.0f : 0.6f;
            std::string label = r.label;
            while (!label.empty() && label.front() == ' ') label.erase(label.begin());
            const float w = pm::plain(label, x, y, 60, alpha);
            if (isBool) {
                const bool v = r.label == "Fullscreen" ? a.settings.fullscreen : *r.b;
                pm::checkbox({x - 130, y + 30}, v, a.now - changedAt_[size_t(i)], alpha);
            } else {
                // Cut where it would pass the screen's edge (a typed text, issue #192).
                const std::string v = cutToWidth(valueText(r), right - 30 - (x + w + 60), [](const std::string& t) { return pm::plainWidth(t, 60); });
                if (!v.empty()) pm::plain(v, x + w + 60, y, 60, alpha);
            }
        }
        // The description, centred, in a dark box 270 pixels under the middle
        // (translated before it is cut into lines).
        const std::string help = i18n::trText(rows_[size_t(sel_)].help);
        if (!help.empty()) {
            std::vector<std::string> lines;
            std::string cur;
            size_t p = 0;
            while (p < help.size()) {
                size_t q = help.find(' ', p);
                if (q == std::string::npos) q = help.size();
                const std::string word = help.substr(p, q - p);
                const std::string tryLine = cur.empty() ? word : cur + " " + word;
                if (!cur.empty() && pm::vcrWidth(tryLine, 32) > right - left - 100) {
                    lines.push_back(cur);
                    cur = word;
                } else {
                    cur = tryLine;
                }
                p = q + 1;
            }
            if (!cur.empty()) lines.push_back(cur);
            const float lh = 32 * 1.15f, th = lh * float(lines.size());
            float tw = 0;
            for (const std::string& l : lines) tw = std::max(tw, pm::vcrWidth(l, 32));
            // A long one is pulled up (never shrunk) so its box ends on screen.
            const float ty = std::min((gfx::H - th) * 0.5f + 270.0f, gfx::H - th - 25.0f);
            DrawRectangleRec({(gfx::W - tw) * 0.5f - 10, ty - 10, tw + 20, th + 25}, fade(BLACK, 0.6f));
            for (size_t k = 0; k < lines.size(); ++k) pm::vcr(lines[k], gfx::W * 0.5f, ty + lh * float(k), 32, WHITE, 0, 2.4f);
        }
        drawSearch();
        drawTextWindow();
        gfx::endCanvas();
    }

    int cat_ = -1, catSel_ = 0;  // Psych's look: the category open (its header row), or -1
    float catAnim_ = 0, rowAnim_ = 0;
    std::vector<double> changedAt_;  // when each switch was last flipped (its checkbox animates)

    void chooseFolder() {
        App& a = app();
        if (platform::kAndroid) {
            pickingFolder_ = true;
            platform::pickFolder("Choose your Psych Engine or JS Engine folder");
            return;
        }
        const std::string path = platform::pickFolder("Choose your Psych Engine or JS Engine folder");
        if (!path.empty()) setFolder(path);
        else if (a.settings.psychFolder.empty()) {
            a.settings.psychUi = false;
            a.psychReport = "No folder chosen (you can also drop the folder on this window)";
        }
    }
    void setFolder(const std::string& path) {
        App& a = app();
        a.settings.psychFolder = path;
        a.settings.psychUi = true;
        a.applyPsychUi();
        a.saveSettings();
        sfxPlay(Sfx::Confirm);
    }
    // The interface's pictures and sounds come from the most complete Psych
    // Engine / JS Engine copy among the mods (engine packs such as JS Engine or
    // H-Slice): its row says which, or that there is none.
    void refreshFolderHelp() {
        const App& a = app();
        for (Row& r : rows_)
            if (r.label == "  Download PulseForge music") {
                // Where PulseForge's tracks are, how far their download is, or what went wrong (issue #207).
                std::string note;
                if (!a.forgeTracks.empty())
                    note = TextFormat(i18n::trf("%d tracks in %s."), int(a.forgeTracks.size()), platform::displayPath(a.forgeFolder).c_str());
                else if (a.forgeFetch.busy() && a.forgeFetch.packPercent() >= 0)
                    note = TextFormat(i18n::trf("Downloading them from the mods list's pack: %d%%."), a.forgeFetch.packPercent());
                else if (a.forgeFetch.busy())
                    note = TextFormat(i18n::trf("Downloading them: %d of %d."), a.forgeFetch.ready(), a.forgeFetch.total());
                else if (!a.forgeFetch.error().empty())
                    note = i18n::trText("Not downloaded:") + " " + i18n::trText(a.forgeFetch.error());
                r.help = note.empty() ? std::string(kForgeHelp) : i18n::trText(kForgeHelp) + " " + note;
            } else if (r.label == "Psych Engine interface") {
                const std::string base = "Psych's notes, ratings, health and time bars, fonts, pause menu and sounds.";
                if (pickingFolder_) r.help = "Copying the interface files...";
                else if (!a.psychFolderInUse.empty()) r.help = base + " From " + platform::displayPath(a.psychFolderInUse) + ".";
                else if (a.settings.psychUi)
                    r.help = base + " No copy among your mods yet: install an engine pack such as JS Engine or H-Slice (Freeplay > MOD PACKS).";
                else r.help = base;
            }
    }
    bool pickingFolder_ = false;

    // The search (issue #104): every option, and the words typed.
    std::vector<Row> all_;
    std::string search_;
    bool searching_ = false, askingSearch_ = false;
    bool reload_ = false;  // settings imported: the rows built again
public:
    // Export settings and Import settings (issue #104): saves/<Export name>.json
    // (issue #154: several presets side by side, Import picks one).
    static std::string exportFileName() {
        const std::string n = exportNameClean(app().settings.exportName);
        return (n.empty() ? std::string("settings") : n) + ".json";
    }
    static void exportSettings() {
        gOptionsSubScreen = false;  // no screen opened
        App& a = app();
        a.saveSettings();
        std::error_code ec;
        const std::string dir = a.userDir + "saves";
        std::filesystem::create_directories(std::filesystem::path(std::u8string(dir.begin(), dir.end())), ec);
        const std::string path = a.userDir + "saves/" + exportFileName();
        if (a.settings.exportJson(path, GH_DISPLAY_VERSION))
            a.notify(TextFormat(i18n::trf("Settings exported to %s"), platform::displayPath(path).c_str()));
        else
            a.notify(TextFormat(i18n::trf("Could not write %s"), platform::displayPath(path).c_str()));
    }
    static bool importSettings(const std::string& path) {
        gOptionsSubScreen = false;
        App& a = app();
        Settings next = a.settings;
        std::string err;
        if (!next.importJson(path, &err)) {
            a.notify(TextFormat(i18n::trf("Could not import %s: %s"), platform::displayPath(path).c_str(),
                                i18n::trText(err).c_str()));
            return false;
        }
        const bool full = a.settings.fullscreen;
        a.settings = next;
        if (!platform::kMobile && a.settings.fullscreen != full) {  // as F11 would
            a.settings.fullscreen = full;
            a.toggleFullscreen();
        }
        platform::setVsync(a.settings.vsync);
        psychUi().setSmooth(a.settings.antialiasing);
        a.applyPsychUi();
        a.applyNotePalette();
        a.applyLanguage();
        a.applyVolumes();
        a.chooseMenuMusic();
        a.saveSettings();
        a.notify(TextFormat(i18n::trf("Settings imported from %s"), platform::displayPath(path).c_str()));
        return true;
    }

private:
    double noMatchAt_ = -10;  // when a search last found nothing ("No options found")
    static std::string lowered(std::string s) {
        for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
        return s;
    }
    static bool rowMatches(const Row& r, const std::string& q) {
        std::string label = r.label;
        while (!label.empty() && label.front() == ' ') label.erase(label.begin());
        return lowered(label).find(q) != std::string::npos || lowered(std::string(i18n::tr(r.label))).find(q) != std::string::npos;
    }
    // The list for these words: the options whose names (English or in the
    // language) have them, under one SEARCH RESULTS heading; all of them when
    // there are none. Words that find nothing keep the list as it was, saying so.
    void setSearch(const std::string& text) {
        std::string q = text;
        while (!q.empty() && q.back() == ' ') q.pop_back();
        while (!q.empty() && q.front() == ' ') q.erase(q.begin());
        const std::string chosen = rows_.empty() ? std::string() : rows_[size_t(sel_)].label;
        if (q.empty()) {
            search_.clear();
            rows_ = all_;
            sel_ = 1;
            for (int i = 0; i < int(rows_.size()); ++i)
                if (rows_[size_t(i)].kind != Row::Header && rows_[size_t(i)].label == chosen) sel_ = i;
            if (pm::on()) {  // Psych: the category of the option chosen
                cat_ = -1;
                for (int h : headers())
                    if (h < sel_) cat_ = h;
            }
        } else {
            const std::string lq = lowered(q);
            std::vector<Row> found{{Row::Header, "SEARCH RESULTS", ""}};
            for (const Row& r : all_)
                if (r.kind != Row::Header && rowMatches(r, lq)) found.push_back(r);
            search_ = text;
            if (found.size() == 1) {
                noMatchAt_ = app().now;
                return;
            }
            rows_ = std::move(found);
            sel_ = 1;
            for (int i = 1; i < int(rows_.size()); ++i)
                if (rows_[size_t(i)].label == chosen) sel_ = i;
            if (pm::on()) cat_ = 0;
        }
        catSel_ = 0;
        rowAnim_ = anim_ = float(sel_);
        changedAt_.assign(rows_.size(), -10.0);
    }
    // At the window's right edge (issue #200: past the canvas' on a wider screen).
    Rectangle searchBox() const {
        const float r = gfx::visibleRight();
        return pm::on() ? Rectangle{r - 500, 8, 490, 40} : Rectangle{r - 480, 63, 330, 26};
    }
    // The search box: the words typed (a cursor while typing), or how to search.
    // `t` cut, at its end, to `room` wide (an ellipsis where it was cut).
    static std::string cutToWidth(std::string t, float room, const std::function<float(const std::string&)>& widthOf) {
        if (t.empty() || widthOf(t) <= room) return t;
        while (!t.empty() && widthOf(t + "...") > room) edui::popUtf8(t);
        return t + "...";
    }
    // Issue #192: a text option typed (the YT watermark's, the export name):
    // a window over the options with the whole text in it, line after line
    // as long as it gets, the letters it can still take, and its keys - the
    // row behind keeps the value it had until ENTER keeps the new one.
    void drawTextWindow() const {
        if (!typingText_) return;
        const App& a = app();
        const bool yt = textTarget_ == &a.settings.ytWatermarkText, name = textTarget_ == &a.settings.mpName;
        const std::string title(i18n::tr(yt ? "YT watermark" : name ? "Your name" : "Export name"));
        const std::string count = TextFormat("%d / %d", int(textBuf_.size()), yt ? 80 : name ? 24 : 60);
        const std::string keys(i18n::tr(a.touchMode ? "OK keeps it   BACK leaves it" : "ENTER keeps it   ESC leaves it   CTRL+V pastes"));
        i18n::Untranslated asIs;
        DrawRectangleRec({gfx::visibleLeft(), 0, gfx::visibleRight() - gfx::visibleLeft(), gfx::H}, fade(BLACK, 0.55f));
        if (pm::on()) {
            constexpr float size = 32, lh = 36;
            const LineEdit::Width width = [](const std::string& t) { return pm::vcrWidth(t, size); };
            const LineEdit::Lines lines = textEdit_.wrap(width, 980);
            const float h = 120 + lh * float(lines.size());
            const Rectangle b{(gfx::W - 1040) * 0.5f, (gfx::H - h) * 0.5f, 1040, h};
            DrawRectangleRec(b, Color{255, 255, 255, 235});
            DrawRectangleLinesEx(b, 3, Color{0, 120, 255, 255});
            pm::vcr(title, b.x + 30, b.y + 16, size, BLACK, -1, 0);
            pm::vcr(count, b.x + b.width - 30, b.y + 16, 24, fade(BLACK, 0.6f), 1, 0);
            // The whole text, its cursor and selection (issue #194).
            textEdit_.drawLines(lines, width, [](const std::string& t, float x, float y) { pm::vcr(t, x, y, size, BLACK, -1, 0); },
                                b.x + 30, b.y + 62, size, lh, BLACK, Color{0, 120, 255, 90});
            pm::vcr(keys, b.x + 30, b.y + b.height - 38, 20, fade(BLACK, 0.6f), -1, 0);
            return;
        }
        const pf::Palette p = pf::palette();
        constexpr float scale = 1.6f, lh = 26;
        const LineEdit::Width width = [](const std::string& t) { return pf::width(t, scale); };
        const LineEdit::Lines lines = textEdit_.wrap(width, 920);
        const float h = 112 + lh * float(lines.size());
        const Rectangle b{(gfx::W - 980) * 0.5f, (gfx::H - h) * 0.5f, 980, h};
        DrawRectangleRec(b, p.panel);
        DrawRectangleLinesEx(b, 1, p.accent);
        DrawRectangleRec({b.x, b.y, b.width, 4}, p.accent);
        pf::text(title, b.x + 30, b.y + 20, 1.6f, p.title);
        pf::text(count, b.x + b.width - 30, b.y + 24, 1.15f, p.muted, gfx::Align::Right);
        const Color ink = p.text;
        textEdit_.drawLines(lines, width, [ink](const std::string& t, float x, float y) { pf::text(t, x, y, scale, ink); }, b.x + 30, b.y + 58,
                            8.0f * scale, lh, ink, fade(p.accent, 0.45f));
        pf::text(keys, b.x + 30, b.y + b.height - 30, 1.0f, p.muted);
    }
    void drawSearch() const {
        const App& a = app();
        const Rectangle b = searchBox();
        const bool none = a.now - noMatchAt_ < 3.0;
        std::string t;
        const std::string label(i18n::tr("Search"));
        {
            i18n::Untranslated typed;
            t = label + ": " + search_;
            if (!searching_ && search_.empty()) t = label + " (F)";
        }
        i18n::Untranslated already;
        // Typing: the words with their cursor and selection (issue #194).
        const std::string head = label + ": ";
        if (pm::on()) {
            DrawRectangleRec(b, Color{255, 255, 255, 230});
            DrawRectangleLinesEx(b, 2, searching_ ? Color{0, 120, 255, 255} : BLACK);
            if (searching_) {
                pm::vcr(head, b.x + 10, b.y + 6, 24, BLACK, -1, 0);
                const float hx = b.x + 10 + pm::vcrWidth(head, 24);
                searchEdit_.drawWith([](const std::string& s) { return pm::vcrWidth(s, 24); },
                                     [](const std::string& s, float x, float y) { pm::vcr(s, x, y, 24, BLACK, -1, 0); }, hx, b.y + 6, 24,
                                     b.x + b.width - 10 - hx, BLACK, Color{0, 120, 255, 90});
            } else {
                pm::vcr(t, b.x + 10, b.y + 6, 24, BLACK, -1, 0);
            }
        } else {
            const pf::Palette p = pf::palette();
            DrawRectangleRec(b, p.header);
            DrawRectangleLinesEx(b, 1, searching_ ? p.accent : fade(p.accent, 0.5f));
            if (searching_) {
                pf::text(head, b.x + 8, b.y + 9, 1.15f, p.title);
                const float hx = b.x + 8 + pf::width(head, 1.15f);
                const Color ink = p.title;
                searchEdit_.drawWith([](const std::string& s) { return pf::width(s, 1.15f); },
                                     [ink](const std::string& s, float x, float y) { pf::text(s, x, y, 1.15f, ink); }, hx, b.y + 9, 8.0f * 1.15f,
                                     b.x + b.width - 8 - hx, ink, fade(p.accent, 0.45f));
            } else {
                pf::text(pf::fit(t, 1.15f, b.width - 16), b.x + 8, b.y + 9, 1.15f, p.text);
            }
        }
        if (none) {  // as JS Engine's: in the middle for 3 seconds
            const std::string msg(i18n::tr("No options found matching your query"));
            if (pm::on()) pm::vcr(msg, gfx::W * 0.5f, gfx::H * 0.5f - 8, 16 * 1.5f, WHITE, 0, 2.0f);
            else {
                const float w = pf::width(msg, 1.6f);
                DrawRectangleRec({(gfx::W - w) * 0.5f - 16, gfx::H * 0.5f - 22, w + 32, 40}, fade(BLACK, 0.8f));
                pf::text(msg, gfx::W * 0.5f, gfx::H * 0.5f - 6, 1.6f, pf::palette().accent, gfx::Align::Center);
            }
        }
    }
    void move(int d) {
        const int n = int(rows_.size());
        do { sel_ = (sel_ + d + n) % n; } while (rows_[size_t(sel_)].kind == Row::Header);
        gLastOptionsRow = rows_[size_t(sel_)].label;
        sfxPlay(Sfx::Scroll);
    }
    std::vector<Row> rows_;
    int sel_ = 1, slot_ = 0;
    // Options > Language: 0 Auto, then i18n::languages() in order.
    int langIndex_ = 0;
    // Options > Rating names: Auto, Psych, Ranks, the game's own lists, then
    // the mods' (data/ratingQuotes/); one chosen before and not found now is kept.
    std::vector<std::string> ratingNameList_;
    int ratingNameIdx_ = 0;
    void findRatingNames() {
        App& a = app();
        ratingNameList_ = {"Auto", "Psych", "Ranks"};
        for (const auto& b : builtinRatingLists()) ratingNameList_.push_back(b.first);
        for (const RatingListFile& f : findRatingLists(a.ratingRoots())) ratingNameList_.push_back(f.name);
        const std::string& cur = a.settings.ratingNames;
        ratingNameIdx_ = 0;
        for (size_t k = 1; k < ratingNameList_.size(); ++k)
            if (equalsI(ratingNameList_[k], cur)) ratingNameIdx_ = int(k);
        if (!cur.empty() && ratingNameIdx_ == 0) {
            ratingNameList_.push_back(cur);
            ratingNameIdx_ = int(ratingNameList_.size() - 1);
        }
    }
    // Psych 0.7.3's splash skins found (Options > Note splash skin): "Psych", then each one's name.
    std::vector<std::string> splashSkins_;
    int splashSkinIdx_ = 0;
    void findSplashSkins() {
        App& a = app();
        std::vector<std::string> roots = psychUi().roots();
        if (!a.psychFolderInUse.empty()) {
            std::string base = a.psychFolderInUse;
            if (base.back() != '/' && base.back() != '\\') base += '/';
            for (const char* sub : {"assets/shared/", "assets/", ""}) roots.push_back(base + sub);
        }
        for (const std::string& r : a.library.allAssetRoots()) roots.push_back(r);
        splashSkins_ = {"Psych"};
        for (std::string& n : splashSkinNames(roots)) splashSkins_.push_back(std::move(n));
        const std::string& cur = a.settings.splashSkin;
        splashSkinIdx_ = 0;
        for (size_t k = 1; k < splashSkins_.size(); ++k)
            if (equalsI(splashSkins_[k], cur)) splashSkinIdx_ = int(k);
        if (!cur.empty() && splashSkinIdx_ == 0) {  // chosen before, not found now: kept
            splashSkins_.push_back(cur);
            splashSkinIdx_ = int(splashSkins_.size() - 1);
        }
    }
    // Options > HaxePixel's font (issue #139): its pixel letters, Psych's VCR,
    // the game's two fonts, then each .ttf and .otf of the game's fonts/,
    // the Psych copy's assets/fonts/ and the mods' fonts/ folders (kept as a
    // path under the game's folder when it is there).
    std::vector<std::string> showcaseFonts_, showcaseFontNames_;
    int showcaseFontIdx_ = 0;
    // Options > FPS font (issue #104): the same fonts, the game's own first.
    std::vector<std::string> fpsFonts_, fpsFontNames_;
    int fpsFontIdx_ = 0, textFontIdx_ = 0;
    void findShowcaseFonts() {
        namespace fs = std::filesystem;
        App& a = app();
        showcaseFonts_ = {"", "vcr", "ui", "title"};
        showcaseFontNames_ = {"Pixel (HaxePixel's)", "VCR (Psych's)", "Rajdhani (the game's)", "Luckiest Guy (the game's)"};
        auto u8 = [](const fs::path& p) {
            const std::u8string s = p.generic_u8string();
            return std::string(s.begin(), s.end());
        };
        std::vector<std::pair<std::string, std::string>> dirs{{a.base + "fonts/", "fonts"}};
        if (!a.psychFolderInUse.empty()) {
            std::string b = a.psychFolderInUse;
            if (b.back() != '/' && b.back() != '\\') b += '/';
            dirs.push_back({b + "assets/fonts/", "Psych"});
        }
        for (const std::string& r : a.library.allAssetRoots()) {
            const fs::path rp(std::u8string(r.begin(), r.end()));
            dirs.push_back({r + "fonts/", u8(rp.parent_path().filename())});
        }
        std::set<std::string> seen;
        for (const auto& [dir, where] : dirs) {
            std::error_code ec;
            std::vector<fs::path> files;
            for (fs::directory_iterator it(fs::path(std::u8string(dir.begin(), dir.end())), ec), end; !ec && it != end; it.increment(ec))
                if (endsWithI(u8(it->path()), ".ttf") || endsWithI(u8(it->path()), ".otf")) files.push_back(it->path());
            std::sort(files.begin(), files.end());
            for (const fs::path& f : files) {
                std::string full = u8(fs::weakly_canonical(f, ec));
                if (ec) full = u8(f);
                if (!seen.insert(toLower(full)).second) continue;
                std::string base = u8(fs::weakly_canonical(fs::path(std::u8string(a.base.begin(), a.base.end())), ec));
                if (!base.empty() && base.back() != '/') base += '/';
                showcaseFonts_.push_back(!base.empty() && full.rfind(base, 0) == 0 ? full.substr(base.size()) : full);
                showcaseFontNames_.push_back(u8(f.filename()) + " (" + where + ")");
            }
        }
        // The FPS counter's: the game's letters first ("" there), the pixel ones as "pixel".
        fpsFonts_ = {"", "vcr", "title", "pixel"};
        fpsFontNames_ = {"Rajdhani (the game's)", psychUi().font() ? "VCR (Psych's)" : "VCR (Psych's: no Psych copy yet)",
                         "Luckiest Guy (the game's)", "Pixel (HaxePixel's)"};
        fpsFonts_.insert(fpsFonts_.end(), showcaseFonts_.begin() + 4, showcaseFonts_.end());
        fpsFontNames_.insert(fpsFontNames_.end(), showcaseFontNames_.begin() + 4, showcaseFontNames_.end());
        auto pick = [](std::vector<std::string>& paths, std::vector<std::string>& names, const std::string& cur) {
            for (size_t k = 0; k < paths.size(); ++k)
                if (paths[k] == cur) return int(k);
            paths.push_back(cur);  // chosen before, not found now: kept
            names.push_back(cur);
            return int(paths.size() - 1);
        };
        showcaseFontIdx_ = pick(showcaseFonts_, showcaseFontNames_, a.settings.showcaseFont);
        fpsFontIdx_ = pick(fpsFonts_, fpsFontNames_, a.settings.fpsFont);
        textFontIdx_ = pick(fpsFonts_, fpsFontNames_, a.settings.textFont);
    }
    // Frames per second, 1 to 1000 (issue #104), then Unlimited (0) for the frame limit.
    static std::vector<int> fpsChoices(bool unlimited) {
        std::vector<int> v(1000);
        for (int k = 0; k < 1000; ++k) v[size_t(k)] = k + 1;
        if (unlimited) v.push_back(0);
        return v;
    }
    static std::vector<int> stepChoices(int from, int to, int step) {
        std::vector<int> v;
        for (int k = from; k <= to; k += step) v.push_back(k);
        return v;
    }
    static std::vector<std::string> percentNames(int from, int to, int step) {
        std::vector<std::string> v;
        for (int k = from; k <= to; k += step) v.push_back(std::to_string(k) + "%");
        return v;
    }
    static std::vector<std::string> unitNames(int from, int to, int step, const char* unit) {
        std::vector<std::string> v;
        for (int k = from; k <= to; k += step) v.push_back(std::to_string(k) + unit);
        return v;
    }
    // The keys CPU control and Spam all keys can use (issues #243 and #245):
    // none the game takes in a song (F3 debug, F11 full screen, 7, R, ENTER...).
    static std::vector<int> extraKeyCodes() {
        return {KEY_F1, KEY_F2, KEY_F4, KEY_F5, KEY_F6, KEY_F7, KEY_F8, KEY_F9, KEY_F10, KEY_F12, KEY_TAB, KEY_LEFT_SHIFT,
                KEY_RIGHT_SHIFT, KEY_SPACE, KEY_B, KEY_C, KEY_G, KEY_H, KEY_N, KEY_V, KEY_X, KEY_Z, KEY_Q, KEY_E};
    }
    static std::vector<std::string> extraKeyNames() {  // as the Controls screen names them ("Space" in the language)
        std::vector<std::string> v;
        for (int code : extraKeyCodes()) v.push_back(keyName(code));
        return v;
    }
    static std::vector<int> rangeChoices(int from, int to) {
        std::vector<int> v(size_t(to - from + 1));
        for (int k = from; k <= to; ++k) v[size_t(k - from)] = k;
        return v;
    }
    // A row of numbers typed with ENTER: frames per second, Max notes shown.
    static bool fpsRow(const Row& r) { return r.kind == Row::Choice && r.names.empty() && r.choices.size() >= 1000; }
    static std::vector<int> indexChoices(size_t n) {
        std::vector<int> v(n);
        for (size_t k = 0; k < n; ++k) v[k] = int(k);
        return v;
    }
    std::vector<int> splashSkinChoices() const {
        std::vector<int> v(splashSkins_.size());
        for (size_t k = 0; k < v.size(); ++k) v[k] = int(k);
        return v;
    }
    static std::vector<int> langChoices() {
        std::vector<int> v;
        for (size_t k = 0; k <= i18n::languages().size(); ++k) v.push_back(int(k));
        return v;
    }
    static std::vector<std::string> langNames() {
        std::vector<std::string> v{"Auto (device)"};
        for (const i18n::Language& l : i18n::languages()) v.push_back(l.name);
        return v;
    }
    float anim_ = 1;
    bool waiting_ = false;
    bool typingText_ = false, askingText_ = false;  // the YT watermark's text or the export name being typed
    std::string* textTarget_ = nullptr;                 // which of the two
    std::string (*textClean_)(const std::string&) = nullptr;
    bool typingNumber_ = false, askingNumber_ = false;  // a frame rate being typed (textBuf_)
    // The number typed into such a row, within its choices: 1 to 1000 FPS, 1
    // to 20,000 notes (Unlimited / No limit for nothing or 0 where the row has it).
    void setTypedFps(Row& r, const std::string& text) {
        App& a = app();
        long long v = 0;
        for (char c : text)
            if (c >= '0' && c <= '9') v = std::min(v * 10 + (c - '0'), 100000000LL);
        bool unlimited = false;
        long long lo = LLONG_MAX, hi = 1;
        for (int c : r.choices) {
            if (c == 0) unlimited = true;
            else lo = std::min(lo, (long long)c), hi = std::max(hi, (long long)c);
        }
        int want = v <= 0 ? (unlimited ? 0 : *r.i) : int(std::clamp(v, std::min(lo, hi), hi));
        // The nearest of the row's numbers (a Custom width or height: even).
        if (want > 0 && std::find(r.choices.begin(), r.choices.end(), want) == r.choices.end()) {
            long long near = LLONG_MAX;
            int pick = want;
            for (int c : r.choices)
                if (c > 0 && std::llabs((long long)c - want) < near) near = std::llabs((long long)c - want), pick = c;
            want = pick;
        }
        *r.i = want;
        sfxPlay(Sfx::Confirm);
        a.saveSettings();
    }
    std::string textBuf_;
    LineEdit textEdit_, searchEdit_;  // what is typed: its cursor and selection (issue #194)

public:
    // Rebinding: the next key is the binding; typing: the keys are letters.
    bool keyReserved(int) const override { return waiting_ || typingText_ || typingNumber_ || searching_; }
};

// ----------------------------------------------------------- Key bindings --
// The keys of every key count, 1 to 18: the lanes as a song shows them, each
// with its key. LEFT/RIGHT pick a lane (on the top row, the key count), ENTER
// or a tap on a lane waits for its new key, BACKSPACE gives the lane its
// default back, R all of them.

class KeyBindState : public State {
public:
    bool wheelMoves() const override { return true; }  // the wheel moves the selection (issue #104)
    TouchLayout touchLayout() const override {
        TouchLayout t;
        t.keys = {{"FEWER KEYS", KEY_PAGE_DOWN}, {"MORE KEYS", KEY_PAGE_UP}, {"RESET LANE", KEY_DELETE}, {"RESET ALL", KEY_R}};
        return t;
    }
    bool keyReserved(int) const override { return waiting_; }  // the next key is the binding

    void update(double dt) override {
        App& a = app();
        Input& in = a.input;
        Settings& s = a.settings;
        anim_ = approach(anim_, float(lane_), 14.0f, float(dt));
        if (waiting_) {
            const int code = in.firstPressed();
            if (code == KEY_ESCAPE || code == KEY_BACK) {
                waiting_ = false;
                sfxPlay(Sfx::Cancel);
            } else if (code > 0 && code < kPadBase) {
                setKey(s, lane_, code);
                waiting_ = false;
                sfxPlay(Sfx::Confirm);
                a.saveSettings();
            }
            return;
        }
        const int before = keys_;
        if (in.pressed(KEY_PAGE_UP) || (row_ == 0 && in.right())) keys_ = std::min(ek::kTableKeys, keys_ + 1);
        if (in.pressed(KEY_PAGE_DOWN) || (row_ == 0 && in.left())) keys_ = std::max(1, keys_ - 1);
        if (keys_ != before) {
            lane_ = clampv(lane_, 0, keys_ - 1);
            sfxPlay(Sfx::Scroll);
        }
        if (in.up() && row_ == 1) { row_ = 0; sfxPlay(Sfx::Scroll); }
        if (in.down() && row_ == 0) { row_ = 1; sfxPlay(Sfx::Scroll); }
        if (row_ == 1) {
            if (in.left()) { lane_ = (lane_ + keys_ - 1) % keys_; sfxPlay(Sfx::Scroll); }
            if (in.right()) { lane_ = (lane_ + 1) % keys_; sfxPlay(Sfx::Scroll); }
        }
        if (in.accept()) {
            if (row_ == 0) row_ = 1;
            else waiting_ = true;
            sfxPlay(Sfx::Scroll);
        }
        if (in.pressed(KEY_DELETE) || (in.pressed(KEY_BACKSPACE) && row_ == 1)) {
            setKey(s, lane_, 0);
            sfxPlay(Sfx::Cancel);
            a.saveSettings();
            return;
        }
        if (in.pressed(KEY_R)) {
            for (int l = 0; l < keys_; ++l) setKey(s, l, 0);
            sfxPlay(Sfx::Confirm);
            a.saveSettings();
        }
        // A tap or click on a lane: that lane waits for its key.
        if (IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) {
            const Vector2 p = gfx::toCanvas(GetMousePosition());
            for (int l = 0; l < keys_; ++l) {
                const Vector2 c = laneCenter(l);
                if (std::fabs(p.x - c.x) < laneStep() * 0.5f && std::fabs(p.y - c.y) < 90) {
                    lane_ = l;
                    row_ = 1;
                    waiting_ = true;
                    sfxPlay(Sfx::Scroll);
                    return;
                }
            }
        }
        if (in.back() && !in.pressed(KEY_BACKSPACE)) {
            a.saveSettings();
            sfxPlay(Sfx::Cancel);
            a.change(makeOptions());
        }
    }

    void draw() override {
        App& a = app();
        const Settings& s = a.settings;
        gfx::beginCanvas();
        const bool forge = pf::on();
        const pf::Palette fp = pf::palette();
        const char* keys = "UP/DOWN row   LEFT/RIGHT keys or lane   ENTER rebind   BACKSPACE default   R all defaults   ESC back";
        if (forge) {
            pf::frame("KEY BINDINGS", pf::Surface::Controls, keys, a.now);
            pf::panel({150, 118, 980, 546});
        } else {
            drawMenuBackground(a.now, 0x5C9CFF, menuPulse());
            gfx::text(FontId::Title, "KEY BINDINGS", 60, 22, 48, kGold, Align::Left, 2.0f);
        }
        const bool top = row_ == 0;
        const std::string count = TextFormat(i18n::trf(keys_ == 1 ? "<   %d KEY   >" : "<   %d KEYS   >"), keys_);
        if (forge) {
            const Rectangle box{440, 140, 400, 50};
            DrawRectangleRec(box, top ? fp.selected : fp.header);
            DrawRectangleLinesEx(box, 1, top ? fp.accent : fade(fp.accent, 0.35f));
            if (top) DrawRectangleRec({box.x, box.y, 4, box.height}, fp.accent);
            i18n::Untranslated already;
            pf::text(count, 640, 157, 2.0f, top ? fp.title : fp.text, Align::Center);
        } else {
            DrawRectangleRounded({440, 110, 400, 56}, 0.4f, 8, top ? Color{100, 71, 220, 120} : Color{0, 0, 0, 110});
            gfx::text(FontId::Title, count, 640, 116, 38, top ? kGold : kIvory, Align::Center, 2.0f);
        }
        const auto lanes = s.laneKeys(keys_);
        const auto defaults = Settings::defaultLaneKeys(keys_);
        const float size = std::min(96.0f, laneStep() * 0.9f);
        for (int l = 0; l < keys_; ++l) {
            const Vector2 c = laneCenter(l);
            const bool on = row_ == 1 && l == lane_;
            const Rectangle hl{c.x - laneStep() * 0.5f + 2, c.y - 70, laneStep() - 4, 190};
            if (on && forge) {
                DrawRectangleRec(hl, fade(fp.selected, 0.85f));
                DrawRectangleLinesEx(hl, 1, fp.accent);
            } else if (on) {
                DrawRectangleRounded(hl, 0.2f, 8, Color{100, 71, 220, 110});
            }
            gfx::drawNote(gfx::laneDir(keys_, l), {c.x, c.y}, size, on ? 1.0f : 0.75f);
            const int code = l < int(lanes.size()) && !lanes[size_t(l)].empty() ? lanes[size_t(l)][0] : 0;
            const bool changed = l < int(defaults.size()) && !defaults[size_t(l)].empty() && code != defaults[size_t(l)][0];
            const std::string name = on && waiting_ ? std::string("?") : std::string(code ? keyName(code) : "-");
            const float ts = keys_ > 12 ? 20.0f : keys_ > 8 ? 24.0f : 30.0f;
            if (forge) {  // as big as the lane lets it be
                const float sc = std::clamp((laneStep() - 10) / std::max(8.0f, pf::width(name, 1.0f)), 0.75f, ts / 13.0f);
                pf::text(name, c.x, c.y + 70, sc, on ? fp.title : (changed ? fp.accent : fp.text), Align::Center);
            } else {
                gfx::text(FontId::Ui, name, c.x, c.y + 64, ts, on ? WHITE : (changed ? kGold : kIvory), Align::Center, 1.5f);
            }
        }
        std::string help = waiting_ ? "Press the key for this lane (ESC: keep the one it has)"
                                    : forge ? "Lanes for charts with this many keys. Violet: a key you chose."
                                            : "Lanes for charts with this many keys. Gold: a key you chose.";
        if (keys_ == 4 && !waiting_) help = "4 keys: also in Options > CONTROLS, with a second key for each lane.";
        if (forge) {
            pf::statusBar(help, waiting_ ? fp.accent : pf::kGood);
            gfx::endCanvas();
            return;
        }
        DrawRectangleRec({0, gfx::H - 84, gfx::W, 44}, Color{0, 0, 0, 120});
        gfx::text(FontId::Ui, help, gfx::W / 2, gfx::H - 76, 24, kIvory, Align::Center);
        if (!a.touchMode) {
            DrawRectangleRec({0, gfx::H - 40, gfx::W, 40}, Color{0, 0, 0, 150});
            gfx::text(FontId::Ui, keys, gfx::W / 2, gfx::H - 33, 22, Color{220, 214, 235, 255}, Align::Center);
        }
        gfx::endCanvas();
    }

private:
    // PulseForge's rails take the sides: the lanes stay inside its panel.
    float laneStep() const { return pf::on() ? std::min(110.0f, 940.0f / float(keys_)) : std::min(130.0f, 1180.0f / float(keys_)); }
    Vector2 laneCenter(int lane) const {
        const float w = laneStep() * float(keys_);
        return {640.0f - w * 0.5f + laneStep() * (float(lane) + 0.5f), pf::on() ? 360.0f : 330.0f};
    }
    void setKey(Settings& s, int lane, int code) {
        if (keys_ == 4) {
            const Settings d;
            s.keys4[lane][0] = code ? code : d.keys4[lane][0];
            return;
        }
        std::vector<int>& v = s.laneBinds[keys_];
        v.resize(size_t(keys_), 0);
        v[size_t(lane)] = code;
    }
    int keys_ = 9, lane_ = 0, row_ = 1;
    float anim_ = 0;
    bool waiting_ = false;
};

// ------------------------------------------------------------ Calibration --

class CalibrationState : public State {
public:
    bool wantsMenuMusic() const override { return false; }
    TouchLayout touchLayout() const override {
        TouchLayout t;
        t.pad = false;
        t.tapCode = KEY_SPACE;  // tap anywhere on the beat
        t.keys = {{"APPLY", KEY_ENTER}, {"RESET", KEY_R}, {"CANCEL", KEY_ESCAPE}};
        return t;
    }
    void enter() override {
        App& a = app();
        a.stopMenuMusic();
        // 16 beats at 120 BPM, accent on every bar.
        synth::Stereo s(size_t(8.0 * synth::SR));
        for (int b = 0; b < 16; ++b) {
            synth::bell(s, nullptr, b * 0.5, b % 4 == 0 ? 88 : 81, 0.9f, 0);
            synth::kick(s, b * 0.5, 0.5f, 0.6f);
        }
        auto pcm = std::make_shared<Pcm>();
        pcm->channels = 2;
        pcm->data = synth::toPcm16(s, 0.8f);
        a.mixer.setTracks(pcm, nullptr, nullptr);
        a.mixer.setRate(1.0);
        a.mixer.setLoop(true, 0, 8.0);
        a.mixer.play(0);
    }
    void update(double) override {
        App& a = app();
        const double clock = a.mixer.time(a.now) * 1000.0;
        for (const InputEvent& e : a.input.events()) {
            if (!e.down) continue;
            if (e.code == KEY_ESCAPE || e.code == KEY_BACKSPACE) {
                sfxPlay(Sfx::Cancel);
                a.change(makeOptions());
                return;
            }
            if (e.code == KEY_ENTER) {
                if (taps_.size() >= 4) {
                    a.settings.offsetMs = float(std::lround(mean()));
                    a.saveSettings();
                    sfxPlay(Sfx::Confirm);
                }
                a.change(makeOptions());
                return;
            }
            if (e.code == KEY_R) { taps_.clear(); continue; }
            const double t = clock - (a.now - e.t) * 1000.0;
            const double k = std::round(t / 500.0);
            const double diff = t - k * 500.0;
            taps_.push_back(diff);
            if (taps_.size() > 24) taps_.erase(taps_.begin());
            lastTap_ = a.now;
        }
        clock_ = clock;
    }
    void draw() override {
        App& a = app();
        gfx::beginCanvas();
        const bool forge = pf::on();
        const pf::Palette fp = pf::palette();
        const char* keys = a.touchMode ? "APPLY needs 4+ taps" : "ENTER apply (needs 4+ taps)   R reset   ESC cancel";
        const char* how = a.touchMode ? "Tap the screen on every beat you HEAR (not see). Keep going for a few bars."
                                      : "Tap any key on every beat you HEAR (not see). Keep going for a few bars.";
        if (forge) {
            pf::frame("CALIBRATE OFFSET", pf::Surface::Generic, keys, a.now);
            pf::text(how, gfx::W / 2, 132, 1.45f, fp.text, Align::Center);
        } else {
            drawMenuBackground(a.now, 0x5CC8FF, 0);
            gfx::text(FontId::Title, "CALIBRATE OFFSET", gfx::W / 2, 40, 48, kGold, Align::Center, 2.0f);
            gfx::text(FontId::Ui, how, gfx::W / 2, 110, 28, kIvory, Align::Center, 1.5f);
        }
        // visual metronome, compensated with the current offset
        const double vis = clock_ - a.settings.offsetMs;
        const double frac = std::fmod(vis / 500.0 + 1000.0, 1.0);
        const float pulse = float(std::exp(-frac * 7.0));
        const Color beat = forge ? fp.accent : kGold;
        gfx::glow({640, 330}, 120 + 60 * pulse, fade(beat, 0.4f + 0.4f * pulse));
        DrawCircleV({640, 330}, 50 + 14 * pulse, fade(beat, 0.85f));
        gfx::drawReceptor(gfx::kDown, {640, 520}, 90, WHITE);
        for (int k = -1; k < 6; ++k) {
            const double beatT = (std::floor(vis / 500.0) + k) * 500.0;
            const float y = 520 + float(beatT - vis) * 0.45f * 2.0f;
            if (y > 520 - 60 && y < 760) gfx::drawNote(gfx::kDown, {640, y}, 90);
        }
        std::string res = "Taps: 0";
        if (!taps_.empty()) {
            double sd = 0;
            const double m = mean();
            for (double t : taps_) sd += (t - m) * (t - m);
            sd = std::sqrt(sd / double(taps_.size()));
            res = TextFormat(i18n::trf("Average: %+.0f ms    Spread: %.0f ms    Taps: %d"), m, sd, int(taps_.size()));
        }
        const std::string now = TextFormat(i18n::trf("Current offset: %+d ms"), int(a.settings.offsetMs));
        if (forge) {
            i18n::Untranslated already;
            pf::text(res, gfx::W / 2, 412, 2.0f, fp.title, Align::Center);
            pf::text(now, gfx::W / 2, 452, 1.3f, fp.muted, Align::Center);
            if (a.touchMode) pf::statusBar(keys, pf::kGood);  // the buttons say the rest
            gfx::endCanvas();
            return;
        }
        gfx::text(FontId::Ui, res, gfx::W / 2, 410, 34, WHITE, Align::Center, 1.5f);
        gfx::text(FontId::Ui, now, gfx::W / 2, 450, 24, fade(kIvory, 0.7f), Align::Center);
        DrawRectangleRec({0, gfx::H - 40, gfx::W, 40}, Color{0, 0, 0, 150});
        gfx::text(FontId::Ui, keys, gfx::W / 2, gfx::H - 33, 22, Color{220, 214, 235, 255}, Align::Center);
        gfx::endCanvas();
    }

private:
    double mean() const {
        double s = 0;
        for (double t : taps_) s += t;
        return taps_.empty() ? 0 : s / double(taps_.size());
    }
    std::vector<double> taps_;
    double clock_ = 0, lastTap_ = 0;
};


// ------------------------------------------------------------ note colors --

// Psych's Note Colors: each direction's main colour, highlight and outline
// (the three channels of Psych 0.7's colour-template note skins), changed by
// hue, saturation and brightness. The notes show the Psych interface's skin
// when it is on. Issue #104 adds JS Engine's quants - the Quant-Based
// preset's colours, three for each beat division (TAB switches the set) -
// a palette to pick from, copy and paste, a hex code typed in, resets of a
// colour, a note or all, and presets of the player's own (top right).
class NoteColorsState : public State {
public:
    bool usesMouse() const override { return true; }  // Options > Hide the cursor leaves it here (issue #197)
    // Touchscreens (issue #55): every action has a button on the screen; a
    // tap on a note picks it, a finger on a bar or the palette sets a colour.
    TouchLayout touchLayout() const override {
        TouchLayout t;
        t.pad = false;
        t.keys = {{"BACK", KEY_ESCAPE}};
        return t;
    }
    // Typing a hex code or a preset's name: the keys are the text's.
    bool keyReserved(int) const override { return typing_ != Typing::None; }
    void enter() override {
        const Settings& s = app().settings;
        quants_ = s.colorPreset() == notecolor::kQuant;  // the set songs show now
        loadHsv();
        psychUi().setPalette(s.noteColors);  // the colours being set, even with Enable note colors off
        strip_ = float(firstShown());
    }
    void update(double dt) override {
        App& a = app();
        Input& in = a.input;
        const bool shift = in.isDown(KEY_LEFT_SHIFT) || in.isDown(KEY_RIGHT_SHIFT);
        strip_ = approach(strip_, float(firstShown()), 12.0f, float(dt));
        if (asking_) {  // phones and tablets: the system's text box
            std::string text;
            const platform::TextAsk st = platform::textStatus(&text);
            if (st == platform::TextAsk::Done || st == platform::TextAsk::Cancelled) {
                asking_ = false;
                platform::resetText();
                const Typing what = typing_;
                typing_ = Typing::None;
                if (st == platform::TextAsk::Done) finishTyping(what, text);
            }
            return;
        }
        if (typing_ != Typing::None) {
            // The cursor, the selection and the clipboard (issue #194): a hex
            // code's six digits (in capitals), or a name of 40 bytes without '|'.
            if (typing_ == Typing::Hex) {
                lineEdit_.keys(in, [](char32_t c) { return c < 128 && std::isxdigit(int(c)); }, 6);
                for (char& c : lineEdit_.text) c = char(std::toupper(static_cast<unsigned char>(c)));
            } else {
                lineEdit_.keys(in, [](char32_t c) { return c != '|'; }, 40);
            }
            lineEdit_.mouseDrawn(in);
            buf_ = lineEdit_.text;
            if (in.pressed(KEY_ESCAPE)) {
                typing_ = Typing::None;
                sfxPlay(Sfx::Cancel);
            } else if (in.pressed(KEY_ENTER) || in.pressed(KEY_KP_ENTER)) {
                const Typing what = typing_;
                typing_ = Typing::None;
                finishTyping(what, buf_);
            }
            return;
        }
        if (in.back() && !in.pressed(KEY_BACKSPACE)) {
            a.saveSettings();
            a.applyNotePalette();
            sfxPlay(Sfx::Cancel);
            a.change(makeOptions());
            return;
        }
        if (in.pressed(KEY_TAB)) {
            if (quants_) {  // then Psych 0.6.3's (issue #150)
                to063();
                return;
            }
            switchSet();
        }
        if (in.pressed(KEY_Q) || in.pressed(KEY_PAGE_UP)) pick(sel() - 1);
        if (in.pressed(KEY_E) || in.pressed(KEY_PAGE_DOWN)) pick(sel() + 1);
        // The arrows alone (W/A/S/D and the other letters are shortcuts here).
        if (in.arrowUp()) { row_ = (row_ + 8) % 9; sfxPlay(Sfx::Scroll); }
        if (in.arrowDown()) { row_ = (row_ + 1) % 9; sfxPlay(Sfx::Scroll); }
        const int step = in.arrowLeft() ? -1 : in.arrowRight() ? 1 : 0;
        if (step) {
            float& v = hsvAt(sel(), row_ / 3)[size_t(row_ % 3)];
            v = row_ % 3 == 0 ? std::fmod(v + step * (shift ? 30.0f : 3.0f) + 360.0f, 360.0f)
                              : clampv(v + step * (shift ? 0.1f : 0.02f), 0.0f, 1.0f);
            apply();
        }
        if (in.pressed(KEY_C)) copy(shift);
        if (in.pressed(KEY_V)) paste();
        if (in.pressed(KEY_H)) startHex();
        if (in.pressed(KEY_R)) reset(shift ? Reset::Note : Reset::Colour);
        if (in.pressed(KEY_T)) reset(Reset::All);
        if (in.pressed(KEY_S)) startSave();
        if (in.pressed(KEY_L)) loadPreset();
        if (in.pressed(KEY_DELETE)) deletePreset();
        if (in.pressed(KEY_LEFT_BRACKET)) pickPreset(presetSel_ - 1);
        if (in.pressed(KEY_RIGHT_BRACKET)) pickPreset(presetSel_ + 1);
        mouse(in);
    }
    void draw() override {
        App& a = app();
        const Settings& s = a.settings;
        const PsychUi& ui = psychUi();
        gfx::beginCanvas();
        const bool forge = pf::on();
        const pf::Palette fp = pf::palette();
        const Color gold = forge ? fp.accent : kGold, ivory = forge ? fp.text : kIvory;
        const char* keys =
            "TAB set (then 0.6.3)   Q/E note   ARROWS bars   C/V copy/paste   H hex   R reset (SHIFT note, T all)   S/L/DEL preset   ESC back";
        if (forge) {
            pf::frame("NOTE COLORS", pf::Surface::Generic, keys, a.now);
        } else {
            drawMenuBackground(a.now, 0x5C9CFF, menuPulse());
            DrawRectangleRec({0, 0, gfx::W, gfx::H}, fade(BLACK, 0.35f));
            gfx::text(FontId::Title, "NOTE COLORS", 60, 18, 44, kGold, Align::Left, 2.0f);
        }
        const Vector2 m = gfx::toCanvas(GetMousePosition());

        // The two sets, and what songs show of them now.
        static const char* tabs[3] = {"ARROWS", "QUANTS", "0.6.3"};
        for (int t = 0; t < 3; ++t) button(tabBox(t), tabs[t], CheckCollisionPointRec(m, tabBox(t)), t < 2 && (t == 1) == quants_);
        const char* note = !s.noteColorsOn ? "Enable note colors is off: songs show Psych's colours."
                           : !quants_ && ui.fixedColours() ? "This skin has its own colours: songs use the 0.6.3 tab's."
                           : quants_ && s.colorPreset() != notecolor::kQuant ? "Songs show these with Note color preset: Quant-Based."
                           : !quants_ && s.colorPreset() != notecolor::kNormal ? "Songs show these with Note color preset: Normal."
                                                                                : "";
        if (*note) {
            i18n::Untranslated already;
            const std::vector<std::string> lines = wrapPlain(std::string(i18n::tr(note)), 16, 320);
            for (size_t k = 0; k < lines.size() && k < 2; ++k)
                label(lines[k], 560, tabBox(0).y + (lines.size() > 1 ? 0.0f : 8.0f) + 18.0f * float(k), 16, fade(ivory, 0.8f), Align::Left, 1.0f);
        }

        // The notes: the four directions, or the twenty divisions (seven at a time).
        const Vector2 o = gfx::canvasOrigin();
        const float cs = gfx::canvasScale();
        const Rectangle strip = stripArea();
        BeginScissorMode(int(o.x + strip.x * cs), int(o.y + strip.y * cs), int(strip.width * cs), int(strip.height * cs));
        for (int i = 0; i < count(); ++i) {
            const Rectangle b = noteBox(i);
            if (b.x + b.width < strip.x || b.x > strip.x + strip.width) continue;
            const Vector2 c{b.x + b.width * 0.5f, b.y + b.height * 0.5f};
            const bool on = i == sel();
            if (on && forge) DrawRectangleLinesEx(b, 2, gold);
            else if (on) DrawRectangleRoundedLinesEx(b, 0.15f, 8, 3, kGold);
            const uint32_t* col = colorsOf(i);
            const int dir = i % 4;
            const float size = b.width * 0.8f;
            bool drawn = false;
            if (!quants_ && !ui.fixedColours()) {
                ui.beginDir(dir);
                drawn = ui.note(dir, c, size, 1, 0);
                ui.endDir();
            } else if (ui.colourTemplate()) {
                ui.beginColours(col);
                drawn = ui.note(dir, c, size, 1, 0);
                ui.endColours();
            } else if (ui.active()) {  // colours of its own: swapped to the main one
                ui.beginTinted(dir);
                drawn = ui.note(dir, c, size, 1, 0, col[0]);
                ui.endDir();
            }
            if (!drawn) {  // no Psych skin: the three colours as rings
                DrawCircleV(c, size * 0.43f, rgb(col[2]));
                DrawCircleV(c, size * 0.37f, rgb(col[0]));
                DrawCircleV({c.x - size * 0.12f, c.y - size * 0.12f}, size * 0.08f, rgb(col[1]));
            }
            static const char* dirs[4] = {"LEFT", "DOWN", "UP", "RIGHT"};
            i18n::Untranslated names;  // 4th, 8th... as JS Engine writes them
            const std::string name = quants_ ? notecolor::quantName(i) : std::string(i18n::tr(dirs[i]));
            label(name, c.x, b.y + b.height + 4, 18, on ? gold : ivory, Align::Center, 1.0f);
        }
        EndScissorMode();
        if (quants_) {  // more on either side
            if (strip_ > 0.05f) label("<", strip.x - 18, strip.y + 40, 30, gold, Align::Center, 1.0f);
            if (strip_ < float(count() - kShown) - 0.05f) label(">", strip.x + strip.width + 18, strip.y + 40, 30, gold, Align::Center, 1.0f);
        }

        // The selected note's colours and their bars.
        static const char* channels[3] = {"Main", "Highlight", "Outline"};
        static const char* parts[3] = {"Hue", "Saturation", "Brightness"};
        for (int r = 0; r < 9; ++r) {
            const Rectangle b = bar(r);
            const int ch = r / 3, part = r % 3;
            if (part == 0) {
                const uint32_t c = colorsOf(sel())[ch];
                label(channels[ch], 60, b.y - 4, 24, row_ / 3 == ch ? gold : ivory, Align::Left, 1.5f);
                const Rectangle sw = swatchBox(ch);
                DrawRectangleRounded(sw, 0.3f, 6, rgb(c));
                if (row_ / 3 == ch) DrawRectangleRoundedLinesEx(sw, 0.3f, 6, 2, gold);
                i18n::Untranslated hex;
                label(TextFormat("#%06X", unsigned(c)), sw.x + sw.width * 0.5f, sw.y + sw.height + 6, 16, ivory, Align::Center, 1.0f);
            }
            // The bar shows what each value would give.
            const std::array<float, 3>& h = hsvAt(sel(), ch);
            for (int i = 0; i < 48; ++i) {
                const float f = (i + 0.5f) / 48.0f;
                Vector3 q{h[0], h[1], h[2]};
                if (part == 0) q.x = f * 360.0f;
                else if (part == 1) q.y = f;
                else q.z = f;
                DrawRectangleRec({b.x + b.width * i / 48.0f, b.y, b.width / 48.0f + 1, b.height}, ColorFromHSV(q.x, q.y, q.z));
            }
            const float v = part == 0 ? h[0] / 360.0f : h[size_t(part)];
            DrawRectangleLinesEx(b, r == row_ ? 2.5f : 1.0f, r == row_ ? gold : fade(ivory, 0.5f));
            DrawRectangleRec({b.x + b.width * v - 3, b.y - 5, 6, b.height + 10}, WHITE);
            label(parts[part], b.x - 14, b.y - 1, 18, r == row_ ? gold : fade(ivory, 0.8f), Align::Right, 1.0f);
        }

        // Presets, top right: the saved ones of this set.
        const Rectangle pl = presetPanel();
        if (forge) pf::panel(pl);
        else DrawRectangleRounded(pl, 0.06f, 8, Color{0, 0, 0, 140});
        label("PRESETS", pl.x + 12, pl.y + 6, 20, gold, Align::Left, 1.5f);
        const std::vector<int> rows = presetRows();
        if (rows.empty()) {
            i18n::Untranslated already;
            const std::vector<std::string> lines = wrapPlain(std::string(i18n::tr("No presets yet: S saves these colours as one.")), 18, pl.width - 24);
            for (size_t k = 0; k < lines.size() && k < 4; ++k) label(lines[k], pl.x + 12, pl.y + 40 + 22.0f * float(k), 18, fade(ivory, 0.7f), Align::Left, 1.0f);
        }
        const int top = presetTop(int(rows.size()));
        for (int k = 0; k < kPresetRows && top + k < int(rows.size()); ++k) {
            const Rectangle rb = presetRow(k);
            const bool on = top + k == presetSel_;
            if (on) DrawRectangleRec(rb, forge ? fp.selected : Color{100, 71, 220, 150});
            i18n::Untranslated name;
            label(fitWidth(a.settings.colorPresets[size_t(rows[size_t(top + k)])].name, rb.width - 16), rb.x + 8, rb.y + 2, 18,
                  on ? gold : ivory, Align::Left, 1.0f);
        }
        static const char* presetButtons[3] = {"SAVE", "LOAD", "DELETE"};
        for (int k = 0; k < 3; ++k) button(presetButton(k), presetButtons[k], CheckCollisionPointRec(m, presetButton(k)), false);

        // The palette (JS Engine's), and the buttons.
        for (int r = 0; r < notecolor::kPaletteRows; ++r)
            for (int c = 0; c < notecolor::kPaletteColumns; ++c) DrawRectangleRec(paletteBox(r, c), rgb(notecolor::kPalette[r][c]));
        const Rectangle pa = paletteArea();
        DrawRectangleLinesEx({pa.x - 2, pa.y - 2, pa.width + 4, pa.height + 4}, 1.5f, fade(ivory, 0.6f));
        for (int r = 0; r < notecolor::kPaletteRows; ++r)
            for (int c = 0; c < notecolor::kPaletteColumns; ++c)
                if (CheckCollisionPointRec(m, paletteBox(r, c))) DrawRectangleLinesEx(paletteBox(r, c), 2, WHITE);
        for (int k = 0; k < kButtons; ++k) button(actionButton(k), kButtonNames[k], CheckCollisionPointRec(m, actionButton(k)), false);

        // What the last action did.
        if (!status_.empty() && a.now - statusAt_ < 4.0) {
            const float al = saturate(float(4.0 - (a.now - statusAt_)));
            i18n::Untranslated already;  // in the player's language already, with names they typed
            const std::vector<std::string> lines = wrapPlain(status_, 18, 340);
            for (size_t k = 0; k < lines.size() && k < 3; ++k) label(lines[k], 900, statusY() + 22.0f * float(k), 18, fade(statusOk_ ? ivory : Color{255, 154, 154, 255}, al), Align::Left, 1.0f);
        }

        // Typing a hex code or a name.
        if (typing_ != Typing::None) {
            DrawRectangleRec({0, 0, gfx::W, gfx::H}, fade(BLACK, 0.55f));
            const Rectangle box{gfx::W * 0.5f - 300, gfx::H * 0.5f - 70, 600, 140};
            if (forge) pf::panel(box);
            else {
                DrawRectangleRounded(box, 0.1f, 8, Color{12, 16, 40, 240});
                DrawRectangleRoundedLinesEx(box, 0.1f, 8, 2, kGold);
            }
            label(typing_ == Typing::Hex ? "Hex colour (RRGGBB):" : "Preset name:", box.x + 24, box.y + 18, 22, gold, Align::Left, 1.0f);
            // What is typed, its cursor and selection (issue #194).
            lineEdit_.drawWith([](const std::string& t) { return textWidth(t, 28); },
                               [this, ivory](const std::string& t, float x, float y) { label(t, x, y, 28, ivory, Align::Left, 1.0f); },
                               box.x + 24, box.y + 56, 28, box.width - 48, ivory);
            label("ENTER keep   ESC cancel", box.x + box.width - 24, box.y + box.height - 30, 18, fade(ivory, 0.7f), Align::Right, 1.0f);
        }

        if (!a.touchMode && !forge) {
            DrawRectangleRec({0, gfx::H - 34, gfx::W, 34}, Color{0, 0, 0, 150});
            // Smaller when a language makes it wider than the screen.
            const std::string shown(i18n::trText(keys));
            i18n::Untranslated already;
            const float w = gfx::measure(FontId::Ui, shown, 18).x, size = w > gfx::W - 40 ? std::max(12.0f, 18 * (gfx::W - 40) / w) : 18;
            gfx::text(FontId::Ui, shown, gfx::W / 2, gfx::H - 17 - size * 0.67f, size, Color{220, 214, 235, 255}, Align::Center);
        }
        gfx::endCanvas();
    }

private:
    enum class Typing { None, Hex, Name };
    enum class Reset { Colour, Note, All };
    static constexpr int kShown = 7;       // quants in view at once
    static constexpr int kPresetRows = 6;  // presets in view at once
    static constexpr int kButtons = 6;
    static constexpr const char* kButtonNames[kButtons] = {"COPY", "PASTE", "RESET COLOR", "RESET NOTE", "RESET ALL", "TYPE HEX"};

    bool quants_ = false;  // the quants' colours (else the arrows')
    int sel_[2] = {0, 0};  // the note picked in each set
    int row_ = 0;          // the bar: channel x 3 + hue/saturation/brightness
    // Each note's channels as hue (degrees), saturation and brightness: a
    // grey keeps the hue it had while its saturation is 0.
    std::vector<std::array<float, 3>> hsv_;
    float strip_ = 0;  // the first quant in view (eased)
    int presetSel_ = 0;
    int deleteArmed_ = -1;  // DEL once: the preset a second DEL deletes
    double deleteAt_ = -10;
    Typing typing_ = Typing::None;
    bool asking_ = false;
    std::string buf_;
    LineEdit lineEdit_;  // buf_ as typed: its cursor and selection (issue #194)
    std::string status_;
    bool statusOk_ = true;
    double statusAt_ = -10;
    // The game's own clipboard: phones have no system one the game can reach.
    static inline std::string clip_;

    static Color rgb(uint32_t c) { return Color{(unsigned char)(c >> 16), (unsigned char)(c >> 8), (unsigned char)c, 255}; }
    static std::array<float, 3> toHsv(uint32_t c) {
        const Vector3 v = ColorToHSV(rgb(c));
        return {v.x, v.y, v.z};
    }
    static float below() { return pf::on() ? 28.0f : 0.0f; }  // under PulseForge's header band
    int count() const { return quants_ ? notecolor::kQuantCount : 4; }
    int sel() const { return sel_[quants_ ? 1 : 0]; }
    uint32_t* colorsOf(int i) const {
        Settings& s = app().settings;
        return quants_ ? s.quantColors[i] : s.noteColors[i];
    }
    const uint32_t* defaultsOf(int i) const {
        static const Settings psych;
        return quants_ ? notecolor::kDefaultQuantColors[i] : psych.noteColors[i];
    }
    std::array<float, 3>& hsvAt(int i, int ch) { return hsv_[size_t(i * 3 + ch)]; }
    const std::array<float, 3>& hsvAt(int i, int ch) const { return hsv_[size_t(i * 3 + ch)]; }
    void loadHsv() {
        hsv_.assign(size_t(count() * 3), {0, 0, 0});
        for (int i = 0; i < count(); ++i)
            for (int k = 0; k < 3; ++k) hsvAt(i, k) = toHsv(colorsOf(i)[k]);
    }

    // Layout (1280 x 720).
    Rectangle tabBox(int t) const { return {60.0f + 160.0f * float(t), 78 + below(), 150, 34}; }
    Rectangle stripArea() const { return {60, 120 + below(), 800, 156}; }
    Rectangle noteBox(int i) const {
        const Rectangle s = stripArea();
        if (!quants_) return {s.x + 95.0f + 160.0f * float(i), s.y + 6, 130, 130};
        return {s.x + 8.0f + 114.0f * (float(i) - strip_), s.y + 14, 100, 100};
    }
    int firstShown() const { return quants_ ? std::clamp(sel() - 3, 0, count() - kShown) : 0; }
    Rectangle bar(int r) const { return {380, 300.0f + below() + float(r / 3) * 120.0f + float(r % 3) * 34.0f, 480, 22}; }
    Rectangle swatchBox(int ch) const { return {60, 326.0f + below() + float(ch) * 120.0f, 120, 40}; }
    Rectangle presetPanel() const { return {900, 78 + below(), 340, 232}; }
    Rectangle presetRow(int k) const { return {908, 112 + below() + 24.0f * float(k), 324, 24}; }
    Rectangle presetButton(int k) const { return {908.0f + 110.0f * float(k), 268 + below(), 104, 32}; }
    Rectangle paletteArea() const { return {902, 324 + below(), 336, 84}; }
    Rectangle paletteBox(int r, int c) const { return {902.0f + 21.0f * float(c), 324 + below() + 21.0f * float(r), 21, 21}; }
    Rectangle actionButton(int k) const { return {900.0f + 172.0f * float(k % 2), 422 + below() + 42.0f * float(k / 2), 166, 34}; }
    float statusY() const { return 546 + below(); }
    int presetTop(int n) const { return std::clamp(presetSel_ - kPresetRows / 2, 0, std::max(0, n - kPresetRows)); }

    void label(std::string_view t, float x, float y, float size, Color c, Align al, float spacing) const {
        if (pf::on()) pf::sized(t, x, y, size, c, al);
        else gfx::text(FontId::Ui, t, x, y, size, c, al, spacing);
    }
    // How wide a text is as label() draws it (PulseForge's letters or the game's).
    static float textWidth(const std::string& t, float size) {
        return pf::on() ? pf::width(t, size / 13.0f) : gfx::measure(FontId::Ui, t, size).x;
    }
    // Words on lines within `width`, as they are (not translated again).
    static std::vector<std::string> wrapPlain(const std::string& text, float size, float width) {
        std::vector<std::string> lines;
        std::string cur;
        size_t i = 0;
        while (i < text.size()) {
            size_t j = text.find(' ', i);
            if (j == std::string::npos) j = text.size();
            const std::string word = text.substr(i, j - i);
            const std::string tryLine = cur.empty() ? word : cur + " " + word;
            if (!cur.empty() && textWidth(tryLine, size) > width) {
                lines.push_back(cur);
                cur = word;
            } else {
                cur = tryLine;
            }
            i = j + 1;
        }
        if (!cur.empty()) lines.push_back(cur);
        return lines;
    }
    static std::string fitWidth(const std::string& t, float w) {
        if (textWidth(t, 18) <= w) return t;
        std::string s = t;
        while (!s.empty() && textWidth(s + "...", 18) > w) edui::popUtf8(s);
        return s + "...";
    }
    void button(Rectangle b, const char* text, bool hot, bool on) const {
        const bool forge = pf::on();
        // Smaller when a language makes the word wider than the button.
        const std::string shown(i18n::tr(text));
        i18n::Untranslated already;
        const float most = forge ? 16.0f : 20.0f, w = textWidth(shown, most);
        const float size = w > b.width - 10 ? std::max(9.0f, most * (b.width - 10) / w) : most;
        if (forge) {
            const pf::Palette fp = pf::palette();
            DrawRectangleRec(b, on ? fp.selected : hot ? fade(fp.selected, 0.6f) : fp.header);
            DrawRectangleLinesEx(b, 1, fp.accent);
            pf::sized(shown, b.x + b.width * 0.5f, b.y + (b.height - size) * 0.5f, size, on ? fp.title : fp.text, Align::Center);
            return;
        }
        DrawRectangleRounded(b, 0.3f, 6, on ? Color{100, 71, 220, 220} : hot ? Color{70, 50, 150, 200} : Color{0, 0, 0, 150});
        DrawRectangleRoundedLinesEx(b, 0.3f, 6, 1.5f, fade(kGold, on || hot ? 0.9f : 0.5f));
        gfx::text(FontId::Ui, shown, b.x + b.width * 0.5f, b.y + (b.height - size) * 0.5f, size, on ? kGold : kIvory, Align::Center, 1.0f);
    }
    void say(std::string text, bool ok) {
        status_ = std::move(text);
        statusOk_ = ok;
        statusAt_ = app().now;
        sfxPlay(ok ? Sfx::Confirm : Sfx::Cancel);
    }

    // The selected note's colours from its bars, into the settings.
    void apply() {
        uint32_t* c = colorsOf(sel());
        for (int k = 0; k < 3; ++k) {
            const std::array<float, 3>& q = hsvAt(sel(), k);
            const Color v = ColorFromHSV(q[0], q[1], q[2]);
            c[k] = uint32_t(v.r) << 16 | uint32_t(v.g) << 8 | v.b;
        }
        if (!quants_) psychUi().setPalette(app().settings.noteColors);
    }
    void setColour(int i, int ch, uint32_t rgbValue) {
        colorsOf(i)[ch] = rgbValue & 0xFFFFFFu;
        hsvAt(i, ch) = toHsv(rgbValue);
        if (!quants_) psychUi().setPalette(app().settings.noteColors);
    }
    void to063() {
        App& a = app();
        a.saveSettings();
        a.applyNotePalette();
        sfxPlay(Sfx::Scroll);
        a.change(makeNoteColors063());
    }
    void switchSet() {
        quants_ = !quants_;
        loadHsv();
        strip_ = float(firstShown());
        presetSel_ = 0;
        deleteArmed_ = -1;
        sfxPlay(Sfx::Scroll);
    }
    void pick(int i) {
        const int n = count();
        sel_[quants_ ? 1 : 0] = ((i % n) + n) % n;
        sfxPlay(Sfx::Scroll);
    }

    void copy(bool whole) {
        const uint32_t* c = colorsOf(sel());
        clip_ = whole ? notecolor::hexText(c, 3) : notecolor::hexText(c + row_ / 3, 1);
        if (!platform::kMobile) SetClipboardText(clip_.c_str());
        say(whole ? TextFormat(i18n::trf("Copied the note's colours: %s"), clip_.c_str()) : TextFormat(i18n::trf("Copied #%s"), clip_.c_str()), true);
    }
    // Three colours or more: the whole note; one or two: the colour picked.
    void paste() {
        std::vector<uint32_t> c;
        const char* sys = platform::kMobile ? nullptr : GetClipboardText();
        if (!(sys && notecolor::parseHexColors(sys, c)) && !notecolor::parseHexColors(clip_, c)) {
            say(std::string(i18n::tr("The clipboard has no colour.")), false);
            return;
        }
        if (c.size() >= 3) {
            for (int k = 0; k < 3; ++k) setColour(sel(), k, c[size_t(k)]);
            say(std::string(i18n::tr("Pasted the note's colours.")), true);
        } else {
            setColour(sel(), row_ / 3, c[0]);
            say(TextFormat(i18n::trf("Pasted #%06X"), unsigned(c[0])), true);
        }
    }
    void reset(Reset what) {
        for (int i = 0; i < count(); ++i) {
            if (what != Reset::All && i != sel()) continue;
            for (int k = 0; k < 3; ++k)
                if (what != Reset::Colour || k == row_ / 3) setColour(i, k, defaultsOf(i)[k]);
        }
        say(std::string(i18n::tr(what == Reset::Colour ? "The colour is back to its default."
                                 : what == Reset::Note ? "The note's colours are back to their defaults."
                                                       : "Every note's colours are back to their defaults.")),
            true);
    }

    void startTyping(Typing what, const std::string& initial, const char* title) {
        typing_ = what;
        buf_ = initial;
        lineEdit_.set(initial, true);  // all of it chosen: what is typed replaces it
        if (platform::textBoxes() && platform::askText(std::string(i18n::tr(title)), initial)) asking_ = true;
        sfxPlay(Sfx::Scroll);
    }
    void startHex() {
        char b[8];
        std::snprintf(b, sizeof b, "%06X", unsigned(colorsOf(sel())[row_ / 3] & 0xFFFFFFu));
        startTyping(Typing::Hex, b, "Hex colour (RRGGBB):");
    }
    void startSave() { startTyping(Typing::Name, TextFormat(i18n::trf("Preset %d"), int(presetRows().size()) + 1), "Preset name:"); }
    void finishTyping(Typing what, const std::string& text) {
        if (what == Typing::Hex) {
            std::vector<uint32_t> c;
            if (!notecolor::parseHexColors(text, c)) {
                i18n::Untranslated typed;
                say(TextFormat(i18n::trf("Not a colour: %s"), text.c_str()), false);
                return;
            }
            setColour(sel(), row_ / 3, c[0]);
            say(TextFormat(i18n::trf("Set #%06X"), unsigned(c[0])), true);
            return;
        }
        savePreset(notecolor::cleanPresetName(text));
    }

    // The saved presets of the set in view: indices into Settings::colorPresets.
    std::vector<int> presetRows() const {
        std::vector<int> r;
        const std::vector<notecolor::SavedPreset>& all = app().settings.colorPresets;
        for (size_t i = 0; i < all.size(); ++i)
            if (all[i].quants == quants_) r.push_back(int(i));
        return r;
    }
    void pickPreset(int k) {
        const int n = int(presetRows().size());
        if (n == 0) return;
        presetSel_ = std::clamp(k, 0, n - 1);
        deleteArmed_ = -1;
        sfxPlay(Sfx::Scroll);
    }
    void savePreset(const std::string& name) {
        App& a = app();
        notecolor::SavedPreset p;
        p.name = name;
        p.quants = quants_;
        for (int i = 0; i < count(); ++i)
            for (int k = 0; k < 3; ++k) p.colors.push_back(colorsOf(i)[k]);
        std::vector<notecolor::SavedPreset>& all = a.settings.colorPresets;
        auto same = std::find_if(all.begin(), all.end(), [&](const notecolor::SavedPreset& q) { return q.quants == quants_ && q.name == name; });
        if (same != all.end()) {
            *same = p;  // the same name: saved over
        } else if (all.size() >= Settings::kMostColorPresets) {
            say(std::string(i18n::tr("1,000 presets is the most: DELETE one first.")), false);
            return;
        } else {
            all.push_back(p);
        }
        a.saveSettings();
        const std::vector<int> rows = presetRows();
        for (size_t k = 0; k < rows.size(); ++k)
            if (all[size_t(rows[k])].name == name) presetSel_ = int(k);
        i18n::Untranslated typed;
        say(TextFormat(i18n::trf("Saved the preset \"%s\"."), name.c_str()), true);
    }
    void loadPreset() {
        const std::vector<int> rows = presetRows();
        if (rows.empty() || presetSel_ >= int(rows.size())) {
            say(std::string(i18n::tr("No preset to load: S saves these colours as one.")), false);
            return;
        }
        const notecolor::SavedPreset& p = app().settings.colorPresets[size_t(rows[size_t(presetSel_)])];
        for (int i = 0; i < count(); ++i)
            for (int k = 0; k < 3; ++k) setColour(i, k, p.colors[size_t(i * 3 + k)]);
        i18n::Untranslated named;
        say(TextFormat(i18n::trf("Loaded the preset \"%s\"."), p.name.c_str()), true);
    }
    void deletePreset() {
        App& a = app();
        const std::vector<int> rows = presetRows();
        if (rows.empty() || presetSel_ >= int(rows.size())) return;
        const int at = rows[size_t(presetSel_)];
        const std::string name = a.settings.colorPresets[size_t(at)].name;
        i18n::Untranslated named;
        if (deleteArmed_ != at || a.now - deleteAt_ > 3.0) {  // twice, to be sure
            deleteArmed_ = at;
            deleteAt_ = a.now;
            status_ = TextFormat(i18n::trf("DELETE again to delete \"%s\"."), name.c_str());
            statusOk_ = true;
            statusAt_ = a.now;
            sfxPlay(Sfx::Scroll);
            return;
        }
        a.settings.colorPresets.erase(a.settings.colorPresets.begin() + at);
        a.saveSettings();
        deleteArmed_ = -1;
        presetSel_ = std::max(0, std::min(presetSel_, int(presetRows().size()) - 1));
        say(TextFormat(i18n::trf("Deleted the preset \"%s\"."), name.c_str()), true);
    }

    // The mouse (and a finger): a click on a set, a note, a colour, the
    // palette, a preset or a button; dragging a bar sets it; the wheel moves
    // through the notes, or the presets when over them.
    void mouse(Input& in) {
        App& a = app();
        const Vector2 m = gfx::toCanvas(GetMousePosition());
        const float wheel = in.wheel();
        if (wheel != 0) {
            if (CheckCollisionPointRec(m, presetPanel())) pickPreset(presetSel_ + (wheel > 0 ? -1 : 1));
            else if (CheckCollisionPointRec(m, stripArea())) pick(sel() + (wheel > 0 ? -1 : 1));
        }
        if (in.mousePressed(MOUSE_BUTTON_LEFT) && !(a.touchMode && a.touch.covers(GetMousePosition()))) {
            auto hit = [&](Rectangle r) { return CheckCollisionPointRec(m, r); };
            for (int t = 0; t < 2; ++t)
                if (hit(tabBox(t)) && (t == 1) != quants_) switchSet();
            if (hit(tabBox(2))) {
                to063();
                return;
            }
            if (hit(stripArea()))
                for (int i = 0; i < count(); ++i)
                    if (hit(noteBox(i)) && i != sel()) pick(i);
            for (int ch = 0; ch < 3; ++ch) {
                const Rectangle sw = swatchBox(ch);
                if (hit(sw)) row_ = ch * 3;
                if (hit({sw.x, sw.y + sw.height, sw.width, 26})) {  // its hex code: typed in
                    row_ = ch * 3;
                    startHex();
                }
            }
            for (int r = 0; r < notecolor::kPaletteRows; ++r)
                for (int c = 0; c < notecolor::kPaletteColumns; ++c)
                    if (hit(paletteBox(r, c))) {
                        setColour(sel(), row_ / 3, notecolor::kPalette[r][c]);
                        sfxPlay(Sfx::Scroll);
                    }
            const int n = int(presetRows().size()), top = presetTop(n);
            for (int k = 0; k < kPresetRows && top + k < n; ++k)
                if (hit(presetRow(k))) pickPreset(top + k);
            if (hit(presetButton(0))) startSave();
            if (hit(presetButton(1))) loadPreset();
            if (hit(presetButton(2))) deletePreset();
            for (int k = 0; k < kButtons; ++k) {
                if (!hit(actionButton(k))) continue;
                switch (k) {
                    case 0: copy(false); break;
                    case 1: paste(); break;
                    case 2: reset(Reset::Colour); break;
                    case 3: reset(Reset::Note); break;
                    case 4: reset(Reset::All); break;
                    default: startHex(); break;
                }
            }
        }
        if (IsMouseButtonDown(MOUSE_BUTTON_LEFT) && typing_ == Typing::None)
            for (int r = 0; r < 9; ++r) {
                const Rectangle b = bar(r);
                if (!CheckCollisionPointRec(m, {b.x - 4, b.y - 6, b.width + 8, b.height + 12})) continue;
                row_ = r;
                const float f = saturate((m.x - b.x) / b.width);
                hsvAt(sel(), r / 3)[size_t(r % 3)] = r % 3 == 0 ? f * 359.9f : f;
                apply();
            }
    }
};

// -------------------------------------------------------------- note skin --

// Psych's Note Skins option with the notes on show: the skins on the left
// (Default and the noteSkins/ of the Psych copy and of every installed mod),
// the chosen one on the right as a song shows it: receptors, notes coming up,
// holds and the receptors' hit animation. UP/DOWN (or a click on a name)
// change it at once; P turns the Psych Engine interface, which the skins
// belong to, on or off; ENTER or ESC save and go back.
// Psych 0.6.3's Note Colors (issue #150): each arrow's hue, saturation and
// brightness shifts, what a note skin with colours of its own takes (Note
// colors' RGB colours are a colour template's, 0.7.3 and later). Laid out and
// worked as 0.6.3's NotesSubState, as JS Engine had it before 0.7.3's colours
// (issue #169): the four arrows down the left over menuDesat in pink, the
// chosen one whole and the rest smaller and faded, the black bar behind it
// with "Hue Saturation Brightness" and the three values in bold letters.
// UP/DOWN the arrow, LEFT/RIGHT the value, ENTER changes it (LEFT/RIGHT, held
// faster after half a second; ENTER or ESC stop), RESET (R) puts the arrow's
// three (while changing, the value) back to 0. Beyond 0.6.3: SHIFT steps by
// 10, the wheel changes the value, a click picks it (again: changes it), T
// resets every arrow, TAB opens the 0.7.3+ tab.
class NoteColors063State : public State {
public:
    TouchLayout touchLayout() const override {
        TouchLayout t;
        t.keys = {{"RESET", KEY_R}, {"0.7.3+", KEY_TAB}};
        return t;
    }
    void enter() override { value_ = app().settings.noteHsv[dir_][part_]; }
    void update(double dt) override {
        App& a = app();
        Input& in = a.input;
        Settings& s = a.settings;
        const bool shift = in.isDown(KEY_LEFT_SHIFT) || in.isDown(KEY_RIGHT_SHIFT);
        if (in.pressed(KEY_TAB)) {  // the colour templates' colours
            a.saveSettings();
            a.applyNotePalette();
            sfxPlay(Sfx::Scroll);
            a.change(makeNoteColors());
            return;
        }
        if (in.pressed(KEY_T)) {
            for (int d = 0; d < 4; ++d)
                for (int k = 0; k < 3; ++k) set(d, k, 0);
            value_ = 0;
            sfxPlay(Sfx::Cancel);
        }
        const Vector2 m = gfx::toCanvas(GetMousePosition());
        if (in.mousePressed(MOUSE_BUTTON_LEFT) && !(a.touchMode && a.touch.covers(GetMousePosition()))) {
            for (int d = 0; d < 4; ++d) {
                for (int k = 0; k < 3; ++k)
                    if (CheckCollisionPointRec(m, numberBox(d, k))) {
                        if (d == dir_ && k == part_ && !changing_) {
                            changing_ = true;
                            hold_ = 0;
                        } else {
                            changing_ = false;
                            dir_ = d, part_ = k;
                        }
                        value_ = s.noteHsv[dir_][part_];
                        sfxPlay(Sfx::Scroll);
                    }
                if (!changing_ && CheckCollisionPointRec(m, Rectangle{kPosX, rowY(d), 157, 157}) && d != dir_) {
                    dir_ = d;
                    value_ = s.noteHsv[dir_][part_];
                    sfxPlay(Sfx::Scroll);
                }
            }
        }
        if (changing_) {
            const bool l = navDown(in, 2), r = navDown(in, 3);
            if (hold_ < 0.5) {
                const double step = shift ? 10 : 1;
                if (navPressed(in, 2)) {
                    change(-step);
                    sfxPlay(Sfx::Scroll);
                } else if (navPressed(in, 3)) {
                    change(step);
                    sfxPlay(Sfx::Scroll);
                } else if (in.pressed(KEY_R)) {
                    set(dir_, part_, 0);
                    value_ = 0;
                    sfxPlay(Sfx::Scroll);
                }
                hold_ = l || r ? hold_ + dt : 0;
            } else {  // held: 90 a second for the hue, 50 for the others
                const double add = part_ ? 50 : 90;
                if (l) change(-dt * add);
                else if (r) change(dt * add);
                if (!l && !r) {
                    sfxPlay(Sfx::Scroll);
                    hold_ = 0;
                }
            }
            if (in.back() || in.accept()) {
                changing_ = false;
                sfxPlay(Sfx::Cancel);
            }
        } else {
            if (navPressed(in, 0)) pick((dir_ + 3) % 4, part_);
            if (navPressed(in, 1)) pick((dir_ + 1) % 4, part_);
            if (navPressed(in, 2) || in.pressed(KEY_Q)) pick(dir_, (part_ + 2) % 3);
            if (navPressed(in, 3) || in.pressed(KEY_E)) pick(dir_, (part_ + 1) % 3);
            if (in.pressed(KEY_R)) {
                for (int k = 0; k < 3; ++k) set(dir_, k, 0);
                value_ = 0;
                sfxPlay(Sfx::Scroll);
            }
            if (in.accept()) {
                changing_ = true;
                hold_ = 0;
                sfxPlay(Sfx::Scroll);
            } else if (in.back()) {
                a.saveSettings();
                a.applyNotePalette();
                sfxPlay(Sfx::Cancel);
                a.change(makeOptions());
                return;
            }
        }
        const float wheel = in.wheel();
        if (wheel != 0) {
            value_ = s.noteHsv[dir_][part_];
            change((wheel > 0 ? 1 : -1) * (shift ? 10 : 1));
        }
    }
    void draw() override {
        App& a = app();
        const Settings& s = a.settings;
        const PsychUi& ui = psychUi();
        gfx::beginCanvas();
        const auto bg = [&] { pm::background(pm::kDesat, Color{0xEA, 0x71, 0xFD, 255}); };
        if (s.menuBlur) gfx::drawBlurred(bg);
        else bg();
        const float selY = rowY(dir_);
        DrawRectangleRec({kPosX - 25, selY - 20, 870, 200}, fade(BLACK, 0.4f));
        for (int d = 0; d < 4; ++d) {
            const bool on = d == dir_;
            const float alpha = on ? 1.0f : changing_ ? 0.0f : 0.6f, scale = on ? 1.0f : 0.75f;
            if (alpha <= 0) continue;
            ui.beginDir(d);
            const bool drawn = ui.noteSprite(d, {kPosX, rowY(d)}, scale, alpha);
            ui.endDir();
            if (!drawn) gfx::drawNote(d, {kPosX + 78.5f, rowY(d) + 78.5f}, 150.0f * scale, alpha);
            for (int k = 0; k < 3; ++k) {
                const bool picked = on && k == part_;
                const float na = picked ? 1.0f : changing_ ? 0.0f : 0.6f;
                if (na > 0) pm::bold063(std::to_string(s.noteHsv[d][k]), numberBox(d, k).x, rowY(d) + 60, 1.0f, na);
            }
        }
        // "Hue    Saturation  Brightness", Alphabet's plain letters at 0.6:
        // set_scaleX scales the letters' places from the screen's left edge,
        // so the words begin at 0.6 x 790 and sit on a line 110 under the bar's
        // top + 50 (spaces 28, 2 between letters, all at 0.6).
        const float A = ui.alphabetLetterHeight(false), h = (A > 0 ? A : 60.0f) * 0.6f, base = selY + 40;
        static const char* words[3] = {"Hue", "Saturation", "Brightness"};
        static const int spaces[3] = {4, 2, 0};
        float x = 0.6f * (kPosX + 560);
        for (int k = 0; k < 3; ++k) {
            const std::string w = i18n::trText(words[k]);
            i18n::Untranslated already;
            pm::plain(w, x, base - h, h);
            x += pm::plainWidth(w, h) + 0.6f * (2.0f * float(w.size()) + 28.0f * float(spaces[k]));
        }
        // What 0.6.3 leaves out: when these won't show in songs, why.
        const char* note = !s.noteColorsOn ? "Enable note colors is off: songs show Psych's colours."
                           : !ui.fixedColours() ? "For skins with their own colours (0.6.3's); this one uses the 0.7.3+ tab's."
                           : s.colorPreset() != notecolor::kNormal ? "Songs show these with Note color preset: Normal."
                                                                   : "";
        if (*note) {
            const std::string t(i18n::trText(note));
            i18n::Untranslated already;
            const float tw = pm::vcrWidth(t, 18);
            DrawRectangleRec({(gfx::W - tw) * 0.5f - 8, gfx::H - 26, tw + 16, 26}, fade(BLACK, 0.6f));
            pm::vcr(t, gfx::W * 0.5f, gfx::H - 23, 18, WHITE, 0, 1.25f);
        }
        gfx::endCanvas();
    }

private:
    static constexpr float kPosX = 230;
    inline static int dir_ = 0, part_ = 0;  // as 0.6.3's, kept between visits
    bool changing_ = false;
    double hold_ = 0, value_ = 0;
    static float rowY(int d) { return 165.0f * float(d) + 35.0f; }
    // Where a value's bold letters go: 225 apart from 480, moved left by 20 a
    // letter past the first (and 10 for a minus) as 0.6.3 centres them.
    static Rectangle numberBox(int d, int k) {
        const int v = app().settings.noteHsv[d][k];
        const std::string t = std::to_string(v);
        const float x = kPosX + 225.0f * float(k) + 250.0f - 20.0f * float(t.size() - 1) - (v < 0 ? 10.0f : 0.0f);
        const float w = pm::boldWidth(t, 68);
        return {x, rowY(d) + 60, std::max(60.0f, w), 70};
    }
    static bool navPressed(const Input& in, int d) {
        static const int keys[4][3] = {{KEY_UP, KEY_W, kPadBase + GAMEPAD_BUTTON_LEFT_FACE_UP},
                                       {KEY_DOWN, KEY_S, kPadBase + GAMEPAD_BUTTON_LEFT_FACE_DOWN},
                                       {KEY_LEFT, KEY_A, kPadBase + GAMEPAD_BUTTON_LEFT_FACE_LEFT},
                                       {KEY_RIGHT, KEY_D, kPadBase + GAMEPAD_BUTTON_LEFT_FACE_RIGHT}};
        return in.pressed(keys[d][0]) || in.pressed(keys[d][1]) || in.pressed(keys[d][2]);
    }
    static bool navDown(const Input& in, int d) {
        static const int keys[4][3] = {{KEY_UP, KEY_W, kPadBase + GAMEPAD_BUTTON_LEFT_FACE_UP},
                                       {KEY_DOWN, KEY_S, kPadBase + GAMEPAD_BUTTON_LEFT_FACE_DOWN},
                                       {KEY_LEFT, KEY_A, kPadBase + GAMEPAD_BUTTON_LEFT_FACE_LEFT},
                                       {KEY_RIGHT, KEY_D, kPadBase + GAMEPAD_BUTTON_LEFT_FACE_RIGHT}};
        return in.isDown(keys[d][0]) || in.isDown(keys[d][1]) || in.isDown(keys[d][2]);
    }
    void pick(int d, int k) {
        dir_ = d, part_ = k;
        value_ = app().settings.noteHsv[d][k];
        sfxPlay(Sfx::Scroll);
    }
    // 0.6.3's updateValue: the value moved, held at -180..180 (hue) or
    // -100..100, kept rounded.
    void change(double by) {
        const double most = part_ ? 100 : 180;
        value_ += by;
        if (std::floor(value_ + 0.5) < -most) value_ = -most;
        else if (std::floor(value_ + 0.5) > most) value_ = most;
        set(dir_, part_, int(std::floor(value_ + 0.5)));
    }
    static void set(int d, int k, int v) {
        Settings& s = app().settings;
        s.noteHsv[d][k] = clampv(v, k ? -100 : -180, k ? 100 : 180);
        psychUi().setArrowHsv(s.noteHsv);
    }
};

class NoteSkinState : public State {
public:
    TouchLayout touchLayout() const override {
        TouchLayout t;
        t.keys = {{app().settings.psychUi ? "PSYCH UI: ON" : "PSYCH UI: OFF", KEY_P}};
        return t;
    }
    void enter() override {
        start_ = app().now;
        listSkins();
        anim_ = float(sel_);
    }
    void update(double dt) override {
        App& a = app();
        Input& in = a.input;
        anim_ = approach(anim_, float(sel_), 14.0f, float(dt));
        if ((in.back() && !in.pressed(KEY_BACKSPACE)) || in.accept()) {
            if (pending_) apply();
            a.saveSettings();
            sfxPlay(in.accept() ? Sfx::Confirm : Sfx::Cancel);
            a.change(makeOptions());
            return;
        }
        if (in.pressed(KEY_P)) {  // the Psych Engine interface: the skins are part of it
            if (pending_) apply();
            a.settings.psychUi = !a.settings.psychUi;
            a.applyPsychUi();
            a.saveSettings();
            listSkins();
            sfxPlay(Sfx::Confirm);
        }
        const int n = rows();
        int to = sel_;
        if (in.up()) to = (sel_ + n - 1) % n;
        if (in.down()) to = (sel_ + 1) % n;
        if (in.pressed(KEY_PAGE_UP)) to = std::max(0, sel_ - 8);
        if (in.pressed(KEY_PAGE_DOWN)) to = std::min(n - 1, sel_ + 8);
        if (in.pressed(KEY_HOME)) to = 0;
        if (in.pressed(KEY_END)) to = n - 1;
        const float wheel = in.wheel();
        if (wheel > 0.5f) to = std::max(0, sel_ - 1);
        if (wheel < -0.5f) to = std::min(n - 1, sel_ + 1);
        // A click (or a tap) on a name picks it; not the touch buttons.
        if (in.mousePressed(MOUSE_BUTTON_LEFT) && !(a.touchMode && a.touch.covers(GetMousePosition()))) {
            const Vector2 m = gfx::toCanvas(GetMousePosition());
            for (int i = 0; i < n; ++i)
                if (CheckCollisionPointRec(m, rowBox(i))) to = i;
        }
        if (to != sel_) {
            sel_ = to;
            a.settings.noteSkin = sel_ == 0 ? std::string() : skins_[size_t(sel_ - 1)];
            // Loaded when the choice rests a moment: holding DOWN through a
            // long list does not load every skin on the way.
            pending_ = true;
            pendingAt_ = a.now + 0.12;
            sfxPlay(Sfx::Scroll);
        }
        if (pending_ && a.now >= pendingAt_) apply();
    }
    void draw() override {
        App& a = app();
        psychUi().holdAlpha = a.settings.holdsOpaque ? 1.0f : 0.6f;
        const PsychUi& ui = psychUi();
        gfx::beginCanvas();
        const bool forge = pf::on();
        const pf::Palette fp = pf::palette();
        const Color ivory = forge ? fp.text : kIvory;
        const char* keys = "UP/DOWN or click: skin   P Psych interface ON/OFF   ENTER/ESC save and back";
        // Default: the Psych copy's notes, or the game's own without the interface.
        const std::string choose =
            std::string(TextFormat(i18n::trf("%d to choose from"), rows())) + "  //  " +
            std::string(i18n::tr(ui.active() ? "Default: the Psych copy's notes" : "Default: the game's own notes"));
        if (forge) {
            pf::frame("NOTE SKIN", pf::Surface::Generic, keys, a.now);
            i18n::Untranslated already;
            pf::statusBar(choose, pf::kGood);
        } else {
            drawMenuBackground(a.now, 0x5C9CFF, menuPulse());
            DrawRectangleRec({0, 0, gfx::W, gfx::H}, fade(BLACK, 0.3f));
            gfx::text(FontId::Title, "NOTE SKIN", 60, 22, 48, kGold, Align::Left, 2.0f);
            gfx::text(FontId::Ui, choose, 64, 82, 22, fade(kIvory, 0.8f), Align::Left, 1.0f);
        }

        // The names.
        const float top = listTop(), bottom = listBottom(), mid = (top + bottom) * 0.5f - 22;
        for (int i = 0; i < rows(); ++i) {
            const Rectangle b = rowBox(i);
            if (b.y < top - 4 || b.y + b.height > bottom + 4) continue;
            const bool on = i == sel_;
            const float alpha = saturate(1.0f - std::fabs(b.y - mid) / (bottom - top) * 1.2f) * 0.7f + 0.3f;
            const std::string name = i == 0 ? std::string(i18n::tr("Classic (FNF)")) : skins_[size_t(i - 1)];
            if (forge) {  // PulseForge's lit row
                if (on) {
                    DrawRectangleRec(b, fp.selected);
                    DrawRectangleLinesEx(b, 1, fp.accent);
                    DrawRectangleRec({b.x, b.y, 4, b.height}, fp.accent);
                }
                i18n::Untranslated already;
                pf::text(pf::fit((on ? "> " : "  ") + name, 1.6f, b.width - 24), b.x + 16, b.y + 15, 1.6f, fade(on ? fp.title : fp.text, alpha));
                continue;
            }
            if (on) DrawRectangleRounded(b, 0.3f, 8, Color{100, 71, 220, 110});
            gfx::text(FontId::Ui, on ? "> " + name : name, b.x + 16, b.y + 6, 30, fade(on ? kGold : kIvory, alpha), Align::Left, 1.5f);
        }

        // The preview: the skin as a song shows it.
        const Rectangle p = panel();
        if (forge) {
            pf::panel(p);
        } else {
            DrawRectangleRounded(p, 0.06f, 8, Color{8, 14, 34, 170});
            DrawRectangleRoundedLinesEx(p, 0.06f, 8, 2, fade(kGold, 0.5f));
        }
        // With the Psych Engine interface its note skin is drawn; without it
        // the chosen skin is drawn as a song draws it then (another skin, in
        // the note colours), and Default is the game's own notes.
        const bool skinOn = ui.active();
        const int sk = skinOn ? -1 : ownSkin_;
        const bool paint = sk >= 0 && ui.skinTemplate(sk);
        auto beginDir = [&](int dir) {
            if (skinOn) {
                ui.beginDir(dir);
            } else if (paint) {
                const uint32_t c[3] = {ui.paletteColor(dir, 0), ui.paletteColor(dir, 1), ui.paletteColor(dir, 2)};
                ui.beginColours(c);
            }
        };
        auto endDir = [&] {
            if (skinOn) ui.endDir();
            else if (paint) ui.endColours();
        };
        const float size = 104, gap = 120;
        const float strumY = p.y + 80, fadeY = p.y + p.height - (skinOn || !a.settings.psychUi ? 20.0f : 60.0f);
        const float speed = 0.45f;  // pixels per millisecond (Psych's scroll speed 1)
        const double ms = (a.now - start_) * 1000.0;
        const double loop = kLoopMs;
        const float alphaAll = 1.0f;
        const Vector2 o = gfx::canvasOrigin();
        const float cs = gfx::canvasScale();
        // A skin with colours of its own under a note color preset: as songs
        // draw it (issue #174), every lane from the red arrow, each note in
        // the preset's colour (the pattern at 120 BPM, Boyfriend's for Char-Based).
        const bool tinted = skinOn && ui.presetArrows();
        auto colourAt = [&](double t) -> uint32_t {
            if (!tinted) return notecolor::kOwn;
            const double beats = t / 500.0;
            return notecolor::of(a.settings.colorPreset(), 1, 0, beats, 0x31B0D1, notecolor::rainbowTurns(t, beats, a.settings.rainbowTime),
                                 0, true);
        };
        auto beginLane = [&](int dir, uint32_t rgb) {
            if (rgb != notecolor::kOwn) ui.beginTinted(dir);
            else beginDir(dir);
        };
        BeginScissorMode(int(o.x + p.x * cs), int(o.y + p.y * cs), int(p.width * cs), int(p.height * cs));
        for (int dir = 0; dir < 4; ++dir) {
            const Vector2 c{p.x + p.width * 0.5f + (float(dir) - 1.5f) * gap, strumY};
            // The receptor lights up while a note of its lane is being hit.
            float conf = 0;
            double since = 1e9;  // the lighting note's hit, for the animation's frame
            double litAt = 0;    // when that note was hit
            for (const PreviewNote& n : kPattern) {
                if (n.lane != dir) continue;
                const double at = std::fmod(ms - n.t + loop * 4, loop);  // time since this note's last hit
                const double lit = std::max(n.len, 140.0);
                if (at < lit) {
                    conf = std::max(conf, float(n.len > 0 && at < n.len ? 1.0 : 1.0 - (at - std::max(0.0, n.len)) / 140.0));
                    if (at / 1000.0 < since) litAt = ms - at;
                    since = std::min(since, at / 1000.0);
                }
            }
            const int state = conf > 0.01f ? 2 : 0;
            const uint32_t litRgb = state ? colourAt(litAt) : notecolor::kOwn;
            if (state) beginLane(dir, litRgb);  // idle receptors stay grey
            const bool drawn = ui.strum(dir, c, size, state, alphaAll, 0, since, litRgb, sk);
            if (state) endDir();
            if (!drawn) {
                if (conf > 0.01f) {
                    gfx::glow(c, size * 0.95f * conf, fade(gfx::dirColor(dir), 0.6f * alphaAll));
                    gfx::drawNote(dir, c, size, alphaAll, 1.0f + 0.06f * conf);
                } else {
                    gfx::drawReceptor(dir, c, size, fade(WHITE, alphaAll));
                }
            }
            // The notes coming up, and their holds, under the pattern's loop.
            beginLane(dir, tinted ? 0u : notecolor::kOwn);
            const double cycle = std::floor(ms / loop);
            for (int k = 0; k < 3; ++k)
                for (const PreviewNote& n : kPattern) {
                    if (n.lane != dir) continue;
                    const double t = n.t + (cycle + k) * loop;
                    const uint32_t rgb = colourAt(t);
                    if (n.len > 0 && ms < t + n.len) {
                        const float y0 = strumY + float(std::max(0.0, t - ms)) * speed;
                        const float y1 = strumY + float(t + n.len - ms) * speed;
                        const float al = alphaAll * saturate((fadeY - y0) / 80.0f);
                        if (y1 > y0 + 1 && al > 0.01f && !ui.hold(dir, c.x, y0, y1, size * 0.3f, al, rgb, true, sk))
                            gfx::drawSustain(dir, c.x, y0, y1, size * 0.3f, al * 0.85f + 0.15f, true);
                    }
                    if (t < ms) continue;
                    const float y = strumY + float(t - ms) * speed;
                    const float al = alphaAll * saturate((fadeY - y) / 80.0f);
                    if (al <= 0.01f) continue;
                    if (!ui.note(dir, {c.x, y}, size, al, 0, rgb, sk)) gfx::drawNote(dir, {c.x, y}, size, al);
                }
            endDir();
        }
        EndScissorMode();
        // What draws the notes: with the Psych Engine interface its skin; the
        // game's own Default without it. The Psych interface on but no copy
        // found says why, under the preview.
        if (a.settings.psychUi && !skinOn) {
            const std::string why = a.psychReport.empty() ? std::string(i18n::tr("No Psych Engine or JS Engine copy among your mods."))
                                                          : a.psychReport;
            const Rectangle box{p.x + 20, p.y + p.height - 54, p.width - 40, 40};
            if (forge) {
                DrawRectangleRec(box, fp.header);
                DrawRectangleLinesEx(box, 1, fp.accent);
                i18n::Untranslated already;
                pf::text(pf::fit(why, 1.15f, box.width - 24), box.x + box.width * 0.5f, box.y + 14, 1.15f, ivory, Align::Center);
            } else {
                DrawRectangleRounded(box, 0.3f, 8, Color{0, 0, 0, 200});
                const std::vector<std::string> lines = wrapWidth(FontId::Ui, why, 20, box.width - 24);
                if (!lines.empty()) gfx::text(FontId::Ui, lines[0], box.x + box.width * 0.5f, box.y + 9, 20, kIvory, Align::Center);
            }
        }

        if (!a.touchMode && !forge) {
            DrawRectangleRec({0, gfx::H - 40, gfx::W, 40}, Color{0, 0, 0, 150});
            gfx::text(FontId::Ui, keys, gfx::W / 2, gfx::H - 33, 22, Color{220, 214, 235, 255}, Align::Center);
        }
        gfx::endCanvas();
    }

private:
    // The preview's chart: two bars at 120 BPM, looped (times and lengths in ms).
    struct PreviewNote {
        double t;
        int lane;
        double len;
    };
    static constexpr double kLoopMs = 4000;
    static constexpr PreviewNote kPattern[] = {
        {0, 0, 0},    {250, 1, 0},  {500, 2, 0},    {750, 3, 0},  {1000, 1, 750}, {1250, 3, 0},
        {1500, 0, 0}, {1750, 2, 0}, {2000, 3, 0},   {2250, 0, 0}, {2500, 2, 500}, {2750, 1, 0},
        {3000, 3, 0}, {3250, 0, 0}, {3250, 3, 0},   {3500, 1, 0}, {3750, 2, 0},
    };

    std::vector<std::string> skins_;  // row k + 1; row 0 is Default
    int ownSkin_ = -1;                // PsychUi::extraSkin of the chosen one without the Psych interface
    int sel_ = 0;
    float anim_ = 0;
    double start_ = 0;
    bool pending_ = false;
    double pendingAt_ = 0;

    int rows() const { return int(skins_.size()) + 1; }
    // Default and the skins of the Psych copy in use and of every installed mod.
    // Default, the Psych copy's, every installed mod's and the game's own
    // (issue #104), by the names their list.txt gives.
    void listSkins() {
        const App& a = app();
        skins_ = psychNoteSkins(a.psychFolderInUse, a.skinRoots());
        std::erase_if(skins_, [](const std::string& n) { return noteSkinKey(n) == "default"; });
        sel_ = 0;
        for (size_t k = 0; k < skins_.size(); ++k)
            if (noteSkinKey(skins_[k]) == noteSkinKey(a.settings.noteSkin)) sel_ = int(k) + 1;
        loadOwnSkin();
    }
    void apply() {
        pending_ = false;
        App& a = app();
        PsychUi& ui = psychUi();
        if (ui.active()) ui.changeNoteSkin(a.settings.noteSkin);
        else ui.setNoteSkin(a.settings.noteSkin);
        loadOwnSkin();
        a.saveSettings();  // kept even if the game is closed on this screen
    }
    // Without the Psych interface: the chosen skin as another skin, as songs
    // draw it then.
    void loadOwnSkin() {
        const App& a = app();
        ownSkin_ = -1;
        if (psychUi().active() || a.settings.noteSkin.empty()) return;
        const std::string png = psychNoteSkinFile(a.psychFolderInUse, a.skinRoots(), a.settings.noteSkin);
        if (!png.empty()) ownSkin_ = psychUi().extraSkin(png);
    }
    // Touchscreens: the arrows and OK/BACK buttons cover the bottom corners.
    float listTop() const { return pf::on() ? 128.0f : 120.0f; }
    float listBottom() const { return app().touchMode ? 390.0f : pf::on() ? 650.0f : 640.0f; }
    Rectangle rowBox(int i) const {
        const float mid = (listTop() + listBottom()) * 0.5f - 22;
        return {50, mid + (float(i) - anim_) * 48, 470, 44};
    }
    Rectangle panel() const {
        if (pf::on()) return {560, 124, 660, app().touchMode ? 396.0f : 536.0f};
        return {560, 100, 660, app().touchMode ? 420.0f : 540.0f};
    }
};

// Options > Import settings... (issue #154, as H-Slice+JS's): the presets
// in the saves folder - the JSON files Export settings wrote, under any
// Export name - to choose the one that becomes the settings.
class SettingsPresetsState : public State {
public:
    void enter() override {
        App& a = app();
        dir_ = a.userDir + "saves/";
        std::error_code ec;
        for (const auto& e : std::filesystem::directory_iterator(std::filesystem::path(std::u8string(dir_.begin(), dir_.end())), ec)) {
            if (ec) break;
            const std::u8string u = e.path().filename().u8string();
            const std::string name(u.begin(), u.end());
            if (e.is_regular_file(ec) && name.size() > 5 && toLower(name.substr(name.size() - 5)) == ".json") names_.push_back(name);
        }
        std::sort(names_.begin(), names_.end(), [](const std::string& x, const std::string& y) { return toLower(x) < toLower(y); });
        // The one Export settings writes now first under the cursor.
        for (size_t i = 0; i < names_.size(); ++i)
            if (names_[i] == OptionsState::exportFileName()) sel_ = int(i);
        anim_ = float(sel_);
    }
    void update(double dt) override {
        App& a = app();
        Input& in = a.input;
        anim_ = approach(anim_, float(sel_), 14.0f, float(dt));
        if (in.back() && !in.pressed(KEY_BACKSPACE)) {
            sfxPlay(Sfx::Cancel);
            back();
            return;
        }
        const int n = int(names_.size());
        if (n == 0) return;
        int to = sel_;
        if (in.up()) to = (sel_ + n - 1) % n;
        if (in.down()) to = (sel_ + 1) % n;
        const float wheel = in.wheel();
        if (wheel > 0.5f) to = std::max(0, sel_ - 1);
        if (wheel < -0.5f) to = std::min(n - 1, sel_ + 1);
        bool pick = in.accept();
        if (in.mousePressed(MOUSE_BUTTON_LEFT) && !(a.touchMode && a.touch.covers(GetMousePosition()))) {
            const Vector2 m = gfx::toCanvas(GetMousePosition());
            for (int i = 0; i < n; ++i)
                if (CheckCollisionPointRec(m, rowBox(i))) {
                    pick = pick || i == sel_;  // a second click on it chooses it
                    to = i;
                }
        }
        if (to != sel_) {
            sel_ = to;
            sfxPlay(Sfx::Scroll);
        } else if (pick) {
            const bool ok = OptionsState::importSettings(dir_ + names_[size_t(sel_)]);
            sfxPlay(ok ? Sfx::Confirm : Sfx::Cancel);
            if (ok) back();
        }
    }
    void draw() override {
        App& a = app();
        gfx::beginCanvas();
        const bool forge = pf::on();
        const pf::Palette fp = pf::palette();
        const char* keys = "UP/DOWN: preset   ENTER or click it again: import   ESC back";
        const std::string info = names_.empty() ? std::string(i18n::tr("No presets yet: Export settings writes one"))
                                                : std::string(TextFormat(i18n::trf("%d to choose from"), int(names_.size())));
        const std::string where = platform::displayPath(dir_);
        if (forge) {
            pf::frame("IMPORT SETTINGS", pf::Surface::Generic, keys, a.now);
            i18n::Untranslated already;
            pf::statusBar(info + "  //  " + where, names_.empty() ? pf::kBad : pf::kGood);
        } else {
            drawMenuBackground(a.now, 0x5C9CFF, menuPulse());
            DrawRectangleRec({0, 0, gfx::W, gfx::H}, fade(BLACK, 0.3f));
            gfx::text(FontId::Title, "IMPORT SETTINGS", 60, 22, 48, kGold, Align::Left, 2.0f);
            i18n::Untranslated already;
            gfx::text(FontId::Ui, info + "  //  " + where, 64, 82, 22, fade(kIvory, 0.8f), Align::Left, 1.0f);
        }
        const float top = 120, bottom = a.touchMode ? 390.0f : 640.0f, mid = (top + bottom) * 0.5f - 22;
        for (int i = 0; i < int(names_.size()); ++i) {
            const Rectangle b = rowBox(i);
            if (b.y < top - 4 || b.y + b.height > bottom + 4) continue;
            const bool on = i == sel_;
            const float alpha = saturate(1.0f - std::fabs(b.y - mid) / (bottom - top) * 1.2f) * 0.7f + 0.3f;
            const std::string& name = names_[size_t(i)];
            i18n::Untranslated already;
            if (forge) {
                if (on) {
                    DrawRectangleRec(b, fp.selected);
                    DrawRectangleLinesEx(b, 1, fp.accent);
                    DrawRectangleRec({b.x, b.y, 4, b.height}, fp.accent);
                }
                pf::text(pf::fit((on ? "> " : "  ") + name, 1.6f, b.width - 24), b.x + 16, b.y + 15, 1.6f, fade(on ? fp.title : fp.text, alpha));
                continue;
            }
            if (on) DrawRectangleRounded(b, 0.3f, 8, Color{100, 71, 220, 110});
            gfx::text(FontId::Ui, on ? "> " + name : name, b.x + 16, b.y + 6, 30, fade(on ? kGold : kIvory, alpha), Align::Left, 1.5f);
        }
        if (!forge) gfx::text(FontId::Ui, keys, gfx::W * 0.5f, gfx::H - 34, 20, fade(kIvory, 0.7f), Align::Center, 1.0f);
        gfx::endCanvas();
    }

private:
    std::string dir_;
    std::vector<std::string> names_;
    int sel_ = 0;
    float anim_ = 0;
    Rectangle rowBox(int i) const {
        const float mid = (120.0f + (app().touchMode ? 390.0f : 640.0f)) * 0.5f - 22;
        return {80, mid + (float(i) - anim_) * 48, 900, 44};
    }
    static void back() {
        gLastOptionsRow = "Import settings...";
        app().change(makeOptions());
    }
};

std::unique_ptr<State> makeNoteSkins() { return std::make_unique<NoteSkinState>(); }
std::unique_ptr<State> makeSettingsPresets() { return std::make_unique<SettingsPresetsState>(); }
std::unique_ptr<State> makeNoteColors() { return std::make_unique<NoteColorsState>(); }
std::unique_ptr<State> makeNoteColors063() { return std::make_unique<NoteColors063State>(); }
std::unique_ptr<State> makeKeyBindings() { return std::make_unique<KeyBindState>(); }

std::unique_ptr<State> makeOptions() { return std::make_unique<OptionsState>(); }
// Options > Adjust Delay and Combo (issue #104, Psych's NoteOffsetState):
// the rating and the combo's digits where songs pop them up, dragged with
// the mouse or a finger, or moved with the arrows (the rating) and W A S D
// (the digits), SHIFT for ten pixels at a time; TAB turns to the delay, the
// audio offset set with the arrows against a metronome and a falling note
// that shows where the beat is with it. R resets what is shown; ESC or
// ENTER keeps the changes.
class AdjustComboState : public State {
public:
    bool usesMouse() const override { return true; }  // Options > Hide the cursor leaves it here (issue #197)
    bool wantsMenuMusic() const override { return false; }
    TouchLayout touchLayout() const override {
        TouchLayout t;
        t.pad = false;
        if (delay_) t.keys = {{"-", KEY_LEFT}, {"+", KEY_RIGHT}, {"COMBO", KEY_TAB}, {"RESET", KEY_R}, {"BACK", KEY_ESCAPE}};
        else t.keys = {{"DELAY", KEY_TAB}, {"RESET", KEY_R}, {"BACK", KEY_ESCAPE}};
        return t;
    }
    void enter() override {
        App& a = app();
        a.stopMenuMusic();
        // The calibration's metronome: 16 beats at 120 BPM, accent on every bar.
        synth::Stereo st(size_t(8.0 * synth::SR));
        for (int b = 0; b < 16; ++b) {
            synth::bell(st, nullptr, b * 0.5, b % 4 == 0 ? 88 : 81, 0.9f, 0);
            synth::kick(st, b * 0.5, 0.5f, 0.6f);
        }
        auto pcm = std::make_shared<Pcm>();
        pcm->channels = 2;
        pcm->data = synth::toPcm16(st, 0.8f);
        a.mixer.setTracks(pcm, nullptr, nullptr);
        a.mixer.setRate(1.0);
        a.mixer.setLoop(true, 0, 8.0);
        a.mixer.play(0);
    }
    void update(double) override {
        App& a = app();
        Input& in = a.input;
        Settings& s = a.settings;
        clock_ = a.mixer.time(a.now) * 1000.0;
        const bool shift = in.isDown(KEY_LEFT_SHIFT) || in.isDown(KEY_RIGHT_SHIFT);
        const float step = shift ? 10.0f : 1.0f;
        if (in.pressed(KEY_ESCAPE) || in.pressed(KEY_BACKSPACE) || in.pressed(KEY_ENTER)) {
            a.saveSettings();
            sfxPlay(in.pressed(KEY_ENTER) ? Sfx::Confirm : Sfx::Cancel);
            gOptionsSubScreen = true;
            a.change(makeOptions());
            return;
        }
        if (in.pressed(KEY_TAB)) {
            delay_ = !delay_;
            dragging_ = -1;
            sfxPlay(Sfx::Scroll);
        }
        if (delay_) {
            if (in.pressed(KEY_R)) s.offsetMs = 0;
            const int dir = in.left() ? -1 : in.right() ? 1 : 0;
            if (dir) s.offsetMs = std::clamp(s.offsetMs + float(dir) * step, -1000.0f, 1000.0f);
            return;
        }
        float* off = s.comboOffset;
        if (in.pressed(KEY_R)) off[0] = off[1] = off[2] = off[3] = 0;
        auto nudge = [&](int k, float d, float lim) { off[k] = std::clamp(off[k] + d, -lim, lim); };
        if (in.left()) nudge(0, -step, 600);
        if (in.right()) nudge(0, step, 600);
        if (in.up()) nudge(1, step, 400);
        if (in.down()) nudge(1, -step, 400);
        if (in.pressed(KEY_A)) nudge(2, -step, 600);
        if (in.pressed(KEY_D)) nudge(2, step, 600);
        if (in.pressed(KEY_W)) nudge(3, step, 400);
        if (in.pressed(KEY_S)) nudge(3, -step, 400);
        // The mouse or a finger: grab one and move it.
        const Vector2 m = gfx::toCanvas(GetMousePosition());
        if (in.mousePressed(MOUSE_BUTTON_LEFT) && !(a.touchMode && a.touch.covers(GetMousePosition()))) {
            dragging_ = CheckCollisionPointRec(m, ratingBox()) ? 0 : CheckCollisionPointRec(m, comboBox()) ? 1 : -1;
            grab_ = m;
        }
        if (dragging_ >= 0 && IsMouseButtonDown(MOUSE_BUTTON_LEFT)) {
            const int k = dragging_ * 2;
            nudge(k, m.x - grab_.x, 600);
            nudge(k + 1, grab_.y - m.y, 400);  // y goes up
            grab_ = m;
        }
        if (in.mouseReleased(MOUSE_BUTTON_LEFT)) dragging_ = -1;
    }
    void draw() override {
        App& a = app();
        const Settings& s = a.settings;
        const PsychUi& ui = psychUi();
        gfx::beginCanvas();
        const bool forge = pf::on();
        const pf::Palette fp = pf::palette();
        const char* keys = delay_ ? (a.touchMode ? "- / + change the delay" : "LEFT/RIGHT delay (SHIFT: 10 ms)   TAB combo   R reset   ESC back")
                                  : (a.touchMode ? "Drag the rating and the combo where you want them"
                                                 : "ARROWS rating   W A S D combo   SHIFT: 10 px   drag with the mouse   TAB delay   R reset   ESC back");
        if (forge) pf::frame("ADJUST DELAY AND COMBO", pf::Surface::Generic, keys, a.now);
        else {
            drawMenuBackground(a.now, 0x5CC8FF, 0);
            gfx::text(FontId::Title, "ADJUST DELAY AND COMBO", gfx::W / 2, 40, 44, kGold, Align::Center, 2.0f);
        }
        const Color ink = forge ? fp.text : kIvory, accent = forge ? fp.accent : kGold;
        if (delay_) {
            // The beat as the note shows it, the offset taken away as songs take it.
            const double vis = clock_ - s.offsetMs;
            const double frac = std::fmod(vis / 500.0 + 1000.0, 1.0);
            const float pulse = float(std::exp(-frac * 7.0));
            gfx::glow({640, 300}, 110 + 50 * pulse, fade(accent, 0.35f + 0.4f * pulse));
            DrawCircleV({640, 300}, 44 + 12 * pulse, fade(accent, 0.85f));
            gfx::drawReceptor(gfx::kDown, {640, 520}, 90, WHITE);
            for (int k = -1; k < 6; ++k) {
                const double beatT = (std::floor(vis / 500.0) + k) * 500.0;
                const float y = 520 + float(beatT - vis) * 0.9f;
                if (y > 460 && y < 760) gfx::drawNote(gfx::kDown, {640, y}, 90);
            }
            const std::string t = TextFormat(i18n::trf("Audio offset: %+d ms"), int(std::lround(s.offsetMs)));
            i18n::Untranslated already;
            if (forge) pf::text(t, gfx::W / 2, 150, 2.0f, fp.title, Align::Center);
            else gfx::text(FontId::Ui, t, gfx::W / 2, 140, 34, WHITE, Align::Center, 1.5f);
        } else {
            // Where songs pop them up (the middle of the screen as the stage's).
            DrawLine(0, gfx::H / 2, gfx::W, gfx::H / 2, fade(ink, 0.15f));
            DrawLine(int(gfx::W * 0.35f), 0, int(gfx::W * 0.35f), gfx::H, fade(ink, 0.15f));
            const Rectangle rb = ratingBox(), cb = comboBox();
            if (dragging_ == 0) DrawRectangleLinesEx(rb, 2, fade(accent, 0.8f));
            if (dragging_ == 1) DrawRectangleLinesEx(cb, 2, fade(accent, 0.8f));
            if (psychLook()) {
                const Vector2 rs = ui.ratingSize(0);
                ui.ratingAt(0, rb.x, rb.y, std::floor(rs.x * 0.7f) / rs.x, 1.0f);
                float x = cb.x;
                for (const char d : std::string("123")) {
                    const Vector2 ns = ui.numSize(d - '0');
                    if (ns.x > 0) ui.numAt(d - '0', x, cb.y, std::floor(ns.x * 0.5f) / ns.x, 1.0f);
                    x += 43.0f;
                }
            } else {
                gfx::text(FontId::Title, ratingInfo(kDivine).name, rb.x + rb.width * 0.5f, rb.y, 46, Color{255, 215, 100, 255}, Align::Center, 2.5f);
                gfx::text(FontId::Ui, "x123", cb.x + cb.width * 0.5f, cb.y, 34, WHITE, Align::Center, 2.0f);
            }
            const std::string t = TextFormat(i18n::trf("Rating: %+d, %+d    Combo: %+d, %+d"), int(std::lround(s.comboOffset[0])),
                                             int(std::lround(s.comboOffset[1])), int(std::lround(s.comboOffset[2])),
                                             int(std::lround(s.comboOffset[3])));
            i18n::Untranslated already;
            if (forge) pf::text(t, gfx::W / 2, 122, 1.3f, fp.muted, Align::Center);
            else gfx::text(FontId::Ui, t, gfx::W / 2, 96, 24, fade(kIvory, 0.8f), Align::Center);
        }
        if (!forge) {
            DrawRectangleRec({0, gfx::H - 40, gfx::W, 40}, Color{0, 0, 0, 150});
            gfx::text(FontId::Ui, keys, gfx::W / 2, gfx::H - 33, 20, Color{220, 214, 235, 255}, Align::Center);
        }
        gfx::endCanvas();
    }

private:
    // Psych's pictures when the Psych Engine interface has them, else the game's own letters.
    static bool psychLook() { return psychUi().active() && psychUi().ratingSize(0).x > 0; }
    // Where the rating and the digits are, as songs place them (popUpScore's, before they fall).
    Rectangle ratingBox() const {
        const float* off = app().settings.comboOffset;
        if (psychLook()) {
            const Vector2 rs = psychUi().ratingSize(0);
            const float k = std::floor(rs.x * 0.7f) / rs.x;
            return {gfx::W * 0.35f - 40.0f + off[0], (gfx::H - rs.y) * 0.5f - 60.0f - off[1], rs.x * k, rs.y * k};
        }
        return {gfx::W / 2 + off[0] - 110, 300 - off[1], 220, 52};
    }
    Rectangle comboBox() const {
        const float* off = app().settings.comboOffset;
        if (psychLook()) {
            const Vector2 ns = psychUi().numSize(1);
            const float h = ns.y * (ns.x > 0 ? std::floor(ns.x * 0.5f) / ns.x : 0.5f);
            return {gfx::W * 0.35f - 90.0f + off[2], (gfx::H - ns.y) * 0.5f + 80.0f - off[3], 43.0f * 3, std::max(h, 30.0f)};
        }
        return {gfx::W / 2 + off[2] - 60, 352 - off[3], 120, 40};
    }
    bool delay_ = false;
    int dragging_ = -1;  // 0 the rating, 1 the combo
    Vector2 grab_{};
    double clock_ = 0;
};

std::unique_ptr<State> makeCalibration() { return std::make_unique<CalibrationState>(); }
std::unique_ptr<State> makeAdjustCombo() { return std::make_unique<AdjustComboState>(); }

}  // namespace gh
