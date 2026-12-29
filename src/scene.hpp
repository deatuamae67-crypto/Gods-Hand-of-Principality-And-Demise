// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

// Psych-style scene model for mod songs: sprites, texts, characters, cameras,
// strums, tweens and timers, with Flixel's positioning rules. Pure logic
// (no rendering), so scripts and stages can be tested headless;
// scene_draw.cpp renders it with raylib.
#pragma once

#include <algorithm>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <initializer_list>
#include <string>
#include <string_view>
#include <tuple>
#include <variant>
#include <vector>

#include "animate_atlas.hpp"
#include "psych.hpp"

namespace gh::scene {

using Value = std::variant<std::monostate, bool, double, std::string>;
double toNum(const Value& v, double def = 0);
bool toBool(const Value& v, bool def = false);
std::string toStr(const Value& v);

constexpr float kW = 1280, kH = 720;

bool readFile(const std::string& path, std::string& out);  // binary-safe, UTF-8 paths

// File lookup across content roots (the song's mod first), case-insensitive
// so mods made on Windows also work on Linux and macOS.
class Files {
public:
    void setRoots(std::vector<std::string> roots);
    // The other installed mods' asset folders: find() looks there when the
    // song's own roots do not have a file (mods reuse each other's characters,
    // stages, images and sounds; a borrowed stage or character brings its
    // script). list() never does, so another mod's global scripts/ do not run
    // in this one.
    void setSharedRoots(std::vector<std::string> roots);
    const std::vector<std::string>& roots() const { return roots_; }
    const std::vector<std::string>& sharedRoots() const { return shared_; }
    std::string find(const std::string& rel) const;  // full path or ""
    std::string findOwn(const std::string& rel) const;  // the song's own roots only
    // The first of `rels` found, each of the first `rootFirst` roots tried
    // with every name before the next (a mod's own file, whatever its name,
    // before a later root's), then as find() does with each name.
    std::string findFirst(std::initializer_list<std::string> rels, size_t rootFirst) const;
    // Files directly inside relDir (across roots, first root wins per name).
    std::vector<std::string> list(const std::string& relDir, const std::string& ext) const;

private:
    std::string resolveIn(const std::string& root, const std::string& rel) const;
    const std::vector<std::string>& dirEntries(const std::string& dir) const;
    std::vector<std::string> roots_, shared_;
    mutable std::map<std::string, std::vector<std::string>> dirCache_;
    mutable std::map<std::string, std::string> sharedFound_;  // rel path -> file ("" = none) in the shared roots
};

struct Graphic {
    std::vector<std::string> files;          // PNG paths, one per texture
    std::vector<std::pair<int, int>> sizes;  // texture sizes
    // Its frames; an Adobe Animate atlas's grow as animations ask for them
    // (animFrames), so they can change on a shared, const graphic.
    mutable std::vector<psych::AtlasFrame> frames;
    bool solid = false;
    uint32_t solidColor = 0xFFFFFFFF;        // ARGB
    // A picture from images/icons/: a health icon a script added beside
    // iconP1 and iconP2 (issue #196), hidden with them by Showcase Mode.
    bool healthIcon = false;
    // Asked for as an atlas (makeAnimatedLuaSprite, loadFrames) but with no
    // XML, JSON or packer text beside it: the game shows the picture whole,
    // where Flixel gives the sprite no frames at all (checkEmptyFrame).
    bool noFrameData = false;
    // An Adobe Animate texture atlas (images/<key>/Animation.json): frame i
    // draws pieces[i], pieces of the spritemaps (files) each with its own
    // matrix; `made` finds a frame already made (symbol, frame, stage matrix).
    std::shared_ptr<const psych::AnimateAtlas> animate;
    mutable std::vector<std::vector<psych::AnimatePiece>> pieces;
    mutable std::map<std::tuple<int, int, bool>, int> made;
};
using GraphicPtr = std::shared_ptr<const Graphic>;

// The frames of an animation of a graphic: Flixel's addByPrefix (or
// addByIndices, with indices) for an atlas; for an Adobe Animate atlas, the
// frames of a label of its main timeline or of a symbol (labelsFirst: which
// is looked for first), made as they are asked for.
std::vector<int> animFrames(const Graphic& g, std::string_view prefix, const std::vector<int>& indices = {},
                            bool labelsFirst = true, bool stageMatrix = false);

class GraphicCache {
public:
    explicit GraphicCache(const Files& f) : files_(f) {}
    // A plain PNG, or a grid of frames when a size is given or `animated`:
    // Flixel's loadGraphic(image, animated, frameWidth, frameHeight).
    GraphicPtr image(const std::string& key, int gridW = 0, int gridH = 0, bool animated = false);
    GraphicPtr atlas(const std::string& keys);  // Sparrow/Packer; "a,b" merges several
    GraphicPtr solid(int w, int h, uint32_t argb);
    std::vector<std::string> missing;           // keys not found (for the debug log)
    std::vector<std::string> pngFiles() const;  // every texture referenced so far

private:
    bool loadPng(const std::string& key, std::string& path, int& w, int& h);
    bool loadAnimate(Graphic& g, const std::string& key, const std::string& animationJson);
    const Files& files_;
    std::map<std::string, GraphicPtr> cache_;
};

// Flixel's checkEmptyFrame: a sprite drawn with no picture takes HaxeFlixel's
// default one (16 by 16), and its size and origin from it; its scale and
// offset stay as they were. Done for the sprites with a shader alone, which
// paint over it (issue #121: Amphotercity Reformed's tunnel is a
// makeLuaSprite with no image, scaled 250 times, with a shader); the game
// draws nothing for the others, as before (Flixel shows its logo there).
// A picture with no frame data, asked for as an atlas (Graphic::noFrameData),
// gives no frames in Flixel either, so with a shader it is the same 16 by 16
// picture, its offset updateHitbox's for no frame (issue #254: Broken Tool's
// background is a makeAnimatedLuaSprite of a picture with no XML, scaled 192
// times to 3072 pixels, under its Minecraft shader).
extern const char* const kFlixelDefaultFile;  // the picture's name for readFile
GraphicPtr flixelDefaultGraphic();
class Sprite;
void checkEmptyFrame(Sprite& s);

// Psych's three cameras, then those the scripts make (new FlxCamera):
// Cam(kScriptCam0 + i) is Scene::scriptCams[i].
enum class Cam : uint8_t { Game = 0, Hud = 1, Other = 2 };
inline constexpr int kScriptCam0 = 3;
inline constexpr size_t kMaxScriptCams = 250;

// A shader on a sprite or a camera. Like Psych's FlxRuntimeShader, every
// sprite gets its own instance (its own uniform values) of a named source.
struct ShaderInstance {
    std::string name;
    std::map<std::string, std::vector<float>, std::less<>> floats;
    std::map<std::string, std::vector<int>, std::less<>> ints;  // ints and bools
    std::map<std::string, std::string, std::less<>> samplers;   // image keys
    float timeRate = 0;  // built-in effects: their time uniform advances by elapsed * timeRate
    std::string timeName = "uTime";  // that uniform (JS Engine's VCR effect: iTime, blocked glitch: time)
};
using ShaderPtr = std::shared_ptr<ShaderInstance>;
struct ShaderSource {
    std::string frag, vert;
};
enum class Kind : uint8_t { Sprite, Text, Character, Marker };

struct Anim {
    std::string name;
    std::vector<int> frames;
    double fps = 24;
    bool loop = false;
    bool hasOffset = false;
    float offX = 0, offY = 0;
};

struct TextStyle {
    std::string text, font;
    float size = 16;
    uint32_t color = 0xFFFFFFFF, borderColor = 0xFF000000;
    float borderSize = 0;
    int align = 0;  // 0 left, 1 center, 2 right
    float fieldWidth = 0;
    bool italic = false;
    // Made by a script (makeLuaText, new FlxText): drawn with the Three digit
    // delimiter on its numbers when it is on (issue #104), `text` itself
    // left as the script wrote it; the grouped copy is kept until it changes.
    bool fromScript = false;
    std::string groupedFrom, grouped;
};

class Sprite {
public:
    virtual ~Sprite() = default;
    std::string tag;
    Kind kind = Kind::Sprite;
    GraphicPtr graphic;
    float x = 0, y = 0, width = 0, height = 0, frameW = 0, frameH = 0;
    float offsetX = 0, offsetY = 0, originX = 0, originY = 0;
    // The offset is updateHitbox's (not one a script or an animation set):
    // checkEmptyFrame redoes it for a sprite Flixel gives no frames.
    bool hitboxOffset = false;
    float scaleX = 1, scaleY = 1, scrollX = 1, scrollY = 1;
    float angle = 0, alpha = 1;
    // How much the camera's zoom reaches it: 1 all of it, 0 none (Codename
    // Engine's zoomFactor: a sky that stays its size as the camera zooms).
    float zoomFactor = 1;
    // A stage sprite that plays its animation on the beat (every
    // `beatEvery` beats; Codename's type="beat"), 0 if it does not.
    int beatEvery = 0;
    uint32_t color = 0xFFFFFF;
    // Flixel's colorTransform: each pixel's red, green, blue and alpha times
    // a multiplier, plus an offset (-255..255). The red, green and blue
    // multipliers are `color`'s until a script sets one (ctOwn), and a script
    // setting `color` takes them back, as FlxSprite.color does; the alpha
    // multiplier comes on top of `alpha`. D&B's Colored_Apple event tweens
    // these to draw characters in one flat colour (issue #49).
    float ctMul[4] = {1, 1, 1, 1};
    float ctOff[4] = {0, 0, 0, 0};
    bool ctOwn = false;
    // Drawn differently from `color` alone (a transform tweened back to none is not).
    bool colorTransformed() const {
        if (ctOff[0] != 0 || ctOff[1] != 0 || ctOff[2] != 0 || ctOff[3] != 0 || ctMul[3] != 1) return true;
        if (!ctOwn) return false;
        for (int c = 0; c < 3; ++c)
            if (ctMul[c] != float((color >> (16 - 8 * c)) & 255) / 255.0f) return true;
        return false;
    }
    float ctMultiplier(int c) const;          // the one in force: 0 red .. 3 alpha
    void setCtMultiplier(int c, float v);
    // FlxSprite.setColorTransform: color and alpha from the multipliers, and the offsets.
    void setColorTransform(const float mul[4], const float off[4]);
    bool flipX = false, flipY = false, visible = true, antialiasing = true, active = true;
    Cam cam = Cam::Game;
    int blend = 0;  // 0 normal, 1 add, 2 multiply, 3 screen, 4 subtract
    bool inScene = false;
    ShaderPtr shader;
    // More shader layers after `shader` (addSpriteShader), each applied to
    // what the one before it drew.
    std::vector<ShaderPtr> moreShaders;

