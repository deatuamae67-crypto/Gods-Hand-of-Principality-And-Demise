// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

// The "Psych Engine" interface style: notes, receptors, holds, ratings,
// combo numbers, countdown, health bar, font, sounds and menu music taken
// from a Psych Engine / JS Engine copy that the player points the game at.
// None of those files ship with this game; anything missing falls back to
// the game's own look.
#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "raylib.h"

namespace gh {

namespace scene {
class Files;
}

class PsychUi {
public:
    static constexpr int kRatingPics = 5;  // sick, good, bad, shit, perfect (ratingAt's `which`; 4: Perfect!!, #104)
    // Looks for the assets under `folder` (the engine's folder, its assets/
    // folder, or shared/). Returns how many pieces were found; `report`
    // says what is missing.
    int load(const std::string& folder, std::string& report);
    // The same, looking in `firstRoots` before the folder: a song's own mod
    // brings its own fonts, health bar, notes, ratings and sounds, as in Psych
    // (Paths looks in the current mod first).
    int load(const std::string& folder, std::string& report, const std::vector<std::string>& firstRoots);
    void unload();
    // Before load(): Psych's "Note Skins" option (images/noteSkins/NOTE_assets-<skin>.png,
    // "" = NOTE_assets) and "Note Colors" (per direction: main, highlight, outline).
    void setNoteSkin(const std::string& skin) {
        skin_ = skin;
        ++generation_;
    }
    // Once loaded: another note skin, from the same folders, without loading
    // the rest again (the Note skin screen's preview). False when it is off
    // or no NOTE_assets was found.
    bool changeNoteSkin(const std::string& skin);
    // Psych's pixel notes for a pixel stage (#104, Thorns): the copy's or
    // mod's pixelUI/NOTE_assets.png and its ENDS (grids of 4 x 5 and 4 x 2
    // pictures) as the note skin, unsmoothed; off, the usual skin again. The
    // atlas they become is written to cacheDir. True while they are in use.
    bool usePixelNotes(bool on, const std::string& cacheDir);
    bool pixelNotes() const { return pixel_; }
    // Where else a note skin may be: every installed mod's folders.
    void setSkinRoots(std::vector<std::string> roots) { skinRoots_ = std::move(roots); }
    void setPalette(const uint32_t colors[4][3]);
    // Psych 0.6.3's Note Colors (issue #150): each direction's hue (degrees),
    // saturation and brightness (percent) shifts, what a skin with colours of
    // its own takes instead of the palette above (that is a template's).
    void setArrowHsv(const int hsv[4][3]);
    // Note color presets' Quant-Based (issue #104): each beat division's
    // colours (main, highlight, outline; notecolor::kQuantCount of them) and
    // whether notes drawn between beginTinted and endDir take them: a note
    // given a division's main colour gets that division's highlight and
    // outline. Other colours keep a white highlight and an outline a third as
    // bright; so does every note where the graphics card can't run it.
    void setQuantPalette(const uint32_t colors[][3], bool on);
    // The note colours in use: direction dir's main colour (k 0), highlight (1) and outline (2), 0xRRGGBB.
    uint32_t paletteColor(int dir, int k) const { return palette_[dir & 3][std::clamp(k, 0, 2)]; }
    bool active() const { return active_; }
    // The note skin in use is a colour template (Psych 0.7's noteSkins/): its notes show the note colours.
    bool colourTemplate() const { return active_ && template_; }
    // The note skin in use has colours of its own (Psych 0.6.3's NOTE_assets).
    bool fixedColours() const { return active_ && notes_.id && !template_; }
    // Changes whenever the notes may look different (loaded, skin, colours,
    // smoothing): pictures of notes made before are out of date.
    uint32_t generation() const { return generation_; }
    // Psych's antialiasing option: smooth (bilinear) or sharp scaling of the pictures.
    void setSmooth(bool smooth);
    void setActive(bool on) { active_ = on; }

