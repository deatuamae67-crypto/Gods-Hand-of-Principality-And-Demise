// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

// Renders a scene::Scene with raylib, reproducing Flixel's sprite transform
// (trimmed atlas frames, origin, scale, rotation, flips, scroll factors) and
// FlxCamera zoom/rotation/shake, plus camera flashes and fades.
#pragma once

#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "raylib.h"
#include "scene.hpp"

namespace gh {

struct UniformDefault;

// A mod's OpenFL fragment shader made into a GPU shader for this context:
// GLSL 330 or 120 on computers; on OpenGL ES the GLSL ES 3.00 translation
// when the device takes it (nearly all phones do), then GLSL ES 1.0, both
// with the int-to-float conversions desktop compilers make by themselves
// written out (issues #60, #72), and last GLSL ES 1.0 as written. defaults:
// the uniforms' initial values to set; log: the compiler's message of the
// first try when none compiles. A shader with id 0 or raylib's default id
// did not compile.
Shader loadOpenflShader(const std::string& frag, std::vector<UniformDefault>* defaults, std::string* log);

class SceneRenderer {
public:
    ~SceneRenderer();
    // Uploads every texture the scene references so far (call while loading).
    // The pictures are decoded on every processor core at once and reach the
    // graphics card here, one after the other, as each is ready.
    void preload(scene::Scene& sc);
    double lastPreloadMs = 0;  // how long the last preload took
    int lastPreloadCount = 0;  // pictures it loaded
    int lastPreloadKept = 0;   // pictures it found uploaded already (kept from the last song)
    // clear() keeps the pictures uploaded (up to a budget) for whatever loads
    // next: a retry, a restart from the pause menu, or the next song with the
    // same stage or characters takes them as they are, without decoding them
    // again. The next preload frees what it does not use; so does this.
    static void releaseKept();
    // Draws every object on camera `cam` in scene order. Markers call `marker`
    // (gfGroup, hud); built-in characters call `builtin`.
    void drawCamera(scene::Scene& sc, scene::Cam cam,
                    const std::function<void(const scene::Sprite& marker)>& marker,
                    const std::function<void(const scene::Character& c, Vector2 feet, float scale)>& builtin);
    void drawEffects(const scene::Camera& c);  // flash / fade overlays (screen space)
    // One sprite on the current target as a camera of zoom 1 and no scroll
    // draws it: the game's own stage, with characters from files on it
    // (Options > Characters...), draws them in its own canvas.
    void drawLoose(const scene::Sprite& s);
    // World point -> canvas point for a camera and scroll factor.
    static Vector2 toScreen(const scene::Camera& c, float x, float y, float sfx, float sfy);
    Texture2D* texture(const std::string& file);
    bool takeKept(const std::string& file);  // a kept picture of this file, if it has not changed
    // Textures owned elsewhere (video frames, 3D views), drawn for graphics
    // whose file is `key`; upsideDown: a render texture's (its first row at the bottom).
    void setDynamicTexture(const std::string& key, const Texture2D& t, bool upsideDown = false) {
        dynamic_[key] = t;
        if (upsideDown) upsideDown_.insert(key);
        else upsideDown_.erase(key);
    }
    void removeDynamicTexture(const std::string& key) {
        dynamic_.erase(key);
        upsideDown_.erase(key);
    }
    void clear();
    // Draws `src` (a camera rendered to a texture) through the camera's
    // shaders into `dest` on the current target.
    void drawFiltered(scene::Scene& sc, const std::vector<scene::ShaderPtr>& filters, const RenderTexture2D& src,
                      Rectangle dest);
    std::vector<std::string> errors;  // shader problems, shown by the play state
    // Sprites with more than one shader (addSpriteShader): each frame their
    // current frame goes through the shaders in order, each on what the one
    // before it drew, into a texture the cameras then draw in its place.
    // Called once a frame before the cameras, outside any canvas or texture.
    void prepareShaderLayers(scene::Scene& sc);
    // Psych's Anti-Aliasing option: OFF draws every picture with sharp pixels.
    static inline bool smoothScaling = true;
    // Characters and BG off (and the song's own background video): no
    // character on any camera, the scripts' own cameras too.
    bool hideCharacters = false;
    // Showcase Mode with no health bar (issue #196): the health icons the
    // scripts add (pictures from images/icons/) go with iconP1 and iconP2,
    // on any camera but the game's.
    bool hideHealthIcons = false;

private:
    struct CompiledShader {
        Shader sh{};
        bool ok = false;
        std::map<std::string, int> locs;
    };
    CompiledShader* shaderFor(const scene::Scene& sc, const std::string& name);
    // Compiles an OpenFL fragment shader into `cs` (errors go to `errors`).
    void compile(CompiledShader& cs, const std::string& name, const std::string& frag);
    // The colour transform alone, for sprites with no shader of their own.
    CompiledShader* colorTransformShader();
    // The sprite's colorTransform into the shader drawing it (identity: none).
    void setColorTransform(CompiledShader& cs, const scene::Sprite* s);
    int loc(CompiledShader& cs, const std::string& name);
    // What flixel_texture2D does to each pixel it reads, as Flixel sets
    // hasTransform and hasColorTransform: nothing (a camera's shaders), the
    // alpha alone (a sprite drawn white), or the whole colour transform (a
    // tint, a solid colour, a colorTransform).
    enum class Xform { None, Alpha, Color };
    void setXform(CompiledShader& cs, Xform x);
    void applyUniforms(CompiledShader& cs, const scene::ShaderInstance& inst, float texW, float texH, bool renderTexture,
                       const scene::Scene& sc, Xform x);
    std::map<std::string, CompiledShader> shaders_;
    RenderTexture2D pingPong_[2]{};
    scene::Scene* sc_ = nullptr;
    struct LayerTarget {
        RenderTexture2D rt[2]{};
        RenderTexture2D text{};  // a text's own bitmap, which its shaders take (issue #137)
        int result = -1;      // which of rt holds the finished picture
        unsigned frame = 0;   // prepared in this frame (layerFrame_)
    };
    std::map<const scene::Sprite*, LayerTarget> layers_;
    unsigned layerFrame_ = 0;