    std::vector<Anim> anims;
    int cur = -1, animFrame = 0;
    double animTime = 0;
    bool finished = true, paused = false, reversed = false;
    int frame = 0;

    TextStyle text;

    void setGraphic(GraphicPtr g);  // Flixel frames setter: sizes from frame 0, origin centred
    void updateHitbox();
    void setGraphicSize(float w, float h);
    void centerOrigin() { originX = frameW * 0.5f; originY = frameH * 0.5f; }
    void screenCenter(bool cx, bool cy);
    void addAnim(Anim a);
    bool play(const std::string& name, bool force = false, bool rev = false, int startFrame = 0);
    void finishAnim();
    void updateAnim(double dt);
    // FlxObject motion: velocity, acceleration, drag and maxVelocity (and
    // their angular forms), moved each frame as Flixel's updateMotion does.
    float velX = 0, velY = 0, accX = 0, accY = 0, dragX = 0, dragY = 0, maxVelX = 10000, maxVelY = 10000;
    float angVel = 0, angAcc = 0, angDrag = 0, maxAngular = 10000;
    bool moves = true;
    void updateMotion(double dt);
    // FlxBackdrop (issue #212): the picture repeated across the camera's
    // view on these axes (1 X, 2 Y, 3 both), `spacing` pixels between copies.
    uint8_t repeatAxes = 0;
    float spacingX = 0, spacingY = 0;
    const Anim* curAnim() const { return cur >= 0 && cur < int(anims.size()) ? &anims[size_t(cur)] : nullptr; }
    std::string curAnimName() const { const Anim* a = curAnim(); return a ? a->name : ""; }
    bool hasAnim(std::string_view n) const;
    Anim* anim(std::string_view n);

