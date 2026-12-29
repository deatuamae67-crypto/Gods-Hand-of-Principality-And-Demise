// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

// Headless tests for the Psych compatibility layer: atlases, character and
// stage JSON, events, the scene model and the Lua API. Also a corpus runner:
// gh_tests --psych-corpus <dir> loads every atlas, character, stage and
// script found under <dir> and reports anything that fails.
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include <vector>

#include "basegame.hpp"
#include "builtin_events.hpp"
#include "char_files.hpp"
#include "chart.hpp"
#include "common.hpp"
#include "lua_host.hpp"
#include "note_splash.hpp"
#include "animate_atlas.hpp"
#include "psych.hpp"
#include "scene.hpp"
#include "script3d.hpp"
#include "lauxlib.h"
#include "lua.h"
#include "lualib.h"

using namespace gh;

extern int g_fail, g_pass;
#define PCHECK(cond)                                                             \
    do {                                                                         \
        if (cond) ++g_pass;                                                      \
        else { ++g_fail; std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } \
    } while (0)

static bool pnear(double a, double b, double eps = 1e-4) { return std::fabs(a - b) <= eps; }

namespace {

struct StubGame : ScriptGame {
    double pos = 0, health = 1, score = 0, iconY = 0;  // iconY: a HUD object the game keeps (iconP1)
    std::vector<std::string> events, prints;
    int countdownStarts = 0;
    double clock = -1;  // os.clock's game clock (-1: the real time)
    double songPosition() const override { return pos; }
    double gameClock() const override { return clock; }
    bool getGameProp(std::string_view p, scene::Value& out) override {
        if (p == "health") { out = health; return true; }
        if (p == "songScore") { out = score; return true; }
        if (p == "iconP1.y") { out = iconY; return true; }
        if (p == "class:ClientPrefs.downScroll") { out = false; return true; }
        if (p == "notes.length" || p == "unspawnNotes.length" || p == "eventNotes.length") { out = 0.0; return true; }
        return false;
    }
    bool setGameProp(std::string_view p, const scene::Value& v) override {
        if (p == "health") { health = scene::toNum(v); return true; }
        if (p == "songScore") { score = scene::toNum(v); return true; }
        if (p == "iconP1.y") { iconY = scene::toNum(v); return true; }
        return false;
    }
    void triggerEvent(const std::string& n, const std::string& a, const std::string& b) override {
        events.push_back(n + "|" + a + "|" + b);
    }
    void debugPrint(const std::string& t, uint32_t) override { prints.push_back(t); }
    struct Notice { std::string text; bool error, debugMode; };
    std::vector<Notice> notices;
    void debugNotice(const std::string& t, bool error, bool debugMode) override {
        notices.push_back({t, error, debugMode});
        prints.push_back(t);
    }
    void startCountdown() override { ++countdownStarts; }
    int twists = 0;
    void doTwist() override { ++twists; }
    std::string saveRoot;
    std::string saveDir() override { return saveRoot; }
    scene::Scene* scene = nullptr;  // for extra characters (HScript new Character)
    bool makeExtraCharacter(const std::string& tag, const std::string& name, bool isPlayer, float x, float y) override {
        if (!scene) return false;
        auto c = std::make_shared<scene::Character>();
        c->kind = scene::Kind::Character;
        c->name = name;
        c->tag = tag;
        c->builtin = true;
        c->isPlayer = isPlayer;
        c->x = x;
        c->y = y;
        c->width = c->frameW = 400;
        c->height = c->frameH = 400;
        scene->objects[tag] = c;
        return true;
    }
};

const char* kAtlas = "\xEF\xBB\xBF<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
                     "<TextureAtlas imagePath=\"bf.png\">\n"
                     "  <!-- comment <SubTexture name=\"ghost\"/> -->\n"
                     "  <SubTexture name=\"BF idle dance0010\" x=\"0\" y=\"0\" width=\"10\" height=\"20\"/>\n"
                     "  <SubTexture name=\"BF idle dance0002\" x=\"10\" y=\"0\" width=\"10\" height=\"20\" frameX=\"-3\" frameY=\"-4\" frameWidth=\"16\" frameHeight=\"28\"/>\n"
                     "  <SubTexture name=\"BF idle dance0001\" x=\"20\" y=\"0\" width=\"12\" height=\"20\" rotated=\"true\"/>\n"
                     "  <SubTexture name=\"BF NOTE LEFT0000\" x=\"0\" y=\"20\" width=\"8\" height=\"8\"/>\n"
                     "  <SubTexture name=\"Tom &amp; Jerry0000\" x=\"0\" y=\"30\" width=\"4\" height=\"4\"/>\n"
                     "</TextureAtlas>\n";

void testAtlas() {
    psych::Atlas a;
    PCHECK(a.parseSparrow(kAtlas));
    PCHECK(a.frames.size() == 5);
    PCHECK(a.imagePath == "bf.png");
    PCHECK(a.frames[4].name == "Tom & Jerry0000");
    const auto idle = a.byPrefix("BF idle dance");
    PCHECK(idle.size() == 3 && idle[0] == 2 && idle[1] == 1 && idle[2] == 0);  // numeric order 1, 2, 10
    PCHECK(pnear(a.frames[1].fx, -3) && pnear(a.frames[1].fw, 16) && pnear(a.frames[1].fh, 28));
    PCHECK(a.frames[2].rotated && pnear(a.frames[2].fw, 20) && pnear(a.frames[2].fh, 12));
    PCHECK(pnear(a.frames[0].fw, 10));  // no frameWidth: the frame itself
    const auto ind = a.byIndices("BF idle dance", {10, 1, 7});
    PCHECK(ind.size() == 2 && ind[0] == 0 && ind[1] == 2);
    PCHECK(a.byPrefix("nope").empty());
    psych::Atlas p;
    PCHECK(p.parsePacker("idle_0 = 0 0 32 32\nidle_1 = 32 0 32 32\n"));
    PCHECK(p.frames.size() == 2 && pnear(p.frames[1].x, 32));
    // TexturePacker's JSON (3.0.1): the hash form, a trimmed frame and a rotated one.
    psych::Atlas tp;
    PCHECK(tp.parseTexturePacker(R"J({"frames": {
        "spin0001": {"frame": {"x": 2, "y": 4, "w": 10, "h": 20}, "rotated": false, "trimmed": true,
                     "spriteSourceSize": {"x": 3, "y": 5, "w": 10, "h": 20}, "sourceSize": {"w": 16, "h": 30}},
        "spin0000": {"frame": {"x": 20, "y": 0, "w": 12, "h": 6}, "rotated": true, "trimmed": false,
                     "spriteSourceSize": {"x": 0, "y": 0, "w": 12, "h": 6}, "sourceSize": {"w": 12, "h": 6}},
        "spin0000": {"frame": {"x": 99, "y": 99, "w": 1, "h": 1}}},
        "meta": {"image": "spin.png", "size": {"w": 64, "h": 64}}})J"));
    PCHECK(tp.frames.size() == 2 && tp.imagePath == "spin.png");  // a name twice: the first kept
    PCHECK(pnear(tp.frames[0].x, 2) && pnear(tp.frames[0].y, 4) && pnear(tp.frames[0].w, 10) && pnear(tp.frames[0].h, 20));
    PCHECK(pnear(tp.frames[0].fx, -3) && pnear(tp.frames[0].fy, -5) && pnear(tp.frames[0].fw, 16) && pnear(tp.frames[0].fh, 30));
    // Rotated: kept turned in the texture, its sides swapped there; shown 12 x 6.
    PCHECK(tp.frames[1].rotated && pnear(tp.frames[1].w, 6) && pnear(tp.frames[1].h, 12));
    PCHECK(pnear(tp.frames[1].fw, 12) && pnear(tp.frames[1].fh, 6));
    const auto spin = tp.byPrefix("spin");
    PCHECK(spin.size() == 2 && spin[0] == 1 && spin[1] == 0);
    // The array form, each frame with its "filename"; no sourceSize: the frame itself.
    psych::Atlas ta;
    PCHECK(ta.parseTexturePacker(R"J({"frames": [
        {"filename": "note0000", "frame": {"x": 0, "y": 0, "w": 8, "h": 8}},
        {"filename": "note0001", "frame": {"x": 8, "y": 0, "w": 8, "h": 9}, "rotated": false}]})J"));
    PCHECK(ta.frames.size() == 2 && ta.frames[1].name == "note0001" && pnear(ta.frames[1].fh, 9) && pnear(ta.frames[1].fx, 0));
    std::string terr;
    PCHECK(!ta.parseTexturePacker(R"J({"animations": {}})J", &terr) && !terr.empty());  // no "frames"
    PCHECK(!ta.parseTexturePacker("not json", &terr));
    const unsigned char png[24] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A, 0, 0, 0, 13, 'I', 'H', 'D', 'R',
                                   0, 0, 0x01, 0x2C, 0, 0, 0, 0x96};
    int w = 0, h = 0;
    PCHECK(psych::pngSize(std::string_view(reinterpret_cast<const char*>(png), 24), w, h) && w == 300 && h == 150);
    PCHECK(!psych::pngSize("not a png at all, really not", w, h));
}

void testCharacterAndStage() {
    const char* json = R"({"animations": [
        {"loop": false, "offsets": [-5, 3], "anim": "idle", "fps": 24, "name": "BF idle dance", "indices": []},
        {"loop": true, "offsets": [0, 0], "anim": "danceLeft", "fps": 24, "name": "BF idle dance", "indices": [1, 2]}],
      "no_antialiasing": true, "image": "characters/BOYFRIEND, characters/extra", "position": [0, 350],
      "healthicon": "bf", "flip_x": true, "scale": 1.5, "camera_position": [10, -20],
      "healthbar_colors": [49, 176, 209], "sing_duration": 6.1})";
    psych::CharacterDef d;
    std::string err;
    PCHECK(psych::parseCharacter(json, d, err));
    PCHECK(d.images.size() == 2 && d.images[1] == "characters/extra");
    PCHECK(d.anims.size() == 2 && d.anims[0].anim == "idle" && pnear(d.anims[0].offX, -5));
    PCHECK(d.anims[1].indices.size() == 2 && d.anims[1].loop);
    PCHECK(!d.antialiasing && d.flipX && pnear(d.scale, 1.5) && pnear(d.posY, 350) && pnear(d.camY, -20));
    PCHECK(d.barColor == 0x31B0D1 && d.icon == "bf" && pnear(d.singDuration, 6.1));
    // JS Engine's health drain and screen shake (issue #65): its defaults when left out.
    PCHECK(!d.healthDrain && !d.shakeScreen && pnear(d.drainAmount, 0.023) && pnear(d.drainFloor, 0.1) &&
           pnear(d.shakeIntensity, 0.0075) && pnear(d.shakeDuration, 0.1));
    PCHECK(psych::parseCharacter(R"({"image": "characters/bambi", "health_drain": true, "drain_amount": 0.05, "drain_floor": 0.3,
        "shake_screen": true, "shake_intensity": 0.02, "shake_duration": 0.25})", d, err));
    PCHECK(d.healthDrain && d.shakeScreen && pnear(d.drainAmount, 0.05) && pnear(d.drainFloor, 0.3) && pnear(d.shakeIntensity, 0.02) &&
           pnear(d.shakeDuration, 0.25));
    // Issue #212: no healthbar_colors is Psych's red (Char-Based notes take it), not grey.
    PCHECK(d.barColor == 0xFF0000);

    const char* vslice = R"({"version": "1.0.0", "name": "Pico", "renderType": "sparrow", "assetPath": "characters/Pico_Basic",
      "scale": 1, "healthIcon": {"id": "pico"}, "offsets": [0, -400], "cameraOffsets": [0, 0], "singTime": 8,
      "animations": [{"name": "idle", "prefix": "Pico Idle Dance", "offsets": [0, 0]}, {"name": "singLEFT", "prefix": "Pico Note Right", "offsets": [-1, 2]}]})";
    PCHECK(psych::parseCharacter(vslice, d, err));
    PCHECK(d.images.size() == 1 && d.icon == "pico" && d.anims.size() == 2 && pnear(d.posY, -400));

    psych::StageDef st;
    PCHECK(psych::parseStage(R"({"directory": "week6", "defaultZoom": 1.05, "stageUI": "pixel", "boyfriend": [970, 320],
        "girlfriend": [580, 430], "opponent": [100, 100], "hide_girlfriend": true, "camera_boyfriend": [-100, -100],
        "camera_speed": 2, "objects": [{"type": "square", "name": "bg", "x": -5, "y": -6, "scale": [50, 60], "color": "FF0000"},
        {"type": "gfGroup"}]})", st, err));
    PCHECK(st.pixel && st.hideGf && pnear(st.zoom, 1.05) && pnear(st.bf[0], 970) && pnear(st.camBf[1], -100));
    PCHECK(st.objects.size() == 2 && st.objects[0].color == 0xFF0000 && pnear(st.objects[0].scaleY, 60));
    PCHECK(pnear(st.camSpeed, 2));
}

void testEventsAndMeta() {
    const char* chart = R"({"song": {"song": "Ev", "bpm": 100, "player1": "bf-pixel", "player2": "spirit", "gfVersion": "gf-pixel",
      "stage": "schoolEvil", "events": [[2000, [["Hey!", "bf", "0.6"], ["Add Camera Zoom", "", ""]]], [500, [["Change Character", "dad", "monster"]]]],
      "notes": [{"mustHitSection": true, "sectionNotes": [[0, 0, 0], [100, -1, "Play Animation", "hey", "bf"], [200, 1, 0, "GF Sing"]]}]}})";
    std::vector<psych::ChartEvent> ev;
    psych::parseEvents(chart, ev);
    PCHECK(ev.size() == 4);
    PCHECK(ev[0].timeMs == 100 && ev[0].name == "Play Animation" && ev[0].v2 == "bf");
    PCHECK(ev[1].timeMs == 500 && ev[1].name == "Change Character" && ev[1].v2 == "monster");
    PCHECK(ev[2].name == "Hey!" && ev[3].name == "Add Camera Zoom");
    const psych::SongMeta m = psych::parseSongMeta(chart);
    PCHECK(m.player == "bf-pixel" && m.opponent == "spirit" && m.gf == "gf-pixel" && m.stage == "schoolEvil");
    Chart c;
    std::string err;
    PCHECK(parseChart(chart, "Hard", c, err));
    PCHECK(c.events.size() == 4 && c.gf == "gf-pixel" && c.stage == "schoolEvil");
    PCHECK(c.notes.size() == 2 && (c.notes[1].flags & kFlagGF) && c.noteTypes[c.notes[1].type] == "GF Sing");

    std::vector<psych::ChartEvent> vs;
    psych::parseEvents(R"({"notes": {}, "events": [{"t": 10, "e": "ZoomCamera", "v": {"zoom": 1.3, "duration": 4, "ease": "expoOut"}},
        {"t": 20, "e": "PlayAnimation", "v": {"target": "gf", "anim": "cheer", "force": true}}]})", vs);
    PCHECK(vs.size() == 2 && vs[0].name == "__vslice_zoom" && vs[0].v1 == "1.3" && vs[1].name == "Play Animation" && vs[1].v2 == "gf");
    PCHECK(vs[0].v2 == "4|expoOut|stage");
    // V-Slice 0.5+: the ease split into a type and a direction; scroll speed in steps; focus offsets and eases.
    vs.clear();
    psych::parseEvents(R"({"notes": {}, "events": [
        {"t": 0, "e": "ZoomCamera", "v": {"zoom": 0.8, "duration": 16, "ease": "expo", "easeDir": "Out", "mode": "direct"}},
        {"t": 1, "e": "ScrollSpeed", "v": {"scroll": 1.5, "duration": 8, "ease": "quad", "easeDir": "InOut", "absolute": true}},
        {"t": 2, "e": "FocusCamera", "v": {"char": 2, "x": -50, "y": 20, "duration": 4, "ease": "sine", "easeDir": "In"}},
        {"t": 3, "e": "FocusCamera", "v": {"char": 1}},
        {"t": 4, "e": "ZoomCamera", "v": {"zoom": 1, "ease": "INSTANT", "easeDir": "Out"}}]})", vs);
    PCHECK(vs.size() == 5);
    PCHECK(vs.size() == 5 && vs[0].v2 == "16|expoOut|direct");
    PCHECK(vs.size() == 5 && vs[1].name == "__vslice_scroll" && vs[1].v1 == "1.5" && vs[1].v2 == "8|quadInOut|true");
    PCHECK(vs.size() == 5 && vs[2].name == "__vslice_focus" && vs[2].v1 == "2" && vs[2].v2 == "-50|20|4|sineIn");
    PCHECK(vs.size() == 5 && vs[3].v1 == "1" && vs[3].v2 == "0|0|4|CLASSIC");
    PCHECK(vs.size() == 5 && vs[4].v2 == "4|INSTANT|stage");

    PCHECK(psych::parseColor("FF0000") == 0xFFFF0000u);
    PCHECK(psych::parseColor("0xFF00FF00") == 0xFF00FF00u);
    PCHECK(psych::parseColor("#0000ff") == 0xFF0000FFu);
    PCHECK(psych::parseColor("white") == 0xFFFFFFFFu);
    PCHECK(psych::parseColor("garbage", 7) == 7);
    for (const char* e : {"linear", "quadIn", "quadOut", "cubeInOut", "sineInOut", "bounceOut", "elasticOut", "backIn", "expoInOut",
                          "circOut", "smoothStepInOut", "quartOut", "quintInOut"}) {
        PCHECK(pnear(psych::ease(e, 0.0), 0.0, 1e-3));
        PCHECK(pnear(psych::ease(e, 1.0), 1.0, 1e-3));
    }
    PCHECK(pnear(psych::ease("quadIn", 0.5), 0.25));
}

scene::GraphicPtr fakeAtlas(int frames, float w, float h) {
    auto g = std::make_shared<scene::Graphic>();
    g->files.push_back("fake.png");
    g->sizes.push_back({int(w * frames), int(h)});
    for (int i = 0; i < frames; ++i) {
        psych::AtlasFrame f;
        f.name = "anim" + std::to_string(1000 + i).substr(1);
        f.x = w * float(i);
        f.w = f.fw = w;
        f.h = f.fh = h;
        g->frames.push_back(f);
    }
    return g;
}

