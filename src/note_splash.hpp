// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

// Psych Engine's note splashes (issue #76): the bursts a SICK! hit makes on
// its receptor, as Psych Engine 0.6.3 and 0.7.3 and later draw them - their
// atlases, animations, frame rates, offsets and colours - read from the
// song's mod, the other installed mods or the Psych Engine copy: a chart's
// splashSkin, the player's splash skin and the splashes note types give
// their notes included. Pure data, no drawing: the play state draws them.
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "psych.hpp"

namespace gh {

// Whose rules a splash follows. Psych063: images/noteSplashes.png first, two
// variants at most, 24 frames a second give or take 2, and the picture's own
// colours (moved round the colour wheel by Psych 0.6.3's colour swap).
// Psych073: images/noteSplashes/noteSplashes.png first, its .txt (0.7.3) or
// .json (1.0) settings, as many variants as it has, and the colours of the
// notes (the picture is a template of red, green and blue).
enum class SplashRules : uint8_t { Psych063, Psych073 };

// A splash atlas's settings, from the .txt next to it (Psych 0.7.3: the
// animation's name, the lowest and highest frame rates, then an offset for
// each animation) or its .json (Psych 1.0: each animation by its note data,
// a scale, whether the notes' colours may recolour it, fixed colours).
struct SplashConfig {
    bool txt = false, json = false;
    std::string anim = "note splash";
    int fpsMin = 22, fpsMax = 26;
    // 0.7.3: by animation id (direction + 4 x (variant - 1)), wrapped round.
    std::vector<std::pair<float, float>> offsets;
    struct Anim {
        std::string prefix;
        std::vector<int> indices;
        float offX = 0, offY = 0;
        int fpsMin = 22, fpsMax = 26;
        int noteData = 0;  // direction + 4 x variant
    };
    std::vector<Anim> anims;  // 1.0
    float scale = 1;
    bool allowRGB = true;
    // 1.0's "rgb": a colour for the template's red, green and blue (-1 in a
    // part: that part of the note's own colour); unset: the note's colour.
    bool rgbSet[3] = {false, false, false};
    int rgb[3][3] = {{-1, -1, -1}, {-1, -1, -1}, {-1, -1, -1}};
};
bool parseSplashTxt(std::string_view text, SplashConfig& out);
bool parseSplashJson(std::string_view text, SplashConfig& out);

// One animation of a splash: its frames (indices into the atlas), its frame
// rates (one picked at random between them each time) and its offset (the
// sprite's: Psych's 10, 10 and the settings' own).
struct SplashAnim {
    std::vector<int> frames;
    int fpsMin = 22, fpsMax = 26;
    float offX = 10, offY = 10;
};

// The animations an atlas gives each direction (purple, blue, green, red):
// variants[dir][k] is variant k + 1 ("note splash purple 1", "... 2"...).
struct SplashSkin {
    std::vector<SplashAnim> variants[4];
    float scale = 1;
    bool allowRGB = true;
    bool rgbSet[3] = {false, false, false};
    int rgb[3][3] = {{-1, -1, -1}, {-1, -1, -1}, {-1, -1, -1}};
    bool empty() const {
        for (const auto& v : variants)
            if (!v.empty()) return false;
        return true;
    }
};
SplashSkin buildSplashSkin(const std::vector<psych::AtlasFrame>& frames, const SplashConfig& cfg, SplashRules rules);

// Psych keeps its colour-template splashes in images/noteSplashes/: those are
// recoloured with the notes' colours. Older pictures straight in images/
// (noteSplashes, HURTnoteSplashes, a mod's own) keep theirs.
bool isSplashTemplateKey(std::string_view key);

// The skin chosen in the options as Psych adds it to the default splash's
// name: "-" and the name in lower case, its spaces as "_" (0.7.3) or "-" (1.0).
std::string splashSkinPostfix(std::string_view skin, bool psych1);

// The splash skins a Psych copy and the mods offer (images/noteSplashes/list.txt
// and the noteSplashes-<name>.png pictures next to it), by name, without "Psych".
std::vector<std::string> splashSkinNames(const std::vector<std::string>& roots);

// Psych 0.6.3's colour swap (hue turned, saturation added, brightness
// multiplied by 1 + b) that takes colour `from` to colour `to`, both 0xRRGGBB:
// a 0.6.3 splash drawn in its direction's colour then shows `to`.
void colorSwapBetween(uint32_t from, uint32_t to, float out[3]);

// The frame of a splash animation `seconds` after it began at `fps` frames a
// second, or -1 once it has played through (Psych kills it then).
int splashFrameAt(const SplashAnim& a, double fps, double seconds);

// Note types' and characters' own note skins (issue #79): whether a note
// atlas is a colour template, from its four arrows' pixels. Psych 0.7's
// templates draw every arrow alike in pure red, green and blue, which the
// note's three colours replace; older pictures (and JS Engine's Classic skin,
// though it sits in noteskins/) have their own: purple, blue, green and red.
struct NoteHeads {
    float mean[4][3] = {};  // each arrow's average colour (0 to 1) over its opaque pixels
    float purity[4] = {};   // the share of those in a single pure channel
    int count[4] = {};
};
// rect[d]: direction d's arrow as stored in the picture (x, y, width, height).
NoteHeads measureNoteHeads(const uint8_t* rgba, int w, int h, const int rect[4][4]);
// A colour template: all four arrows pure and alike.
bool templateHeads(const NoteHeads& m);
// Clearly a picture with its own colours: arrows of different colours.
bool colouredHeads(const NoteHeads& m);
// Whether a note skin is recoloured: a template by its pixels, or one in a
// noteSkins/ folder (as Psych 0.7 and JS Engine keep them) whose arrows do
// not show colours of their own.
bool noteSkinIsTemplate(const NoteHeads& m, std::string_view path);

// Psych's Note Skins (Options > Note skin, issue #104): the pictures
// images/noteSkins/NOTE_assets-<key>.png of some folders, named as their
// list.txt names them ("Future" for NOTE_assets-future.png).
// The key Psych makes of a name: trimmed, in lower case, spaces as _.
std::string noteSkinKey(std::string_view name);
// The skins in images/noteSkins/ (or noteskins/) of these folders, one of
// each key: the names list.txt gives, in its order, folder after folder;
// then the pictures no list names, by their own names, sorted.
std::vector<std::string> listNoteSkins(const std::vector<std::string>& roots);
// Skin `name`'s picture in the first of these folders that has it ("" when
// none): the one its key names, or the one named as it is, in any case.
std::string findNoteSkin(const std::vector<std::string>& roots, std::string_view name);

// Random numbers for the splashes' variants and frame rates (xorshift32):
// the same song played again, or rendered, picks the same ones.
inline uint32_t splashRandom(uint32_t& s) {
    if (s == 0) s = 0x9E3779B9u;
    s ^= s << 13;
    s ^= s >> 17;
    s ^= s << 5;
    return s;
}
// A whole number from lo to hi (both included), as FlxG.random.int.
inline int splashRandomInt(uint32_t& s, int lo, int hi) {
    if (hi <= lo) return lo;
    return lo + int(splashRandom(s) % uint32_t(hi - lo + 1));
}

}  // namespace gh