    virtual bool get(std::string_view field, Value& out) const;
    virtual bool set(std::string_view field, const Value& v);
};
using SpritePtr = std::shared_ptr<Sprite>;

// One argument of `new FlxBackdrop(...)` after its picture, as either script
// language hands it over.
struct CtorArg {
    enum Kind { None, Num, Bool, Str } kind = None;
    double num = 0;
    bool flag = false;
    std::string str;
};
// FlxBackdrop's settings from its constructor: flixel-addons 3's
// (graphic, repeatAxes = XY, spacingX = 0, spacingY = 0), or 2's
// (graphic, scrollX = 1, scrollY = 1, repeatX = true, repeatY = true, spaceX = 0, spaceY = 0).
void initBackdrop(Sprite& s, const std::vector<CtorArg>& after);
// FlxAxes as a script gives it (X 0x01, Y 0x10, XY 0x11, or "x", "y", "xy") as repeatAxes' bits.
uint8_t axesBits(const CtorArg& a);

class Character : public Sprite {
public:
    std::string name;
    psych::CharacterDef def;
    bool isPlayer = false;
    bool builtin = false;  // no JSON found: drawn with the game's own figures
    int builtinId = 0;
    double holdTimer = 0, heyTimer = 0, now = 0, lastAnimAt = -10, lastDanceAt = -10;
    // When it last took a pose, in the order of every character's poses
    // (animSerial()): who sang while a note's callbacks ran (issue #104).
    uint64_t lastAnimSerial = 0;
    bool specialAnim = false, stunned = false, skipDance = false, danceIdle = false, danced = false, hasMiss = false;
    int danceEvery = 2;
    std::string idleSuffix, lastAnim;
    float camX = 0, camY = 0, posX = 0, posY = 0;
    std::string icon = "face";
    uint32_t barColor = 0xA1A1A1;
    double singDuration = 4;
    float groupX = 0, groupY = 0;  // boyfriendGroup / dadGroup / gfGroup position