void testSceneModel() {
    {
        // Issue #121: a sprite with no picture and a shader gets Flixel's
        // default 16x16 one when drawn (checkEmptyFrame), its scale and
        // offset kept; without a shader it stays empty.
        scene::Sprite e;
        e.scaleX = e.scaleY = 250;
        e.updateHitbox();
        scene::checkEmptyFrame(e);
        PCHECK(!e.graphic);
        e.shader = std::make_shared<scene::ShaderInstance>();
        scene::checkEmptyFrame(e);
        PCHECK(e.graphic && e.graphic->frames.size() == 1 && pnear(e.frameW, 16) && pnear(e.width, 16));
        PCHECK(pnear(e.originX, 8) && pnear(e.scaleX, 250) && pnear(e.offsetX, 0));
        std::string png;
        PCHECK(scene::readFile(scene::kFlixelDefaultFile, png) && png.size() == 484 && png.compare(1, 3, "PNG") == 0);
        scene::Sprite t;
        t.kind = scene::Kind::Text;
        t.shader = e.shader;
        scene::checkEmptyFrame(t);
        PCHECK(!t.graphic);

        // Issue #254: a picture with no XML asked for as an atlas
        // (makeAnimatedLuaSprite) is shown whole, but under a shader it is
        // Flixel's frameless sprite: the 16x16 picture, updateHitbox's offset
        // for no frame (0), the script's own offset kept.
        auto plain = std::make_shared<scene::Graphic>(*fakeAtlas(1, 1280, 720));
        plain->noFrameData = true;
        scene::Sprite bg;
        bg.setGraphic(plain);
        bg.scaleX = bg.scaleY = 192;
        bg.updateHitbox();
        PCHECK(bg.hitboxOffset && pnear(bg.offsetX, -0.5f * (1280 * 192 - 1280)));
        scene::checkEmptyFrame(bg);
        PCHECK(bg.graphic == plain);  // no shader: the picture, as before
        bg.shader = e.shader;
        scene::checkEmptyFrame(bg);
        PCHECK(bg.graphic && bg.graphic != plain && pnear(bg.frameW, 16) && pnear(bg.width, 16) && pnear(bg.originX, 8));
        PCHECK(pnear(bg.offsetX, 0) && pnear(bg.offsetY, 0) && pnear(bg.scaleX, 192));
        scene::checkEmptyFrame(bg);
        PCHECK(pnear(bg.frameW, 16));
        scene::Sprite own;
        own.setGraphic(plain);
        own.scaleX = own.scaleY = 4;
        own.updateHitbox();
        PCHECK(own.set("offset.x", scene::Value(30.0)) && !own.hitboxOffset);
        own.moreShaders.push_back(e.shader);  // addSpriteShader's layers count too
        scene::checkEmptyFrame(own);
        PCHECK(pnear(own.frameW, 16) && pnear(own.offsetX, 30));
        // A picture with its XML keeps its frames under a shader.
        scene::Sprite anim;
        anim.setGraphic(fakeAtlas(2, 100, 50));
        anim.shader = e.shader;
        scene::checkEmptyFrame(anim);
        PCHECK(pnear(anim.frameW, 100) && anim.graphic->frames.size() == 2);
    }
    scene::Sprite s;
    s.setGraphic(fakeAtlas(4, 100, 50));
    PCHECK(pnear(s.width, 100) && pnear(s.originX, 50) && pnear(s.originY, 25));
    s.scaleX = s.scaleY = 2;
    s.updateHitbox();
    PCHECK(pnear(s.width, 200) && pnear(s.offsetX, -50) && pnear(s.offsetY, -25));
    s.setGraphicSize(300, 0);
    PCHECK(pnear(s.scaleX, 3) && pnear(s.scaleY, 3));
    s.screenCenter(true, false);
    PCHECK(pnear(s.x, (1280 - s.width) / 2));

    scene::Anim a;
    a.name = "go";
    a.frames = {0, 1, 2, 3};
    a.fps = 10;
    s.addAnim(a);
    PCHECK(s.play("go", true));
    s.updateAnim(0.25);  // 2.5 frames
    PCHECK(s.animFrame == 2 && !s.finished);
    s.updateAnim(0.06);
    PCHECK(s.animFrame == 3 && !s.finished);  // last frame shows for one frame time
    s.updateAnim(0.1);
    PCHECK(s.finished && s.animFrame == 3);
    PCHECK(!s.play("missing"));

    // FlxBackdrop (issue #212): flixel-addons 3's and 2's constructors, FlxAxes, spacing.
    {
        auto arg = [](double n) { scene::CtorArg a; a.kind = scene::CtorArg::Num; a.num = n; return a; };
        auto flag = [](bool b) { scene::CtorArg a; a.kind = scene::CtorArg::Bool; a.flag = b; return a; };
        auto text = [](const char* t) { scene::CtorArg a; a.kind = scene::CtorArg::Str; a.str = t; return a; };
        scene::Sprite b;
        scene::initBackdrop(b, {});
        PCHECK(b.repeatAxes == 3 && b.spacingX == 0 && b.scrollX == 1);
        scene::initBackdrop(b, {arg(16), arg(4), arg(6)});  // (graphic, FlxAxes.Y, 4, 6)
        PCHECK(b.repeatAxes == 2 && pnear(b.spacingX, 4) && pnear(b.spacingY, 6));
        scene::initBackdrop(b, {text("x")});
        PCHECK(b.repeatAxes == 1);
        scene::Sprite o;
        scene::initBackdrop(o, {arg(0.5), arg(0.25), flag(true), flag(false), arg(10)});  // the old form
        PCHECK(o.repeatAxes == 1 && pnear(o.scrollX, 0.5) && pnear(o.scrollY, 0.25) && pnear(o.spacingX, 10) && o.spacingY == 0);
        scene::Value v;
        PCHECK(o.set("repeatAxes", scene::Value(17.0)) && o.repeatAxes == 3 && o.get("repeatAxes", v) && scene::toNum(v) == 17);
        PCHECK(o.set("spacing.y", scene::Value(3.0)) && pnear(o.spacingY, 3));
    }

    scene::Character c;
    // Issue #212: a script's healthColorArray, one channel at a time.
    PCHECK(c.set("healthColorArray[0]", scene::Value(255.0)) && c.set("healthColorArray[1]", scene::Value(0.0)) &&
           c.set("healthColorArray[2]", scene::Value(300.0)) && c.barColor == 0xFF00FF);
    c.setGraphic(fakeAtlas(4, 100, 100));
    for (const char* n : {"danceLeft", "danceRight", "singLEFT"}) {
        scene::Anim an;
        an.name = n;
        an.frames = {0, 1};
        an.fps = 24;
        an.hasOffset = true;
        an.offX = std::string(n) == "singLEFT" ? 12.0f : 0.0f;
        c.addAnim(an);
    }
    c.recalcDance(true);
    PCHECK(c.danceIdle && c.danceEvery == 1);
    c.dance();
    PCHECK(c.curAnimName() == "danceRight");
    c.dance();
    PCHECK(c.curAnimName() == "danceLeft");
    c.playAnim("singLEFT", true);
    PCHECK(pnear(c.offsetX, 12));
    c.updateChar(0.5, 100, false);  // 0.5 s > 100 ms * 0.0011 * 4: back to dancing
    PCHECK(c.curAnimName().rfind("dance", 0) == 0);
    // Spam (issue #92): every note starts its pose over, as Psych and JS
    // Engine do (the same pose twice in one frame is one start); at 1000 BPM
    // the pose stays 0.2 s (issue #36: Psych's would be 0.066 s).
    {
        scene::Character k;
        k.setGraphic(fakeAtlas(4, 100, 100));
        for (const char* n : {"idle", "singLEFT", "singRIGHT"}) {
            scene::Anim an;
            an.name = n;
            an.frames = {0, 1, 2, 3};
            an.fps = 24;
            k.addAnim(an);
        }
        k.recalcDance(true);
        k.dance();
        auto tick = [&](double dt, double stepMs = 150.0) {  // 100 BPM unless said
            k.updateAnim(dt);
            k.updateChar(dt, stepMs, false);
        };
        k.sing("singLEFT");
        tick(0.09);
        PCHECK(k.curAnimName() == "singLEFT" && k.animFrame >= 2);  // it moved on
        k.sing("singLEFT");  // the next note: from the start
        PCHECK(k.curAnimName() == "singLEFT" && k.animFrame == 0);
        // Issues #153 and #163: every frame's notes start it over, as H-Slice
        // (no waiting for part of the pose: spam acted as one hit)...
        tick(0.05);
        k.sing("singLEFT");
        PCHECK(k.curAnimName() == "singLEFT" && k.animFrame == 0 && k.holdTimer == 0);
        tick(0.06);
        k.sing("singRIGHT");  // another direction: at once
        PCHECK(k.curAnimName() == "singRIGHT" && k.animFrame == 0);
        // ...the frame's first note taking the pose, not the last lane hit
        // (which kept dense spam in all four directions on one pose).
        tick(0.02);
        k.sing("singRIGHT", 300);
        k.sing("singLEFT", 100);
        k.sing("singRIGHT", 200);
        PCHECK(k.curAnimName() == "singLEFT" && k.animFrame == 0);
        scene::setFrameStamp(1);  // the game's next frame, the character's own clock still: a new start
        k.sing("singRIGHT", 400);
        PCHECK(k.curAnimName() == "singRIGHT");
        scene::setFrameStamp(0);
        tick(0.09);
        k.sing("singRIGHT");
        k.sing("singRIGHT");  // twice in one frame: still one start
        PCHECK(k.curAnimName() == "singRIGHT" && k.animFrame == 0 && k.holdTimer == 0);
        // Issue #167: a pose lasts Psych's stepCrochet * 0.0011 * singDuration
        // at the song's tempo, however fast: 0.66 s at 100 BPM...
        tick(0.6);
        PCHECK(k.curAnimName() == "singRIGHT");
        tick(0.1);
        PCHECK(k.curAnimName() == "idle");
        // ...66 ms at 1000 BPM (it was held at least 0.2 s)...
        k.sing("singLEFT");
        tick(0.05, 15.0);
        PCHECK(k.curAnimName() == "singLEFT");
        tick(0.03, 15.0);
        PCHECK(k.curAnimName() == "idle");
        // ...half as long at twice the rate (the same in the song), and JS
        // Engine's singDurMult (the GF speed from 500 BPM) times it.
        scene::Character::setPoseTiming(2, 1);
        k.sing("singLEFT");
        tick(0.3);
        PCHECK(k.curAnimName() == "singLEFT");
        tick(0.05);
        PCHECK(k.curAnimName() == "idle");
        scene::Character::setPoseTiming(1, 2);
        k.sing("singRIGHT");
        tick(0.1, 15.0);
        PCHECK(k.curAnimName() == "singRIGHT");
        tick(0.05, 15.0);
        PCHECK(k.curAnimName() == "idle");
        scene::Character::setPoseTiming(1, 1);
        k.playAnim("singLEFT", true);  // scripts are never held back
        k.playAnim("singRIGHT", true);
        PCHECK(k.curAnimName() == "singRIGHT");
    }

    // JS Engine's Double Note Ghosts and CrossFade (issue #74): a ghost is a
    // copy of the singer's frames that fades and goes, one Double ghost per
    // singer, CrossFade copies up to their group's limit.
    {
        scene::Scene gs;
        auto ch = std::make_shared<scene::Character>();
        ch->kind = scene::Kind::Character;
        ch->setGraphic(fakeAtlas(4, 100, 100));
        for (const char* n : {"singLEFT", "singRIGHT"}) {
            scene::Anim an;
            an.name = n;
            an.frames = {0, 1, 2, 3};
            an.fps = 24;
            ch->addAnim(an);
        }
        ch->x = 50;
        ch->y = 60;
        gs.bf = ch;
        gs.order = {ch};
        ch->playAnim("singLEFT", true);
        gs.doubleGhost(*ch, "missing", 0xFF0000);  // no such pose: no ghost
        PCHECK(gs.ghosts.empty());
        gs.doubleGhost(*ch, "singRIGHT", 0x8040FF);
        gs.doubleGhost(*ch, "singRIGHT", 0x8040FF);  // the singer's one ghost starts over
        PCHECK(gs.ghosts.size() == 1 && gs.ghosts[0].owner == ch.get() && gs.ghosts[0].group == scene::kGhostDouble);
        PCHECK(gs.ghosts[0].spr.curAnimName() == "singRIGHT" && gs.ghosts[0].spr.color == 0x8040FFu &&
               pnear(gs.ghosts[0].spr.alpha, 0.8) && pnear(gs.ghosts[0].spr.x, 50) && pnear(gs.ghosts[0].spr.y, 60));
        PCHECK(ch->curAnimName() == "singLEFT");  // the singer keeps its own pose
        PCHECK(gs.crossFade(*ch, scene::kGhostCrossBf, 1, 1, false, 0x1B008C));  // Static: +60, -50, still
        PCHECK(!gs.crossFade(*ch, scene::kGhostCrossBf, 1, 1, false, 0x1B008C));  // the limit is reached
        PCHECK(gs.ghosts.size() == 2 && pnear(gs.ghosts[1].spr.x, 110) && pnear(gs.ghosts[1].spr.y, 10) &&
               pnear(gs.ghosts[1].spr.alpha, 0.3) && pnear(gs.ghosts[1].spr.velX, 0));
        for (int i = 0; i < 20; ++i) PCHECK(gs.crossFade(*ch, scene::kGhostCrossOpp, 99, 0, true, 0));
        PCHECK(gs.ghosts.size() == 22);
        for (size_t i = 2; i < gs.ghosts.size(); ++i) {  // Mid-Fight Masses: 0..60 right, -50..50 down, drifting at 60 px/s
            const scene::Sprite& g = gs.ghosts[i].spr;
            PCHECK(g.x >= 50 && g.x <= 110 && g.y >= 10 && g.y <= 110 && pnear(std::fabs(g.velX), 60));
        }
        gs.update(0.375, 100, false);  // the CrossFade copies (0.35 s) are gone, the Double ghost half faded
        PCHECK(gs.ghosts.size() == 1 && pnear(gs.ghosts[0].spr.alpha, 0.4));
        gs.update(0.4, 100, false);
        PCHECK(gs.ghosts.empty());
        gs.doubleGhost(*ch, "singLEFT", 0);
        gs.remove(ch);  // a removed singer takes its ghosts along
        PCHECK(gs.ghosts.empty());

        // Psych's Toggle Trail event (issue #74) copies the singer's atlas and
        // the frame it shows into a new sprite, by name.
        ch->def.images = {"characters/BOYFRIEND", "characters/BF_extra"};
        scene::Value v;
        PCHECK(ch->get("imageFile", v) && scene::toStr(v) == "characters/BOYFRIEND,characters/BF_extra");
        ch->playAnim("singRIGHT", true);
        ch->updateAnim(0.1);  // two frames on
        PCHECK(ch->get("animation.frameName", v) && scene::toStr(v) == "anim002");
        scene::Sprite trail;
        trail.setGraphic(fakeAtlas(4, 100, 100));
        PCHECK(trail.set("animation.frameName", v) && trail.frame == 2 && trail.finished);
        PCHECK(trail.set("animation.frameName", scene::Value(std::string("nothing"))) && trail.frame == 2);
        scene::Sprite bare;  // no atlas: no frame name
        PCHECK(bare.get("animation.frameName", v) && scene::toStr(v).empty());
    }

    scene::Scene sc;
    auto spr = std::make_shared<scene::Sprite>();
    spr->tag = "box";
    spr->setGraphic(fakeAtlas(1, 10, 10));
    sc.objects["box"] = spr;
    scene::Tween tw;
    tw.tag = "move";
    tw.target = "box";
    tw.fields.push_back({"x", 0, 100, false});
    tw.dur = 1;
    sc.tween(tw);
    sc.update(0.5, 100, false);
    PCHECK(pnear(spr->x, 50, 0.5));
    sc.update(0.6, 100, false);
    PCHECK(pnear(spr->x, 100) && sc.tweens.empty() && sc.completions.size() == 1);
    scene::Timer t;
    t.tag = "tick";
    t.time = 0.1;
    t.loops = 3;
    sc.completions.clear();
    sc.timer(t);
    sc.update(0.35, 100, false);
    PCHECK(sc.completions.size() == 3 && sc.timers.empty() && sc.completions.back().left == 0);
    scene::Value v;
    PCHECK(sc.setProp("camGame.zoom", 1.5) && sc.getProp("camGame.zoom", v) && pnear(scene::toNum(v), 1.5));
    sc.keys = 4;
    sc.strums.resize(8);
    PCHECK(sc.setProp("playerStrums.members[2].x", 321.0) && pnear(sc.strums[6].x, 321));
    PCHECK(sc.getProp("strumLineNotes.length", v) && pnear(scene::toNum(v), 8));
    PCHECK(sc.setProp("someVariable", std::string("hi")) && sc.getProp("someVariable", v) && scene::toStr(v) == "hi");
}