    // Drawing in canvas units. `size` is a note's width, as in gfx::drawNote.
    // Each returns false when that piece is missing (draw the game's own).
    // Psych 0.7 / JS Engine note skins are colour templates: the notes of a
    // direction are drawn between beginDir and endDir to get their colours.
    // A skin with colours of its own (Psych 0.6.3's, JS Engine's Classic):
    // beginDir shifts its arrows by 0.6.3's Note Colors (setArrowHsv), as
    // 0.6.3's colour swap does (issue #150), and beginTinted turns them to
    // each note's preset colour (issue #104); nothing while unshifted.
    void beginDir(int dir) const;
    // Note color presets (issue #50): between beginTinted and endDir the notes,
    // holds and receptors of a colour template take the colour each one is
    // given (`rgb`, 0xRRGGBB) as Psych's arrows show one - that colour, a white
    // highlight and an outline a third as bright. It goes in the vertices, so
    // notes of many colours are still drawn together. Skins with fixed colours
    // keep theirs; `rgb` past 0xFFFFFF (notecolor::kOwn): the direction's own,
    // with beginDir.
    // dir: the lane's direction (a skin with colours of its own needs it).
    void beginTinted(int dir = -1) const;
    void endDir() const;
    // Whether beginDir/beginTinted put a shader on a skin with colours of its
    // own: a note color preset is on (`preset`), or 0.6.3's Note Colors
    // shift an arrow (false for colour templates, which always have one).
    bool fixedSkinShaded(bool preset) const;
    // Options > Note color preset (notecolor::Preset) for the 0.6.3 presets
    // below. Set by App::applyNotePalette.
    void setPreset(int preset);
    // Psych 0.6.3's presets (issue #174): a skin with colours of its own
    // under a preset other than Normal is drawn as JS Engine's 0.6.3
    // versions draw it - every lane's notes, holds and receptors from the
    // red (right) arrow's pictures, the notes and receptors turned to the
    // lane, so a colour looks the same in every lane (each arrow's outline
    // and highlight have hues of their own); beginTinted turns them from the
    // red arrow's colour, and Grayscale and Char-Based take the copy's
    // GRAY_NOTE_assets and NOTE_assets_colored when it has them (JS Engine
    // 0.6.3's, as it draws them), else the same made from the red arrow.
    // Not on a pixel stage (JS Engine draws its own arrows there).
    bool presetArrows() const;
    // 0.6.3's Note Colors of direction dir: hue in turns, saturation and brightness as fractions.
    const float* arrowHsv(int dir) const { return arrowHsv_[dir & 3]; }
    // skin: one of extraSkin()'s, -1 the note skin in use.
    bool note(int dir, Vector2 c, float size, float alpha, float angle, uint32_t rgb = 0xFF000000u, int skin = -1) const;
    // The width and height note() covers around its centre ({0, 0} without the skin).
    Vector2 noteExtent(int dir, float size, int skin = -1) const;
    // The note as a FlxSprite of the skin draws it (no setGraphicSize): its
    // frame's box with the top-left corner at `pos`, scaled by `scale` about
    // the box's centre (Psych 0.6.3's Note Colors, issue #169).
    bool noteSprite(int dir, Vector2 pos, float scale, float alpha) const;
    // How far from its centre a receptor of that size may draw: its biggest
    // picture (idle, pressed or any lit frame) turned any way (0: none).
    float strumReach(int dir, float size, int skin = -1) const;
    // How long a receptor's hit animation lasts (its confirm frames at 24 a
    // second, as Psych plays them); 0 without the Psych interface or frames.
    double confirmSeconds(int dir) const;
    // state: 0 idle, 1 pressed, 2 hit; t: seconds since the hit (its animation's frame).
    bool strum(int dir, Vector2 c, float size, int state, float alpha, float angle, double t, uint32_t rgb = 0xFF000000u,
               int skin = -1) const;
    // cap false: a piece of a hold, its body alone (the Rainbow preset's holds change colour along them).
    // Drawn at holdAlpha of `alpha`: Psych's 60%, or whole (Options: Full opacity holds, issue #91).
    float holdAlpha = 0.6f;
    bool hold(int dir, float x, float y0, float y1, float width, float alpha, uint32_t rgb = 0xFF000000u, bool cap = true,
              int skin = -1) const;
    // How tall hold()'s end is drawn at `width` (0 without the skin's pieces).
    float holdEndLength(int dir, float width, int skin = -1) const;