    void recalcDance(bool initial);
    void dance();
    void playAnim(const std::string& n, bool force = false, bool rev = false, int startFrame = 0);
    // A note's sing pose (the engine's; scripts call playAnim), started over
    // by every note as Psych and JS Engine do (issue #92) - once a frame, by
    // the frame's first note (noteMs: its time), as H-Slice's one hit a frame
    // (issues #153 and #163): dense spam shows each frame the direction it
    // starts with, not the last lane's every frame (which looked frozen).
    void sing(const std::string& anim, double noteMs = -1e300);
    double singFrame = -1, singStamp = -1, singNoteMs = 0;  // the frame (now, frameStamp()) and note time of the last start
    // JS Engine's Double Note Ghosts (issue #74): the row (a 48th of a beat)
    // of the chord it sang last, so it takes a chord's first pose once
    // (Character.mostRecentRow).
    long long ghostRow = -(1LL << 62);
    // Psych Character.update: hey/special/miss endings, hold timer, -loop anims.
    void updateChar(double dt, double stepMs, bool playerHolding);
    // How long poses are kept (Options: Sing pose length, #104): the player's
    // characters' and the others', 0 BPM-Based ... 4 Fast (Settings::poseLengthBf).
    static void setPoseLengths(int player, int others);
    // The song's playback rate (poses last as long in the song at any rate,
    // Psych's / pitch) and JS Engine's singDurMult (the GF speed from 500
    // BPM), set every frame of a song (issue #167).
    static void setPoseTiming(double rate, double mult);
    bool get(std::string_view field, Value& out) const override;
    bool set(std::string_view field, const Value& v) override;
};
using CharacterPtr = std::shared_ptr<Character>;
// The count of poses every character has taken so far (Character::lastAnimSerial).
uint64_t animSerial();
// The game's frame (its clock, set once a frame by the play state): two
// sing poses in one frame are one start (Character::sing), even for a
// character whose own clock is not running.
void setFrameStamp(double t);
double frameStamp();

// JS Engine's afterimages of a singer (issue #74): a copy of its pose, drawn
// just behind it, that fades away. Double Note Ghosts: one a singer, in its
// health bar colour, singing another note of a chord. CrossFade: faded
// copies that drift off, so many at once a group (its limit).
enum GhostGroup : uint8_t { kGhostDouble, kGhostCrossBf, kGhostCrossOpp, kGhostCrossGf };
struct Ghost {
    Sprite spr;                        // the copy: pose, place, flips, scale, tint and alpha
    const Character* owner = nullptr;  // drawn just behind it (only compared)
    uint8_t group = kGhostDouble;
    float alpha0 = 0.8f;               // the alpha it fades from, to nothing...
    double life = 0.75, t = 0;         // ...in `life` seconds; `t` since it appeared
};

struct Camera {
    float zoom = 1, angle = 0, alpha = 1, x = 0, y = 0, scrollX = 0, scrollY = 0;
    bool visible = true;
    bool followsGame = false;  // follow(camFollow): it scrolls as the game camera does
    float shakeIntensity = 0, shakeTime = 0, shakeX = 0, shakeY = 0;
    uint32_t flashColor = 0xFFFFFFFF;
    float flashDur = 0, flashTime = 0;
    uint32_t fadeColor = 0xFF000000;
    float fadeDur = 0, fadeTime = 0, fadeAlpha = 0;
    bool fadeIn = false;
    bool fadeClears = false;  // the fade goes at its end (Codename's reversed flash)
    uint32_t bgColor = 0;
    std::vector<ShaderPtr> filters;  // camera shaders (ShaderFilter), applied in order
    void update(double dt, unsigned seed);
    bool get(std::string_view field, Value& out) const;
    bool set(std::string_view field, const Value& v);
};

struct Strum {
    float x = 0, y = 0, alpha = 1, angle = 0, scaleX = 0.7f, scaleY = 0.7f, direction = 90;
    bool visible = true, downScroll = false;
    float defX = 0, defY = 0;
    float defScale = 0.7f;  // its scale when nothing changed it (JS Engine's noteTweenScaleX/Y count from it)
    // A script's picture for it (Psych's texture, issue #79): images/<texture>.png; "" its side's.
    std::string texture;
    bool get(std::string_view field, Value& out) const;
    bool set(std::string_view field, const Value& v);
};

struct Tween {
    std::string tag, target;
    struct Field { std::string name; double from = 0, to = 0; bool init = false; };
    std::vector<Field> fields;
    bool isColor = false;
    uint32_t c0 = 0, c1 = 0;
    double dur = 1, t = 0, delay = 0;
    std::string ease = "linear", onComplete;
    int script = -1;
};

struct Timer {
    std::string tag;
    double time = 1, t = 0;
    int loops = 1, done = 0;
    int script = -1;
};

struct Completion {
    bool timer = false;
    int script = -1;
    std::string tag, fn;
    int loops = 0, left = 0;
};

class Scene {
public:
    Scene() : gfx(files) {}
    Files files;
    GraphicCache gfx;