void testLua() {
    scene::Scene sc;
    sc.keys = 4;
    sc.strums.resize(8);
    sc.bf = std::make_shared<scene::Character>();
    sc.bf->kind = scene::Kind::Character;
    sc.bf->name = "bf";
    sc.gfMarker = std::make_shared<scene::Sprite>();
    sc.gfMarker->kind = scene::Kind::Marker;
    sc.order = {sc.gfMarker, sc.bf};
    StubGame game;
    ScriptHost host(sc, game);
    host.callBudget = 0.3;
    host.loadBudget = 0.5;
    const char* code = R"LUA(
        created = 0
        function onCreate()
            created = created + 1
            makeLuaSprite('bg', '', -100, -50)
            makeGraphic('bg', 200, 100, 'FF0000')
            addLuaSprite('bg', false)
            makeLuaText('label', 'Hello', 0, 10, 20)
            addLuaText('label')
            setProperty('bg.alpha', 0.5)
            setProperty('boyfriend.x', 777)
            setProperty('health', 1.5)
            doTweenX('slide', 'bg', 300, 1, 'linear')
            runTimer('t1', 0.2, 2)
            noteTweenAlpha('fade', 5, 0.25, 0.5, 'quadOut')
            setVar('shared', 42)
        end
        function onUpdate(e) beat = (beat or 0) + 1 end
        function onTimerCompleted(tag, loops, left) last = tag .. ':' .. left end
        function onTweenCompleted(tag) tweened = tag end
        function onStartCountdown() return Function_Stop end
        function label() return 'beat ' .. curBeat end
    )LUA";
    PCHECK(host.loadString("test.lua", code));
    PCHECK(host.errors.empty());
    if (!host.errors.empty()) std::printf("  %s\n", host.errors[0].c_str());
    PCHECK(sc.objects.count("bg") && sc.order.front()->tag == "bg");  // inserted behind the characters
    PCHECK(pnear(sc.objects["bg"]->alpha, 0.5) && pnear(sc.bf->x, 777) && pnear(game.health, 1.5));
    PCHECK(sc.objects["label"]->kind == scene::Kind::Text && sc.objects["label"]->cam == scene::Cam::Hud);
    host.setGlobal("curBeat", 4.0);
    PCHECK(host.call("onStartCountdown") == ScriptHost::kStop);
    for (int i = 0; i < 12; ++i) {
        host.call("onUpdate", {scene::Value(0.1)});
        sc.update(0.1, 100, false);
        host.dispatchCompletions();
    }
    PCHECK(pnear(sc.objects["bg"]->x, 300) && pnear(sc.strums[5].alpha, 0.25));
    scene::Value v;
    PCHECK(sc.getProp("shared", v) && pnear(scene::toNum(v), 42));
    PCHECK(host.errors.empty());

    // Integral numbers print like Psych's Lua ("4", not "4.0"), Lua 5.1 shims work.
    PCHECK(host.loadString("compat.lua", R"LUA(
        function onCreate()
            debugPrint('beat ' .. curBeat)
            debugPrint(tostring(unpack({7, 8})))
            debugPrint(tostring(bit.band(12, 10)))
            debugPrint(tostring(math.pow(2, 3)))
            debugPrint(stringSplit('a,b,c', ',')[2])
            debugPrint(getPropertyFromClass('backend.ClientPrefs', 'data.downScroll'))
        end)LUA"));
    PCHECK(game.prints.size() >= 6);
    if (game.prints.size() >= 6) {
        PCHECK(game.prints[0] == "beat 4");
        PCHECK(game.prints[1] == "7");
        PCHECK(game.prints[2] == "8");
        PCHECK(game.prints[3] == "8.0");
        PCHECK(game.prints[4] == "b");
        PCHECK(game.prints[5] == "false");
    }

    // Numbers as LuaJIT takes them (#104, HSB SYSTEM's fadeEvents.lua:50 and
    // its Shaking Notes): math.random with limits that are not whole numbers,
    // an empty range or 0, and floats where Lua wants a whole number.
    game.prints.clear();
    const size_t errsBefore = host.errors.size();
    PCHECK(host.loadString("ljnum.lua", R"LUA(
        function onCreate()
            math.randomseed(12.75)
            local ok, half, rev, whole, zero = true, true, true, true, true
            for i = 1, 2000 do
                local a = math.random(-2.5, 2.5)
                if a < -2.5 or a > 2.5 or (a + 0.5) % 1 ~= 0 then half = false end
                local b = math.random(5, 1)
                if b < 2 or b > 5 then rev = false end
                local c = math.random(3)
                if c < 1 or c > 3 or math.type(c) ~= 'integer' then whole = false end
                if math.random(0) ~= 1 then zero = false end
                local f = math.random()
                if f < 0 or f >= 1 then ok = false end
            end
            debugPrint(tostring(ok and half and rev and whole and zero))
            debugPrint('a' .. math.random(2, 2) .. math.random(7.0))
            debugPrint(string.rep('ab', 2.5) .. ('hello'):sub(2.9, 3.2) .. string.format('%d', 7.9) .. string.char(65.4))
            local t = {} t[1.5] = 'x' t[2] = 'y'
            debugPrint(tostring(t[1]) .. t[1.5] .. t[2.0] .. tostring(math.random(1, 2, 3) <= 2))
            math.randomseed(42) local r1 = math.random(1, 1000000)
            math.randomseed(42) local r2 = math.random(1, 1000000)
            debugPrint(tostring(r1 == r2))
        end)LUA"));
    PCHECK(host.errors.size() == errsBefore);
    if (host.errors.size() > errsBefore) std::printf("  %s\n", host.errors.back().c_str());
    PCHECK(game.prints.size() >= 5);
    if (game.prints.size() >= 5) {
        PCHECK(game.prints[0] == "true");
        // "a2" and a whole number from 1 to 7, never "a2.0..."
        PCHECK(game.prints[1].size() == 3 && game.prints[1].rfind("a2", 0) == 0 && game.prints[1][2] >= '1' && game.prints[1][2] <= '7');
        PCHECK(game.prints[2] == "ababel7A");
        PCHECK(game.prints[3] == "nilxytrue");
        PCHECK(game.prints[4] == "true");
    }

    // Sandbox: no io / os.execute / dofile, require only finds the song's own
    // Lua modules, and runaway loops are stopped.
    game.prints.clear();
    PCHECK(host.loadString("sandbox.lua", R"LUA(
        function onCreate()
            debugPrint(tostring(io), tostring(os.execute), tostring(loadfile), tostring(dofile))
            debugPrint(tostring(pcall(require, "io")), tostring(pcall(require, "../../etc/passwd")))
        end
        function onUpdate() while true do end end)LUA"));
    PCHECK(game.prints.size() >= 2 && game.prints[0] == "nilnilnilnil" && game.prints[1] == "falsefalse");
    const size_t before = host.errors.size();
    host.call("onUpdate", {scene::Value(0.016)});
    PCHECK(host.errors.size() == before + 1 && host.errors.back().find("too long") != std::string::npos);

    // os.clock counts real time, as on Windows: a shader's iTime keeps moving
    // while the game waits (Linux's C clock() counts CPU time).
    game.prints.clear();
    PCHECK(host.loadString("clock.lua", R"LUA(
        local t0 = 0
        function onCreate() t0 = os.clock() end
        function onBeatHit() debugPrint(tostring(os.clock() - t0)) end)LUA"));
    std::this_thread::sleep_for(std::chrono::milliseconds(120));
    host.call("onBeatHit");
    PCHECK(!game.prints.empty() && std::atof(game.prints.back().c_str()) >= 0.1 && std::atof(game.prints.back().c_str()) < 5);
    // In Rendering mode it is the game's clock, the video's time (issue #127):
    // a shader's iTime moves as the video does, however slowly it is made.
    game.prints.clear();
    PCHECK(host.loadString("clock2.lua", R"LUA(
        function onStepHit() debugPrint(string.format('%.3f', os.clock())) end)LUA"));
    game.clock = 12.5;
    host.call("onStepHit");
    game.clock = -1;
    host.call("onStepHit");
    PCHECK(game.prints.size() == 2 && game.prints[0] == "12.500" && game.prints[1] != "12.500");

    // JS Engine's PlayState.doTwist() from scripts (issue #60, HSB SYSTEM's
    // fadeEvents.lua): runHaxeCode('game.doTwist();') and callMethod('doTwist').
    PCHECK(host.loadString("twist.lua", R"LUA(
        function onBeatHit()
            runHaxeCode('game.doTwist();')
            callMethod('doTwist', {''})
        end)LUA"));
    host.call("onBeatHit");
    PCHECK(game.twists == 2);

    // JS Engine's noteTweenScaleX/Y count from a receptor's own size, scale
    // 0.7 (issue #62: Hellbreaker Remake's bops, 1.2 then back to 1).
    PCHECK(host.loadString("bop.lua", R"LUA(
        function onSectionHit()
            noteTweenScaleX('bigX', 0, 1.2, 0.001, 'expoOut')
            noteTweenScaleY('backY', 5, 1, 0.2, 'expoOut')
        end)LUA"));
    sc.strums[5].scaleY = 0.84f;
    host.call("onSectionHit");
    sc.update(0.5, 100, false);
    // (Flixel's expoOut stops at 99.9% of the way.)
    PCHECK(pnear(sc.strums[0].scaleX, 0.84f, 0.001f) && pnear(sc.strums[5].scaleY, 0.7f, 0.001f) && pnear(sc.strums[0].scaleY, 0.7f));

    // Warnings and errors say whether the script set luaDebugMode (Psych only
    // shows them on screen then; Options > DEBUG decides here).
    game.notices.clear();
    PCHECK(host.loadString("quiet.lua", R"LUA(
        function onCreate() makeLuaSprite('a', 'no_such_image', 0, 0) end
        function onStepHit() local x = nil; x.y = 1 end)LUA"));
    PCHECK(host.loadString("loud.lua", R"LUA(
        luaDebugMode = true
        function onCreate() makeLuaSprite('b', 'no_such_image', 0, 0) end
        function onStepHit() local x = nil; x.y = 1 end)LUA"));
    host.call("onStepHit");
    auto noticeOf = [&](const char* script, bool error) -> const StubGame::Notice* {
        for (const auto& n : game.notices)
            if (n.error == error && n.text.find(script) != std::string::npos) return &n;
        return nullptr;
    };
    PCHECK(noticeOf("quiet.lua", false) && !noticeOf("quiet.lua", false)->debugMode);
    PCHECK(noticeOf("quiet.lua", true) && !noticeOf("quiet.lua", true)->debugMode);
    PCHECK(noticeOf("loud.lua", false) && noticeOf("loud.lua", false)->debugMode);
    PCHECK(noticeOf("loud.lua", true) && noticeOf("loud.lua", true)->debugMode);
    PCHECK(!host.loadString("nope.lua", "function onCreate( end"));  // a script that does not load is always reported
    PCHECK(noticeOf("nope.lua", true) && noticeOf("nope.lua", true)->debugMode);

    // Syntax errors are reported, not fatal.
    PCHECK(!host.loadString("broken.lua", "function onCreate( end"));
    PCHECK(host.errors.back().find("broken.lua") != std::string::npos);

    // Kade modchart helpers address strums by number.
    PCHECK(host.loadString("data/song/modchart.lua", R"LUA(
        function start(song) setActorX(500, 4); setActorAlpha(0.5, 1) end)LUA"));
    PCHECK(host.kadeMode && pnear(sc.strums[4].x, 500) && pnear(sc.strums[1].alpha, 0.5));
}

namespace fs = std::filesystem;

std::string modRootOf(const fs::path& file) {
    // The nearest parent that looks like a Psych mod / asset root.
    for (fs::path p = file.parent_path(); !p.empty() && p != p.root_path(); p = p.parent_path()) {
        std::error_code ec;
        if (fs::is_directory(p / "images", ec) || fs::is_directory(p / "characters", ec) || fs::is_directory(p / "stages", ec) ||
            fs::is_directory(p / "data", ec))
            return p.string() + "/";
    }
    return file.parent_path().string() + "/";
}

}  // namespace

// Issue #22: extra character scripts (ItsCapp's) make a sprite and only call
// setObjectOrder, which in Psych inserts it; doTweenY reaches HUD objects the
// game keeps (iconP1) as setProperty does; a Sparrow atlas keeps the first
// frame of a repeated name, as Flixel does.
void testIssue22Scripts() {
    scene::Scene sc;
    sc.keys = 4;
    sc.strums.resize(8);
    sc.bf = std::make_shared<scene::Character>();
    sc.bf->kind = scene::Kind::Character;
    sc.bf->name = "bf";
    sc.gfMarker = std::make_shared<scene::Sprite>();
    sc.gfMarker->kind = scene::Kind::Marker;
    sc.order = {sc.gfMarker, sc.bf};
    StubGame game;
    {
        ScriptHost host(sc, game);
        host.loadBudget = 0.5;
        host.callBudget = 0.5;
        PCHECK(host.loadString("extra.lua", R"LUA(
            function onCreate()
                makeLuaSprite('extra', '', 10, 20)
                makeGraphic('extra', 50, 50, 'FFFFFF')
                setPropertyLuaSprite('extra', 'alpha', not true)
                setObjectOrder('extra', 21, false)
                doTweenY('up', 'iconP1', 500, 1, 'linear')
                doTweenAlpha('fade', 'iconP1', 0.5, 1, 'linear')
            end
        )LUA"));
        PCHECK(host.errors.empty());
        if (!host.errors.empty()) std::printf("  %s\n", host.errors[0].c_str());
        PCHECK(sc.indexOf("extra") == int(sc.order.size()) - 1 && sc.objects["extra"]->inScene);
        PCHECK(pnear(sc.objects["extra"]->alpha, 0));
        for (int i = 0; i < 11; ++i) {
            sc.update(0.1, 100, false);
            host.dispatchCompletions();
        }
        PCHECK(pnear(game.iconY, 500));
        // Moving it again keeps one copy.
        PCHECK(host.loadString("order.lua", "function onCreate() setObjectOrder('extra', 0) end"));
        PCHECK(sc.indexOf("extra") == 0 && std::count(sc.order.begin(), sc.order.end(), sc.objects["extra"]) == 1);
    }
    PCHECK(!sc.gameGet && !sc.gameSet);  // gone with the script host

    // Shader layers: several shaders on one sprite, in order.
    for (const char* n : {"a", "b", "c"}) sc.shaderSources[n] = scene::ShaderSource{"void main(){}", ""};
    {
        ScriptHost host(sc, game);
        host.loadBudget = 0.5;
        PCHECK(host.loadString("layers.lua", R"LUA(
            function onCreate()
                makeLuaSprite('s', '', 0, 0)
                makeGraphic('s', 10, 10, 'FFFFFF')
                addLuaSprite('s')
                setSpriteShader('s', 'a')
                posB = addSpriteShader('s', 'b')
                posC = addSpriteShader('s', 'c', 1)
                order1 = table.concat(getSpriteShaders('s'), ',')
                moveSpriteShader('s', 1, 3)
                order2 = table.concat(getSpriteShaders('s'), ',')
                setSpriteShaderOrder('s', {'b'})
                order3 = table.concat(getSpriteShaders('s'), ',')
                setShaderFloat('s', 'k', 2)
                setShaderFloat('s', 'k', 5, 'c')
                setShaderFloat('s', 'k', 7, 2)
                kFirst = getShaderFloat('s', 'k')
                kC = getShaderFloat('s', 'k', 'c')
                kA = getShaderFloat('s', 'k', 2)
                removeSpriteShader('s', 'b')
                order4 = table.concat(getSpriteShaders('s'), ',')
                removeSpriteShader('s')
                n5 = #getSpriteShaders('s')
                for _, k in ipairs({'posB', 'posC', 'order1', 'order2', 'order3', 'kFirst', 'kC', 'kA', 'order4', 'n5'}) do
                    setVar(k, _G[k])
                end
            end
        )LUA"));
        PCHECK(host.errors.empty());
        if (!host.errors.empty()) std::printf("  %s\n", host.errors[0].c_str());
        auto g = [&](const char* name) {
            scene::Value v;
            sc.getProp(name, v);
            return scene::toStr(v);
        };
        PCHECK(g("posB") == "2" && g("posC") == "1");
        PCHECK(g("order1") == "c,a,b" && g("order2") == "a,b,c" && g("order3") == "b,a,c");
        PCHECK(g("kFirst") == "2" && g("kC") == "5" && g("kA") == "7");  // layer 2 is a after the reorder
        PCHECK(g("order4") == "a,c" && g("n5") == "0");
    }

    psych::Atlas a;
    PCHECK(a.parseSparrow(R"XML(<TextureAtlas imagePath="x.png">
        <SubTexture name="idle0000" x="0" y="0" width="10" height="10"/>
        <SubTexture name="idle0001" x="10" y="0" width="10" height="10"/>
        <SubTexture name="idle0000" x="20" y="0" width="10" height="10"/>
        </TextureAtlas>)XML"));
    PCHECK(a.frames.size() == 2 && a.byPrefix("idle").size() == 2 && pnear(a.frames[0].x, 0));
}

// Issue #22: runHaxeCode as Psych mods write it: one-line functions,
// comprehensions, FlxEase, groups, game.members with insert, Type, Date,
// Sys, velocity and the characters' arrays.
void testIssue22Haxe() {
    scene::Scene sc;
    sc.keys = 4;
    sc.strums.resize(8);
    for (int i = 0; i < 3; ++i) {
        auto c = std::make_shared<scene::Character>();
        c->kind = scene::Kind::Character;
        c->name = i == 0 ? "bf" : i == 1 ? "dad" : "gf";
        (i == 0 ? sc.bf : i == 1 ? sc.dad : sc.gf) = c;
    }
    sc.gfMarker = std::make_shared<scene::Sprite>();
    sc.gfMarker->kind = scene::Kind::Marker;
    sc.order = {sc.gfMarker, sc.gf, sc.dad, sc.bf};
    StubGame game;
    ScriptHost host(sc, game);
    host.callBudget = 0.5;
    host.loadBudget = 0.5;
    const char* checks[] = {
        "var arr = [1, 2, 3]; arr.map(function(x) return x * 2)[2] == 6 && arr.filter(function(x) return x > 1).length == 2;",
        "function add(a, ?b = 3) return a + b; add(1) == 4 && add(1, 1) == 2;",
        "var sq = [for (i in 0...4) i * i]; sq.length == 4 && sq[3] == 9;",
        "var odd = [for (x in [1, 2, 3, 4, 5]) if (x % 2 == 1) x]; odd.join(',') == '1,3,5';",
        "var m = [for (i in 0...3) 'k' + i => i * 10]; m.get('k2') == 20;",
        "var pairs = [for (a in 0...2) for (b in 0...2) a * 2 + b]; pairs.join('') == '0123';",
        "FlxEase.circOut(0.5) > 0.5 && FlxEase.linear(0.25) == 0.25;",
        "var g = new FlxTypedGroup(); g.add(new FlxSprite()); g.add(new FlxSprite()); var n = 0; g.forEach(function(s) n++); g.length == 2 && n == 2 && g.members.length == 2;",
        "var sg = new FlxSpriteGroup(); var a = new FlxSprite(10, 0); sg.add(a); sg.x = 100; a.x == 110 && sg.x == 100;",
        "var spr = new FlxSprite(); game.insert(game.members.indexOf(game.dadGroup), spr); game.members.indexOf(spr) == game.members.indexOf(game.dadGroup) - 1;",
        "var grp = new FlxTypedGroup(); var x1 = new FlxSprite(); grp.add(x1); game.add(grp); var x2 = new FlxSprite(); grp.add(x2); game.members.indexOf(x2) > game.members.indexOf(x1) && game.members.indexOf(x1) >= 0;",
        "Type.resolveClass('flixel.FlxG') != null && Type.getClassName(Type.resolveClass('flixel.text.FlxText')) == 'FlxText';",
        "Date.now().getTime() > 1e12 && Sys.time() > 1e9 && Date.now().getFullYear() >= 2024;",
        "game.dad.cameraPosition[0] = 40; game.dad.cameraPosition[0] == 40 && game.dad.positionArray.length == 2;",
        "game.dadGroup.members.length == 1;",
        "var mover = new FlxSprite(0, 0); game.add(mover); mover.velocity.x = 100; setVar('mover', mover); true;",
    };
    for (const char* code : checks) {
        hx::Interp ip(sc, game, &host, host.hxShared);
        hx::Value r;
        std::string err;
        const bool ok = ip.run(code, "issue22", r, err) && r.truthy();
        if (!ok) std::printf("  HScript: %s | %s\n", code, err.c_str());
        PCHECK(ok);
    }
    PCHECK(pnear(sc.dad->camX, 40));
    // velocity moves the sprite as the scene runs (Flixel updateMotion).
    scene::Sprite* mover = nullptr;
    for (auto& kv : sc.objects)
        if (std::abs(kv.second->velX - 100) < 1e-3) mover = kv.second.get();
    PCHECK(mover != nullptr);
    for (int i = 0; i < 5; ++i) sc.update(0.1, 100, false);
    PCHECK(mover && pnear(mover->x, 50));
}

// The scripts' 3D (issue #114): what the Lua API asks of the game's views,
// recorded by a stand-in (the views themselves need the graphics card).
struct Fake3D : Script3D {
    std::map<std::string, std::pair<int, int>, std::less<>> views;
    std::map<std::string, std::string, std::less<>> models;  // tag -> "view|what"
    std::map<std::string, double, std::less<>> props;        // "tag.field"
    std::map<std::string, uint32_t, std::less<>> colors;     // "tag.which"
    std::vector<std::string> log;
    static std::string key(std::string_view t, std::string_view f) { return std::string(t) + "." + std::string(f); }
    bool makeView(const std::string& t, int w, int h) override {
        views[t] = {w, h};
        return true;
    }
    bool hasView(std::string_view t) const override { return views.count(t) != 0; }
    bool loadModel(const std::string& t, const std::string& v, const std::string& path, std::string& err) override {
        if (!hasView(v)) { err = "no view"; return false; }
        models[t] = v + "|" + path;
        return true;
    }
    bool makeShape(const std::string& t, const std::string& v, std::string_view shape, float a, float b, float c,
                   std::string& err) override {
        if (!hasView(v)) { err = "no view"; return false; }
        char buf[128];
        std::snprintf(buf, sizeof buf, "%s|%s %g %g %g", v.c_str(), std::string(shape).c_str(), a, b, c);
        models[t] = buf;
        return true;
    }
    bool hasModel(std::string_view t) const override { return models.count(t) != 0; }
    void removeModel(std::string_view t) override {
        if (auto it = models.find(t); it != models.end()) models.erase(it);
    }
    bool setTexture(std::string_view t, const std::string& png, std::string&) override {
        log.push_back("texture " + std::string(t) + " " + std::to_string(png.size()));
        return hasModel(t);
    }
    bool setModelProp(std::string_view t, std::string_view f, double v) override {
        if (!hasModel(t)) return false;
        props[key(t, f)] = v;
        return true;
    }
    bool getModelProp(std::string_view t, std::string_view f, double& v) const override {
        auto it = props.find(key(t, f));
        if (it == props.end()) return false;
        v = it->second;
        return true;
    }
    bool setModelColor(std::string_view t, uint32_t rgb) override {
        colors[key(t, "color")] = rgb;
        return hasModel(t);
    }
    bool setViewProp(std::string_view t, std::string_view f, double v) override {
        if (!hasView(t)) return false;
        props[key(t, f)] = v;
        return true;
    }
    bool getViewProp(std::string_view t, std::string_view f, double& v) const override { return getModelProp(t, f, v); }
    bool setViewColor(std::string_view t, std::string_view which, uint32_t argb) override {
        colors[key(t, which)] = argb;
        return hasView(t);
    }
    std::vector<std::string> animations(std::string_view t) const override {
        return hasModel(t) ? std::vector<std::string>{"idle", "walk"} : std::vector<std::string>{};
    }
    bool playAnimation(std::string_view t, const std::string& which, bool loop, float fps) override {
        log.push_back("play " + std::string(t) + " " + which + (loop ? " loop " : " once ") + std::to_string(int(fps)));
        return which == "walk" || which == "1";
    }
    void stopAnimation(std::string_view t) override { log.push_back("stop " + std::string(t)); }
    bool animationFinished(std::string_view) const override { return false; }
};
struct Game3D : StubGame {
    Fake3D fake;
    Script3D* views3d() override { return &fake; }
};

void testScript3D() {
    scene::Scene sc;
    sc.keys = 4;
    sc.strums.resize(8);
    Game3D game;
    ScriptHost host(sc, game);
    PCHECK(host.loadString("three.lua", R"LUA(
        function onCreate()
            local made = makeLuaView3D('v', 100, 50, 320, 200)
            addLuaSprite('v', true)
            makeLuaView3D('w', 0, 0, 64, 64)
            local box = makeShape3D('box', 'v', 'cube', 2, 1, 3)
            local bad = makeShape3D('bad', 'nope', 'cube')
            local missing = makeModel3D('m', 'v', 'missing')
            setModel3DPosition('box', 1, 2, 3)
            setModel3DRotation('box', 10, 20, 30)
            setModel3DScale('box', 2)
            setModel3DProperty('box', 'color', 'FF8000')
            setModel3DProperty('box', 'visible', false)
            setView3DCamera('v', 0, 5, 10, 0, 1, 0, 60)
            setView3DLight('v', 0, -1, 0, '00FF00', '101010')
            setView3DBackground('v', '80FFFFFF')
            setView3DBackground('w', '000000')
            local anims = getModel3DAnimations('box')
            local played = playModel3DAnimation('box', 1, false, 24)
            local exists = model3DExists('box') and view3DExists('v') and not model3DExists('nope')
            debugPrint(tostring(made) .. tostring(box) .. tostring(bad) .. tostring(missing))
            debugPrint(getModel3DProperty('box', 'y') .. ' ' .. tostring(getModel3DProperty('box', 'visible')) .. ' ' ..
                       getView3DProperty('v', 'fov') .. ' ' .. tostring(getModel3DProperty('box', 'nothing')))
            debugPrint(#anims .. anims[2] .. tostring(played) .. tostring(exists))
            removeModel3D('box')
            debugPrint(tostring(model3DExists('box')))
        end)LUA"));
    PCHECK(host.errors.empty());
    if (!host.errors.empty()) std::printf("  %s\n", host.errors[0].c_str());
    const Fake3D& f = game.fake;
    std::vector<std::string> said;
    for (const std::string& p : game.prints)
        if (p.find("3D") == std::string::npos && p.find("makeShape3D") == std::string::npos && p.find("makeModel3D") == std::string::npos)
            said.push_back(p);
    PCHECK(said.size() == 4);
    if (said.size() == 4) {
        PCHECK(said[0] == "truetruefalsefalse");
        PCHECK(said[1] == "2 false 60 nil");
        PCHECK(said[2] == "2walktruetrue");
        PCHECK(said[3] == "false");
    }
    // The view's sprite shows its picture, the size it was made.
    PCHECK(sc.objects.count("v") && sc.objects["v"]->graphic && sc.objects["v"]->graphic->files.size() == 1);
    if (sc.objects.count("v") && sc.objects["v"]->graphic) {
        const scene::Sprite& v = *sc.objects["v"];
        PCHECK(v.graphic->files[0] == Script3D::textureKey("v") && pnear(v.frameW, 320) && pnear(v.frameH, 200) &&
               pnear(v.x, 100) && pnear(v.y, 50) && v.inScene);
    }
    PCHECK(f.views.count("v") && f.views.at("v") == std::make_pair(320, 200));
    PCHECK(!f.models.count("bad") && !f.models.count("m") && !f.models.count("box"));
    auto prop = [&](const char* k) { auto it = f.props.find(k); return it == f.props.end() ? -999.0 : it->second; };
    PCHECK(pnear(prop("box.x"), 1) && pnear(prop("box.y"), 2) && pnear(prop("box.z"), 3));
    PCHECK(pnear(prop("box.angleX"), 10) && pnear(prop("box.angleY"), 20) && pnear(prop("box.angleZ"), 30));
    PCHECK(pnear(prop("box.scaleX"), 2) && pnear(prop("box.scaleY"), 2) && pnear(prop("box.scaleZ"), 2) && pnear(prop("box.visible"), 0));
    PCHECK(pnear(prop("v.camY"), 5) && pnear(prop("v.camZ"), 10) && pnear(prop("v.targetY"), 1) && pnear(prop("v.fov"), 60) &&
           pnear(prop("v.lightY"), -1));
    auto color = [&](const char* k) { auto it = f.colors.find(k); return it == f.colors.end() ? 0x12345678u : it->second; };
    PCHECK((color("box.color") & 0xFFFFFF) == 0xFF8000 && (color("v.light") & 0xFFFFFF) == 0x00FF00 &&
           (color("v.ambient") & 0xFFFFFF) == 0x101010);
    PCHECK(color("v.background") == 0x80FFFFFFu && color("w.background") == 0xFF000000u);  // six digits: opaque
    PCHECK(std::find(f.log.begin(), f.log.end(), "play box 1 once 24") != f.log.end());

    // Where the game has no 3D (no stage): nothing made, no error.
    scene::Scene sc2;
    StubGame plain;
    ScriptHost host2(sc2, plain);
    PCHECK(host2.loadString("none.lua", R"LUA(
        function onCreate()
            debugPrint(tostring(makeLuaView3D('v', 0, 0, 10, 10)) .. #getModel3DAnimations('x') .. tostring(model3DExists('x')))
        end)LUA"));
    PCHECK(host2.errors.empty() && !sc2.objects.count("v"));
    PCHECK(std::find(plain.prints.begin(), plain.prints.end(), "false0false") != plain.prints.end());
}

// Issue #264: Codename Engine's characters, stages and charts, and Adobe
// Animate texture atlases (fixtures made here, not taken from any mod).
static void testCodenameAndAnimate() {
    // An Animate atlas: two pieces in one spritemap, a symbol "arm" (two
    // frames, the second moved), the main timeline (labels "idle" 0-1 and
    // "hey" 2) placing the body and the arm.
    const std::string spritemap = R"({"ATLAS": {"SPRITES": [
        {"SPRITE": {"name": "0", "x": 0, "y": 0, "w": 10, "h": 20, "rotated": false}},
        {"SPRITE": {"name": "1", "x": 10, "y": 0, "w": 4, "h": 8, "rotated": true}}]},
        "meta": {"image": "spritemap1.png", "size": {"w": 16, "h": 32}}})";
    const std::string animation = R"({"AN": {"N": "test", "SN": "main", "TL": {"L": [
        {"LN": "arm", "FR": [{"I": 0, "DU": 2, "E": [{"SI": {"SN": "arm", "IN": "", "ST": "G", "FF": 0, "LP": "LP",
            "TRP": {"x": 0, "y": 0}, "MX": [1, 0, 0, 1, 10, 5]}}]},
                             {"I": 2, "DU": 1, "E": [{"SI": {"SN": "arm", "ST": "G", "FF": 0, "LP": "LP",
            "MX": [1, 0, 0, 1, 10, 5], "C": {"M": "CA", "AM": 0.5}}}]}]},
        {"LN": "body", "FR": [{"I": 0, "DU": 2, "N": "idle", "E": [{"ASI": {"N": "0", "MX": [1, 0, 0, 1, -5, -10]}}]},
                              {"I": 2, "DU": 1, "N": "hey", "E": [{"ASI": {"N": "0", "MX": [2, 0, 0, 2, -5, -10]}}]}]}]}},
        "SD": {"S": [{"SN": "arm", "TL": {"L": [{"LN": "a", "FR": [
            {"I": 0, "DU": 1, "E": [{"ASI": {"N": "1", "MX": [1, 0, 0, 1, 0, 0]}}]},
            {"I": 1, "DU": 1, "E": [{"ASI": {"N": "1", "MX": [1, 0, 0, 1, 3, 0]}}]}]}]}}]},
        "MD": {"FRT": 30}})";
    psych::AnimateAtlas aa;
    std::string err;
    PCHECK(aa.parse(animation, {spritemap}, &err));
    PCHECK(aa.sprites.size() == 2 && aa.images.size() == 1 && aa.images[0] == "spritemap1.png" && pnear(aa.fps, 30));
    PCHECK(aa.sprites.size() == 2 && aa.sprites[1].rotated && pnear(aa.sprites[1].fw, 8) && pnear(aa.sprites[1].fh, 4));
    psych::AnimateAtlas::Clip clip;
    PCHECK(aa.find("idle", true, clip) && clip.symbol == -1 && clip.start == 0 && clip.length == 2);
    PCHECK(aa.find("HEY", true, clip) && clip.symbol == -1 && clip.start == 2 && clip.length == 1);  // any case
    PCHECK(aa.find("arm", false, clip) && clip.symbol >= 0 && clip.length == 2 && aa.length(clip.symbol) == 2);
    PCHECK(!aa.find("nope", true, clip));
    std::vector<psych::AnimatePiece> pieces;
    aa.flatten(-1, 0, false, pieces);  // the body under the arm: lower layers first
    PCHECK(pieces.size() == 2 && pieces[0].sprite == 0 && pnear(pieces[0].m[4], -5) && pnear(pieces[0].m[5], -10));
    PCHECK(pieces.size() == 2 && pieces[1].sprite == 1 && pnear(pieces[1].m[4], 10) && pnear(pieces[1].m[5], 5));
    float box[4] = {0, 0, 0, 0};
    PCHECK(aa.bounds(pieces, box) && pnear(box[0], -5) && pnear(box[1], -10) && pnear(box[2], 18) && pnear(box[3], 10));
    pieces.clear();
    aa.flatten(-1, 1, false, pieces);  // the arm's own second frame: moved
    PCHECK(pieces.size() == 2 && pnear(pieces[1].m[4], 13) && pnear(pieces[1].mul[3], 1));
    pieces.clear();
    aa.flatten(-1, 2, false, pieces);  // "hey": the body twice as big; the arm's new keyframe from its first frame, half seen
    PCHECK(pieces.size() == 2 && pnear(pieces[0].m[0], 2) && pnear(pieces[1].m[4], 10) && pnear(pieces[1].mul[3], 0.5f));
    PCHECK(!aa.parse(R"({"AN": {"TL": {"L": []}}})", {spritemap}, &err));  // no frames
    PCHECK(!aa.parse(animation, {R"({"ATLAS": {"SPRITES": []}})"}, &err));  // no pieces

    // A Codename character: offsets in the frame's pixels (times its scale),
    // indices as ranges, its camera and colour.
    psych::CharacterDef cd;
    PCHECK(psych::parseCodenameCharacter(R"(<!DOCTYPE codename-engine-character>
        <character x="-20" y="35" camx="40" camy="-10" flipX="true" isPlayer="true" holdTime="6" scale="1.5"
                   color="#31B0D1" antialiasing="false" sprite="hero/main" icon="heroic" defFps="12">
          <!-- a comment <anim name="nope"/> -->
          <anim name="idle" anim="Hero Idle" loop="true" x="2" y="-4"/>
          <anim name="singLEFT" anim="Hero Left" fps="30" indices="0..2, 7, 5..4"/>
        </character>)", "hero", cd, err));
    PCHECK(cd.codename && cd.codenamePlayer && cd.flipX && !cd.antialiasing && !cd.animateLabels);
    PCHECK(pnear(cd.posX, -20) && pnear(cd.posY, 35) && pnear(cd.camX, 40) && pnear(cd.camY, -10));
    PCHECK(pnear(cd.scale, 1.5) && pnear(cd.singDuration, 6) && cd.barColor == 0x31B0D1 && cd.icon == "heroic");
    PCHECK(cd.images.size() == 1 && cd.images[0] == "characters/hero/main");
    PCHECK(cd.anims.size() == 2 && cd.anims[0].anim == "idle" && cd.anims[0].prefix == "Hero Idle" && cd.anims[0].loop);
    PCHECK(cd.anims.size() == 2 && pnear(cd.anims[0].fps, 12) && pnear(cd.anims[0].offX, 3) && pnear(cd.anims[0].offY, -6));
    PCHECK(cd.anims.size() == 2 && pnear(cd.anims[1].fps, 30) && !cd.anims[1].loop &&
           cd.anims[1].indices == std::vector<int>({0, 1, 2, 7, 5, 4}));
    psych::CharacterDef plain;
    PCHECK(psych::parseCodenameCharacter(R"(<character><anim name="idle"/></character>)", "plain", plain, err));
    PCHECK(plain.images.size() == 1 && plain.images[0] == "characters/plain" && plain.icon == "plain" && plain.anims[0].prefix == "idle");
    PCHECK(!psych::parseCodenameCharacter("<stage/>", "x", plain, err));

    // A Codename stage: its folder, sprites (one animated on the beat, one
    // looping without anims of its own), a solid, the characters' places and
    // what only low-memory machines show.
    psych::StageDef sd;
    PCHECK(psych::parseCodenameStage(R"(<stage zoom="0.6" folder="stages/park">
        <sprite name="sky" sprite="sky" x="-100" y="-50" scroll="0" zoomfactor="0"/>
        <sprite name="lamp" sprite="lamp" x="10" y="20" scalex="2" scaley="0.5" type="beat" beatInterval="4">
          <anim name="bump" anim="lamp bump" fps="24"/>
        </sprite>
        <sprite name="fountain" sprite="fountain" type="loop" alpha="0.5" angle="15"/>
        <solid name="floor" x="0" y="300" width="800" height="40" color="#203040"/>
        <low-memory><sprite name="cheap" sprite="cheap"/></low-memory>
        <girlfriend x="400" y="100" scroll="0.9"/>
        <dad x="100" y="120" camxoffset="30"/>
        <boyfriend x="770" y="110" camyoffset="-20"/>
      </stage>)", sd, err));
    PCHECK(pnear(sd.zoom, 0.6) && pnear(sd.charScroll[2], 0.9f) && pnear(sd.camDad[0], 30) && pnear(sd.camBf[1], -20));
    PCHECK(pnear(sd.bf[0], 770) && pnear(sd.dad[1], 120) && pnear(sd.gf[0], 400));
    auto obj = [&](const char* n) -> const psych::StageObject* {
        for (const psych::StageObject& o : sd.objects)
            if (o.name == n) return &o;
        return nullptr;
    };
    const psych::StageObject *sky = obj("sky"), *lamp = obj("lamp"), *fountain = obj("fountain"), *floor = obj("floor");
    PCHECK(sky && sky->image == "stages/park/sky" && pnear(sky->scrollX, 0) && pnear(sky->zoomFactor, 0) && pnear(sky->x, -100));
    PCHECK(lamp && lamp->beatEvery == 4 && pnear(lamp->scaleX, 2) && pnear(lamp->scaleY, 0.5f) && lamp->anims.size() == 1 &&
           lamp->firstAnim == "bump" && !lamp->animateLabels);
    PCHECK(fountain && fountain->anims.size() == 1 && fountain->anims[0].prefix.empty() && fountain->anims[0].loop &&
           pnear(fountain->alpha, 0.5f) && pnear(fountain->angle, 15));
    PCHECK(floor && floor->type == "square" && pnear(floor->scaleX, 800) && pnear(floor->scaleY, 40) && floor->color == 0x203040);
    PCHECK(!obj("cheap"));  // low-memory only
    PCHECK(!psych::parseCodenameStage("<character/>", sd, err));

    // A Codename chart with its song's meta.json and events.json: the
    // opponent's and the player's lines, girlfriend on her speakers, the
    // camera on the player at 1 s.
    const std::string chart = R"({"codenameChart": true, "stage": "park", "scrollSpeed": 2.5, "noteTypes": ["Hurt"],
        "strumLines": [
          {"type": 0, "position": "dad", "characters": ["hero"], "visible": true, "notes": [{"time": 500, "id": 1, "sLen": 0, "type": 0}]},
          {"type": 1, "position": "boyfriend", "characters": ["bf"], "visible": true,
           "notes": [{"time": 750, "id": 3, "sLen": 400, "type": 0}, {"time": 1000, "id": 0, "sLen": 0, "type": 1}]},
          {"type": 2, "position": "girlfriend", "characters": ["speakers", "gf"], "visible": false, "notes": []}],
        "events": []})";
    const std::string song = R"({"codenameSong": true, "meta": {"name": "test", "bpm": 150},
        "events": {"events": [{"time": 1000, "name": "Camera Movement", "params": [1]}]}})";
    Chart cn;
    PCHECK(parseChart(chart, "hard", cn, err, song));
    PCHECK(cn.notes.size() == 3 && cn.opponent == "hero" && cn.player == "bf" && cn.gf == "gf" && cn.stage == "park");
    PCHECK(cn.notes.size() == 3 && cn.notes[0].side == 0 && cn.notes[0].lane == 1 && cn.notes[1].side == 1 && cn.notes[1].lane == 3);
    PCHECK(cn.notes.size() == 3 && pnear(cn.notes[1].length, 400) && cn.noteTypes[cn.notes[2].type] == "Hurt");
    PCHECK(pnear(cn.bpmAt(0), 150) && pnear(cn.speed, 2.5));
    bool focus = false, line = false;
    for (const psych::ChartEvent& e : cn.events) {
        focus |= e.name == "__vslice_focus" && pnear(e.timeMs, 1000);
        line |= e.name == "__cne_line" && e.v1 == "gf" && e.v2 == "speakers,gf";
    }
    PCHECK(focus && line);
    Chart noGf;  // no girlfriend's line: no girlfriend
    PCHECK(parseChart(R"({"codenameChart": true, "strumLines": [{"type": 0, "characters": ["a"], "notes": []},
        {"type": 1, "characters": ["b"], "notes": [{"time": 0, "id": 0}]}]})", "hard", noGf, err));
    PCHECK(noGf.gf == "none" && noGf.notes.size() == 1);
}

void runPsychTests() {
    testCodenameAndAnimate();
    testAtlas();
    testCharacterAndStage();
    testEventsAndMeta();
    testSceneModel();
    testLua();
    testIssue22Scripts();
    testIssue22Haxe();
    testScript3D();
}

// Loads every atlas, character, stage and Lua script under dir.
int runPsychCorpus(const char* dir) {
    int atlases = 0, atlasFail = 0, chars = 0, charFail = 0, stages = 0, stageFail = 0, scripts = 0, scriptFail = 0;
    std::error_code ec;
    for (fs::recursive_directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        if (!it->is_regular_file(ec)) continue;
        const fs::path p = it->path();
        const std::string name = p.filename().string(), parent = p.parent_path().filename().string();
        std::string text;
        if (endsWithI(name, ".xml")) {
            if (!scene::readFile(p.string(), text) || text.find("TextureAtlas") == std::string::npos) continue;
            psych::Atlas a;
            ++atlases;
            std::string err;
            if (!a.parseSparrow(text, &err)) { ++atlasFail; std::printf("atlas FAIL %s: %s\n", p.string().c_str(), err.c_str()); }
        } else if (endsWithI(name, ".json") && (parent == "characters" || parent == "stages")) {
            if (!scene::readFile(p.string(), text)) continue;
            if (text.rfind("version https://git-lfs", 0) == 0) continue;
            std::string err;
            if (parent == "characters") {
                psych::CharacterDef d;
                ++chars;
                if (!psych::parseCharacter(text, d, err)) { ++charFail; std::printf("char FAIL %s: %s\n", p.string().c_str(), err.c_str()); }
            } else {
                psych::StageDef d;
                ++stages;
                if (!psych::parseStage(text, d, err)) { ++stageFail; std::printf("stage FAIL %s: %s\n", p.string().c_str(), err.c_str()); }
            }
        } else if (endsWithI(name, ".lua")) {
            scene::Scene sc;
            sc.files.setRoots({modRootOf(p)});
            sc.keys = 4;
            sc.strums.resize(8);
            for (const char* who : {"bf", "dad", "gf"}) {
                auto c = std::make_shared<scene::Character>();
                c->kind = scene::Kind::Character;
                c->name = who;
                c->builtin = true;
                c->width = c->frameW = 400;
                c->height = c->frameH = 400;
                (std::string(who) == "bf" ? sc.bf : std::string(who) == "dad" ? sc.dad : sc.gf) = c;
            }
            sc.gfMarker = std::make_shared<scene::Sprite>();
            sc.gfMarker->kind = scene::Kind::Marker;
            sc.order = {sc.gfMarker, sc.gf, sc.dad, sc.bf};
            // The HUD objects the game exposes (icons, bars, texts).
            for (const char* hudName : {"iconP1", "iconP2", "healthBar", "healthBarBG", "scoreTxt", "timeBar", "timeBarBG",
                                        "timeTxt", "botplayTxt", "comboGroup", "grpNoteSplashes"}) {
                auto s = std::make_shared<scene::Sprite>();
                s->tag = hudName;
                s->cam = scene::Cam::Hud;
                sc.hud[hudName] = s;
            }
            StubGame game;
            game.scene = &sc;
            ScriptHost host(sc, game);
            host.callBudget = 0.5;
            ++scripts;
            host.setGlobal("curBeat", 0.0);
            host.setGlobal("curStep", 0.0);
            host.setGlobal("songName", std::string("test"));
            for (const char* n : {"bpm", "curBpm"}) host.setGlobal(n, 120.0);
            host.setGlobal("crochet", 500.0);
            host.setGlobal("stepCrochet", 125.0);
            host.setGlobal("scrollSpeed", 2.0);
            host.setGlobal("screenWidth", 1280.0);
            host.setGlobal("screenHeight", 720.0);
            host.setGlobal("downscroll", false);
            host.setGlobal("middlescroll", false);
            host.setGlobal("mustHitSection", true);
            // Globals the game sets for every script.
            host.setGlobal("curDecBeat", 0.0);
            host.setGlobal("curDecStep", 0.0);
            host.setGlobal("currentModDirectory", std::string());
            host.setGlobal("hideHud", false);
            host.setGlobal("gfSection", false);
            host.setGlobal("altAnim", false);
            host.setGlobal("curSection", 0.0);
            host.setGlobal("shadersEnabled", true);
            host.setGlobal("playbackRate", 1.0);
            host.setGlobal("version", std::string("0.7.3"));
            for (const char* n : {"boyfriendName", "dadName", "gfName"}) host.setGlobal(n, std::string(n).substr(0, std::string(n).size() - 4));
            for (int i = 0; i < 4; ++i) {
                host.setGlobal(("defaultPlayerStrumX" + std::to_string(i)).c_str(), 732.0 + 112 * i);
                host.setGlobal(("defaultPlayerStrumY" + std::to_string(i)).c_str(), 50.0);
                host.setGlobal(("defaultOpponentStrumX" + std::to_string(i)).c_str(), 92.0 + 112 * i);
                host.setGlobal(("defaultOpponentStrumY" + std::to_string(i)).c_str(), 50.0);
            }
            host.load(p.string());
            host.call("onCreatePost");
            for (int f = 0; f < 120; ++f) {
                game.pos = f * 16.0;
                host.setGlobal("curDecBeat", f / 8.0);
                host.setGlobal("curDecStep", f / 2.0);
                host.call("onUpdate", {scene::Value(1.0 / 60)});
                if (f % 8 == 0) {
                    host.setGlobal("curBeat", double(f / 8));
                    host.call("onBeatHit", {scene::Value(double(f / 8))});
                    host.call("beatHit", {scene::Value(double(f / 8))});
                }
                if (f % 2 == 0) {
                    host.setGlobal("curStep", double(f / 2));
                    host.call("onStepHit");
                }
                if (f == 30) host.call("goodNoteHit", {scene::Value(0.0), scene::Value(1.0), scene::Value(std::string()), scene::Value(false)});
                if (f == 40) host.call("opponentNoteHit", {scene::Value(0.0), scene::Value(2.0), scene::Value(std::string()), scene::Value(false)});
                if (f == 50 && parent == "custom_events")
                    host.call("onEvent", {scene::Value(p.stem().string()), scene::Value(std::string("1")), scene::Value(std::string("0.5"))});
                sc.update(1.0 / 60, 120, false);
                host.dispatchCompletions();
                host.call("onUpdatePost", {scene::Value(1.0 / 60)});
            }
            if (!host.errors.empty()) {
                ++scriptFail;
                std::printf("script %s: %zu error(s), first: %s\n", p.string().c_str(), host.errors.size(), host.errors[0].c_str());
            }
        }
    }
    std::printf("atlases %d (%d failed), characters %d (%d failed), stages %d (%d failed), scripts %d (%d with errors)\n", atlases,
                atlasFail, chars, charFail, stages, stageFail, scripts, scriptFail);
    return atlasFail + charFail + stageFail;
}

// ------------------------------------------------- AutoChart, replays, zips --
#include "autochart.hpp"
#include "chart_binary.hpp"
#include "chart_stream.hpp"
#include "effects.hpp"
#include "shader_glsl.hpp"
#include "composer.hpp"
#include "miniz.h"
#include "mod_install.hpp"
#include "vfs.hpp"
#include "sevenzip.hpp"
#include "replay.hpp"
#include "session.hpp"

namespace {

void testAutoChart() {
    // 40 s of clicks at 128 BPM: low thumps on beats, high ticks on off-beats.
    const int rate = 44100;
    const double bpm = 128, beat = 60.0 / bpm, first = 0.37;
    std::vector<int16_t> pcm(size_t(rate * 40), 0);
    for (double t = first; t < 39.5; t += beat / 2) {
        const bool onBeat = std::fmod((t - first) / beat + 1e-6, 1.0) < 0.25;
        const double f = onBeat ? 90 : 3200;
        for (int i = 0; i < rate / 12; ++i) {
            const size_t k = size_t(t * rate) + size_t(i);
            if (k >= pcm.size()) break;
            const double env = std::exp(-double(i) / (rate * 0.02));
            pcm[k] = int16_t(std::clamp(pcm[k] + 14000.0 * env * std::sin(2 * kPi * f * i / rate), -32767.0, 32767.0));
        }
    }
    Chart c;
    AutoChartInfo info;
    PCHECK(autoChart(pcm.data(), pcm.size(), 1, rate, 2, c, &info));
    PCHECK(std::fabs(info.bpm - bpm) < 1.5);
    PCHECK(c.notes.size() > 100 && c.playerNotes > 30 && c.opponentNotes > 30);
    // Notes sit on the detected grid near the real clicks.
    int onGrid = 0;
    for (const Note& n : c.notes) {
        const double rel = (n.time / 1000.0 - first) / (beat / 4);
        if (std::fabs(rel - std::round(rel)) < 0.2) ++onGrid;
    }
    PCHECK(onGrid > int(c.notes.size() * 9 / 10));
    Chart easy;
    PCHECK(autoChart(pcm.data(), pcm.size(), 1, rate, 0, easy) && easy.notes.size() < c.notes.size());
    std::vector<int16_t> silence(size_t(rate) * 10, 0);
    PCHECK(!autoChart(silence.data(), silence.size(), 1, rate, 1, c));
}

// Clicks at 128 BPM from 0.37 s: thumps (90 Hz) on beats, ticks (3200 Hz) on
// off-beats; `which` 1: only the thumps, 2: only the ticks, 3: both.
std::vector<int16_t> clicks(int which, double seconds = 40) {
    const int rate = 44100;
    const double beat = 60.0 / 128, first = 0.37;
    std::vector<int16_t> pcm(size_t(rate * seconds), 0);
    for (double t = first; t < seconds - 0.5; t += beat / 2) {
        const bool onBeat = std::fmod((t - first) / beat + 1e-6, 1.0) < 0.25;
        if (!(which & (onBeat ? 1 : 2))) continue;
        const double f = onBeat ? 90 : 3200;
        for (int i = 0; i < rate / 12; ++i) {
            const size_t k = size_t(t * rate) + size_t(i);
            if (k >= pcm.size()) break;
            const double env = std::exp(-double(i) / (rate * 0.02));
            pcm[k] = int16_t(std::clamp(pcm[k] + 14000.0 * env * std::sin(2 * kPi * f * i / rate), -32767.0, 32767.0));
        }
    }
    return pcm;
}

// Where notes fall: the share of a side's notes on beats (0) or off-beats (0.5).
double shareAt(const Chart& c, int side, double frac) {
    const double beatMs = 60000.0 / 128, first = 370;
    int on = 0, all = 0;
    for (const Note& n : c.notes) {
        if (n.side != side) continue;
        ++all;
        const double b = (n.time - first) / beatMs - frac;
        if (std::fabs(b - std::round(b)) < 0.1) ++on;
    }
    return all ? double(on) / all : 0.0;
}

void testAutoChartTracks() {
    const std::vector<int16_t> kick = clicks(1), hat = clicks(2), both = clicks(3);
    auto track = [](const std::vector<int16_t>& pcm, AutoRole role, AutoLanes lanes) {
        AutoTrack t;
        t.samples = pcm.data();
        t.frames = pcm.size();
        t.channels = 1;
        t.sampleRate = 44100;
        t.role = role;
        t.lanes = lanes;
        return t;
    };
    // The thumps are the player's, the ticks the opponent's, lanes by drum.
    AutoChartSpec spec;
    spec.tracks = {track(kick, AutoRole::Player, AutoLanes::Drums), track(hat, AutoRole::Opponent, AutoLanes::Drums)};
    spec.tempo = {{370, 128, 0}};
    spec.difficulty = 1;
    Chart c;
    AutoChartInfo info;
    std::string err;
    PCHECK(autoChartSpec(spec, c, &info, &err) && c.autoCharted && !info.trained);
    PCHECK(c.playerNotes > 40 && c.opponentNotes > 40);
    PCHECK(shareAt(c, 1, 0.0) > 0.9 && shareAt(c, 0, 0.5) > 0.9);
    int lane0 = 0, lane3 = 0;
    for (const Note& n : c.notes) (n.side == 1 ? lane0 : lane3) += (n.side == 1 ? n.lane == 0 : n.lane == 3) ? 1 : 0;
    PCHECK(lane0 > int(c.playerNotes.satLL() * 9 / 10) && lane3 > int(c.opponentNotes.satLL() * 9 / 10));
    // Hard: chords and a finer grid, the player's notes still on the thumps.
    spec.difficulty = 2;
    Chart hard;
    PCHECK(autoChartSpec(spec, hard, nullptr, &err) && hard.notes.size() >= c.notes.size() && shareAt(hard, 1, 0.0) > 0.9);
    spec.difficulty = 1;
    // An ignored track gives nothing; Easy keeps fewer.
    spec.tracks[1].role = AutoRole::Ignore;
    Chart one;
    PCHECK(autoChartSpec(spec, one, nullptr, &err) && one.opponentNotes.isZero() && one.playerNotes > 30);
    spec.tracks[1].role = AutoRole::Opponent;
    spec.difficulty = 0;
    Chart easy;
    PCHECK(autoChartSpec(spec, easy, nullptr, &err) && easy.notes.size() < c.notes.size());
    // An FL Studio channel read with SNIFF's keys: exact.
    AutoChartSpec fl;
    AutoTrack ch;
    ch.flpNotes = {{0, 24, 48, 0, 100, 0}, {96, 24, 61, 0, 100, 0}, {192, 192, 51, 0, 100, 0}, {288, 24, 70, 0, 100, 0}};
    ch.lanes = AutoLanes::Keys;
    fl.tracks = {ch};
    fl.tempo = {{0, 150, 0}};
    fl.difficulty = 3;
    Chart flc;
    PCHECK(autoChartSpec(fl, flc, nullptr, &err) && flc.notes.size() == 3);
    if (flc.notes.size() == 3) {
        PCHECK(flc.notes[0].side == 1 && flc.notes[0].lane == 0 && std::fabs(flc.notes[0].time) < 1e-6);
        PCHECK(flc.notes[1].side == 0 && flc.notes[1].lane == 1 && std::fabs(flc.notes[1].time - 400) < 1e-6);
        PCHECK(flc.notes[2].side == 1 && flc.notes[2].lane == 3 && std::fabs(flc.notes[2].length - 700) < 1e-3);  // 2 beats - 1/4
    }
    // Nothing to chart: an error, not a chart.
    AutoChartSpec none;
    Chart nc;
    PCHECK(!autoChartSpec(none, nc, nullptr, &err) && !err.empty());
}

// The model learns from charted songs: here, songs whose player sings the
// thumps on the beats and the opponent the ticks off them.
void testAutoChartTraining() {
    const std::vector<int16_t> kick = clicks(1, 30), hat = clicks(2, 30), both = clicks(3, 30);
    Chart truth;
    truth.keys = 4;
    truth.tempo = {{0, 128, 0}};
    for (double t = 370; t < 29500; t += 60000.0 / 128 / 2) {
        const bool onBeat = std::fmod((t - 370) / (60000.0 / 128) + 1e-6, 1.0) < 0.25;
        Note n;
        n.time = t;
        n.side = onBeat ? 1 : 0;
        n.lane = onBeat ? 0 : 3;
        truth.notes.push_back(n);
    }
    truth.finalize(128);
    AutoModel m;
    const AutoSound inst{both.data(), both.size(), 1, 44100}, vp{kick.data(), kick.size(), 1, 44100}, vo{hat.data(), hat.size(), 1, 44100};
    size_t learned = 0;
    for (uint64_t seed = 1; seed <= 4; ++seed) learned += autoLearnSong(m, truth, inst, vp, vo, seed);
    m.songs.push_back("test:clicks");
    PCHECK(learned > 200 && m.trained() && m.knows("test:clicks") && m.nps(1.0) > 1.0);
    // Generating with it: the roles say which sound is whose voice.
    AutoChartSpec spec;
    auto track = [](const std::vector<int16_t>& pcm, AutoRole role) {
        AutoTrack t;
        t.samples = pcm.data();
        t.frames = pcm.size();
        t.channels = 1;
        t.sampleRate = 44100;
        t.role = role;
        return t;
    };
    spec.tracks = {track(both, AutoRole::Turns), track(kick, AutoRole::Player), track(hat, AutoRole::Opponent)};
    spec.tempo = {{370, 128, 0}};
    spec.difficulty = 2;
    spec.model = &m;
    Chart c;
    AutoChartInfo info;
    std::string err;
    PCHECK(autoChartSpec(spec, c, &info, &err) && info.trained && c.autoCharted);
    PCHECK(c.playerNotes > 20 && c.opponentNotes > 20);
    PCHECK(shareAt(c, 1, 0.0) > 0.8 && shareAt(c, 0, 0.5) > 0.8);
    // Saved and read back, it charts the same.
    const std::string path = (std::filesystem::temp_directory_path() / "gh_autochart_model.txt").string();
    PCHECK(m.save(path));
    AutoModel back;
    PCHECK(back.load(path) && back.notes == m.notes && back.knows("test:clicks"));
    spec.model = &back;
    Chart c2;
    PCHECK(autoChartSpec(spec, c2, nullptr, &err) && c2.notes.size() == c.notes.size());
    std::filesystem::remove(path);
    AutoModel bad;
    {
        std::ofstream(path) << "something else";
    }
    PCHECK(!bad.load(path) && !bad.trained());
    std::filesystem::remove(path);
}

void testReplayDeterminism() {
    Chart c;
    c.keys = 4;
    for (int i = 0; i < 64; ++i) c.notes.push_back({1000.0 + i * 180.0, i % 5 == 0 ? 300.0f : 0.0f, uint8_t(i % 4), 1, kNormal, 0, 0});
    c.finalize(120);
    SessionConfig cfg;
    Session a;
    a.init(c, cfg);
    Replay rec;
    Rng rng(7);
    std::vector<ReplayEvent> evs;
    for (const Note& n : c.notes) {
        const double err = (rng.uniform() - 0.5) * 140.0;
        evs.push_back({n.time + err, n.lane, true});
        evs.push_back({n.time + err + std::max(40.0, n.length + (rng.uniform() - 0.6) * 200.0), n.lane, false});
    }
    std::sort(evs.begin(), evs.end(), [](const ReplayEvent& x, const ReplayEvent& y) { return x.t < y.t; });
    auto run = [&](Session& s, const std::vector<ReplayEvent>& list) {
        size_t i = 0;
        for (double t = 0; t < 14000; t += 4) {
            while (i < list.size() && list[i].t <= t) {
                const ReplayEvent& e = list[i++];
                if (e.down) s.press(e.lane, e.t);
                else s.release(e.lane, e.t);
            }
            s.update(t);
            s.events.clear();
        }
    };
    run(a, evs);
    rec.songId = "custom:test/song";
    rec.diff = "Hard";
    rec.events = evs;
    const std::string path = (std::filesystem::temp_directory_path() / "gh_replay_test.ghr").string();
    PCHECK(rec.save(path));
    Replay back;
    PCHECK(back.load(path) && back.events.size() == evs.size() && back.songId == rec.songId);
    Session b;
    b.init(c, cfg);
    run(b, back.events);
    PCHECK(a.score == b.score && a.misses == b.misses && a.counts == b.counts && a.maxCombo == b.maxCombo);
    PCHECK(replayFileName("custom:My Mod/song", "Hard", "best") == "custom_my_mod_song-hard-best.ghr");
    {
        // Where a run's best is kept (issues #257 and #262): Hold auto hits,
        // CPU control and Spam all keys as the song's own best unless their
        // "... scores" option says Their own; chart modifiers always apart.
        RunScoreTags t;
        PCHECK(runScoreId("song", t) == "song");
        t.holdAutoHits = 2;
        t.cpu = true;
        t.spam = true;
        PCHECK(runScoreId("song", t) == "song");  // the defaults: the score Freeplay shows
        t.cpuOwn = true;
        PCHECK(runScoreId("song", t) == "song#cpu");
        t.spamOwn = true;
        PCHECK(runScoreId("song", t) == "song#cpu#spamall");
        t.holdAutoOwn = true;
        PCHECK(runScoreId("song", t) == "song#holdauto2#cpu#spamall");  // as 3.0.3 and 3.0.4 kept them
        t.cpu = t.spam = false;  // Their own, but not used: the run is the song's
        t.holdAutoHits = 0;
        PCHECK(runScoreId("song", t) == "song");
        RunScoreTags m;
        m.opponent = m.autoChart = m.bothSides = m.split = true;
        m.jacks = 3;
        m.notesPerHit = 2;
        m.cpu = m.spam = true;
        PCHECK(runScoreId("song", m) == "song#opponent#autochart#bothsides#split#jacks3#perhit2");
        m.notesPerHit = 1;
        PCHECK(runScoreId("song", m) == "song#opponent#autochart#bothsides#split#jacks3");
    }
    // The judgement it was played with (Psych's windows, Rating Offset) goes with it.
    rec.windows[0] = 20;
    rec.windows[3] = 100;
    rec.ratingOffset = -12.5;
    PCHECK(rec.save(path));
    Replay judged;
    PCHECK(judged.load(path) && pnear(judged.windows[0], 20) && pnear(judged.windows[1], 90) && pnear(judged.windows[3], 100) &&
           pnear(judged.ratingOffset, -12.5));
    // JS Engine's More Spammable Inputs, health drain and practice mode
    // (issue #65) go with it too.
    rec.ezSpam = true;
    rec.opponentDrain = true;
    rec.drainLevel = 2.5;
    rec.practice = true;
    PCHECK(rec.save(path));
    Replay drained;
    PCHECK(drained.load(path) && drained.ezSpam && drained.opponentDrain && pnear(drained.drainLevel, 2.5) && drained.practice);
    // So does the note multiplier mode (WR mode or the modifier): the same
    // presses count the same notes whatever the options are now.
    PCHECK(drained.noMultipliers == -1);
    for (int8_t mode : {int8_t(1), int8_t(0)}) {
        rec.noMultipliers = mode;
        PCHECK(rec.save(path));
        Replay moded;
        PCHECK(moded.load(path) && moded.noMultipliers == mode);
    }
    // And how the counts a file saves were counted (Counts saved in a file,
    // 3.0.5): older replays (-1) counted every note of them.
    PCHECK(drained.wrCounts == -1);
    for (int8_t mode : {int8_t(0), int8_t(1)}) {
        rec.wrCounts = mode;
        PCHECK(rec.save(path));
        Replay counted;
        PCHECK(counted.load(path) && counted.wrCounts == mode);
    }
    rec.wrCounts = -1;
    // The Game Modifiers of issue #104 and Over Health, as they were played.
    rec.healthGain = 3;
    rec.healthLoss = 0.5;
    rec.instakill = rec.bothSides = true;
    rec.jacks = 2;
    rec.notesPerHit = 7;
    rec.overHealth = 3;
    rec.holdsOneHit = true;
    rec.denpaBug = true;
    PCHECK(rec.save(path));
    Replay modded;
    PCHECK(modded.load(path) && pnear(modded.healthGain, 3) && pnear(modded.healthLoss, 0.5) && modded.instakill && modded.bothSides &&
           modded.jacks == 2 && modded.notesPerHit == 7 && modded.overHealth == 3 && modded.holdsOneHit &&
           modded.denpaBug);
    // CPU control (issue #243): its timing and the times it went on and off,
    // among the presses - a run with it plays back the same.
    {
        Replay cpu = rec;
        cpu.cpuSpread = 35;
        cpu.events = {{kCpuFromStart, kReplayCpu, true}, {2500, kReplayCpu, false}, {2600, 1, true}, {2700, 1, false}};
        PCHECK(cpu.save(path));
        Replay back2;
        PCHECK(back2.load(path) && pnear(back2.cpuSpread, 35) && back2.events.size() == 4);
        PCHECK(back2.events[0].lane == kReplayCpu && back2.events[0].down && back2.events[0].t < -1e8);
        PCHECK(back2.events[1].lane == kReplayCpu && !back2.events[1].down && pnear(back2.events[1].t, 2500));
        PCHECK(back2.events[2].lane == 1 && back2.events[2].down);
        // A session fed those events (as PlayState feeds a replay) comes out the same.
        Session x, y;
        SessionConfig cc;
        cc.cpuSpreadMs = 35;
        x.init(c, cc);
        y.init(c, cc);
        auto feed = [&](Session& s, const std::vector<ReplayEvent>& list, double step) {
            size_t i = 0;
            for (double t = 0; t < 14000; t += step) {
                while (i < list.size() && list[i].t <= t) {
                    const ReplayEvent& e = list[i++];
                    if (e.lane == kReplayCpu) s.setCpu(e.down, e.t);
                    else if (e.down) s.press(e.lane, e.t);
                    else s.release(e.lane, e.t);
                }
                s.update(t);
                s.events.clear();
            }
        };
        feed(x, cpu.events, 4);
        feed(y, back2.events, 9.7);  // other frames: the same judgement
        PCHECK(x.score == y.score && x.misses == y.misses && x.counts == y.counts && x.maxCombo == y.maxCombo);
        PCHECK(!(x.counts[kDivine] + x.counts[kGrace]).isZero());
    }
    // An older replay (no judgement lines) was played with the defaults.
    {
        std::ofstream old(std::filesystem::path(path), std::ios::binary);
        old << "GHREPLAY 1\nsong=custom:x\ndiff=Hard\nrate=1\nevents=0\n";
    }
    Replay older;
    PCHECK(older.load(path) && pnear(older.windows[0], 45) && pnear(older.windows[3], 166) && pnear(older.ratingOffset, 0));
    PCHECK(!older.ezSpam && !older.opponentDrain && pnear(older.drainLevel, 1) && !older.practice);
    PCHECK(older.noMultipliers == -1);  // played with the options of the time
    PCHECK(older.overHealth == 0 && older.notesPerHit == 1 && older.jacks == 0 && !older.instakill && !older.holdsOneHit && !older.denpaBug);
    PCHECK(older.cpuSpread == 0);
    std::filesystem::remove(path);
}

void testChartStreaming() {
    // A Dave & Bambi style 9K chart: notes stacked in one lane, a legacy
    // event note, note types, options.mania, fields after the notes.
    std::string j = "{\"song\": {\"player2\": \"bambi\", \"notes\": [";
    Rng rng(3);
    int stacked = 0;
    for (int sec = 0; sec < 40; ++sec) {
        if (sec) j += ",";
        j += "{\"sectionNotes\": [";
        for (int k = 0; k < 30; ++k) {
            const double t = sec * 2000.0 + k * 60.0 + (rng.uniform() < 0.5 ? 0.25 : 0.0);
            const int d = int(rng.uniform() * 18);
            if (k) j += ",";
            char buf[160];
            if (k == 7) std::snprintf(buf, sizeof buf, "[%.3f, %d, 0, \"Hurt Note\"]", t, d);
            else if (k == 9) std::snprintf(buf, sizeof buf, "[%.3f, -1, \"Hey!\", \"bf\", \"0.6\"]", t);
            else std::snprintf(buf, sizeof buf, "[%.6f, %d, %d]", t, d, k == 3 ? 400 : 0);
            j += buf;
            if (k % 5 == 0 && k != 9) {  // a stacked copy 0.3 ms later
                std::snprintf(buf, sizeof buf, ",[%.6f, %d, 0]", t + 0.3, d);
                j += buf;
                ++stacked;
            }
        }
        j += "], \"mustHitSection\": ";
        j += sec % 2 ? "true" : "false";
        j += ", \"lengthInSteps\": 16}";
    }
    j += "], \"options\": {\"mania\": 3, \"speed\": 7}, \"song\": \"Blocked\", \"stage\": \"farm\", \"bpm\": 120}}";
    const std::string path = (std::filesystem::temp_directory_path() / "gh_stream_test.json").string();
    std::ofstream(path, std::ios::binary) << j;
    Chart dom, streamed;
    std::string err;
    PCHECK(parseChart(j, "Hard", dom, err));
    PCHECK(loadChartFile(path, "Hard", streamed, err, {}, 1));  // force streaming
    PCHECK(dom.keys == 9 && streamed.keys == 9);
    PCHECK(dom.notes.size() == streamed.notes.size() && dom.notes.size() > 1000);
    bool same = dom.notes.size() == streamed.notes.size();
    for (size_t i = 0; same && i < dom.notes.size(); ++i) {
        const Note& a = dom.notes[i];
        const Note& b = streamed.notes[i];
        same = std::fabs(a.time - b.time) < 1e-6 && std::fabs(a.length - b.length) < 1e-3 && a.lane == b.lane &&
               a.side == b.side && a.kind == b.kind && a.flags == b.flags && a.stack == b.stack;
    }
    PCHECK(same);
    PCHECK(streamed.title == "Blocked" && streamed.stage == "farm" && streamed.opponent == "bambi");
    PCHECK(streamed.events.size() == dom.events.size() && streamed.events.size() == 40 && streamed.events[0].name == "Hey!");
    PCHECK(streamed.rawNoteCount == streamed.notes.size() + size_t(stacked));
    // Every note of the file is still counted.
    PCHECK(streamed.playerNotes + streamed.opponentNotes == streamed.rawNoteCount);
    PCHECK(dom.playerNotes + dom.opponentNotes == streamed.rawNoteCount);
    const ChartPeek pk = peekChart(path);
    PCHECK(pk.song == "Blocked" && pk.player2 == "bambi" && pk.stage == "farm" && pk.isChart);

    // Sections parsed on worker threads give exactly what one thread gives,
    // whole or cut in pieces (tiny caps), with comments holding brackets,
    // note types with brackets and quotes, and events among the notes.
    {
        std::string tricky = j;
        const std::string mark = "\"sectionNotes\": [";
        const size_t at = tricky.find(mark);
        PCHECK(at != std::string::npos);
        tricky.insert(at + mark.size(), "/* a [comment] } with { brackets */ [12.5, 3, 0, \"Odd [type] \\\" ]\"], // and ] here\n");
        const std::string tpath = (std::filesystem::temp_directory_path() / "gh_stream_threads.json").string();
        auto sameAsOneThread = [&](const std::string& text, const char* what) {
            std::ofstream(tpath, std::ios::binary | std::ios::trunc) << text;
            std::string skel0, err0;
            StreamedNotes one;
            PCHECK(streamChartSkeleton(tpath, skel0, one, err0, 0));
            PCHECK(one.types.size() >= 2);  // the odd type and Hurt Note
            for (size_t cap : {size_t(64), size_t(300), size_t(4096), size_t(1) << 20}) {
                std::string skel, e;
                StreamedNotes par;
                const bool ok = streamChartSkeleton(tpath, skel, par, e, 3, cap);
                PCHECK(ok);
                bool same = ok && skel == skel0 && par.notes.size() == one.notes.size() &&
                            par.rangeStart == one.rangeStart && par.types == one.types &&
                            par.dataCount == one.dataCount && par.rawCount == one.rawCount && par.maxData == one.maxData;
                for (size_t i = 0; same && i < one.notes.size(); ++i) {
                    const StreamedNote& a = one.notes[i];
                    const StreamedNote& b = par.notes[i];
                    same = a.time == b.time && a.length == b.length && a.data == b.data && a.stack == b.stack &&
                           a.type == b.type;
                }
                if (!same) std::printf("  parallel sections differ (%s) with cap %zu (%s)\n", what, cap, e.c_str());
                PCHECK(same);
            }
            return one.notes.size();
        };
        const size_t tricky1 = sameAsOneThread(tricky, "brackets in comments and types");
        // Comments longer than the 4 MiB read buffer, ending and starting
        // right where it is refilled: a block comment whose "*/" is cut
        // between two reads, and a 5 MiB line comment whose "//" is.
        {
            const size_t kBuf = size_t(4) << 20, p0 = at + mark.size();
            std::string longer = tricky.substr(0, p0);
            std::string fill;
            while (longer.size() + 2 + fill.size() < kBuf - 1) fill += "a*[b]{c}\"d\\ ** x ";
            fill.resize(kBuf - 1 - longer.size() - 2);
            longer += "/*" + fill + "*/";  // its '*' is the last byte of the first read
            PCHECK(longer.size() == kBuf + 1 && longer[kBuf - 1] == '*');
            longer += "[13.5, 1, 0], ";
            longer.append(2 * kBuf - 1 - longer.size(), ' ');
            longer += "//";  // its first '/' ends the second read
            for (size_t k = 0; k < 5 * (size_t(1) << 20) / 16; ++k) longer += "]}[{\"*/*  ** /x ";
            longer += "\n";
            longer += tricky.substr(p0);
            PCHECK(longer[2 * kBuf - 1] == '/' && longer[2 * kBuf] == '/');
            PCHECK(sameAsOneThread(longer, "comments longer than the read buffer") == tricky1 + 1);
        }
        std::filesystem::remove(tpath);
    }

    // Binary charts (.ghc, issue #22): the same chart, notes, events and song
    // data as the JSON, in a fraction of the size; peeks read their song
    // fields; a damaged file is an error, not a crash.
    {
        namespace fs = std::filesystem;
        const std::string ghc = (fs::temp_directory_path() / "gh_binary_chart.ghc").string();
        ConvertStats st;
        std::string e;
        PCHECK(convertChartToBinary(path, ghc, e, &st));
        if (!e.empty()) std::printf("  binary chart: %s\n", e.c_str());
        PCHECK(isBinaryChart(ghc) && !isBinaryChart(path));
        PCHECK(st.outBytes > 0 && st.outBytes * 5 < st.inBytes);
        std::printf("  binary chart: %llu notes, %llu bytes of JSON -> %llu (%.1fx smaller)\n", (unsigned long long)st.notes,
                    (unsigned long long)st.inBytes, (unsigned long long)st.outBytes, double(st.inBytes) / double(std::max<uint64_t>(1, st.outBytes)));
        Chart fromJson, fromBin;
        PCHECK(loadChartFile(path, "Hard", fromJson, e, {}, 1));
        PCHECK(loadChartFile(ghc, "Hard", fromBin, e));
        bool same = fromJson.notes.size() == fromBin.notes.size() && fromJson.notes.size() > 1000;
        for (size_t i = 0; same && i < fromJson.notes.size(); ++i) {
            const Note& a = fromJson.notes[i];
            const Note& b = fromBin.notes[i];
            same = std::fabs(a.time - b.time) < 1e-5 && std::fabs(a.length - b.length) < 1e-2 && a.lane == b.lane && a.side == b.side &&
                   a.kind == b.kind && a.flags == b.flags && a.stack == b.stack && a.type == b.type;
        }
        PCHECK(same);
        PCHECK(fromBin.title == fromJson.title && fromBin.stage == fromJson.stage && fromBin.opponent == fromJson.opponent &&
               fromBin.events.size() == fromJson.events.size() && fromBin.keys == fromJson.keys &&
               fromBin.noteTypes == fromJson.noteTypes && std::fabs(fromBin.speed - fromJson.speed) < 1e-9);
        const ChartPeek pb = peekChart(ghc);
        PCHECK(pb.song == "Blocked" && pb.player2 == "bambi" && pb.isChart);

        // The chart editor's .ghc without a JSON (StreamedNotesBuilder): the
        // notes it builds are exactly what reading the same chart's JSON
        // gives - stacks past 255, notes under 1 ms apart, exactly 1 ms
        // apart, types joining an untyped stack, times with many decimals.
        {
            struct N { double t; int d; double l; const char* type; int copies; };
            const std::vector<std::vector<N>> secs = {
                {{0, 0, 0, "", 1}, {150.25, 1, 120.5, "", 1}, {500, 2, 0, "", 300}, {600, 3, 0, "", 1}, {600.4, 3, 30, "", 1}},
                {{700, 0, 0, "", 1}, {701, 0, 0, "", 1}, {800, 5, 0, "Hurt Note", 1}, {900, 6, 0, "", 1}, {900.2, 6, 0, "Alt Note", 1},
                 {1234.56789012, 7, 0.0000004, "", 1}},
                {},
                {{3000, 4, 999.9999996, "Hurt Note", 2}, {3000, 1, 0, "", 600}},
            };
            auto fmt = [](double v) {  // as the editor writes numbers
                char b[40];
                if (v == std::floor(v) && std::fabs(v) < 1e15) std::snprintf(b, sizeof b, "%.1f", v);
                else std::snprintf(b, sizeof b, "%.6f", v);
                std::string o = b;
                while (o.size() > 1 && o.back() == '0' && o[o.size() - 2] != '.') o.pop_back();
                return o;
            };
            std::string json = "{\"song\": {\"song\": \"Built\", \"bpm\": 150, \"speed\": 2.5, \"player1\": \"bf\", \"player2\": \"dad\", "
                               "\"events\": [[100, [[\"Hey!\", \"BF\", \"0.6\"]]]], \"notes\": [";
            std::string skeleton = json;
            StreamedNotes built;
            StreamedNotesBuilder b(built);
            for (size_t k = 0; k < secs.size(); ++k) {
                const std::string head = std::string(k ? "," : "") + "{\"sectionBeats\": 4, \"mustHitSection\": " + (k % 2 ? "false" : "true") +
                                         ", \"sectionNotes\": ";
                json += head + "[";
                skeleton += head + b.beginArray();
                bool first = true;
                for (const N& n : secs[k])
                    for (int c = 0; c < n.copies; ++c) {
                        json += std::string(first ? "" : ", ") + "[" + fmt(n.t) + ", " + std::to_string(n.d) + ", " + fmt(n.l) +
                                (*n.type ? std::string(", \"") + n.type + "\"" : std::string()) + "]";
                        first = false;
                        b.add(std::round(n.t * 1e6) / 1e6, n.d, std::round(n.l * 1e6) / 1e6, n.type);
                    }
                json += "]}";
                skeleton += "}";
            }
            json += "]}}";
            skeleton += "]}}";
            b.finish();
            const std::string jpath = (fs::temp_directory_path() / "gh_builder_chart.json").string();
            std::ofstream(jpath, std::ios::binary | std::ios::trunc) << json;
            for (int threads : {0, 3}) {
                std::string skel, err2;
                StreamedNotes read;
                PCHECK(streamChartSkeleton(jpath, skel, read, err2, threads, threads ? 64 : 0));
                bool same = read.notes.size() == built.notes.size() && read.rangeStart == built.rangeStart &&
                            read.types == built.types && read.dataCount == built.dataCount && read.rawCount == built.rawCount &&
                            read.maxData == built.maxData;
                for (size_t i = 0; same && i < read.notes.size(); ++i) {
                    const StreamedNote& x = read.notes[i];
                    const StreamedNote& y = built.notes[i];
                    same = x.time == y.time && x.length == y.length && x.data == y.data && x.stack == y.stack && x.type == y.type;
                }
                if (!same) std::printf("  builder notes differ from the JSON's (%d threads)\n", threads);
                PCHECK(same);
            }
            PCHECK(built.rawCount == 304 + 6 + 602 && built.types.size() == 2);
            // Its .ghc loads as the same chart as the JSON.
            const std::string bpath = (fs::temp_directory_path() / "gh_builder_chart.ghc").string();
            std::string err2;
            PCHECK(writeBinaryChart(bpath, skeleton, built, 3, err2));
            Chart cj, cb;
            PCHECK(loadChartFile(jpath, "Normal", cj, err2, {}, 1) && loadChartFile(bpath, "Normal", cb, err2));
            bool same = cj.notes.size() == cb.notes.size() && cj.events.size() == cb.events.size() && cj.title == cb.title &&
                        cj.noteTypes == cb.noteTypes && cj.notes.size() > 5;
            for (size_t i = 0; same && i < cj.notes.size(); ++i) {
                const Note& x = cj.notes[i];
                const Note& y = cb.notes[i];
                same = std::fabs(x.time - y.time) < 1e-5 && std::fabs(x.length - y.length) < 1e-2 && x.lane == y.lane && x.side == y.side &&
                       x.stack == y.stack && x.type == y.type && x.flags == y.flags;
            }
            PCHECK(same);
            fs::remove(jpath);
            fs::remove(bpath);
        }
        // Damaged: cut short, or a byte changed in the notes.
        std::string bytes;
        {
            std::ifstream in(ghc, std::ios::binary);
            bytes.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
        }
        const std::string bad = ghc + ".bad";
        std::ofstream(bad, std::ios::binary) << bytes.substr(0, bytes.size() / 2);
        Chart broken;
        PCHECK(!loadChartFile(bad, "Hard", broken, e) && !e.empty());
        std::string flipped = bytes;
        flipped[flipped.size() - 10] = char(flipped[flipped.size() - 10] ^ 0x55);
        std::ofstream(bad, std::ios::binary | std::ios::trunc) << flipped;
        e.clear();
        PCHECK(!loadChartFile(bad, "Hard", broken, e));
        fs::remove(bad);
        fs::remove(ghc);
    }

    // The chart cache: the first load keeps the notes, the second reads them
    // back (the cache file is not written again) and gives the same chart.
    namespace fs = std::filesystem;
    const fs::path cacheDir = fs::temp_directory_path() / "gh_chart_cache_test";
    fs::remove_all(cacheDir);
    setChartCacheDir(cacheDir.string());
    auto cacheFiles = [&] {
        std::vector<fs::path> v;
        std::error_code ec;
        for (fs::directory_iterator it(cacheDir, ec), end; !ec && it != end; it.increment(ec))
            if (it->path().extension() == ".ghcc") v.push_back(it->path());
        return v;
    };
    Chart first, second;
    PCHECK(loadChartFile(path, "Hard", first, err, {}, 1));
    const std::vector<fs::path> files = cacheFiles();
    PCHECK(files.size() == 1);
    const auto written = files.empty() ? fs::file_time_type() : fs::last_write_time(files[0]);
    PCHECK(loadChartFile(path, "Hard", second, err, {}, 1));
    PCHECK(!files.empty() && fs::last_write_time(files[0]) == written);
    bool sameCached = first.notes.size() == second.notes.size() && second.notes.size() == streamed.notes.size();
    for (size_t i = 0; sameCached && i < first.notes.size(); ++i) {
        const Note& a = first.notes[i];
        const Note& b = second.notes[i];
        sameCached = a.time == b.time && a.length == b.length && a.lane == b.lane && a.side == b.side && a.kind == b.kind &&
                     a.flags == b.flags && a.stack == b.stack;
    }
    PCHECK(sameCached);
    PCHECK(second.title == "Blocked" && second.events.size() == 40 && second.rawNoteCount == streamed.rawNoteCount &&
           second.keys == 9);
    // A changed chart file is read again.
    std::string changed = j;
    changed.replace(changed.find("\"song\": \"Blocked\""), 17, "\"song\": \"Changed!\"");
    std::ofstream(path, std::ios::binary | std::ios::trunc) << changed;
    Chart third;
    PCHECK(loadChartFile(path, "Hard", third, err, {}, 1) && third.title == "Changed!");
    // A damaged cache file is not used.
    for (const fs::path& f : cacheFiles()) fs::resize_file(f, 40);
    Chart fourth;
    PCHECK(loadChartFile(path, "Hard", fourth, err, {}, 1) && fourth.title == "Changed!" &&
           fourth.notes.size() == streamed.notes.size());
    setChartCacheDir("");
    fs::remove_all(cacheDir);
    std::filesystem::remove(path);
}

void testShaderTranslation() {
    const std::string out = translateShader(
        "#pragma header\nprecision mediump float;\nuniform sampler2D bitmap;\nvarying vec2 openfl_TextureCoordv;\n"
        "uniform sampler2D texture;\nuniform float iTime;\nvoid main() {\n"
        "  vec4 a = texture2D(bitmap, openfl_TextureCoordv);\n  vec4 b = texture2D( texture , vec2(0.5));\n"
        "  vec4 c = flixel_texture2D(bitmap, openfl_TextureCoordv);\n  gl_FragColor = a + b + c;\n}\n");
    PCHECK(out.rfind("#version 330", 0) == 0);
    PCHECK(out.find("gh_texBitmap( openfl_TextureCoordv)") != std::string::npos);
    PCHECK(out.find("gh_tex( gh_userTexture , vec2(0.5))") != std::string::npos);
    PCHECK(out.find("gh_FragColor = a + b + c") != std::string::npos);
    PCHECK(out.find("uniform sampler2D bitmap") == std::string::npos);  // supplied by the prelude
    PCHECK(out.find("varying") == std::string::npos && out.find("#pragma") == std::string::npos);
    PCHECK(out.find("uniform float iTime;") != std::string::npos);
    // OpenGL ES 2 (Android): GLSL ES 1.0 with a float precision and varyings.
    const std::string es = translateShader("#pragma header\nvoid main() { gl_FragColor = texture2D(bitmap, openfl_TextureCoordv); }\n", true);
    PCHECK(es.rfind("#version 100", 0) == 0);
    PCHECK(es.find("precision mediump float;") != std::string::npos && es.find("varying vec2 fragTexCoord;") != std::string::npos);
    PCHECK(es.find("gh_FragColor = gh_texBitmap( openfl_TextureCoordv)") != std::string::npos);
    PCHECK(es.find("#define gh_FragColor gl_FragColor") != std::string::npos && es.find(" in vec2") == std::string::npos);
    // OpenGL 2.1 (the Windows Vista/7 build): GLSL 1.20, which has no precision qualifiers.
    const std::string gl21 = translateShader(
        "#pragma header\nprecision mediump float;\nuniform highp float t;\n"
        "void main() { gl_FragColor = texture2D(bitmap, openfl_TextureCoordv) * t; }\n",
        Glsl::Legacy120);
    PCHECK(gl21.rfind("#version 120", 0) == 0);
    PCHECK(gl21.find("precision mediump float;") == std::string::npos && gl21.find("#define highp") != std::string::npos);
    PCHECK(gl21.find("varying vec2 fragTexCoord;") != std::string::npos && gl21.find("#define gh_FragColor gl_FragColor") != std::string::npos);
    PCHECK(gl21.find("gh_FragColor = gh_texBitmap( openfl_TextureCoordv) * t") != std::string::npos);
    PCHECK(gl21.find("out vec4") == std::string::npos && gl21.find("textureLod") == std::string::npos);
    // GL_EXT_gpu_shader4 where the card has it (uint and bit operations on OpenGL 2.1).
    PCHECK(gl21.find("#extension GL_EXT_gpu_shader4 : enable") != std::string::npos &&
           gl21.find("#define uint unsigned int") != std::string::npos);
    // inverse() (GLSL 1.40) for GLSL 1.20 and ES 1.0, unless the shader has its own.
    const char* inv = "#pragma header\nvoid main() { mat3 m = mat3(2.0); gl_FragColor = vec4(inverse(m)[0], 1.0); }\n";
    PCHECK(translateShader(inv, Glsl::Legacy120).find("mat3 inverse(mat3 m)") != std::string::npos);
    PCHECK(translateShader(inv, Glsl::Es100).find("mat4 inverse(mat4 m)") != std::string::npos);
    PCHECK(translateShader(inv, Glsl::Core330).find("mat3 inverse(mat3 m)") == std::string::npos);  // a built-in there
    const std::string ownInv = translateShader(
        "#pragma header\nmat2 inverse(mat2 m) { return m; }\nvoid main() { gl_FragColor = vec4(inverse(mat2(1.0))[0], 0.0, 1.0); }\n",
        Glsl::Legacy120);
    PCHECK(ownInv.find("mat3 inverse(mat3 m)") == std::string::npos);
    // Phones (issue #261): sin and cos with the argument's turn taken in full
    // precision first, as computers' GPUs do (a hash's fract(sin(n) *
    // 43758.5453) with n in the millions), but in const declarations;
    // computers' as they are.
    {
        const char* hashy =
            "#pragma header\nconst float K = sin(0.5) + cos (0.25);\nfloat hash(float n) { return fract(sin(n) * 43758.5453); }\n"
            "void main() { vec2 w = cos(openfl_TextureCoordv * 1000.0); float asinx = asin(0.5); const vec2 C = vec2(cos(1.0));\n"
            "  gl_FragColor = vec4(hash(openfl_TextureCoordv.x * 3.0e6), w, K + asinx + C.x + sin (iTime)); }\n";
        for (Glsl t : {Glsl::Es100, Glsl::Es300}) {
            const std::string s = translateShader(hashy, t);
            PCHECK(s.find("float gh_sinTurn(float x) { return sin(fract(x * 0.15915494) * 6.2831853); }") != std::string::npos);
            PCHECK(s.find("vec2 gh_cosTurn(vec2 x) { return cos(fract(x * 0.15915494) * 6.2831853); }") != std::string::npos);
            PCHECK(s.find("return fract(gh_sinTurn(n) * 43758.5453)") != std::string::npos);
            PCHECK(s.find("vec2 w = gh_cosTurn(openfl_TextureCoordv * 1000.0)") != std::string::npos);
            PCHECK(s.find("gh_sinTurn (iTime)") != std::string::npos);
            PCHECK(s.find("const float K = sin(0.5) + cos (0.25);") != std::string::npos);
            PCHECK(s.find("const vec2 C = vec2(cos(1.0));") != std::string::npos && s.find("asin(0.5)") != std::string::npos);
        }
        const std::string desk = translateShader(hashy, Glsl::Core330);
        PCHECK(desk.find("gh_sinTurn") == std::string::npos && desk.find("return fract(sin(n) * 43758.5453)") != std::string::npos);
        // Left out on demand (a macro with sin in a const's value does not
        // compile with it: the engine then tries without).
        PCHECK(translateShader(hashy, Glsl::Es300, nullptr, true, false).find("gh_sinTurn") == std::string::npos);
        // A shader with a sin of its own keeps it.
        const std::string own = translateShader(
            "#pragma header\nfloat sin(float x) { return x; }\nvoid main() { gl_FragColor = vec4(sin(1.0)); }\n", Glsl::Es300);
        PCHECK(own.find("gh_sinTurn") == std::string::npos);
    }
    // GLSL ES 1.0 (Android): uniforms lose their initial values to the game,
    // globals set from non-constants get their values in main().
    std::vector<UniformDefault> defs;
    const std::string esInit = translateShader(
        "#pragma header\nuniform float uSpeed = 2;\nuniform float uAmp = 0.1 / 3;\nuniform vec2 uDir = vec2(1.0, -0.5);\n"
        "uniform bool uOn = true;\nvec2 uv = openfl_TextureCoordv.xy;\nconst float k = 2.0;\n"
        "void main()\n{\n    gl_FragColor = texture2D(bitmap, uv) * uSpeed * uAmp * k;\n}\n",
        Glsl::Es100, &defs);
    PCHECK(esInit.find("uniform float uSpeed;") != std::string::npos && esInit.find("uniform vec2 uDir;") != std::string::npos);
    PCHECK(esInit.find("uSpeed =") == std::string::npos && esInit.find("const float k = 2.0;") != std::string::npos);
    PCHECK(esInit.find("vec2 uv;") != std::string::npos && esInit.find("{\nuv = openfl_TextureCoordv.xy;") != std::string::npos);
    PCHECK(esInit.find("#extension GL_OES_standard_derivatives : enable") != std::string::npos);
    PCHECK(defs.size() == 4 && defs[0].name == "uSpeed" && defs[0].values == std::vector<float>{2.0f} && !defs[0].isInt);
    PCHECK(defs.size() == 4 && pnear(defs[1].values[0], 0.1f / 3.0f) && defs[2].values == std::vector<float>({1.0f, -0.5f}));
    PCHECK(defs.size() == 4 && defs[3].isInt && defs[3].values == std::vector<float>{1.0f});
    // Desktop GLSL keeps them as they are.
    std::vector<UniformDefault> none;
    const std::string coreInit = translateShader("#pragma header\nuniform float uSpeed = 2;\nvoid main() { gl_FragColor = vec4(uSpeed); }\n",
                                                 Glsl::Core330, &none);
    PCHECK(coreInit.find("uniform float uSpeed = 2;") != std::string::npos && none.empty());
    // texture2D with a bias, texture() used as a call, Shadertoy's main and names.
    const std::string st = translateShader(
        "#pragma header\nvoid main(out vec4 fragColor, in vec2 fragCoord) {\n"
        "  vec2 uv = fragCoord / iResolution.xy;\n"
        "  fragColor = texture(bitmap, uv) + texture2D(bitmap, uv, 0.5) * iTime;\n}\n");
    PCHECK(st.find("void gh_mainImage(out vec4 fragColor") != std::string::npos);
    PCHECK(st.find("gh_mainImage(gh_color, openfl_TextureCoordv * openfl_TextureSize)") != std::string::npos);
    PCHECK(st.find("gh_FragColor = gh_color;") != std::string::npos);
    PCHECK(st.find("gh_texBitmap( uv)") != std::string::npos && st.find("gh_texBitmap( uv, 0.5)") != std::string::npos);
    PCHECK(st.find("#define iResolution vec3(openfl_TextureSize, 0.0)") != std::string::npos);
    PCHECK(st.find("uniform float iTime;") != std::string::npos);
    PCHECK(st.find("vec4 gh_texBitmap(vec2 uv, float bias)") != std::string::npos);
    // A shader naming its own `texture` keeps it as a name.
    const std::string own = translateShader("#define texture flixel_texture2D\nvoid main() { gl_FragColor = texture(bitmap, openfl_TextureCoordv); }\n");
    PCHECK(own.find("#define gh_userTexture flixel_texture2D") != std::string::npos);

    // Issues #60/#72: GLSL ES does not turn ints into floats as desktop GLSL
    // does, so phones failed shaders PCs ran. The conversions are written out.
    PCHECK(explicitConversions("void main() { float a = 1; vec2 uv = openfl_TextureCoordv * 2; gl_FragColor = vec4(a); }\n", false) ==
           "void main() { float a = 1.0; vec2 uv = openfl_TextureCoordv * 2.0; gl_FragColor = vec4(a); }\n");
    PCHECK(explicitConversions("void main() { int i = 3; float x = 2.0; float y = x * i; gl_FragColor = vec4(y); }\n", false)
               .find("float y = x * float(i);") != std::string::npos);
    PCHECK(explicitConversions("#define N 10\nvoid main() { float x = 0.5 * N; gl_FragColor = vec4(x); }\n", false)
               .find("0.5 * float(N)") != std::string::npos);
    PCHECK(explicitConversions("float f(float v) { return v * 2; }\nvoid main() { gl_FragColor = vec4(f(1)); }\n", false) ==
           "float f(float v) { return v * 2.0; }\nvoid main() { gl_FragColor = vec4(f(1.0)); }\n");
    // Built-ins: sin and max on a float get floats, int min stays int,
    // constructors already convert.
    PCHECK(explicitConversions("void main() { vec3 c = vec3(1, 0, 0); float s = sin(1); float m = max(0.5, 1); int k = min(2, 3); "
                               "gl_FragColor = vec4(c * s * m, k); }\n",
                               false) == "void main() { vec3 c = vec3(1, 0, 0); float s = sin(1.0); float m = max(0.5, 1.0); int k = min(2, 3); "
                                         "gl_FragColor = vec4(c * s * m, k); }\n");
    PCHECK(explicitConversions("void main() { float a[3] = float[3](1, 2, 3); float x = 0.0; x += 1; if (x > 0) x = 2; "
                               "for (int i = 0; i < 3; i++) x /= 2; gl_FragColor = vec4(a[0] + x); }\n",
                               false) == "void main() { float a[3] = float[3](1.0, 2.0, 3.0); float x = 0.0; x += 1.0; if (x > 0.0) x = 2.0; "
                                         "for (int i = 0; i < 3; i++) x /= 2.0; gl_FragColor = vec4(a[0] + x); }\n");
    // GLSL ES 1.0 has no "f" suffix; 3.00 keeps it.
    PCHECK(explicitConversions("void main() { float x = 1.0f; gl_FragColor = vec4(x); }\n", true).find("float x = 1.0;") != std::string::npos);
    PCHECK(explicitConversions("void main() { float x = 1.0f; gl_FragColor = vec4(x); }\n", false).find("float x = 1.0f;") != std::string::npos);
    // What it cannot read (an unknown type, a syntax error) comes back as it was.
    const char* unknown = "void main() { Foo f; f.a = 1; gl_FragColor = vec4(f.a); }\n";
    const char* broken = "void main() { float x = ; }\n";
    PCHECK(explicitConversions(unknown, false) == unknown && explicitConversions(broken, true) == broken);
    // GLSL ES 3.00 (phones with OpenGL ES 3): texture(), uint and bit operations.
    const std::string es3 = translateShader("#pragma header\nvoid main() { float k = 2; gl_FragColor = texture2D(bitmap, openfl_TextureCoordv) * k; }\n",
                                            Glsl::Es300);
    PCHECK(es3.rfind("#version 300 es", 0) == 0 && es3.find("out vec4 gh_FragColor;") != std::string::npos);
    PCHECK(es3.find("in vec2 fragTexCoord;") != std::string::npos && es3.find("varying") == std::string::npos);
    PCHECK(es3.find("float k = 2.0;") != std::string::npos && es3.find("mat4 inverse(mat4 m)") == std::string::npos);
    PCHECK(translateShader("#pragma header\nvoid main() { float k = 2; gl_FragColor = vec4(k); }\n", Glsl::Es300, nullptr, false)
               .find("float k = 2;") != std::string::npos);
    // Desktop GLSL converts by itself: nothing written there.
    PCHECK(translateShader("#pragma header\nvoid main() { float k = 2; gl_FragColor = vec4(k); }\n", Glsl::Core330).find("float k = 2;") !=
           std::string::npos);

    // Lua with an `end` too many, or too few.
    lua_State* L = luaL_newstate();
    int fixes = 0;
    std::string fixed = repairLuaEnds(L, "function f()\n  if x then\n  end\nend\nend\n", "@extra", &fixes);
    PCHECK(fixes == 1 && luaL_loadbufferx(L, fixed.data(), fixed.size(), "x", "t") == LUA_OK);
    lua_settop(L, 0);
    fixed = repairLuaEnds(L, "function f()\n  if x then\n    y = 1\n", "@missing", &fixes);
    PCHECK(fixes == 2 && luaL_loadbufferx(L, fixed.data(), fixed.size(), "x", "t") == LUA_OK);
    lua_settop(L, 0);
    fixed = repairLuaEnds(L, "x = 'broken\n", "@other", &fixes);
    PCHECK(fixes == 0 && fixed == "x = 'broken\n");
    // UTF-8 letters in names, as Psych's LuaJIT reads them.
    const char* utf = "\xC3\xA4niName = 1";
    PCHECK(luaL_loadbufferx(L, utf, std::strlen(utf), "utf", "t") == LUA_OK);
    lua_close(L);
}

// Issues #170, #172 and #175 (JS Bambi Fansong Charts). Anti-Tolerant works
// its zoom decay out of JS Engine's camBopInterval on every step: a nil there
// threw, and the intro's black cover stayed. Stillborn Dawn puts its ember
// glow at index 3 before adding it, just in front of the opponent (behind
// BF), where its script means it: added on top of the black silhouette
// (with its colour shader, the blend mode kept), it glows inside it.
void testIssue170And172JsEngine() {
    scene::Scene sc;
    sc.keys = 4;
    sc.strums.resize(8);
    sc.bf = std::make_shared<scene::Character>();
    sc.bf->kind = scene::Kind::Character;
    sc.bf->name = "bf";
    sc.dad = std::make_shared<scene::Character>();
    sc.dad->kind = scene::Kind::Character;
    sc.dad->name = "dad";
    sc.gfMarker = std::make_shared<scene::Sprite>();
    sc.gfMarker->kind = scene::Kind::Marker;
    sc.hudMarker = std::make_shared<scene::Sprite>();
    sc.hudMarker->kind = scene::Kind::Marker;
    sc.order = {sc.gfMarker, sc.dad, sc.bf, sc.hudMarker};  // lastember hides gf
    StubGame game;
    ScriptHost host(sc, game);
    host.loadBudget = 0.5;
    host.callBudget = 0.5;
    PCHECK(host.loadString("lastember.lua", R"LUA(
        function onCreate()
            makeLuaSprite('whitebg', '', 0, 0)
            makeGraphic('whitebg', 3840, 2160, 'ffffff')
            addLuaSprite('whitebg', false)
            makeLuaSprite('1', '', -800, -200)
            setObjectOrder('1', 3, false)
            addLuaSprite('1', false)
        end
        function onStepHit()
            setProperty('camZoomingDecay', 4 / getProperty('camBopInterval'))
        end
        function bop()
            setProperty('camBopInterval', 2)
            setProperty('camBopIntensity', 1.5)
            return getProperty('camBopInterval') .. ',' .. getProperty('camZoomingMult')
        end)LUA"));
    PCHECK(sc.indexOf("whitebg") == 0 && sc.indexOf("gfGroup") == 1 && sc.indexOf("dadGroup") == 2 && sc.indexOf("1") == 3 &&
           sc.indexOf("boyfriendGroup") == 4);
    host.call("onStepHit");
    PCHECK(pnear(sc.camZoomingDecay, 1));
    PCHECK(host.call("bop") == "2,1.5" && pnear(sc.camBopInterval, 2) && pnear(sc.camZoomingMult, 1.5));
    host.call("onStepHit");
    PCHECK(pnear(sc.camZoomingDecay, 2));
    for (const std::string& e : host.errors) std::printf("  %s\n", e.c_str());
    PCHECK(host.errors.empty());
}

// Psych keeps gf inside gfGroup: one member index for both, in the Lua
// order functions and in game.members; gfGroup moves with gf.
void testGfGroupMemberIndices() {
    scene::Scene sc;
    sc.keys = 4;
    sc.strums.resize(8);
    auto chr = [](const char* n) {
        auto c = std::make_shared<scene::Character>();
        c->kind = scene::Kind::Character;
        c->name = n;
        return c;
    };
    sc.bf = chr("bf");
    sc.dad = chr("dad");
    sc.gf = chr("gf");
    sc.gfMarker = std::make_shared<scene::Sprite>();
    sc.gfMarker->kind = scene::Kind::Marker;
    auto stageBg = std::make_shared<scene::Sprite>();
    stageBg->tag = "stageBg";
    sc.objects["stageBg"] = stageBg;
    sc.order = {stageBg, sc.gfMarker, sc.gf, sc.dad, sc.bf};
    PCHECK(sc.memberCount() == 4 && sc.indexOf("gfGroup") == 1 && sc.indexOf("gf") == 1);
    PCHECK(sc.indexOf("dadGroup") == 2 && sc.indexOf("boyfriend") == 3);
    StubGame game;
    ScriptHost host(sc, game);
    host.loadBudget = 0.5;
    host.callBudget = 0.5;
    PCHECK(host.loadString("order.lua", R"LUA(
        function onCreate()
            makeLuaSprite('x', '', 0, 0)
            setObjectOrder('x', 2)
            addLuaSprite('x', false)
        end
        function members()
            return runHaxeCode('return game.members.length + "," + game.members.indexOf(game.dadGroup);')
        end
        function moveGf()
            setObjectOrder('gfGroup', 10)
            return getObjectOrder('gfGroup') .. ',' .. getObjectOrder('x')
        end)LUA"));
    // Just past gfGroup: in front of gf, behind dad.
    PCHECK(sc.order.size() == 6 && sc.order[3] == sc.objects["x"] && sc.indexOf("x") == 2 && sc.indexOf("dad") == 3);
    PCHECK(host.call("members") == "5,3");
    PCHECK(host.call("moveGf") == "4,1");
    PCHECK(sc.order.back() == sc.gf && sc.order[sc.order.size() - 2] == sc.gfMarker);
    for (const std::string& e : host.errors) std::printf("  %s\n", e.c_str());
    PCHECK(host.errors.empty());
}

// Issue #49: D&B's Colored_Apple event draws the characters in one flat
// colour by tweening their colorTransform from HScript, and End of the
// World's white background goes behind them by setObjectOrder before
// addLuaSprite(tag, true), which in Psych does not move it again.
void testIssue49ColorEvents() {
    scene::Scene sc;
    sc.keys = 4;
    sc.strums.resize(8);
    sc.bf = std::make_shared<scene::Character>();
    sc.bf->kind = scene::Kind::Character;
    sc.bf->name = "bf";
    sc.dad = std::make_shared<scene::Character>();
    sc.dad->kind = scene::Kind::Character;
    sc.dad->name = "dad";
    sc.gfMarker = std::make_shared<scene::Sprite>();
    sc.gfMarker->kind = scene::Kind::Marker;
    auto stageBg = std::make_shared<scene::Sprite>();
    stageBg->tag = "stageBg";
    sc.objects["stageBg"] = stageBg;
    sc.order = {stageBg, sc.gfMarker, sc.dad, sc.bf};
    StubGame game;
    ScriptHost host(sc, game);
    host.loadBudget = 0.5;
    host.callBudget = 0.5;
    PCHECK(host.loadString("colors.lua", R"LUA(
        function onCreate()
            makeLuaSprite('whiteBG', '', 0, 0)
            makeGraphic('whiteBG', screenWidth, screenHeight, 'FFFFFF')
            setObjectOrder('whiteBG', 1)
            addLuaSprite('whiteBG', true)
            makeLuaSprite('front', '', 0, 0)
            addLuaSprite('front', true)
            addLuaSprite('front', false)
            setProperty('dad.color', '000000')
            runHaxeCode([[
                FlxTween.tween(game.boyfriend.colorTransform, { redOffset: 49, greenOffset: 176, blueOffset: 255, redMultiplier: 0, greenMultiplier: 0, blueMultiplier: 0 }, 1);
            ]])
        end
        function readBack()
            return string.format('%d,%d', getProperty('boyfriend.colorTransform.blueOffset'), getProperty('boyfriend.colorTransform.greenMultiplier'))
        end)LUA"));
    for (const std::string& e : host.errors) std::printf("  %s\n", e.c_str());
    PCHECK(host.errors.empty());
    // The white background stays where setObjectOrder put it: behind the characters.
    PCHECK(sc.indexOf("whiteBG") == 1 && sc.indexOf("whiteBG") < sc.indexOf("dad"));
    PCHECK(sc.indexOf("front") == int(sc.order.size()) - 1);  // added again behind: not moved, as FlxGroup.insert does
    PCHECK(sc.dad->color == 0 && !sc.dad->colorTransformed());  // a black silhouette: the tint does it
    for (int i = 0; i < 12; ++i) {
        sc.update(0.1, 100, false);
        host.dispatchCompletions();
    }
    scene::Character& bf = *sc.bf;
    PCHECK(bf.colorTransformed() && pnear(bf.ctOff[0], 49) && pnear(bf.ctOff[1], 176) && pnear(bf.ctOff[2], 255));
    PCHECK(pnear(bf.ctMultiplier(0), 0) && pnear(bf.ctMultiplier(1), 0) && pnear(bf.ctMultiplier(2), 0));
    PCHECK(host.call("readBack") == "255,0");
    // And back to none: the event's second half.
    hx::Interp ip(sc, game, &host, host.hxShared);
    hx::Value r;
    std::string err;
    PCHECK(ip.run("FlxTween.tween(game.boyfriend.colorTransform, {redOffset: 0, greenOffset: 0, blueOffset: 0, redMultiplier: 1, "
                  "greenMultiplier: 1, blueMultiplier: 1}, 0.5);",
                  "back", r, err));
    for (int i = 0; i < 8; ++i) sc.update(0.1, 100, false);
    PCHECK(!bf.colorTransformed());
    // setColorTransform: multipliers within 0..1 go into color and alpha, the offsets stay.
    PCHECK(ip.run("game.dad.setColorTransform(0, 0, 0, 0.5, 255, 255, 255, 0);", "set", r, err));
    PCHECK(sc.dad->color == 0 && pnear(sc.dad->alpha, 0.5f) && pnear(sc.dad->ctOff[0], 255) && sc.dad->colorTransformed());
    // A script setting color takes the multipliers back, as FlxSprite.color does.
    bf.setCtMultiplier(0, 0.25f);
    PCHECK(bf.ctOwn && pnear(bf.ctMultiplier(0), 0.25f));
    PCHECK(bf.set("color", scene::Value(double(0xFF8000))) && !bf.ctOwn && pnear(bf.ctMultiplier(1), 128.0f / 255.0f));
    if (!err.empty()) std::printf("  %s\n", err.c_str());
}

void testHScript() {
    scene::Scene sc;
    sc.keys = 4;
    sc.strums.resize(8);
    sc.bf = std::make_shared<scene::Character>();
    sc.bf->kind = scene::Kind::Character;
    sc.bf->name = "bf";
    sc.gfMarker = std::make_shared<scene::Sprite>();
    sc.gfMarker->kind = scene::Kind::Marker;
    sc.order = {sc.gfMarker, sc.bf};
    StubGame game;
    ScriptHost host(sc, game);
    host.callBudget = 0.5;
    host.loadBudget = 0.5;

    // Language: closures, interpolation, loops, switch, maps, arrow functions, try/catch.
    hx::Interp ip(sc, game, &host, host.hxShared);
    hx::Value r;
    std::string err;
    PCHECK(ip.run(R"HX(
        var total = 0;
        for (i in 0...5) total += i;
        var arr = [3, 1, 2];
        arr.sort((a, b) -> a - b);
        var m = ["a" => 1, "b" => 2];
        var sum = 0;
        for (k => v in m) sum += v;
        function fib(n:Int):Int { return n < 2 ? n : fib(n - 1) + fib(n - 2); }
        var counter = function() { var c = 0; return function() { return ++c; }; }();
        counter(); counter();
        var kind = switch (total) { case 10: 'ten'; default: 'other'; };
        var caught = '';
        try { throw 'boom'; } catch (e:Dynamic) { caught = e; }
        var obj = {name: 'bf', hp: 2};
        obj.hp -= 0.5;
        var s = 'total=$total arr=${arr.join(",")} sum=$sum fib=${fib(10)} c=${counter()} $kind $caught ${obj.hp}';
        s;
    )HX", "lang", r, err));
    if (!err.empty()) std::printf("  %s\n", err.c_str());
    PCHECK(r.str() == "total=10 arr=1,2,3 sum=3 fib=55 c=3 ten boom 1.5");
    PCHECK(!ip.run("var x = ;", "bad", r, err) && err.find("line 1") != std::string::npos);
    err.clear();
    PCHECK(!ip.run("while (true) {}", "loop", r, err) && err.find("too long") != std::string::npos);

    // Lua -> runHaxeCode -> scene, shaders on cameras, tweens with callbacks, setVar.
    PCHECK(host.loadString("hx.lua", R"LUA(
        function onCreate()
            makeLuaSprite('bg', '', 0, 0)
            makeGraphic('bg', 10, 10, 'FFFFFF')
            addLuaSprite('bg', false)
            local x = runHaxeCode([[
                var bg = game.getLuaObject('bg');
                bg.x = 50;
                bg.scale.set(2, 3);
                var s = new FlxRuntimeShader('#pragma header
void main() { gl_FragColor = flixel_texture2D(bitmap, openfl_TextureCoordv); }');
                s.setFloat('amount', 0.5);
                game.camGame.setFilters([new ShaderFilter(s)]);
                var spr = new FlxSprite(5, 6);
                spr.makeGraphic(4, 4, FlxColor.RED);
                add(spr);
                setVar('fromHaxe', 42);
                FlxTween.tween(bg, {y: 100}, 0.5, {ease: FlxEase.quadOut, onComplete: function(t) { setVar('tweenDone', true); }});
                new FlxTimer().start(0.2, function(t) { game.boyfriend.x = 777; });
                createCallback('haxeDouble', function(n) { return n * 2; });
                function later(a, b) { return a + b; }
                return bg.x + bg.scale.y;
            ]])
            debugPrint('x=' .. x)
            debugPrint('fn=' .. runHaxeFunction('later', {20, 22}))
            debugPrint('cb=' .. haxeDouble(21))
            debugPrint('var=' .. getVar('fromHaxe'))
        end)LUA"));
    for (const std::string& e : host.errors) std::printf("  %s\n", e.c_str());
    PCHECK(host.errors.empty());
    PCHECK(game.prints.size() >= 4);
    if (game.prints.size() >= 4) {
        PCHECK(game.prints[0] == "x=53");
        PCHECK(game.prints[1] == "fn=42");
        PCHECK(game.prints[2] == "cb=42");
        PCHECK(game.prints[3] == "var=42");
    }
    PCHECK(pnear(sc.objects["bg"]->scaleX, 2) && pnear(sc.objects["bg"]->scaleY, 3));
    PCHECK(sc.camGame.filters.size() == 1 && pnear(sc.camGame.filters[0]->floats["amount"][0], 0.5));
    PCHECK(sc.order.back()->graphic && sc.order.back()->graphic->solid && pnear(sc.order.back()->x, 5));
    for (int i = 0; i < 8; ++i) {
        host.call("onUpdate", {scene::Value(0.1)});
        sc.update(0.1, 100, false);
        host.dispatchCompletions();
    }
    PCHECK(pnear(sc.objects["bg"]->y, 100) && scene::toBool(sc.vars["tweenDone"]) && pnear(sc.bf->x, 777));

    // Change Scrolltype's setOnLuas (issue #104): a Lua table set on a
    // variable HScript made, read back there by index and sent to every Lua
    // script; tables kept by setVar and read by getVar and getProperty.
    game.prints.clear();
    PCHECK(host.loadString("other.lua", "function report() debugPrint('vs=' .. tostring(VertScroll)) end"));
    PCHECK(host.loadString("scroll.lua", R"LUA(
        function shareVar(name, value)
            runHaxeCode('setVar("holder", null);')
            setProperty('holder', {name, value})
            runHaxeCode("game.setOnLuas(getVar('holder')[0], getVar('holder')[1]);")
            setProperty('holder', nil)
        end
        function onCreate()
            shareVar('VertScroll', true)
            setVar('tbl', {1, 2, 3})
            local t = getVar('tbl')
            debugPrint('tbl=' .. #t .. ',' .. t[3] .. ' prop=' .. #getProperty('tbl') .. ' hx=' .. runHaxeCode("return getVar('tbl')[1];"))
            setVar('num', 5)
            runHaxeCode("setVar('num', getVar('num') + 1);")
            setVar('num', getVar('num') * 10)
            debugPrint('num=' .. runHaxeCode("return getVar('num');") .. ' holder=' .. tostring(getVar('holder')))
        end)LUA"));
    host.call("report");
    for (const std::string& e : host.errors) std::printf("  %s\n", e.c_str());
    PCHECK(host.errors.empty());
    PCHECK(game.prints.size() == 3);
    if (game.prints.size() == 3) {
        PCHECK(game.prints[0] == "tbl=3,3 prop=3 hx=2");
        PCHECK(game.prints[1] == "num=60 holder=nil");
        PCHECK(game.prints[2] == "vs=true");
    }

    // .hx script files with Psych callbacks; Function_Stop works like in Lua.
    PCHECK(host.loadHx("scripts/test.hx", R"HX(
        import flixel.FlxG;
        var hits:Array<Int> = [];
        function onCreate() { setVar('hxCreated', true); }
        function goodNoteHit(note) { hits.push(note.noteData); setVar('lastHit', note.noteData + (note.mustPress ? 10 : 0)); }
        function onStartCountdown() { return Function_Stop; }
    )HX"));
    PCHECK(scene::toBool(sc.vars["hxCreated"]));
    host.call("goodNoteHit", {scene::Value(7.0), scene::Value(2.0), scene::Value(std::string()), scene::Value(false)});
    PCHECK(pnear(scene::toNum(sc.vars["lastHit"]), 12));
    PCHECK(host.call("onStartCountdown") == ScriptHost::kStop);
    PCHECK(host.errors.empty());

    // JS Engine mods: camera lists and live filter lists, extra characters,
    // video players, openfl paths, parentLua (Psych 0.7), CoolUtil.
    game.scene = &sc;
    game.prints.clear();
    sc.camGame.filters.clear();
    PCHECK(host.loadString("jsengine.lua", R"LUA(
        function onCreatePost()
            debugPrint(runHaxeCode([[
                for (cam in FlxG.cameras.list) cam.setFilters([]);
                FlxG.cameras.cameraAdded.add(function(c) {});
                var s = new FlxRuntimeShader('#pragma header
void main() { gl_FragColor = flixel_texture2D(bitmap, openfl_TextureCoordv); }');
                game.camGame._filters.push(new ShaderFilter(s));
                var n = 0;
                for (f in game.camGame._filters) if (f.shader == s) n++;
                var ghost = new Character(100, 200, 'pico', false);
                game.add(ghost);
                ghost.alpha = 0.5;
                var video = new MP4Handler();
                video.finishCallback = function() { setVar('videoDone', true); };
                video.playVideo(Paths.video('intro'));
                openfl.Lib.application.window.title = 'Spam';
                var nums = CoolUtil.numberArray(3, 0);
                return FlxG.cameras.list.length + ' ' + n + ' ' + ghost.x + ' ' + nums.length + ' ' +
                       (parentLua.scriptName != null) + ' ' + openfl.Lib.application.window.title;
            ]]))
            addChromaticAbberationEffect('camHUD', 0.01)
            addWiggleEffect('game', 'flag', 1, 2, 0.05)
            addVCREffect('dad')
            clearEffects('v2')
            addGlitchEffect('hbl', 420, 420)  -- issue #131: a name that is nothing gets no effect
        end)LUA"));
    host.call("onCreatePost");
    for (const std::string& e : host.errors) std::printf("  %s\n", e.c_str());
    PCHECK(host.errors.empty());
    PCHECK(!game.prints.empty() && game.prints[0] == "3 1 100 3 true Spam");
    PCHECK(sc.objects.count("__hxchar1") || std::any_of(sc.objects.begin(), sc.objects.end(), [](const auto& kv) {
               return kv.second->kind == scene::Kind::Character && pnear(kv.second->x, 100);
           }));
    PCHECK(sc.camHud.filters.size() == 1 && sc.camHud.filters[0]->name == "__fx_chromatic");
    PCHECK(sc.camGame.filters.empty());  // clearEffects with an unknown name clears it; 'hbl' went nowhere (#131)
    host.dispatchCompletions();
    PCHECK(scene::toBool(sc.vars["videoDone"]));  // no video player in tests: the callback still runs

    // Issue #104: JS Engine's and flixel's number functions, from runHaxeCode
    // and from Lua (callMethodFromClass), written as the options say; texts
    // scripts make are drawn with the delimiter, their own text left as it is.
    game.prints.clear();
    PCHECK(host.loadString("numbers.lua", R"LUA(
        function numbersTest()
            debugPrint(runHaxeCode([[
                return PlayState.formatNumber(1839929) + '|' + FlxStringUtil.formatMoney(1234.5) + '|' +
                       FlxStringUtil.formatMoney(1234.5, false) + '|' + CoolUtil.formatCompactNumber(1560000000000000) + '|' +
                       FlxStringUtil.formatTime(67.25, true);
            ]]))
            debugPrint(callMethodFromClass('PlayState', 'formatNumber', {2500000}))
            makeLuaText('counter', 'Notes: 1839929', 0, 10, 10)
            debugPrint(getTextString('counter'))
        end)LUA"));
    host.call("numbersTest");
    for (const std::string& e : host.errors) std::printf("  %s\n", e.c_str());
    PCHECK(host.errors.empty());
    PCHECK(game.prints.size() >= 3 && game.prints[0] == "1,839,929|1,234.50|1,234|1.56 quadrillion|1:07.25" &&
           game.prints[1] == "2,500,000" && game.prints[2] == "Notes: 1839929");
    PCHECK(sc.objects.count("counter") && sc.objects["counter"]->text.fromScript);
}

void testLuaExtras() {
    namespace fs = std::filesystem;
    const fs::path root = fs::temp_directory_path() / "gh_lua_extras";
    std::error_code ec;
    fs::remove_all(root, ec);
    fs::create_directories(root / "mod" / "data", ec);
    std::ofstream(root / "mod" / "data" / "settings.json")
        << R"([{"name": "Flashy", "save": "flashy", "type": "bool", "value": true}, {"name": "Speed", "save": "spd", "type": "float", "value": 1.5}])";
    for (int run = 0; run < 2; ++run) {
        scene::Scene sc;
        sc.files.setRoots({(root / "mod").string() + "/"});
        sc.keys = 4;
        sc.strums.resize(8);
        StubGame game;
        game.saveRoot = (root / "saves").string() + "/";
        ScriptHost host(sc, game);
        PCHECK(host.loadString("extras.lua", R"LUA(
            function onCreate()
                initSaveData('progress', 'mymod/')
                local n = getDataFromSave('progress', 'plays', 0)
                setDataFromSave('progress', 'plays', n + 1)
                setDataFromSave('progress', 'name', 'bf "the" kid')
                flushSaveData('progress')
                debugPrint('plays=' .. getDataFromSave('progress', 'plays') .. ' ' .. getDataFromSave('progress', 'name'))
                makeLuaSprite('a', '', 0, 0); makeGraphic('a', 100, 100, 'FFFFFF')
                makeLuaSprite('b', '', 50, 50); makeGraphic('b', 100, 100, 'FFFFFF')
                makeLuaSprite('c', '', 500, 0); makeGraphic('c', 10, 10, 'FFFFFF')
                debugPrint(tostring(objectsOverlap('a', 'b')) .. ' ' .. tostring(objectsOverlap('a', 'c')))
                debugPrint(tostring(getModSetting('flashy')) .. ' ' .. getModSetting('spd'))
                callMethod('camGame.flash', {'FF0000', 0.5})
                debugPrint(callMethodFromClass('flixel.math.FlxMath', 'lerp', {0, 10, 0.25}))
                removeFromGroup('playerStrums', 1)
                setOnHScript('fromLua', 7)
                debugPrint(runHaxeCode('return fromLua * 6;'))
            end)LUA"));
        for (const std::string& e : host.errors) std::printf("  %s\n", e.c_str());
        PCHECK(host.errors.empty());
        PCHECK(game.prints.size() >= 5);
        if (game.prints.size() >= 5) {
            PCHECK(game.prints[0] == (run == 0 ? "plays=1 bf \"the\" kid" : "plays=2 bf \"the\" kid"));
            PCHECK(game.prints[1] == "true false");
            PCHECK(game.prints[2] == "true 1.5");
            PCHECK(game.prints[3] == "2.5");
        }
        PCHECK(sc.camGame.flashTime > 0 && (sc.camGame.flashColor & 0xFFFFFF) == 0xFF0000);
        PCHECK(!sc.strums[5].visible);
    }
    PCHECK(fs::exists(root / "saves" / "mymod" / "progress.json"));
    fs::remove_all(root, ec);

    // Psych 0.4-0.7.3 keep Lua tweens and timers by tag, and nil and "" are
    // tags too: a new tween under one stops the last (Aguacate starts nil-tagged
    // tweens every frame; only the last of each frame ever runs, as in Psych).
    {
        scene::Scene sc;
        sc.keys = 4;
        sc.strums.resize(8);
        StubGame game;
        ScriptHost host(sc, game);
        PCHECK(host.loadString("tags.lua", R"LUA(
            function onCreate()
                makeLuaSprite('a', '', 0, 0); makeLuaSprite('b', '', 0, 0)
                doTweenX(nil, 'a', 100, 1)
                doTweenX(nil, 'b', 100, 1)
                doTweenY('', 'a', 50, 1)
                doTweenY('', 'b', 50, 1)
                doTweenAlpha('k', 'a', 0, 1)
                doTweenAngle(nil, 'nothing', 90, 1)
                noteTweenAlpha(missingGlobal, 2, 0.5, 1)
                runTimer(nil, 0.5)
                runTimer(nil, 0.2)
            end
            function onTweenCompleted(tag) debugPrint('tween ' .. tostring(tag)) end
            function onTimerCompleted(tag) debugPrint('timer ' .. tostring(tag)) end)LUA"));
        PCHECK(sc.tweens.size() == 3 && sc.timers.size() == 1);  // the missing target still stopped b's nil tween
        for (int i = 0; i < 12; ++i) {
            sc.update(0.1, 100, false);
            host.dispatchCompletions();
        }
        const scene::Sprite& a = *sc.objects["a"];
        const scene::Sprite& b = *sc.objects["b"];
        PCHECK(pnear(a.x, 0) && pnear(b.x, 0) && pnear(a.y, 0) && pnear(b.y, 50) && pnear(a.alpha, 0));
        PCHECK(pnear(sc.strums[2].alpha, 0.5));  // the last nil tween wins
        auto printed = [&](const char* line) { return std::find(game.prints.begin(), game.prints.end(), line) != game.prints.end(); };
        PCHECK(printed("tween nil") && printed("tween ") && printed("tween k") && printed("timer nil"));
        PCHECK(std::count(game.prints.begin(), game.prints.end(), std::string("timer nil")) == 1);
    }
}

void testZipInstall() {
    namespace fs = std::filesystem;
    const fs::path root = fs::temp_directory_path() / "gh_zip_test";
    std::error_code ec;
    fs::remove_all(root, ec);
    fs::create_directories(root / "mods", ec);
    auto makeZip = [&](const fs::path& out, const std::vector<std::pair<std::string, std::string>>& files) {
        mz_zip_archive z{};
        mz_zip_writer_init_heap(&z, 0, 0);
        for (const auto& f : files) mz_zip_writer_add_mem(&z, f.first.c_str(), f.second.data(), f.second.size(), MZ_DEFAULT_COMPRESSION);
        void* buf = nullptr;
        size_t size = 0;
        mz_zip_writer_finalize_heap_archive(&z, &buf, &size);
        std::ofstream(out, std::ios::binary).write(static_cast<const char*>(buf), std::streamsize(size));
        mz_free(buf);
        mz_zip_writer_end(&z);
    };
    makeZip(root / "mods" / "Cool Mod v2.zip", {{"Cool Mod/data/song/song.json", "{}"}, {"Cool Mod/pack.json", "{\"name\":1}"},
                                                {"Cool Mod/../evil.txt", "x"}});
    makeZip(root / "mods" / "loose.zip", {{"data/a/a.json", "{}"}, {"images/b.png", "png"}});
    std::string report;
    PCHECK(installModZips((root / "mods").string(), report) == 2);
    // 2.9.1: read inside the zips, kept in .installed/ (nothing unpacked).
    auto u8 = [](const fs::path& p) {
        const std::u8string s = p.u8string();
        return std::string(s.begin(), s.end());
    };
    PCHECK(vfs::isFile(u8(root / "mods" / "Cool Mod" / "data" / "song" / "song.json")));
    PCHECK(vfs::isFile(u8(root / "mods" / "loose" / "images" / "b.png")) && !fs::exists(root / "mods" / "loose" / "images"));
    PCHECK(!fs::exists(root / "evil.txt") && !fs::exists(root / "mods" / "evil.txt"));
    PCHECK(fs::exists(root / "mods" / ".installed" / "loose.zip") && !fs::exists(root / "mods" / "loose.zip"));
    PCHECK(report.find("skipped") != std::string::npos);

    // Mods that come as .7z (issue #104): turned into a zip of the same
    // files, then installed as one. Made with 7-Zip 25: LZMA2 (solid) and PPMd,
    // a name with accents in it.
    static const unsigned char kLzma2[] = {
        55,122,188,175,39,28,0,4,175,198,252,25,203,0,0,0,0,0,0,0,34,0,0,0,0,0,0,0,1,213,85,139,1,0,28,123,34,115,111,110,
        103,34,58,49,125,112,110,103,123,34,110,97,109,101,34,58,34,83,101,118,101,110,34,125,0,0,0,129,51,7,174,15,208,
        29,210,124,159,63,71,65,45,30,160,214,51,8,50,239,249,111,30,206,223,174,20,204,171,167,72,30,228,154,41,37,129,
        143,17,240,114,103,63,22,175,91,177,236,53,1,227,114,5,16,220,247,89,92,195,147,46,222,185,114,22,176,107,84,107,
        141,178,164,188,88,215,187,136,101,175,130,82,216,233,150,40,234,18,100,179,247,199,125,218,33,191,9,218,81,81,
        172,48,97,109,223,5,33,4,59,121,73,239,190,223,169,225,212,10,127,202,209,69,245,161,115,100,113,34,249,250,178,
        94,242,85,108,26,198,119,1,18,77,162,246,238,210,220,81,115,54,107,57,71,186,146,9,229,149,48,254,125,164,62,179,
        225,64,0,0,0,23,6,33,1,9,128,170,0,7,11,1,0,1,35,3,1,1,5,93,0,16,0,0,12,129,186,10,1,198,11,178,150,0,0};
    static const unsigned char kPpmd[] = {
        55,122,188,175,39,28,0,4,73,125,153,35,203,0,0,0,0,0,0,0,34,0,0,0,0,0,0,0,190,211,242,10,0,122,167,35,71,129,251,
        34,205,0,57,120,188,148,103,162,121,89,123,163,136,90,193,119,244,106,253,29,128,0,0,129,51,7,174,15,207,217,111,
        188,15,235,234,158,1,14,232,196,170,79,173,94,77,99,153,17,194,43,152,10,106,58,161,214,61,24,115,14,192,121,189,
        22,83,219,177,243,7,213,234,124,217,19,80,61,155,233,106,163,53,211,221,57,37,56,143,58,196,235,229,111,159,93,
        117,50,13,165,45,220,35,201,41,35,175,53,105,158,169,72,170,178,150,220,97,157,29,93,50,14,104,152,197,181,210,
        194,83,78,248,17,34,231,248,83,242,10,149,219,182,252,137,87,101,234,60,71,48,152,151,60,75,115,71,168,197,118,
        101,8,117,62,26,40,158,43,81,81,133,138,225,241,216,17,192,102,142,212,137,170,241,36,120,90,176,156,115,222,164,
        233,112,115,230,246,192,0,0,23,6,29,1,9,128,174,0,7,11,1,0,1,35,3,1,1,5,93,0,16,0,0,12,129,186,10,1,10,113,35,20,
        0,0};
    auto write7z = [&](const fs::path& out, const unsigned char* d, size_t n) {
        std::ofstream(out, std::ios::binary).write(reinterpret_cast<const char*>(d), std::streamsize(n));
    };
    write7z(root / "mods" / "seven.7z", kLzma2, sizeof kLzma2);
    write7z(root / "mods" / "ppmd.7z", kPpmd, sizeof kPpmd);
    write7z(root / "mods" / "cut.7z", kLzma2, sizeof kLzma2 - 40);
    report.clear();
    PCHECK(installModZips((root / "mods").string(), report) == 2);
    const fs::path song = root / "mods" / "Seven Mod" / "data" / fs::path(u8"can\u00e7\u00e3o") / fs::path(u8"can\u00e7\u00e3o.json");
    std::string songText;
    PCHECK(vfs::read(u8(song), songText) && songText == R"({"song":1})");
    PCHECK(vfs::isFile(u8(root / "mods" / "Seven Mod" / "images" / "b.png")) && vfs::isFile(u8(root / "mods" / "Seven Mod" / "pack.json")));
    PCHECK(fs::exists(root / "mods" / ".installed" / "seven.7z") && fs::exists(root / "mods" / ".installed" / "ppmd.7z"));
    PCHECK(fs::exists(root / "mods" / ".installed" / "seven.zip") && !fs::exists(root / "mods" / "seven.7z"));
    PCHECK(fs::exists(root / "mods" / "cut.7z") && !fs::exists(root / "mods" / "cut.zip") && !fs::exists(root / "mods" / "cut.zip.part"));
    PCHECK(report.find("cut.7z: failed") != std::string::npos);
    std::string err;
    PCHECK(!sevenZipToZip((root / "mods" / "nothing.7z").string(), (root / "mods" / "nothing.zip").string(), err) && !err.empty());
    vfs::setMounts({});
    fs::remove_all(root, ec);
}

// Psych's note splashes (issue #76): 0.7.3's .txt and 1.0's .json settings,
// the animations each rule set finds in an atlas, the skins' names, the
// colour swap 0.6.3 recolours with and the frame clock.
void testNoteSplashes() {
    SplashConfig t;
    PCHECK(!parseSplashTxt("", t) && !parseSplashTxt("\n  \n", t));
    PCHECK(parseSplashTxt("\xEF\xBB\xBFnote splash\r\n20 30\r\n\r\n-10 5\n3 4 extra\nx\n", t) && t.txt && !t.json &&
           t.anim == "note splash" && t.fpsMin == 20 && t.fpsMax == 30 && t.offsets.size() == 3 &&
           pnear(t.offsets[0].first, -10) && pnear(t.offsets[0].second, 5) && pnear(t.offsets[1].first, 3) &&
           pnear(t.offsets[2].first, 0) && pnear(t.offsets[2].second, 0));
    PCHECK(parseSplashTxt("splash\n", t) && t.anim == "splash" && t.fpsMin == 22 && t.fpsMax == 26 && t.offsets.empty());

    SplashConfig j;
    PCHECK(!parseSplashJson("[1, 2]", j) && !parseSplashJson("{", j));
    PCHECK(parseSplashJson(R"({"animations": {
        "purple1": {"prefix": "note splash purple 1", "noteData": 0, "indices": [], "offsets": [5, -3], "fps": [20, 30]},
        "blue1": {"prefix": "note splash blue 1", "noteData": 1, "offsets": [0, 0], "fps": [24, 24]},
        "purple2": {"prefix": "note splash purple 2", "noteData": 4, "fps": [26, 22]},
        "nothing": {"prefix": "", "noteData": 2}},
        "scale": 1.5, "allowRGB": false, "rgb": [null, {"r": 255, "g": -1, "b": 0}, null]})", j));
    PCHECK(j.json && !j.txt && pnear(j.scale, 1.5) && !j.allowRGB && j.anims.size() == 3 && !j.rgbSet[0] && j.rgbSet[1] &&
           !j.rgbSet[2] && j.rgb[1][0] == 255 && j.rgb[1][1] == -1 && j.rgb[1][2] == 0);
    PCHECK(parseSplashJson(R"({"scale": -2})", j) && pnear(j.scale, 1) && j.allowRGB && j.anims.empty());

    // An atlas with two variants for every direction and a third for purple only.
    std::vector<psych::AtlasFrame> frames;
    const char* colours[4] = {"purple", "blue", "green", "red"};
    for (int n = 1; n <= 3; ++n)
        for (int d = 0; d < 4; ++d) {
            if (n == 3 && d > 0) continue;
            for (int f = 0; f < 3; ++f) {
                psych::AtlasFrame fr;
                fr.name = std::string("note splash ") + colours[d] + " " + std::to_string(n) + "000" + std::to_string(f);
                fr.w = fr.h = 100;
                frames.push_back(fr);
            }
        }
    const SplashSkin none73 = buildSplashSkin(frames, SplashConfig{}, SplashRules::Psych073);
    bool ok = true;
    for (int d = 0; d < 4; ++d)
        ok = ok && none73.variants[d].size() == 2 && none73.variants[d][0].frames.size() == 3 &&
             pnear(none73.variants[d][1].offX, 10 - 58) && pnear(none73.variants[d][1].offY, 10 - 55);
    PCHECK(ok && !none73.empty());
    SplashConfig two;
    PCHECK(parseSplashTxt("note splash\n22 26\n1 2\n3 4\n", two));
    const SplashSkin txt73 = buildSplashSkin(frames, two, SplashRules::Psych073);
    PCHECK(txt73.variants[0].size() == 2 && pnear(txt73.variants[0][0].offX, 11) && pnear(txt73.variants[1][0].offX, 13) &&
           pnear(txt73.variants[1][0].offY, 14) && pnear(txt73.variants[2][0].offX, 11) && pnear(txt73.variants[0][1].offY, 12));
    SplashConfig bare;
    PCHECK(parseSplashTxt("note splash\n", bare));
    const SplashSkin bare73 = buildSplashSkin(frames, bare, SplashRules::Psych073);
    PCHECK(bare73.variants[3].size() == 2 && pnear(bare73.variants[3][0].offX, 10) && pnear(bare73.variants[3][0].offY, 10));
    const SplashSkin old63 = buildSplashSkin(frames, SplashConfig{}, SplashRules::Psych063);
    PCHECK(old63.variants[0].size() == 2 && old63.variants[3].size() == 2 && old63.variants[0][0].fpsMin == 22 &&
           old63.variants[0][0].fpsMax == 26 && pnear(old63.variants[0][0].offX, 10) && pnear(old63.variants[0][0].offY, 10));
    PCHECK(buildSplashSkin(frames, bare, SplashRules::Psych063).variants[0].size() == 2);
    SplashConfig other;
    PCHECK(parseSplashTxt("other splash\n", other) && buildSplashSkin(frames, other, SplashRules::Psych073).empty());
    PCHECK(parseSplashJson(R"({"animations": {
        "purple1": {"prefix": "note splash purple 1", "noteData": 0, "offsets": [5, -3], "fps": [20, 30]},
        "blue1": {"prefix": "note splash blue 1", "noteData": 1, "indices": [0, 2]},
        "purple2": {"prefix": "note splash purple 2", "noteData": 4, "fps": [26, 22]},
        "gone": {"prefix": "no such frames", "noteData": 3}}, "rgb": [null, null, {"r": 1, "g": 2, "b": 3}]})", j));
    const SplashSkin js = buildSplashSkin(frames, j, SplashRules::Psych073);
    // Pictures the size of a receptor with offsets of a few pixels: centred on
    // it only H-Slice's way (from its corner), so read so (issue #104).
    PCHECK(js.variants[0].size() == 2 && js.variants[1].size() == 1 && js.variants[2].empty() && js.variants[3].empty() &&
           pnear(js.variants[0][0].offX, 5 - 112 * 0.95f) && pnear(js.variants[0][0].offY, -3 - 112) && js.variants[0][0].fpsMin == 20 &&
           js.variants[0][0].fpsMax == 30 && js.variants[0][1].fpsMin == 26 && js.variants[0][1].fpsMax == 26 &&
           js.variants[1][0].frames.size() == 2 && js.rgbSet[2] && js.rgb[2][2] == 3 && !js.rgbSet[0]);
    {
        // H-Slice's .json offsets count from the receptor's corner (issue #104):
        // a skin they centre there is moved by them alone, said Psych 1.0's way;
        // Psych 1.0's own (its offsets centre it from its place) stay as they are.
        std::vector<psych::AtlasFrame> big(1);
        big[0].name = "big splash purple 10000";
        big[0].w = big[0].h = big[0].fw = big[0].fh = 300;
        SplashConfig hs, p1;
        PCHECK(parseSplashJson(R"({"animations": {"purple": {"prefix": "big splash purple", "noteData": 0, "offsets": [95, 105]}}})", hs));
        PCHECK(parseSplashJson(R"({"animations": {"purple": {"prefix": "big splash purple", "noteData": 0, "offsets": [-26, -20]}}})", p1));
        const SplashSkin a = buildSplashSkin(big, hs, SplashRules::Psych073), b = buildSplashSkin(big, p1, SplashRules::Psych073);
        PCHECK(a.variants[0].size() == 1 && pnear(a.variants[0][0].offX, 95 - 112 * 0.95f) && pnear(a.variants[0][0].offY, 105 - 112));
        PCHECK(b.variants[0].size() == 1 && pnear(b.variants[0][0].offX, 10 - 26) && pnear(b.variants[0][0].offY, 10 - 20));
    }

    PCHECK(isSplashTemplateKey("noteSplashes/noteSplashes") && isSplashTemplateKey("NOTESPLASHES/noteSplashes-electric") &&
           !isSplashTemplateKey("noteSplashes") && !isSplashTemplateKey("HURTnoteSplashes"));
    PCHECK(splashSkinPostfix("", false).empty() && splashSkinPostfix("Psych", true).empty() && splashSkinPostfix(" psych ", false).empty() &&
           splashSkinPostfix("Vanilla", false) == "-vanilla" && splashSkinPostfix("My Skin", false) == "-my_skin" &&
           splashSkinPostfix("My Skin", true) == "-my-skin" && splashSkinPostfix("  Diamond ", true) == "-diamond");

    // The skins a folder offers: its list first, then the pictures no line names.
    namespace fs = std::filesystem;
    const fs::path root = fs::temp_directory_path() / "gh_splash_skins";
    std::error_code ec;
    fs::remove_all(root, ec);
    fs::create_directories(root / "images" / "noteSplashes", ec);
    {
        std::ofstream(root / "images" / "noteSplashes" / "list.txt") << "Vanilla\nPsych\n\nMy Skin\nvanilla\n";
        for (const char* f : {"noteSplashes-vanilla.png", "noteSplashes-electric.png", "noteSplashes-my_skin.png", "noteSplashes.png",
                              "noteSplashes-sparkles.xml"})
            std::ofstream(root / "images" / "noteSplashes" / f) << "x";
    }
    const std::vector<std::string> names = splashSkinNames({root.string(), (root / "missing").string(), ""});
    PCHECK(names.size() == 3 && names[0] == "Vanilla" && names[1] == "My Skin" && names[2] == "electric");
    fs::remove_all(root, ec);

    // 0.6.3's colour swap: the same colour stays, red to green turns the hue a third.
    float sw[3];
    colorSwapBetween(0xC24B99, 0xC24B99, sw);
    PCHECK(pnear(sw[0], 0) && pnear(sw[1], 0) && pnear(sw[2], 0));
    colorSwapBetween(0xFF0000, 0x00FF00, sw);
    PCHECK(pnear(sw[0], 1.0 / 3.0) && pnear(sw[1], 0) && pnear(sw[2], 0));
    colorSwapBetween(0xFF0000, 0x800000, sw);
    PCHECK(pnear(sw[0], 0) && pnear(sw[2], 128.0 / 255.0 - 1.0));
    colorSwapBetween(0x000000, 0xFFFFFF, sw);
    PCHECK(pnear(sw[2], 0));

    // The clock: a frame each 1/fps seconds, -1 once it has played through.
    SplashAnim an;
    an.frames = {0, 1, 2, 3, 4, 5, 6, 7, 8};
    PCHECK(splashFrameAt(an, 24, 0) == 0 && splashFrameAt(an, 24, 0.1) == 2 && splashFrameAt(an, 24, -1) == 0 &&
           splashFrameAt(an, 24, 8.5 / 24) == 8 && splashFrameAt(an, 24, 9.0 / 24 + 1e-9) == -1 && splashFrameAt(an, 0, 0.1) == 2 &&
           splashFrameAt(SplashAnim{}, 24, 0) == -1);

    // The same seed, the same variants and frame rates; every value in range.
    uint32_t s1 = 1, s2 = 1, z = 0;
    bool same = true, inRange = true, saw[2] = {false, false};
    for (int i = 0; i < 1000; ++i) {
        const int a = splashRandomInt(s1, 1, 2), b = splashRandomInt(s2, 1, 2);
        same = same && a == b;
        inRange = inRange && a >= 1 && a <= 2;
        saw[a - 1] = true;
    }
    PCHECK(same && inRange && saw[0] && saw[1] && splashRandomInt(s1, 5, 5) == 5 && splashRandomInt(s1, 7, 3) == 7);
    PCHECK(splashRandom(z) != 0 && z != 0);
}

// JS Engine's screen effects: its own GLSL, the parameters its Effect classes
// set, and each one's clock (blocked glitch: "time" from its argument; VCR:
// "iTime"; grain: "uTime" from 0 to 8).
void testJsEngineEffects() {
    scene::Scene sc;
    sc.keys = 4;
    sc.strums.resize(8);
    StubGame game;
    ScriptHost host(sc, game);
    PCHECK(host.loadString("fx.lua", R"LUA(
        function onCreatePost()
            addBlockedGlitchEffect('camHUD', 640, 2.5, 1, true)
            addBlockedGlitchEffect('camHUD', 640, 2.5, 1, false)
            addVCREffect('camGame', 0.3, false)
            addGrainEffect('camOther', 2, 0.5, true)
            addWiggleEffect('camOther', 'flag', 1, 2, 0.05)
            addPulseEffect('camOther', 1, 2, 3)
        end)LUA"));
    host.call("onCreatePost");
    for (const std::string& e : host.errors) std::printf("  %s\n", e.c_str());
    PCHECK(host.errors.empty());
    PCHECK(sc.camHud.filters.size() == 1);  // without its colour transform JS Engine adds nothing
    PCHECK(sc.camGame.filters.size() == 1 && sc.camOther.filters.size() == 3);
    if (sc.camHud.filters.size() != 1 || sc.camGame.filters.size() != 1 || sc.camOther.filters.size() != 3) return;
    scene::ShaderInstance& bg = *sc.camHud.filters[0];
    PCHECK(bg.name == "__fx_blocked" && bg.timeName == "time" && pnear(bg.floats["time"][0], 2.5));
    PCHECK(bg.floats["screenSize"].size() == 2 && pnear(bg.floats["screenSize"][1], 640));
    scene::ShaderInstance& vcr = *sc.camGame.filters[0];
    PCHECK(vcr.timeName == "iTime" && pnear(vcr.floats["glitchModifier"][0], 0.3));
    PCHECK(vcr.ints["distortionOn"] == std::vector<int>{0} && vcr.ints["perspectiveOn"] == std::vector<int>{1} &&
           vcr.ints["vignetteOn"] == std::vector<int>{1} && vcr.ints["scanlinesOn"] == std::vector<int>{1});
    scene::ShaderInstance& grain = *sc.camOther.filters[0];
    PCHECK(pnear(grain.floats["grainsize"][0], 2) && pnear(grain.floats["lumamount"][0], 0.5) && grain.ints["lockAlpha"] == std::vector<int>{1});
    const float g0 = grain.floats["uTime"][0];
    PCHECK(g0 >= 0 && g0 <= 8);
    scene::ShaderInstance& wig = *sc.camOther.filters[1];
    PCHECK(wig.ints["effectType"] == std::vector<int>{4} && pnear(wig.floats["uWaveAmplitude"][0], 0.05));
    scene::ShaderInstance& pulse = *sc.camOther.filters[2];
    PCHECK(pulse.ints["uEnabled"] == std::vector<int>{0} && pulse.timeRate == 0);  // stays off, its time still
    sc.update(0.5, 125.0, false);
    PCHECK(pnear(bg.floats["time"][0], 3.0) && pnear(vcr.floats["iTime"][0], 0.5) && pnear(grain.floats["uTime"][0], g0 + 0.5));
    // Every effect's GLSL goes through the translator into a whole shader.
    for (const char* n : {"__fx_chromatic", "__fx_scanline", "__fx_grain", "__fx_tiltshift", "__fx_vcr", "__fx_wiggle", "__fx_glitch",
                          "__fx_distort", "__fx_pulse", "__fx_invert", "__fx_greyscale", "__fx_3d", "__fx_bloom", "__fx_blocked"}) {
        const std::string_view src = fx::source(n);
        PCHECK(!src.empty() && src.find("void main") != std::string_view::npos);
        for (Glsl target : {Glsl::Core330, Glsl::Es100, Glsl::Es300, Glsl::Legacy120}) {
            const std::string g = translateShader(src, target);
            PCHECK(g.find("gh_FragColor") != std::string::npos && g.find("#pragma header") == std::string::npos);
        }
    }
}

// Issue #104: cameras the scripts make (new FlxCamera). A character on a
// camera of its own, put between the game camera and the HUD, stays clear of
// the game camera's shaders; Lua finds the camera by its setVar name.
void testScriptCameras() {
    scene::Scene sc;
    sc.keys = 4;
    sc.strums.resize(8);
    sc.bf = std::make_shared<scene::Character>();
    sc.bf->kind = scene::Kind::Character;
    sc.bf->name = "bf";
    sc.dad = std::make_shared<scene::Character>();
    sc.dad->kind = scene::Kind::Character;
    sc.dad->name = "dad";
    sc.order = {sc.dad, sc.bf};
    StubGame game;
    ScriptHost host(sc, game);
    PCHECK(host.loadString("cams.lua", R"LUA(
        function onCreatePost()
            runHaxeCode([[
                var camChar = new FlxCamera();
                camChar.bgColor = 0x00000000;
                FlxG.cameras.remove(game.camHUD, false);
                FlxG.cameras.remove(game.camOther, false);
                FlxG.cameras.add(camChar, false);
                FlxG.cameras.add(game.camHUD, false);
                FlxG.cameras.add(game.camOther, false);
                setVar('camChar', camChar);
                game.camGame.setFilters([new ShaderFilter(new FlxRuntimeShader('#pragma header\nvoid main() { gl_FragColor = vec4(1.0); }'))]);
                var camTop = new FlxCamera(0, 0, 1280, 720, 0.5);
                FlxG.cameras.insert(camTop, 1, false);
                camTop.follow(game.camFollow, null, 1);
                game.dad.cameras = [camTop];
                debugPrint(FlxG.cameras.list.length + ',' + FlxG.cameras.list.indexOf(camChar) + ',' + FlxG.cameras.list.indexOf(game.camHUD));
            ]])
            setObjectCamera('boyfriend', 'camChar')
            setProperty('camChar.zoom', 0.8)
            doTweenZoom('z', 'camChar', 1.2, 0.5, 'linear')
            cameraFlash('camChar', 'FFFFFF', 0.5)
        end)LUA"));
    host.call("onCreatePost");
    for (const std::string& e : host.errors) std::printf("  %s\n", e.c_str());
    PCHECK(host.errors.empty());
    PCHECK(sc.scriptCams.size() == 2);
    if (sc.scriptCams.size() != 2) return;
    const scene::Cam camChar = scene::Cam(scene::kScriptCam0), camTop = scene::Cam(scene::kScriptCam0 + 1);
    // Drawn bottom first: the game camera, camTop (inserted at 1), camChar, the HUD, camOther.
    PCHECK((sc.camList == std::vector<scene::Cam>{scene::Cam::Game, camTop, camChar, scene::Cam::Hud, scene::Cam::Other}));
    PCHECK(!game.prints.empty() && game.prints[0] == "5,2,3");  // FlxG.cameras.list in that order
    PCHECK(sc.bf->cam == camChar && sc.dad->cam == camTop);
    PCHECK(sc.camGame.filters.size() == 1 && sc.scriptCams[0].cam.filters.empty());
    PCHECK(sc.camera("camChar") == &sc.scriptCams[0].cam && sc.camByName("camChar") == camChar);
    PCHECK(pnear(sc.scriptCams[0].cam.zoom, 0.8f) && pnear(sc.scriptCams[1].cam.zoom, 0.5f) && sc.scriptCams[1].cam.followsGame);
    PCHECK(sc.scriptCams[0].cam.flashTime > 0);
    sc.camGame.scrollX = 120;
    for (int i = 0; i < 6; ++i) sc.update(0.1, 100, false);
    PCHECK(pnear(sc.scriptCams[0].cam.zoom, 1.2f) && sc.scriptCams[0].cam.flashTime <= 0.0f);
    PCHECK(pnear(sc.scriptCams[1].cam.scrollX, sc.camGame.scrollX) && pnear(sc.scriptCams[0].cam.scrollX, 0));
    // An unknown name is the game camera, as in Psych; a name no longer a camera's too.
    PCHECK(sc.camByName("nope") == scene::Cam::Game && sc.camera("nope") == nullptr);
    PCHECK(host.loadString("cams2.lua", "function onCreate() setVar('camChar', 5) end"));
    host.call("onCreate");
    PCHECK(sc.camByName("camChar") == scene::Cam::Game && sc.camByName("__flxcam0") == camChar);
    // Removing the HUD takes it off the list; FlxG.cameras.list follows.
    hx::Interp ip(sc, game, &host, host.hxShared);
    hx::Value r;
    std::string err;
    PCHECK(ip.run("FlxG.cameras.remove(game.camHUD, false); FlxG.cameras.list.length;", "rm", r, err) && r.num() == 4);
    PCHECK(std::find(sc.camList.begin(), sc.camList.end(), scene::Cam::Hud) == sc.camList.end());
    if (!err.empty()) std::printf("  %s\n", err.c_str());
    // Lua's own: createCamera(tag), addCamera (on top), removeCamera.
    PCHECK(host.loadString("cams3.lua", R"LUA(
        function onCreate()
            createCamera('camBars', 0, 0, 1280, 720, 2)
            addCamera('camBars')
            makeLuaSprite('bar', '', 0, 0)
            setObjectCamera('bar', 'camBars')
            cameraShake('camBars', 0.01, 0.2)
        end
        function takeOff() removeCamera('camBars') removeCamera('camGame') end)LUA"));
    host.call("onCreate");
    PCHECK(sc.scriptCams.size() == 3 && sc.camList.back() == scene::Cam(scene::kScriptCam0 + 2));
    PCHECK(sc.find("bar") && sc.find("bar")->cam == scene::Cam(scene::kScriptCam0 + 2));
    if (sc.scriptCams.size() == 3) PCHECK(pnear(sc.scriptCams[2].cam.zoom, 2.0f) && sc.scriptCams[2].cam.shakeTime > 0);
    host.call("takeOff");  // Psych's own cameras are not the Lua functions' to take off
    PCHECK(sc.camList.back() != scene::Cam(scene::kScriptCam0 + 2) && sc.camList.front() == scene::Cam::Game);
    PCHECK(host.errors.empty());
}

// Issue #79: note types', characters' and receptors' own note skins.
void testNoteTypeSkins() {
    // Four 8x8 arrows side by side.
    const int W = 32, H = 8;
    std::vector<uint8_t> px(size_t(W) * H * 4, 0);
    auto paint = [&](int d, uint8_t r, uint8_t g, uint8_t b, uint8_t a = 255) {
        for (int y = 0; y < H; ++y)
            for (int x = d * 8; x < d * 8 + 8; ++x) {
                uint8_t* p = &px[(size_t(y) * W + size_t(x)) * 4];
                p[0] = r;
                p[1] = g;
                p[2] = b;
                p[3] = a;
            }
    };
    const int rect[4][4] = {{0, 0, 8, 8}, {8, 0, 8, 8}, {16, 0, 8, 8}, {24, 0, 8, 8}};
    // A colour template: every arrow the same pure red (Psych 0.7's noteSkins).
    for (int d = 0; d < 4; ++d) paint(d, 255, 0, 0);
    NoteHeads m = measureNoteHeads(px.data(), W, H, rect);
    PCHECK(m.count[0] == 64 && m.count[3] == 64 && pnear(m.purity[2], 1) && pnear(m.mean[1][0], 1) && pnear(m.mean[1][1], 0));
    PCHECK(templateHeads(m) && !colouredHeads(m) && noteSkinIsTemplate(m, "mods/x/images/BREAK_assets.png"));
    // Psych 0.6.3's arrows in their own colours: not one, even in a noteskins/ folder (JS Engine's Classic).
    paint(0, 0xC2, 0x4B, 0x99);
    paint(1, 0x00, 0xFF, 0xFF);
    paint(2, 0x12, 0xFA, 0x05);
    paint(3, 0xF9, 0x39, 0x3F);
    m = measureNoteHeads(px.data(), W, H, rect);
    PCHECK(!templateHeads(m) && colouredHeads(m) && !noteSkinIsTemplate(m, "C:\\mods\\x\\images\\NoteSkins\\NOTE_assets-classic.png"));
    // Dark arrows alike (0.6.3's HURTNOTE_assets): not pure, so not one -
    // unless kept in noteskins/ (where JS Engine keeps its templates).
    for (int d = 0; d < 4; ++d) paint(d, 0x20, 0x10, 0x10);
    m = measureNoteHeads(px.data(), W, H, rect);
    PCHECK(!templateHeads(m) && !colouredHeads(m) && !noteSkinIsTemplate(m, "images/HURTNOTE_assets.png") &&
           noteSkinIsTemplate(m, "images\\NOTESKINS\\NOTE_assets.png"));
    // See-through pixels are not counted; an arrow hardly seen decides nothing.
    paint(2, 255, 0, 0, 100);
    m = measureNoteHeads(px.data(), W, H, rect);
    PCHECK(m.count[2] == 0 && !templateHeads(m) && !colouredHeads(m));
    // Rectangles past the picture are cut to it.
    const int outside[4][4] = {{-8, -8, 16, 16}, {30, 0, 8, 8}, {40, 0, 8, 8}, {0, 6, 8, 8}};
    m = measureNoteHeads(px.data(), W, H, outside);
    PCHECK(m.count[0] == 64 && m.count[1] == 16 && m.count[2] == 0 && m.count[3] == 16);
    m = measureNoteHeads(nullptr, W, H, rect);
    PCHECK(m.count[0] == 0 && !templateHeads(m) && !colouredHeads(m));

    // JS Engine's character noteskin (images/noteskins/<name>.png for its side's notes).
    psych::CharacterDef d;
    std::string err;
    PCHECK(psych::parseCharacter(R"({"image": "characters/bambi", "noteskin": " NOTE_assets-chip "})", d, err) &&
           d.noteskin == "NOTE_assets-chip");
    PCHECK(psych::parseCharacter(R"({"image": "characters/bf", "noteskin": "  "})", d, err) && d.noteskin.empty());
    PCHECK(psych::parseCharacter(R"({"image": "characters/gf"})", d, err) && d.noteskin.empty());

    // A script's texture for a receptor.
    scene::Strum st;
    scene::Value v;
    PCHECK(st.texture.empty() && st.get("texture", v) && scene::toStr(v).empty());
    PCHECK(st.set("texture", scene::Value(std::string(" noteskins/Chip "))) && st.texture == "noteskins/Chip");
    PCHECK(st.get("texture", v) && scene::toStr(v) == "noteskins/Chip");
    PCHECK(st.set("texture", scene::Value(std::string())) && st.texture.empty());
}

// Options > Note skin (issue #104): names from list.txt, pictures found in
// any case, and the game's own skins whole (every frame Psych asks for).
void testNoteSkinList() {
    namespace fs = std::filesystem;
    auto endsWith = [](std::string a, std::string_view suffix) {  // either kind of slash
        std::replace(a.begin(), a.end(), '\\', '/');
        return a.size() >= suffix.size() && a.compare(a.size() - suffix.size(), suffix.size(), suffix) == 0;
    };
    PCHECK(noteSkinKey("Future") == "future" && noteSkinKey("  Some Skin ") == "some_skin" && noteSkinKey("") == "");
    const fs::path base = fs::temp_directory_path() / "gh_note_skins";
    fs::remove_all(base);
    auto put = [](const fs::path& p, const std::string& text) {
        fs::create_directories(p.parent_path());
        std::ofstream(p, std::ios::binary) << text;
    };
    const fs::path a = base / "copy" / "images" / "noteSkins", b = base / "mod" / "images" / "noteskins";
    for (const char* n : {"future", "chip", "Loose Skin", "zed"}) put(a / (std::string("NOTE_assets-") + n + ".png"), "png");
    put(a / "NOTE_assets.png", "png");                // the plain one: not a skin of its own
    put(a / "list.txt", "\xEF\xBB\xBF" "Future\r\nChip\n\nMissing\n");  // a BOM, CRLF, a name with no picture
    put(b / "NOTE_assets-future.png", "png");          // the same key again: listed once, the first folder's
    put(b / "NOTE_assets-Bright.PNG", "png");
    put(b / "list.txt", "Bright\nFuture\n");
    const std::vector<std::string> roots = {(base / "copy").string(), (base / "mod").string() + "/", "", (base / "none").string()};
    const std::vector<std::string> names = listNoteSkins(roots);
    PCHECK((names == std::vector<std::string>{"Future", "Chip", "Bright", "Loose Skin", "zed"}));
    PCHECK(endsWith(findNoteSkin(roots, "Future"), "copy/images/noteSkins/NOTE_assets-future.png"));
    PCHECK(endsWith(findNoteSkin(roots, "future"), "copy/images/noteSkins/NOTE_assets-future.png"));
    PCHECK(endsWith(findNoteSkin(roots, "Loose Skin"), "NOTE_assets-Loose Skin.png"));  // by its own name
    PCHECK(endsWith(findNoteSkin(roots, "bright"), "NOTE_assets-Bright.PNG"));
    PCHECK(findNoteSkin(roots, "Missing").empty() && findNoteSkin(roots, "").empty() && findNoteSkin({}, "Future").empty());
    fs::remove_all(base);

    // The game's own skins (tools/make_noteskins.py): each in list.txt's
    // order, with every frame a song draws, inside its picture.
    const std::vector<std::string> own = {std::string(GH_SOURCE_DIR) + "/assets/"};
    const std::vector<std::string> skins = listNoteSkins(own);
    PCHECK((skins == std::vector<std::string>{"Bubble", "Sharp", "Outline", "Circles", "Bars", "Diamonds", "Pixel"}));
    const char* colours[4] = {"purple", "blue", "green", "red"};
    const char* arrows[4] = {"arrowLEFT", "arrowDOWN", "arrowUP", "arrowRIGHT"};
    const char* dirs[4] = {"left", "down", "up", "right"};
    for (const std::string& s : skins) {
        const std::string png = findNoteSkin(own, s);
        PCHECK(endsWith(png, "NOTE_assets-" + noteSkinKey(s) + ".png"));
        std::string pic, xml;
        psych::Atlas at;
        const bool read = scene::readFile(png, pic) && scene::readFile(png.substr(0, png.size() - 4) + ".xml", xml) && at.parseSparrow(xml);
        PCHECK(read && pic.size() > 24 && pic.compare(1, 3, "PNG") == 0);
        if (!read || pic.size() <= 24) continue;
        auto be32 = [&](size_t o) { return (uint32_t(uint8_t(pic[o])) << 24) | (uint32_t(uint8_t(pic[o + 1])) << 16) |
                                           (uint32_t(uint8_t(pic[o + 2])) << 8) | uint32_t(uint8_t(pic[o + 3])); };
        const float w = float(be32(16)), h = float(be32(20));
        auto has = [&](const std::string& name) {
            for (const psych::AtlasFrame& f : at.frames)
                if (f.name == name) return f.x >= 0 && f.y >= 0 && f.w > 0 && f.h > 0 && f.x + f.w <= w && f.y + f.h <= h;
            return false;
        };
        bool all = at.frames.size() == 48 && at.imagePath == "NOTE_assets-" + noteSkinKey(s) + ".png";
        for (int d = 0; d < 4; ++d) {
            all = all && has(std::string(colours[d]) + "0000") && has(std::string(arrows[d]) + "0000") &&
                  has(std::string(colours[d]) + " hold piece0000") && has(std::string(colours[d]) + " hold end0000");
            for (int i = 0; i < 4; ++i) {
                char n[40];
                std::snprintf(n, sizeof n, "%s press%04d", dirs[d], i);
                all = all && has(n);
                std::snprintf(n, sizeof n, "%s confirm%04d", dirs[d], i);
                all = all && has(n);
            }
        }
        if (!all) std::printf("  note skin %s: frames missing or outside its picture\n", s.c_str());
        PCHECK(all);
    }
}

// The engine's own Lua (base-game stages and the events engines have built
// in) compiles, and the event table says which events it keeps for itself.
// Characters from files on the game's own stage (issues #107, #115): the
// files of every root, each name once; the game's figures' file names; a
// character stood on the spot or put where Psych's stages put BF.
void testCharacterFiles() {
    namespace fs = std::filesystem;
    const fs::path base = fs::temp_directory_path() / "gh_char_files";
    fs::remove_all(base);
    auto put = [](const fs::path& p, const std::string& text) {
        fs::create_directories(p.parent_path());
        std::ofstream(p, std::ios::binary) << text;
    };
    put(base / "copy" / "characters" / "bf.json", "{}");
    put(base / "copy" / "characters" / "Pico.json", "{}");
    put(base / "copy" / "characters" / "readme.txt", "not one");
    put(base / "copy" / "characters" / ".json", "no name");
    put(base / "copy" / "data" / "characters" / "spooky.json", "{}");
    put(base / "mod" / "characters" / "BF.json", "{}");  // the same name again: the first root's
    put(base / "mod" / "characters" / "bambi.JSON", "{}");
    const std::string copy = (base / "copy").string(), mod = (base / "mod").string() + "/";
    const std::vector<CharacterFile> found = listCharacterFiles({copy, mod, "", (base / "none").string(), copy});
    std::vector<std::string> names;
    for (const CharacterFile& c : found) names.push_back(c.name);
    PCHECK((names == std::vector<std::string>{"bambi", "bf", "Pico", "spooky"}));
    PCHECK(found.size() == 4 && found[1].root.rfind(copy, 0) == 0 && found[0].root == mod &&
           found[3].path.find("data") != std::string::npos);
    PCHECK(listCharacterFiles({}).empty());
    fs::remove_all(base);

    PCHECK(std::string(castFileName(0)) == "hype" && std::string(castFileName(1)) == "principal-p" &&
           std::string(castFileName(2)) == "dj-hand" && std::string(castFileName(3)) == "d-mize" && !castFileName(4) &&
           !castFileName(-1));
    PCHECK(castIdOfFile("hype") == 0 && castIdOfFile("D-Mize") == 3 && castIdOfFile("bf") == -1 && castIdOfFile("") == -1);

    // A frame whose picture (100 x 200) sits 5 in and 20 down in 120 x 240.
    auto g = std::make_shared<scene::Graphic>();
    g->files.push_back("fake.png");
    g->sizes.push_back({100, 200});
    psych::AtlasFrame f;
    f.name = "idle0000";
    f.w = 100;
    f.h = 200;
    f.fx = -5;
    f.fy = -20;
    f.fw = 120;
    f.fh = 240;
    g->frames.push_back(f);
    auto make = [&](bool flip, float posX, float posY) {
        auto c = std::make_shared<scene::Character>();
        c->kind = scene::Kind::Character;
        c->setGraphic(g);
        scene::Anim a;
        a.name = "idle";
        a.frames = {0};
        c->addAnim(std::move(a));
        c->flipX = flip;
        c->posX = posX;
        c->posY = posY;
        return c;
    };
    float l = 0, r = 0, b = 0;
    for (bool flip : {false, true}) {
        auto c = make(flip, 0, 0);
        standCharacterAt(*c, 500, 600);  // stood on the spot: its picture's bottom there, its middle over it
        PCHECK(drawnExtent(*c, l, r, b) && pnear(l, 450) && pnear(r, 550) && pnear(b, 600));
        PCHECK(pnear(characterHeight(*c), 200));
    }
    // Where Psych's stages put BF: its file's position puts its feet near his.
    auto c = make(false, 150, 540);
    placeCharacterAt(*c, 500, 600);
    PCHECK(pnear(c->x, 500 - 210 + 150) && pnear(c->y, 600 - 765 + 540));
    PCHECK(drawnExtent(*c, l, r, b) && pnear(b, 595) && pnear((l + r) * 0.5f, 495));
    // Made for some other place (far off either way): on the spot instead.
    c = make(false, -200, 300);
    placeCharacterAt(*c, 500, 600);
    PCHECK(drawnExtent(*c, l, r, b) && pnear(b, 600) && pnear((l + r) * 0.5f, 500));
}

void testBuiltinScripts() {
    auto compiles = [](const char* name, const char* code) {
        lua_State* L = luaL_newstate();
        const int r = luaL_loadbufferx(L, code, std::strlen(code), name, "t");
        if (r != LUA_OK) std::printf("  %s: %s\n", name, lua_tostring(L, -1));
        lua_close(L);
        return r == LUA_OK;
    };
    for (const char* st : {"stage", "spooky", "philly", "limo", "mall", "mallEvil", "school", "schoolEvil"}) {
        const char* code = basegame::stageLua(st);
        PCHECK(code != nullptr);
        if (code) PCHECK(compiles(st, code));
    }
    const char* events[] = {"Blammed Lights", "Gain", "Opponent Fade", "BF Fade", "Three Two One Go Event", "Subtitle",
                            "Add Subtitle", "Stage Tint", "Set Cam Speed", "Change the Camera Speed", "Flash Camera",
                            "Camera Flash", "thearchyRedFlash", "CameraZoom", "Change the Default Camera Zoom",
                            "the camera move middle", "Cinematics", "Goodbye Hud", "Hide or Show HUD elements",
                            "Hide Hud", "FadeScreen", "FadeText", "Lyrics - Add/Edit", "Lyrics - Reset"};
    for (const char* ev : events) {
        const char* code = builtin::eventLua(ev);
        PCHECK(code != nullptr && builtin::engineEvent(ev));
        if (code) PCHECK(compiles(ev, code));
    }
    // Done in C++: no script, still the engine's.
    for (const char* ev : {"Zoom Camera", "Target Camera", "Philly Glow", "Kill Henchmen", "Flash", "Invert No", "Hey!"})
        PCHECK(builtin::engineEvent(ev) && !builtin::eventLua(ev));
    // Unknown events borrow other mods' scripts.
    PCHECK(!builtin::engineEvent("Image Flash") && !builtin::engineEvent("Toggle Trail"));
    PCHECK(basegame::stageProbeImage("schoolEvil") && std::string(basegame::stageProbeImage("schoolEvil")).find('|') != std::string::npos);
}

}  // namespace

void runExtraTests(bool audio) {
    testBuiltinScripts();
    testAutoChart();
    testAutoChartTracks();
    testAutoChartTraining();
    testReplayDeterminism();
    testZipInstall();
    testChartStreaming();
    testShaderTranslation();
    testHScript();
    testIssue49ColorEvents();
    testIssue170And172JsEngine();
    testGfGroupMemberIndices();
    testLuaExtras();
    testJsEngineEffects();
    testScriptCameras();
    testNoteSplashes();
    testNoteSkinList();
    testCharacterFiles();
    testNoteTypeSkins();
    if (!audio) return;
    // AutoChart on the built-in songs: report the tempo it hears.
    for (const SongDef& def : builtinSongs()) {
        auto comp = compose(def, true);
        Chart c;
        AutoChartInfo info;
        const bool ok = autoChart(comp->inst.data(), comp->inst.size() / 2, 2, 44100, 1, c, &info);
        double ratio = info.bpm / def.bpm;
        while (ratio > 1.4) ratio /= 2;
        while (ratio < 0.7) ratio *= 2;
        std::printf("  AutoChart %-13s %6.1f BPM (real %5.1f)  %zu notes\n", def.title.c_str(), info.bpm, def.bpm, c.notes.size());
        PCHECK(ok && std::fabs(ratio - 1.0) < 0.03);
    }
}
