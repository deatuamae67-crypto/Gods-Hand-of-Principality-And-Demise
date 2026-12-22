// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.
#pragma once

// 3D for scripts (issue #114: "the Source engine's 3D capabilities"): what the
// Lua API asks of the game's 3D views (Views3D, view3d.hpp, draws them). A
// view is a picture of a 3D space - models from files (glTF/GLB, OBJ with its
// MTL, IQM, M3D, MagicaVoxel VOX) or made shapes, lit by a sun and an ambient
// light, animated as their files say, seen through the view's camera - that
// its sprite shows on the stage as any sprite (cameras, shaders, alpha,
// blend, order), the way Flixel mods show a 3D view in a FlxSprite.

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace gh {

class Script3D {
public:
    virtual ~Script3D() = default;
    // The key its sprite's picture is drawn from ("view3d:<tag>").
    static std::string textureKey(std::string_view view) { return "view3d:" + std::string(view); }
    static constexpr int kMaxSide = 4096;  // a view's picture's biggest side

    // A view of w x h pixels (that tag again: its new size, its models kept).
    virtual bool makeView(const std::string& tag, int w, int h) = 0;
    virtual bool hasView(std::string_view tag) const = 0;
    // A model of a file in `view`, under `tag` (one of that tag replaced).
    virtual bool loadModel(const std::string& tag, const std::string& view, const std::string& path, std::string& err) = 0;
    // cube (width, height, depth), sphere and hemisphere (radius), plane
    // (width, depth), cylinder and cone (radius, height), torus (radius,
    // the tube's radius), knot (width, the tube's thickness: 0.5 to 3).
    virtual bool makeShape(const std::string& tag, const std::string& view, std::string_view shape, float a, float b, float c,
                           std::string& err) = 0;
    virtual bool hasModel(std::string_view tag) const = 0;
    virtual void removeModel(std::string_view tag) = 0;
    // A picture (PNG bytes) over every material of the model.
    virtual bool setTexture(std::string_view tag, const std::string& pngBytes, std::string& err) = 0;

    // x y z, angleX angleY angleZ (degrees), scaleX scaleY scaleZ, scale (all
    // three), alpha, visible (0/1); color and animations to read.
    virtual bool setModelProp(std::string_view tag, std::string_view field, double v) = 0;
    virtual bool getModelProp(std::string_view tag, std::string_view field, double& v) const = 0;
    virtual bool setModelColor(std::string_view tag, uint32_t rgb) = 0;
    // camX camY camZ, targetX targetY targetZ, upX upY upZ, fov (degrees; the
    // height seen when ortho), ortho (0/1), lightX lightY lightZ (where the
    // sun shines to), lit (0/1: lit, or the models' own colours as they are);
    // width and height to read.
    virtual bool setViewProp(std::string_view tag, std::string_view field, double v) = 0;
    virtual bool getViewProp(std::string_view tag, std::string_view field, double& v) const = 0;
    // "background" (ARGB; 0, the default, shows the stage through it),
    // "light" and "ambient" (RGB).
    virtual bool setViewColor(std::string_view tag, std::string_view which, uint32_t argb) = 0;

    virtual std::vector<std::string> animations(std::string_view tag) const = 0;
    // By name, or by number (0 the first) when `which` is digits; fps 0: the file's.
    virtual bool playAnimation(std::string_view tag, const std::string& which, bool loop, float fps) = 0;
    virtual void stopAnimation(std::string_view tag) = 0;
    virtual bool animationFinished(std::string_view tag) const = 0;
};

}  // namespace gh