    std::map<std::string, SpritePtr, std::less<>> objects;  // Lua tags and named stage objects
    std::vector<SpritePtr> order;                            // draw order (characters and markers included)
    CharacterPtr bf, dad, gf;
    // hudMarker: where the game draws Psych's timeBarBG, timeBar, timeTxt,
    // strumLineNotes, grpNoteSplashes, notes, healthBarBG and healthBar;
    // iconMarker, just after it: iconP1, iconP2, scoreTxt and botplayTxt. Each
    // counts as that many members (issue #196), so a script's
    // setObjectOrder(tag, getObjectOrder('iconP2') - 1) puts its sprite over
    // the health bar and under the icons, as in Psych 0.6 and JS Engine.
    SpritePtr gfMarker, hudMarker, iconMarker;
    static constexpr const char* kHudMembers[] = {"timeBarBG", "timeBar", "timeTxt", "strumLineNotes",
                                                  "grpNoteSplashes", "notes", "healthBarBG", "healthBar"};
    static constexpr const char* kIconMembers[] = {"iconP1", "iconP2", "scoreTxt", "botplayTxt"};
    // HUD elements exposed to scripts (only visibility/alpha/offsets are used)
    std::map<std::string, SpritePtr, std::less<>> hud;

    Camera camGame, camHud, camOther;
    // Cameras the scripts made (new FlxCamera), named "__flxcam<i>"; a deque,
    // so they stay where they are as more are made.
    struct ScriptCamera {
        std::string name;
        Camera cam;
    };
    std::deque<ScriptCamera> scriptCams;
    // FlxG.cameras.list: the cameras drawn, bottom first. FlxG.cameras.add,
    // insert and remove change it, as in Flixel.
    std::vector<Cam> camList{Cam::Game, Cam::Hud, Cam::Other};
    // The names scripts keep their cameras under (setVar): Psych 0.7.3's
    // cameraFromString looks there, so setObjectCamera('boyfriend', 'camChar').
    std::map<std::string, std::string, std::less<>> camVars;
    // The names scripts keep sprites under (setVar, game.variables.set): as
    // Psych's getObjectDirectly looks in PlayState.variables, Lua's
    // setProperty('tristan.alpha', 1) reaches the character an HScript made
    // with new Character(...) and kept as 'tristan' (issue #195). Name -> tag.
    std::map<std::string, std::string, std::less<>> spriteVars;
    float followX = 0, followY = 0;
    bool camForced = false, camZooming = false;
    // Options > Camera movement (issue #241): H-Slice+JS's (true), faster
    // with a higher BPM (camBpmFactor), or Psych's (false), the same speed
    // whatever the song.
    bool camFollowsBpm = false;
    double defaultCamZoom = 1.05, cameraSpeed = 1, camZoomingMult = 1, camZoomingDecay = 1;
    // The camera bops every this many beats (0: never), camZoomingMult times
    // as hard: JS Engine's camBopInterval and camBopIntensity (issue #170).
    double camBopInterval = 4;
    double gfSpeed = 1;
    std::vector<Strum> strums;  // opponent 0..K-1 then player K..2K-1
    int keys = 4;
    std::vector<Tween> tweens;
    std::vector<Timer> timers;
    std::vector<Completion> completions;  // consumed by the script host
    psych::StageDef stage;
    std::map<std::string, Value, std::less<>> vars;  // setVar/getVar
    std::map<std::string, ShaderSource, std::less<>> shaderSources;  // initLuaShader
    std::map<std::string, ShaderPtr, std::less<>> cameraShaders;     // setCameraShader, by index name
    std::vector<Ghost> ghosts;  // issue #74, oldest first
    double now = 0;
    unsigned frameSeed = 1;