    // Other note skins a song uses (issue #79): note types' textures, JS
    // Engine characters' noteskins, receptors' scripted textures. extraSkin
    // loads a NOTE_assets-like atlas by its picture's path once and gives its
    // number for note(), hold() and strum(); -1 when it is missing (or is the
    // skin in use): those notes keep the skin in use. Drawn even without the
    // Psych interface, at the size the skin in use (or Psych's 0.7) gives a
    // picture of that size. Kept until clearExtraSkins().
    int extraSkin(const std::string& png);
    void clearExtraSkins();
    // Changes with clearExtraSkins: numbers kept from before mean nothing then.
    uint32_t extraEpoch() const { return extraEpoch_; }
    // Whether a skin (-1: the one in use) is a colour template, as its arrows show.
    bool skinTemplate(int skin) const;
    // Whether a skin (-1: the one in use) has direction dir's note (what 0),
    // receptor (1) or hold (2).
    bool hasPiece(int skin, int dir, int what) const;
    // The note skin in use's picture ("" without the interface).
    const std::string& notePath() const { return notePath_; }
    // Between beginColours (or beginSwap) and endColours, whatever is drawn
    // takes three colours in place of a template's red, green and blue
    // (0xRRGGBB, as Psych's RGB shader: a note type's rgbShader), or has
    // Psych 0.6.3's colour swap (hue turned, saturation added, brightness
    // times 1 + b), whichever skin it comes from.
    void beginColours(const uint32_t c[3]) const;
    void beginSwap(const float hsb[3]) const;
    void endColours() const;
    bool rating(int which, Vector2 c, float scale, float alpha) const;  // 0 sick .. 3 shit
    bool combo(long long value, Vector2 c, float scale, float alpha) const;
    // The rating and digit pictures with their top-left corner at (x, y), as
    // Psych's popUpScore places them; their sizes ({0, 0} when missing).
    Vector2 ratingSize(int which) const;
    Vector2 numSize(int digit) const;
    bool ratingAt(int which, float x, float y, float scale, float alpha) const;
    bool numAt(int digit, float x, float y, float scale, float alpha) const;
    // A comma drawn as the digits are (white, a black outline), for a digit
    // picture `h` pixels high whose top-left corner is at (x, y).
    void commaAt(float x, float y, float h, float alpha) const;
    bool countdown(int i, Vector2 c, float alpha) const;  // 0 ready, 1 set, 2 go
    // healthBar.png drawn at `frame` (its own size: healthBarSize(), {0, 0}
    // without it). Psych 0.7's picture is a frame drawn over the colours, 3
    // pixels in; 0.6's is a background under them, 4 pixels in (barInset()).
    Vector2 healthBarSize() const;
    float barInset() const { return barOnTop_ ? 3.0f : 4.0f; }
    bool barOnTop() const { return barOnTop_; }
    // frameAlpha: the picture's own (Psych 0.6 scripts fade healthBarBG on its own); < 0: alpha.
    // fill, when given, draws each colour's part (0 the left one) in its place.
    bool healthBar(Rectangle frame, Color left, Color right, float leftFrac, float alpha, float frameAlpha = -1,
                   const std::function<void(Rectangle, int, Color)>& fill = {}) const;
    // Psych's time bar (timeBar.png around a black bar and its white fill)
    // at `frame` (timeBarSize()); false when the interface is off.
    Vector2 timeBarSize() const;
    bool timeBar(Rectangle frame, float frac, float alpha, float frameAlpha = -1) const;
    // HUD text in vcr.ttf with Psych's black outline, placed as a FlxText
    // whose box is at (x, y): centred on x when align is 0 (left edge at x:
    // -1, right edge: 1), `size` as FlxText's (Flash's em size, not raylib's
    // line height). False without the font. edge: the outline's colour
    // (Showcase Mode's counts: white around dark colours, issue #236).
    bool text(const std::string& s, float x, float y, float size, Color c, int align = 0, float border = 1.25f, Color edge = BLACK) const;
    float textWidth(const std::string& s, float size) const;  // as text() draws it
    float lineHeight(float size) const;                       // a FlxText line (OpenFL's ascent + descent)
    // Alphabet's bold letters (images/alphabet.png), the pause menu's font;
    // `height` is a capital letter's height. Width of the drawn text, or -1
    // without the alphabet.
    float alphabet(const std::string& s, float x, float y, float height, float alpha) const;
    // The same with the plain (not bold) letters, as Psych's option names.
    float alphabetNormal(const std::string& s, float x, float y, float height, float alpha) const;
    // How wide alphabet() / alphabetNormal() draw s (-1 without the alphabet).
    float alphabetWidth(const std::string& s, float height, bool bold = true) const;
    bool hasAlphabet() const { return alphabet_.id != 0; }
    // The height of Alphabet's "A" at scale 1 (the `height` that draws its
    // letters at Flixel's scale 1), or -1 without the alphabet.
    float alphabetLetterHeight(bool bold) const;
    // Psych 0.6.3's bold letters (JS Engine's before 0.7.3's colours, issue
    // #169) at Flixel's `scale`: each letter's box with its top at y (0.7's
    // sit on a line), a symbol moved by its offsetsBold ("-" 30 down), spaces
    // 28 wide. Width drawn, or -1 without the alphabet.
    float alphabet063(const std::string& s, float x, float y, float scale, float alpha) const;
    // The engine copy's folders the interface was read from (with the song's
    // own mod first while a song plays): the menus read their pictures there too.
    const std::vector<std::string>& roots() const { return roots_; }
    const Font* font() const { return font_.texture.id ? &font_ : nullptr; }
    const std::string& menuMusic() const { return menuMusic_; }
    // The pause menu's song: 0 none, 1 breakfast, 2 tea-time (the other one
    // when the chosen one is missing).
    std::string pauseMusic(int which) const;
    void applySounds() const;  // menu and gameplay sounds replace the game's own

private:
    struct Frame {
        Rectangle src{};
        float fx = 0, fy = 0, fw = 0, fh = 0;
        bool rotated = false;
    };
    bool drawFrame(const Texture2D& tex, bool tmpl, const Frame& f, Vector2 c, float scale, float alpha, float angle,
                   bool flipY = false, uint32_t rgb = 0xFF000000u) const;
    // The colour a piece is drawn with: white at `alpha`, or a preset's
    // colour (rgb) on a colour template.
    Color tintOf(float alpha, uint32_t rgb, bool tmpl) const;
    bool loadNotes(const scene::Files& f);
    void unloadNotes();
    using AtlasList = std::vector<std::pair<std::string, Frame>>;
    static std::vector<Frame> frames(const AtlasList& atlas, const std::string& prefix);
    std::vector<Frame> frames(const std::string& prefix) const { return frames(atlas_, prefix); }
    // Each direction's frames, found once per skin: a song draws thousands of
    // notes a frame, and frames() looks through the whole atlas.
    struct DirFrames {
        std::vector<Frame> note, idle, confirm, press, piece, end;
    };
    static void findDirFrames(const AtlasList& atlas, DirFrames out[4]);
    DirFrames dirFrames_[4];
    std::string notePath_;
    struct ExtraSkin {
        std::string path;
        Texture2D tex{};
        bool tmpl = false;
        DirFrames dirs[4];
    };
    std::vector<ExtraSkin> extra_;
    uint32_t extraEpoch_ = 1;
    // Reads a NOTE_assets-like atlas (false: none, or no arrow in it).
    bool readSkin(const std::string& png, ExtraSkin& s) const;
    const DirFrames* dirsOf(int skin, int dir) const;
    // What a skin draws direction dir with: its frames, picture and turn -
    // the 0.6.3 presets' red arrow, turned (presetArrows), for the skin in use.
    struct Pics {
        const DirFrames* df = nullptr;
        const Texture2D* tex = nullptr;
        bool tmpl = false;
        float turn = 0;
    };
    Pics picsOf(int skin, int dir) const;
    // JS Engine 0.6.3's GRAY_NOTE_assets (0) and NOTE_assets_colored (1),
    // where the copy has them (loadNotes), read when their preset is chosen.
    int preset_ = 0;
    std::string presetPng_[2];
    ExtraSkin presetSkin_[2];
    bool presetTried_[2] = {false, false};
    void loadPresetSkin();
    const ExtraSkin* presetSkin() const;  // the chosen preset's, when read
    const Texture2D& texOf(int skin) const { return skin < 0 ? notes_ : extra_[size_t(skin)].tex; }
    bool tmplOf(int skin) const { return skin < 0 ? template_ : extra_[size_t(skin)].tmpl; }
    // The width a picture of width `own` is scaled from: the skin in use's
    // arrow (Psych scales every note picture by the same 0.7).
    float refWidth(int skin, float own) const;
    mutable Shader colourShader_{}, swapShader_{}, swapTintShader_{}, colouredShader_{};
    mutable int colourLoc_[3] = {-1, -1, -1}, swapLoc_ = -1, swapTintLoc_ = -1, colouredLoc_ = -1;
    // beginDir/beginTinted began a shader (endDir ends it); swapTint_: the
    // vertex colour is the colour a fixed-colour skin's note is swapped to.
    mutable bool laneShader_ = false, swapTint_ = false;
    mutable bool extraShaders_ = false;
    bool loadExtraShaders() const;

