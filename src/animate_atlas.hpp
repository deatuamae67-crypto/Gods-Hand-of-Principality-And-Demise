// Adobe Animate's texture atlases: Animation.json, with spritemap1.json and
// spritemap1.png (and more spritemaps for a big one) beside it, as Animate's
// "Generate Texture Atlas" writes them, in its long or its optimised (short
// keys) form. Characters of V-Slice (renderType "animateatlas") and of
// Codename Engine mods come as these.
//
// A symbol's timeline has layers of keyframes; a keyframe places pieces of
// the spritemap and other symbols, each with a matrix (and a colour). A frame
// of an animation is flattened here into the pieces it draws, each with the
// matrix and colour multipliers it ends up with, which the scene renderer
// draws like the frames of any other atlas.
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "psych.hpp"

namespace gh::psych {

struct AnimatePiece {
    uint32_t sprite = 0;              // its picture: AnimateAtlas::sprites[sprite]
    float m[6] = {1, 0, 0, 1, 0, 0};  // where it goes: x' = a x + c y + tx, y' = b x + d y + ty
    float mul[4] = {1, 1, 1, 1};      // its colour multipliers: red, green, blue, alpha
};

class AnimateAtlas {
public:
    // The spritemaps' pieces (tex: which spritemap holds each one) and each
    // spritemap's picture as its JSON names it ("spritemap1.png").
    std::vector<AtlasFrame> sprites;
    std::vector<std::string> images;
    double fps = 24;

    // Animation.json and the text of each spritemap*.json, in order.
    bool parse(std::string_view animation, const std::vector<std::string>& spritemaps, std::string* err = nullptr);

    // What an animation plays: a frame label of the main timeline (its
    // frames) or a symbol's whole timeline; labelsFirst: which of the two is
    // looked for first (V-Slice plays labels, Codename symbols). False when
    // neither has that name.
    struct Clip {
        int symbol = -1;  // -1: the main timeline
        int start = 0, length = 0;
    };
    bool find(std::string_view name, bool labelsFirst, Clip& out) const;
    int length(int symbol) const;  // frames of a timeline (-1 the main one)

    // The pieces of a frame of a timeline (-1 the main one), in the order
    // they are drawn; stageMatrix: placed as the main symbol is on Animate's
    // stage (Codename's applyStageMatrix).
    void flatten(int symbol, int frame, bool stageMatrix, std::vector<AnimatePiece>& out) const;

    // How far a frame's pieces reach (x0, y0, x1, y1); false if it has none.
    bool bounds(const std::vector<AnimatePiece>& pieces, float box[4]) const;

private:
    struct Element {
        int32_t sprite = -1, symbol = -1;  // an atlas sprite's instance, or a symbol's
        float m[6] = {1, 0, 0, 1, 0, 0};
        float mul[4] = {1, 1, 1, 1};
        uint8_t loop = 0;  // 0 loops, 1 plays once, 2 one frame
        int32_t first = 0;
    };
    struct Keyframe {
        int32_t index = 0, duration = 1;
        uint32_t el0 = 0, count = 0;  // its elements: elements_[el0, el0 + count)
    };
    struct Layer {
        std::vector<Keyframe> frames;  // by index
    };
    struct Timeline {
        std::vector<Layer> layers;  // top first, as Animate lists them
        int32_t length = 0;
    };
    struct Label {
        std::string name;
        int start = 0, length = 0;
    };
    const Timeline& timeline(int symbol) const { return symbol < 0 ? main_ : symbols_[size_t(symbol)]; }
    void flattenInto(const Timeline& tl, int frame, const float* m, const float* mul, int depth,
                     std::vector<AnimatePiece>& out) const;

    std::vector<Element> elements_;
    std::vector<Timeline> symbols_;
    std::vector<std::string> names_;
    std::unordered_map<std::string, int> ids_;
    Timeline main_;
    std::vector<Label> labels_;
    float stage_[6] = {1, 0, 0, 1, 0, 0};
};

}  // namespace gh::psych