    // Lookups
    Sprite* find(std::string_view name) const;
    Character* character(std::string_view name) const;  // bf/boyfriend/0, dad/opponent/1, gf/girlfriend/2
    Camera* camera(std::string_view name);
    static Cam camFromName(std::string_view name);  // Psych's three only
    // Any camera: Psych's three by their names, then the scripts' own (by
    // name or by the name a script keeps it under); anything else is the
    // game camera, as in Psych.
    Cam camByName(std::string_view name) const;
    Camera& cam(Cam c);
    const Camera& cam(Cam c) const;
    std::string camName(Cam c) const;  // "camGame", "camHUD", "camOther", "__flxcam<i>"
    Cam newCamera(float x = 0, float y = 0, float zoom = 1);  // new FlxCamera
    void listCamera(Cam c, int pos = -1);  // FlxG.cameras.add (on top) or insert at pos
    void unlistCamera(Cam c);              // FlxG.cameras.remove
    template <class F> void forEachCamera(F&& f) {
        f(camGame), f(camHud), f(camOther);
        for (ScriptCamera& c : scriptCams) f(c.cam);
    }

    // Ordering (Psych add/insert semantics)
    void addBehindCharacters(const SpritePtr& s);  // addLuaSprite(tag, false)
    void addFront(const SpritePtr& s);             // addLuaSprite(tag, true)
    // Whether the sprite is drawn now. Flixel's add() and insert() leave a
    // member where it is, so scripts adding a sprite again (after
    // setObjectOrder, say) do not move it: the Lua and HScript adds ask this.
    bool contains(const SpritePtr& s) const { return std::find(order.begin(), order.end(), s) != order.end(); }
    void remove(const SpritePtr& s);
    // Psych's member indices (getObjectOrder, setObjectOrder, game.members):
    // gf sits inside gfGroup there, one member, where the order lists the
    // group's marker and gf one after the other, so the gf just after its
    // marker takes no index of its own.
    bool inGfGroup(size_t pos) const {
        return pos > 0 && pos < order.size() && gf && order[pos] == gf && order[pos - 1] == gfMarker;
    }
    int memberCount() const;
    int span(size_t pos) const;            // how many members order[pos] counts as (markers: their HUD's)
    int memberIndex(size_t pos) const;     // the member index of order[pos]
    size_t insertPos(int member) const;    // where insert(member, obj) puts obj in order
    SpritePtr member(int index) const;     // members[index], null outside
    void insertMember(int member, const SpritePtr& s);  // FlxGroup.insert
    int indexOf(std::string_view name) const;
    void setOrder(std::string_view name, int pos);

