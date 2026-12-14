// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

#include "app_icon.hpp"

#include <algorithm>
#include <cmath>
#include <vector>

#include "common.hpp"
#include "gfx.hpp"
#include "platform.hpp"

#if defined(__APPLE__) && !defined(GH_IOS)
#include <objc/message.h>
#include <objc/runtime.h>
#endif

namespace gh::appicon {

namespace {

// Pulseforge Rewrite's icon (issue #114: the owner's picture): a white
// crosshair on a dark ground - a ring with a small ring in its middle, a long
// line down from the top into the ring, three short ticks - inside a halo of
// fine dashed circles. Drawn in the units of the owner's picture (600 across).
constexpr Color kGround{35, 34, 31, 255}, kInkWhite{246, 246, 244, 255};

void background(Rectangle /*box*/, Rectangle fill) { DrawRectangleRec(fill, kGround); }

void foreground(Rectangle box) {
    const float u = box.width / 600.0f;
    const Vector2 c{box.x + 0.5f * box.width, box.y + 0.5f * box.width + 49.0f * u};  // the rings' middle
    const float top = box.y + 0.5f * box.width - 267.0f * u;
    // The halo: eight circles of short dashes, some arcs bare, as the picture's.
    uint32_t seed = 0x5EEDu;
    auto rnd = [&]() {
        seed = seed * 1664525u + 1013904223u;
        return float(seed >> 8) / 16777216.0f;
    };
    for (int ring = 0; ring < 8; ++ring) {
        const float r = (148.0f + 8.0f * float(ring)) * u, w = 2.1f * u;
        float a = rnd() * 360.0f;
        const float end = a + 360.0f;
        while (a < end) {
            const float dash = (2.0f + rnd() * 9.0f) * u / r * 57.2958f, gap = (2.5f + rnd() * 10.0f) * u / r * 57.2958f;
            if (rnd() < 0.82f) {
                const float alpha = 0.25f + 0.40f * rnd();
                DrawRing(c, r - w * 0.5f, r + w * 0.5f, a, std::min(a + dash, end), 4, gfx::fade(kInkWhite, alpha));
            } else {
                a += (6.0f + rnd() * 18.0f) * u / r * 57.2958f;  // a bare stretch
            }
            a += dash + gap;
        }
    }
    // The rings, the line from the top and the three ticks.
    DrawRing(c, 115.0f * u, 127.0f * u, 0, 360, 160, kInkWhite);
    DrawRing(c, 19.0f * u, 30.0f * u, 0, 360, 64, kInkWhite);
    const float half = 7.5f * u;
    DrawRectangleRec({c.x - half, top, 2 * half, (c.y - 121.0f * u) - top}, kInkWhite);
    DrawRectangleRec({c.x - half, c.y + 149.0f * u, 2 * half, 69.0f * u}, kInkWhite);
    DrawRectangleRec({c.x - 215.0f * u, c.y - half, 67.0f * u, 2 * half}, kInkWhite);
    DrawRectangleRec({c.x + 148.0f * u, c.y - half, 67.0f * u, 2 * half}, kInkWhite);
}

constexpr int kSuper = 2;  // render textures have no MSAA: draw bigger, then shrink

// Draws into a px x px render texture cleared to `clear` and reads it back.
// `scale`: the icon's square as a part of the picture (Android's layers keep
// the figure inside the middle a launcher shows).
Image capture(int px, Color clear, int layers, float scale) {
    RenderTexture2D rt = LoadRenderTexture(px, px);
    BeginTextureMode(rt);
    ClearBackground(clear);
    const Rectangle fill{0, 0, float(px), float(px)};
    const float side = float(px) * scale, at = (float(px) - side) * 0.5f;
    const Rectangle box{at, at, side, side};
    if (layers & Background) background(box, fill);
    if (layers & Foreground) foreground(box);
    EndTextureMode();
    Image img = LoadImageFromTexture(rt.texture);
    UnloadRenderTexture(rt);
    ImageFlipVertical(&img);
    ImageFormat(&img, PIXELFORMAT_UNCOMPRESSED_R8G8B8A8);
    return img;
}

unsigned char* pixels(Image& img) { return static_cast<unsigned char*>(img.data); }

void makeOpaque(Image& img) {
    unsigned char* p = pixels(img);
    for (int i = 0, n = img.width * img.height; i < n; ++i) p[i * 4 + 3] = 255;
}

// See-through corners: a rounded square (corner radius 20% of the side),
// edges smoothed over a pixel.
void roundCorners(Image& img) {
    const int n = img.width;
    const float r = 0.2f * float(n);
    unsigned char* p = pixels(img);
    for (int y = 0; y < n; ++y)
        for (int x = 0; x < n; ++x) {
            const float fx = float(x) + 0.5f, fy = float(y) + 0.5f;
            const float cx = std::clamp(fx, r, float(n) - r), cy = std::clamp(fy, r, float(n) - r);
            const float d = std::hypot(fx - cx, fy - cy);
            if (d <= r - 0.5f) continue;
            const float cover = saturate(r + 0.5f - d);
            unsigned char& a = p[(y * n + x) * 4 + 3];
            a = static_cast<unsigned char>(std::lround(float(a) * cover));
        }
}

// The foreground alone, with its own transparency: drawn once on black and
// once on white, a pixel's opacity is how little the backdrop shows through
// (the halo's faint dashes included).
Image foregroundAlone(int px, float scale) {
    Image onBlack = capture(px, BLACK, Foreground, scale), onWhite = capture(px, WHITE, Foreground, scale);
    makeOpaque(onBlack);
    makeOpaque(onWhite);
    unsigned char* b = pixels(onBlack);
    const unsigned char* w = pixels(onWhite);
    for (int i = 0, n = px * px; i < n; ++i) {
        int diff = 0;
        for (int k = 0; k < 3; ++k) diff = std::max(diff, int(w[i * 4 + k]) - int(b[i * 4 + k]));
        const int a = std::clamp(255 - diff, 0, 255);
        for (int k = 0; k < 3; ++k) b[i * 4 + k] = a > 0 ? static_cast<unsigned char>(std::min(255, int(b[i * 4 + k]) * 255 / a)) : 0;
        b[i * 4 + 3] = static_cast<unsigned char>(a);
    }
    UnloadImage(onWhite);
    return onBlack;
}

Image renderFor(int size, int layers, bool rounded, float scale = 1.0f) {
    const int px = size * kSuper;
    Image img;
    if (layers == Foreground) {
        img = foregroundAlone(px, scale);
    } else {
        img = capture(px, BLACK, layers, scale);
        makeOpaque(img);  // blending over the cleared target leaves the alpha channel below 1 here and there
        if (rounded) roundCorners(img);
    }
    ImageResize(&img, size, size);
    return img;
}

#if defined(__APPLE__) && !defined(GH_IOS)
// The Dock shows the program's own picture: NSApp.applicationIconImage, set
// through the Objective-C runtime (the program has no app bundle).
void setDockIcon(const Image& img) {
    int bytes = 0;
    unsigned char* png = ExportImageToMemory(img, ".png", &bytes);
    if (!png || bytes <= 0) return;
    using MsgId = id (*)(id, SEL);
    using MsgData = id (*)(id, SEL, const void*, unsigned long);
    using MsgObj = id (*)(id, SEL, id);
    using MsgSet = void (*)(id, SEL, id);
    id data = reinterpret_cast<MsgData>(objc_msgSend)(reinterpret_cast<id>(objc_getClass("NSData")), sel_registerName("dataWithBytes:length:"),
                                                       png, static_cast<unsigned long>(bytes));
    MemFree(png);
    if (!data) return;
    id image = reinterpret_cast<MsgId>(objc_msgSend)(reinterpret_cast<id>(objc_getClass("NSImage")), sel_registerName("alloc"));
    image = reinterpret_cast<MsgObj>(objc_msgSend)(image, sel_registerName("initWithData:"), data);
    if (!image) return;
    id app = reinterpret_cast<MsgId>(objc_msgSend)(reinterpret_cast<id>(objc_getClass("NSApplication")), sel_registerName("sharedApplication"));
    if (app) reinterpret_cast<MsgSet>(objc_msgSend)(app, sel_registerName("setApplicationIconImage:"), image);
    reinterpret_cast<void (*)(id, SEL)>(objc_msgSend)(image, sel_registerName("release"));
}
#endif

}  // namespace

void draw(Rectangle box, int layers) {
    if (layers & Background) background(box, box);
    if (layers & Foreground) foreground(box);
}

Image render(int size, int layers, bool rounded) { return renderFor(size, layers, rounded); }

void applyToWindow() {
    if (platform::kMobile) return;  // the home screen's icon is the app's own (APK, app bundle)
#if defined(_WIN32)
    // The program's own icon resource (GLFW_ICON, src/windows/godshand.rc)
    // is the window's already, with a picture drawn for each size.
#elif defined(__APPLE__) && !defined(GH_IOS)
    Image big = render(512, Both, true);
    setDockIcon(big);
    UnloadImage(big);
#else
    // X11 picks the size it needs from these (Wayland uses the .desktop
    // file's). 128 pixels at most: taskbars and window switchers show less,
    // and the game starts a little sooner.
    static const int kSizes[] = {16, 24, 32, 48, 64, 128};
    std::vector<Image> icons;
    Image big = render(128, Both, true);
    for (int s : kSizes) {
        Image copy = ImageCopy(big);
        if (s != 128) ImageResize(&copy, s, s);
        icons.push_back(copy);
    }
    SetWindowIcons(icons.data(), int(icons.size()));
    for (Image& i : icons) UnloadImage(i);
    UnloadImage(big);
#endif
}

bool exportAll(const std::string& dir) {
    std::string d = dir.empty() ? std::string(".") : dir;
    if (d.back() != '/' && d.back() != '\\') d += '/';
    MakeDirectory(d.c_str());
    bool ok = true;
    auto save = [&](Image img, const std::string& name) {
        ok = ExportImage(img, (d + name).c_str()) && ok;
        UnloadImage(img);
    };
    save(render(1024, Both, true), "icon-1024.png");
    save(render(1024, Both, false), "icon-square-1024.png");
    // Android's adaptive icon: 108 x 108 dp layers of which a launcher shows
    // the middle 72 dp, and the figure stays within the middle 66 dp.
    save(renderFor(1024, Background, false, 72.0f / 108.0f), "android-background-1024.png");
    save(renderFor(1024, Foreground, false, 0.62f), "android-foreground-1024.png");
    return ok;
}

}  // namespace gh::appicon