    bool active_ = false;
    uint32_t generation_ = 0;
    std::string root_, skin_;
    std::vector<std::string> skinRoots_;
    std::vector<std::string> roots_;  // where load() looked (changeNoteSkin looks there again)
    bool pixel_ = false;     // usePixelNotes: the pixel notes in use
    std::string pixelPng_;   // their atlas (loadNotes takes it first)
    size_t ownRoots_ = 0;  // the first of them: the song's mod folders (found first whatever the name)
    uint32_t palette_[4][3] = {{0xC24B99, 0xFFFFFF, 0x3C1F56},
                               {0x00FFFF, 0xFFFFFF, 0x1542B7},
                               {0x12FA05, 0xFFFFFF, 0x0A4447},
                               {0xF9393F, 0xFFFFFF, 0x651038}};
    float arrowHsv_[4][3] = {};  // 0.6.3's shifts: hue in turns, saturation and brightness as fractions
    bool smooth_ = true;
    Texture2D notes_{};
    bool template_ = false;  // RGB template skin (recoloured per direction)
    Shader paletteShader_{};
    Shader tintShader_{};  // note color presets: the colour in each vertex
    Shader quantShader_{};  // and Quant-Based's: each division's three colours
    int quantLoc_[3] = {-1, -1, -1};
    float quantRgb_[3][20 * 3] = {};  // main, highlight, outline: 20 colours each, 0..1
    bool quantOn_ = false;
    mutable bool quantSent_ = false;  // quantRgb_ is in quantShader_'s uniforms
    int locR_ = -1, locG_ = -1, locB_ = -1;
    std::vector<std::pair<std::string, Frame>> atlas_;  // NOTE_assets frames by name
    // Rating pictures: sick, good, bad, shit and (when the copy or mod has one) perfect (#104).
    Texture2D ratings_[kRatingPics]{}, nums_[10]{}, count_[3]{}, bar_{}, timeBar_{};
    // The hit popups' pictures in one texture (ratings, digits and
    // H-Slice+JS's comma, drawn at the digits' height): thousands of popups
    // on a spam chart are a few draw calls, not one a picture (issue #104).
    Texture2D popAtlas_{};
    Rectangle ratingSrc_[kRatingPics]{}, numSrc_[10]{}, commaSrc_{};
    Vector2 commaOff_{};   // the comma picture's top left from commaAt's point, at commaRef_
    float commaRef_ = 0;  // the height it was drawn at
    void buildPopupAtlas(Image (&ratings)[kRatingPics], Image (&nums)[10]);  // gives the pictures up
    bool barOnTop_ = true, timeOnTop_ = true;  // Psych 0.7's frames (see barInset())
    Font font_{};
    // raylib sizes a font by its line height (ascent - descent), Flash by its
    // em square: a FlxText of size 20 is drawn at 20 * fontScale_.
    float fontScale_ = 1.0f, fontAscent_ = 1.0f;
    Texture2D alphabet_{};
    std::vector<std::pair<std::string, Frame>> letters_;  // alphabet frames ("A bold0000"...)
    const Frame* letter(char c, bool bold = true) const;
    const Frame* findLetter(char c, bool bold) const;
    float drawLetters(const std::string& s, float x, float y, float height, float alpha, bool bold, bool draw) const;
    // letter() for each character, found once: the pause menu draws its
    // letters every frame, and the atlas holds hundreds of frames.
    mutable std::array<const Frame*, 128> letterOf_{}, normalOf_{};
    mutable std::array<bool, 128> letterKnown_{}, normalKnown_{};
    // Psych 1.0's alphabet.json: each character's animation name and its
    // offsets (the apostrophe sits high, the dash in the middle...).
    std::array<std::string, 128> letterAnim_{};
    std::array<Vector2, 128> offBold_{}, offNormal_{};
    std::vector<std::pair<int, std::string>> sounds_;  // Sfx id -> file
    std::string menuMusic_, pauseMusic_, teaTime_;
};

PsychUi& psychUi();

// Psych Engine / JS Engine copies already on the player's disk: engine builds
// installed as mod packs (mods/), or unpacked in or next to the game's folder.
// The most complete first (an engine's own build before a mod's reskin).
// The game uses the best one when no folder was chosen.
struct PsychFolder {
    std::string path;
    int score = 0;  // pieces of the interface found
};
std::vector<PsychFolder> findPsychFolders(const std::string& gameBase);
int psychFolderScore(const std::string& folder);
// Whether a mod's folders hold any piece of the interface (a font, the health
// bar, a note skin, ratings, sounds...).
bool hasPsychPieces(const std::vector<std::string>& roots);
// The note skins a copy has (images/noteSkins/NOTE_assets-<name>.png), by
// name (as its list.txt names them). `modRoots`: other folders whose
// noteSkins/ count too (every installed mod's, the game's own).
std::vector<std::string> psychNoteSkins(const std::string& folder, const std::vector<std::string>& modRoots = {});
// Skin `skin`'s picture among those ("" when none).
std::string psychNoteSkinFile(const std::string& folder, const std::vector<std::string>& modRoots, const std::string& skin);

}  // namespace gh