    // Properties by path: "bf.x", "camGame.zoom", "tag.scale.x",
    // "playerStrums.members[0].x", "gf.animation.curAnim.name"
    bool getProp(std::string_view path, Value& out) const;
    bool setProp(std::string_view path, const Value& v);
    Strum* strumByGroup(std::string_view group, int index);
    // What the game keeps outside the scene (the HUD: iconP1, healthBar,
    // scoreTxt...), set by the script host: tweens reach it as getProperty
    // and setProperty do, the game's first, then the scene's.
    std::function<bool(std::string_view, Value&)> gameGet;
    std::function<bool(std::string_view, const Value&)> gameSet;
    bool getAnyProp(std::string_view path, Value& out) const {
        return (gameGet && gameGet(path, out)) || getProp(path, out);
    }
    bool setAnyProp(std::string_view path, const Value& v) { return (gameSet && gameSet(path, v)) || setProp(path, v); }

    // JS Engine's ghosts (issue #74). doubleGhost: the singer's copy (its one)
    // sings `anim` where the singer stands, in `tint` (0xRRGGBB), from 0.8 to
    // nothing in 0.75 s. crossFade: a copy of the singer's frame now, in
    // `tint` at 0.3, that plays on at 24 fps from a little to the side
    // (kCrossFadeNames `mode`), drifts and fades in 0.35 s; false when its
    // group already has `limit` (Flixel's group maxSize takes no more).
    void doubleGhost(const Character& c, const std::string& anim, uint32_t tint);
    bool crossFade(const Character& c, uint8_t group, int limit, int mode, bool isDad, uint32_t tint);
    static bool coin();  // FlxG.random.bool() for the ghosts' colours

    // Tweens and timers
    void tween(Tween tw);
    void cancelTween(std::string_view tag);
    void timer(Timer t);
    void cancelTimer(std::string_view tag);

    void update(double dt, double stepMs, const bool playerHolding);
    // Psych camera follow targets
    void focusOn(int who);  // 0 bf, 1 dad, 2 gf
    void cameraTarget(float& x, float& y, int who) const;
};

}  // namespace gh::scene
