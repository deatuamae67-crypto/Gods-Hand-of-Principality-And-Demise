// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.
#pragma once

// The game's side of the scripts' 3D (script3d.hpp): the models, the views'
// pictures and the light, drawn with raylib.

#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "raylib.h"
#include "script3d.hpp"

namespace gh {

namespace scene {
class Scene;
}
class SceneRenderer;

class Views3D final : public Script3D {
public:
    Views3D() = default;
    ~Views3D();
    Views3D(const Views3D&) = delete;
    Views3D& operator=(const Views3D&) = delete;

    // A view of w x h pixels (a view of that tag again: its new size, its
    // models kept).
    bool makeView(const std::string& tag, int w, int h) override;
    bool hasView(std::string_view tag) const override { return views_.count(tag) != 0; }
    // A model of a file in `view`, under `tag` (one of that tag replaced).
    bool loadModel(const std::string& tag, const std::string& view, const std::string& path, std::string& err) override;
    bool makeShape(const std::string& tag, const std::string& view, std::string_view shape, float a, float b, float c,
                   std::string& err) override;
    bool hasModel(std::string_view tag) const override { return models_.count(tag) != 0; }
    void removeModel(std::string_view tag) override;
    // A picture (PNG bytes) over the model's every material.
    bool setTexture(std::string_view tag, const std::string& pngBytes, std::string& err) override;

    // Fields: x y z, angleX angleY angleZ (degrees), scaleX scaleY scaleZ,
    // scale (all three), alpha, visible (0/1).
    bool setModelProp(std::string_view tag, std::string_view field, double v) override;
    bool getModelProp(std::string_view tag, std::string_view field, double& v) const override;
    bool setModelColor(std::string_view tag, uint32_t rgb) override;
    // Fields: camX camY camZ, targetX targetY targetZ, upX upY upZ, fov
    // (degrees; the height in units when ortho), ortho (0/1), lightX lightY
    // lightZ (where the sun shines to), lit (0/1: the sun and ambient light,
    // or the models' own colours as they are).
    bool setViewProp(std::string_view tag, std::string_view field, double v) override;
    bool getViewProp(std::string_view tag, std::string_view field, double& v) const override;
    // Colours: "background" (ARGB; 0 = see-through, the default), "light"
    // and "ambient" (RGB).
    bool setViewColor(std::string_view tag, std::string_view which, uint32_t argb) override;

    std::vector<std::string> animations(std::string_view tag) const override;
    // By name, or by number (0 the first) when `which` is digits.
    bool playAnimation(std::string_view tag, const std::string& which, bool loop, float fps) override;
    void stopAnimation(std::string_view tag) override;
    bool animationFinished(std::string_view tag) const override;

    bool any() const { return !views_.empty(); }
    void update(double dt);
    // Draws each view whose sprite is on the stage into its picture, which
    // `r` then shows for the sprite. Outside any canvas.
    void render(const scene::Scene& sc, SceneRenderer& r);
    void clear(SceneRenderer* r = nullptr);

private:
    struct ModelSlot {
        std::string view;
        Model model{};
        Matrix base{};  // the file's own transform
        std::vector<unsigned> textures;  // textures to free with it
        ModelAnimation* anims = nullptr;
        int animCount = 0, anim = -1, animFrame = -1;
        double animTime = 0;
        float animFps = 30;
        bool animLoop = true, animDone = false;
        float pos[3] = {0, 0, 0}, rot[3] = {0, 0, 0}, scale[3] = {1, 1, 1};
        uint32_t color = 0xFFFFFF;
        float alpha = 1;
        bool visible = true;
    };
    struct ViewSlot {
        int w = 0, h = 0;
        RenderTexture2D rt{};
        float cam[3] = {0, 2, 6}, target[3] = {0, 0, 0}, up[3] = {0, 1, 0};
        float fov = 45;
        bool ortho = false, lit = true;
        float lightDir[3] = {-0.4f, -1.0f, -0.6f};
        uint32_t background = 0, light = 0xFFFFFF, ambient = 0x4C4C4C;
        std::vector<std::string> order;  // its models, in the order they came
        bool dirty = true;               // drawn again only when something in it changed
    };
    void touch(std::string_view view);
    bool addModel(const std::string& tag, const std::string& view, Model m, std::string& err);
    void freeModel(ModelSlot& m);
    void useLighting(Model& m);
    ModelSlot* model(std::string_view tag);
    const ModelSlot* model(std::string_view tag) const;
    std::map<std::string, std::unique_ptr<ModelSlot>, std::less<>> models_;
    std::map<std::string, ViewSlot, std::less<>> views_;
    Shader lit_{};
    bool litTried_ = false;
    int locDir_ = -1, locLight_ = -1, locAmbient_ = -1, locLit_ = -1;
};

}  // namespace gh