    // A text laid out as Flixel lays out a FlxText's bitmap: wrapped to the
    // field width, each line aligned in it.
    struct TextLayout {
        const Font* fnt = nullptr;
        float size = 0, lineH = 0, boxW = 0, boxH = 0;
        std::vector<std::string> lines;
        std::vector<float> widths;
    };
    TextLayout layoutText(scene::Sprite& s);
    void drawTextLines(const TextLayout& lay, const scene::TextStyle& t, float alpha);  // at the bitmap's own coordinates
    void prepareTextLayers(scene::Scene& sc, scene::Sprite& s, bool& flushed);

    void drawSprite(const scene::Sprite& s, const scene::Camera& c);
    // One copy of the sprite, moved by (addX, addY) world pixels (a FlxBackdrop's tiles).
    void drawSpriteAt(const scene::Sprite& s, const scene::Camera& c, float addX, float addY);
    // A frame of an Adobe Animate atlas: its pieces, each where its matrix puts it.
    void drawAnimate(const scene::Sprite& s, const scene::Camera& c, float addX, float addY, size_t frame, float alpha);
    Texture2D* store(const std::string& file, Image img);  // uploads img (and frees it)
    void drawText(scene::Sprite& s, const scene::Camera& c);
    Font* font(const std::string& file);
    std::map<std::string, Texture2D> tex_;
    std::map<std::string, Texture2D> dynamic_;
    std::set<std::string, std::less<>> upsideDown_;
    std::map<std::string, int> filter_;
    std::map<std::string, Font> fonts_;
    int blend_ = 0;
};

}  // namespace gh
