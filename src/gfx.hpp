// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

// Drawing helpers: virtual 1280x720 canvas, fonts, note textures, glow,
// particles and a few shape primitives that are robust to vertex order.
#pragma once

#include <functional>
#include <string>
#include <string_view>
#include <vector>

#include "raylib.h"

namespace gh::gfx {

constexpr float W = 1280.0f, H = 720.0f;

void init(const std::string& baseDir);
void shutdown();

// Virtual canvas: everything is drawn in 1280x720 units, scaled and letterboxed.
Camera2D screenCamera(float zoom = 1.0f, Vector2 focus = {W / 2, H / 2}, float rotationDeg = 0.0f);
// While drawing into a render texture of this size, the canvas maps onto it
// instead of the window (0, 0 = the window, or the frame target, again).
void setRenderTargetSize(int w, int h);
// Rendering mode: whole frames are drawn into `rt` (a video's size) instead
// of the window. beginTexture/endTexture stand for raylib's Begin/
// EndTextureMode in the game's own passes: ending one goes back to the frame
// target, not to the window.
void beginFrameTarget(const RenderTexture2D& rt);
void endFrameTarget();
bool frameTargetActive();
void beginTexture(const RenderTexture2D& rt);
void endTexture();
// Options > Colorblind filter: all a frame shows in the window is drawn into
// `rt` (the window's size) first - frame targets and textures ended while it
// is on come back to it, not to the window - and endWindowTarget puts it in
// the window through `m`, a 3x3 matrix on linear RGB, row by row.
// colorMatrixReady: false when there is no shader for it (no filter then).
bool colorMatrixReady();
void beginWindowTarget(const RenderTexture2D& rt);
void endWindowTarget(const float m[9]);
// Back to what is being drawn into (the frame target, else the window's
// picture) after something outside gfx bound another framebuffer.
void resumeTarget();
// What the window shows so far this frame, top row first, as
// LoadImageFromScreen (the window's size in pixels) - Colorblind filter on too.
Image loadScreenImage();
// into = into * (1 - a) + from * a, as if `from` were fully opaque (its
// translucent drawing left its alpha below 1): motion blur's blend. a = 1
// copies. Both the same size, outside any frame target.
void blendFrame(const RenderTexture2D& into, const RenderTexture2D& from, float a);
// A fragment shader for the OpenGL the game runs on (3.3, ES 2 or 2.1): the
// body is written once, with GH_VARYING, GH_TEX and GH_FRAG for the words
// the GLSL versions spell differently. 0 in .id when it does not compile.
Shader loadFragmentShader(const char* body);
// Draws what `scene` draws (in canvas units, inside the default canvas)
// blurred: at half size into a texture, then a Gaussian blur across and
// down, twice (`spread` widens it). Without shaders, the scene as it is.
void drawBlurred(const std::function<void()>& scene, float spread = 1.6f);
int targetWidth();   // pixels of what is drawn into now (window or frame target)
int targetHeight();
void beginCanvas(float zoom = 1.0f, Vector2 focus = {W / 2, H / 2}, float rotationDeg = 0.0f);
// What the picture being drawn shows now, in the coordinates being drawn in
// (the camera and render target that are on; not an rlPushMatrix
// transform): what lies wholly outside it need not be drawn.
Rectangle visibleArea();
inline bool inArea(const Rectangle& a, Vector2 c, float r) {
    return c.x + r >= a.x && c.x - r <= a.x + a.width && c.y + r >= a.y && c.y - r <= a.y + a.height;
}
void endCanvas();
// Black past the canvas (sides: also left and right of it - a screen that
// draws across a wider window says no, issue #200).
void drawLetterbox(bool sides = true);
// The canvas' x at the window's left and right edges: past 0 and W on a
// screen wider than 16:9 (issue #200); 0 and W while drawing into a picture.
float visibleLeft();
float visibleRight();
// And its y at the top and bottom edges (0 and H unless a picture is drawn
// in its own shape: setPictureShape).
float visibleTop();
float visibleBottom();
// The whole of what is shown, in canvas units: {0, 0, W, H} on a 16:9
// picture, more past its edges on a picture drawn in its own shape - what a
// screen's background, a flash or a dimming covers.
Rectangle visibleRect();
// Render Mode's Custom picture Fit (issue #216): the frames drawn in the
// video's own shape - the canvas whole in its middle, the world seen past
// its edges instead of bars - so the visible* edges are the picture's own
// while it is on (off: 0 and W, H in any picture, as before).
void setPictureShape(bool own);
bool pictureShape();
// What of the canvas a w x h picture shows with the canvas as big as it fits
// in its middle: past 0..W across on a wider picture, past 0..H on a taller
// one ({0, 0, W, H} on a 16:9 one).
inline Rectangle shownCanvas(float w, float h) {
    if (!(w > 0) || !(h > 0)) return {0, 0, W, H};
    const float s = w / W < h / H ? w / W : h / H;
    const float ox = (w - W * s) * 0.5f, oy = (h - H * s) * 0.5f;
    return {-ox / s, -oy / s, w / s, h / s};
}
// The part of the canvas shown in the window: x from 0 to viewWidth(), like
// Flixel's FlxG.width (a script can narrow it to 960 for a 4:3 picture).
void setViewWidth(float w);
float viewWidth();
float canvasScale();     // window pixels per canvas unit
Vector2 canvasOrigin();  // window position of canvas point (0, 0)
Vector2 toCanvas(Vector2 windowPos);

// ---- text
enum class FontId { Title, Ui, Pixel };  // Pixel: 8x8 letters (the PulseForge menu style)
enum class Align { Left, Center, Right };
void text(FontId f, std::string_view s, float x, float y, float size, Color c, Align a = Align::Left,
          float outline = 0.0f, Color outlineColor = {10, 6, 18, 255});
Vector2 measure(FontId f, std::string_view s, float size);
void setUiTypeface(int choice);
const Font& fontOf(FontId f);
// Options > Text font (issue #271): the font FontId::Ui draws with (nullptr: the game's own).
void setUiFont(const Font* f);
// A font of a file, a .ttf or .otf of the player's or a mod's (Options'
// HaxePixel's font, issue #139): loaded once and kept; nullptr when it
// cannot be read.
const Font* fileFont(const std::string& path);
void glowText(FontId f, std::string_view s, float x, float y, float size, Color c, Color glow, Align a = Align::Center);

// ---- colours
Color rgb(unsigned hex, unsigned char a = 255);
Color fade(Color c, float a);
Color mix(Color a, Color b, float t);
Color brighten(Color c, float amount);  // -1..1

// ---- shapes (vertex order does not matter)
void tri(Vector2 a, Vector2 b, Vector2 c, Color col);
void triColors(Vector2 a, Vector2 b, Vector2 c, Color ca, Color cb, Color cc);  // blended corner colours
void quad(Vector2 a, Vector2 b, Vector2 c, Vector2 d, Color col);
void convex(const std::vector<Vector2>& pts, Color col);  // convex polygon
void convex(const Vector2* pts, size_t n, Color col);
// A thick line: raylib's DrawLineEx (the same four corners), drawn the way
// the other shapes are, so lines between them do not split their batch.
void thickLine(Vector2 a, Vector2 b, float thick, Color col);
// A filled circle with as many sides as its size needs (never more than a
// quarter of a pixel off a true circle; raylib's DrawCircleV always takes 36).
void disc(Vector2 c, float r, Color col);
// raylib's DrawCircleGradient (inner colour at the centre, outer at the edge)
// with as many sides as its size needs.
void circleGradient(Vector2 c, float r, Color inner, Color outer);
// raylib's DrawSplineCatmullRom (through points 1 to n-2, round ends), cut
// into as many pieces as its length needs instead of 24 between each pair.
void splineCatmullRom(const Vector2* pts, int n, float thick, Color col);
void capsule(Vector2 a, Vector2 b, float radius, Color col);
void gradientRect(Rectangle r, Color top, Color bottom);
void glow(Vector2 c, float radius, Color col);  // additive soft light
void softCircle(Vector2 c, float radius, Color col);  // alpha-blended soft disc
// A star: a round, soft centre and a thin ray along each axis (big ones get
// four shorter diagonal rays too).
void star(Vector2 c, float r, Color col);
// A glassy cube turning in the air (ax, ay: its angles); mirror draws its
// reflection in a floor at floorY (flipped, flattened, faint).
void cube(Vector2 at, float size, float ax, float ay, Color base, float alpha, bool mirror, float floorY);

// ---- notes
enum NoteDir { kLeft = 0, kDown = 1, kUp = 2, kRight = 3, kCenter = 4 };
int laneDir(int keys, int lane);
Color dirColor(int dir);
void drawNote(int dir, Vector2 c, float size, float alpha = 1.0f, float scale = 1.0f, float extraRotDeg = 0.0f);
// A note in one colour (Options > Note color preset): the arrow's shading,
// tinted by `color`.
void drawNoteColored(int dir, Vector2 c, float size, Color color, float alpha = 1.0f, float scale = 1.0f, float extraRotDeg = 0.0f);
void drawReceptor(int dir, Vector2 c, float size, Color tint, float scale = 1.0f, float extraRotDeg = 0.0f);
void drawSustain(int dir, float x, float y0, float y1, float width, float alpha, bool capAtY1);
// A hold in `base`'s colours (a note color preset's).
void drawSustain(Color base, float x, float y0, float y1, float width, float alpha, bool capAtY1);

// ---- particles
struct Particle {
    Vector2 p, v;
    float life, maxLife, size, spin;
    Color c;
    int kind;  // 0 soft dot, 1 spark line, 2 ring
};
class Particles {
public:
    void add(const Particle& p) { if (ps_.size() < 2000) ps_.push_back(p); }
    void update(float dt, float gravity = 0.0f);
    void draw(bool additive = true) const;
    void clear() { ps_.clear(); }
    size_t size() const { return ps_.size(); }

private:
    std::vector<Particle> ps_;
};

float randf(float lo, float hi);

}  // namespace gh::gfx
