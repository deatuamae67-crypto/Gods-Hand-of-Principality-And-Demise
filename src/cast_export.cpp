// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

#include "cast_export.hpp"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <numeric>
#include <unordered_map>
#include <vector>

#include "char_files.hpp"
#include "characters.hpp"
#include "common.hpp"
#include "raylib.h"
#include "rlgl.h"

namespace gh {

namespace {

namespace fs = std::filesystem;

fs::path toPath(const std::string& s) { return fs::path(std::u8string(s.begin(), s.end())); }

bool writeBytes(const std::string& path, const void* data, size_t n) {
    std::error_code ec;
    fs::create_directories(toPath(path).parent_path(), ec);
    std::ofstream f(toPath(path), std::ios::binary | std::ios::trunc);
    if (!f) return false;
    f.write(static_cast<const char*>(data), std::streamsize(n));
    return bool(f);
}
bool writeText(const std::string& path, const std::string& text) { return writeBytes(path, text.data(), text.size()); }

constexpr int kSuper = 2;                      // render textures have no MSAA: drawn twice as large, then shrunk
constexpr int kAreaW = 760, kAreaH = 760;      // the space drawn round a figure (1x)
constexpr float kFeetX = 380, kFeetY = 720;    // where its feet are in it
constexpr double kFps = 24;
constexpr double kT0 = 60.0;                   // the moment drawn (the figures sway and blink with time)
constexpr int kIconW = 300, kIconH = 150;      // Psych's icons: two 150 x 150 pictures, normal and losing

// One picture: straight-alpha RGBA, cut to what is drawn.
struct Pic {
    int w = 0, h = 0;
    int x = 0, y = 0;  // its top-left corner in the area it was drawn in (1x)
    std::vector<unsigned char> px;
};

// What `draw` draws (in 1x units), on black and on white, kSuper times as
// large, made one picture with its own transparency at 1x: a pixel's
// opacity is how little of the ground shows through, its colour what is left
// once the black is taken away. Light added on nothing (a glow round the
// eyes) keeps its colour: of the three colours, the one the white shows
// through least says how opaque it is. crop: cut to what is drawn.
Pic capture(RenderTexture2D& rt, int w, int h, const std::function<void()>& draw, bool crop) {
    Image shot[2];
    for (int k = 0; k < 2; ++k) {
        BeginTextureMode(rt);
        ClearBackground(k == 0 ? BLACK : WHITE);
        rlPushMatrix();
        rlScalef(float(kSuper), float(kSuper), 1.0f);
        draw();
        rlPopMatrix();
        EndTextureMode();
        shot[k] = LoadImageFromTexture(rt.texture);
        ImageFormat(&shot[k], PIXELFORMAT_UNCOMPRESSED_R8G8B8A8);
    }
    const int sw = shot[0].width, sh = shot[0].height;
    const unsigned char* b = static_cast<const unsigned char*>(shot[0].data);
    const unsigned char* wt = static_cast<const unsigned char*>(shot[1].data);
    constexpr int n = kSuper * kSuper;
    std::vector<unsigned char> full(size_t(w) * size_t(h) * 4, 0);
    int x0 = w, y0 = h, x1 = -1, y1 = -1;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            int sb[3] = {0, 0, 0}, sl[3] = {0, 0, 0};
            for (int dy = 0; dy < kSuper; ++dy) {
                const int row = sh - 1 - (y * kSuper + dy);  // a render texture reads back upside down
                if (row < 0) continue;
                const size_t at = (size_t(row) * size_t(sw) + size_t(x) * kSuper) * 4;
                for (int dx = 0; dx < kSuper; ++dx)
                    for (int c = 0; c < 3; ++c) {
                        sb[c] += b[at + size_t(dx) * 4 + size_t(c)];
                        sl[c] += wt[at + size_t(dx) * 4 + size_t(c)];
                    }
            }
            int shows = 255 * n;
            for (int c = 0; c < 3; ++c) shows = std::min(shows, sl[c] - sb[c]);
            const int a = 255 * n - std::clamp(shows, 0, 255 * n);  // times n
            if (a <= n / 2) continue;
            unsigned char* o = &full[(size_t(y) * size_t(w) + size_t(x)) * 4];
            for (int c = 0; c < 3; ++c) o[c] = static_cast<unsigned char>(std::min(255, (sb[c] * 255 + a / 2) / a));
            o[3] = static_cast<unsigned char>(std::min(255, (a + n / 2) / n));
            x0 = std::min(x0, x);
            y0 = std::min(y0, y);
            x1 = std::max(x1, x);
            y1 = std::max(y1, y);
        }
    UnloadImage(shot[0]);
    UnloadImage(shot[1]);
    Pic p;
    if (!crop) {
        p.w = w;
        p.h = h;
        p.px = std::move(full);
        return p;
    }
    if (x1 < 0) {  // nothing drawn: a pixel, so the frame still exists
        p.w = p.h = 1;
        p.x = int(kFeetX);
        p.y = int(kFeetY);
        p.px.assign(4, 0);
        return p;
    }
    p.x = x0;
    p.y = y0;
    p.w = x1 - x0 + 1;
    p.h = y1 - y0 + 1;
    p.px.resize(size_t(p.w) * size_t(p.h) * 4);
    for (int y = 0; y < p.h; ++y)
        std::copy_n(&full[(size_t(y0 + y) * size_t(w) + size_t(x0)) * 4], size_t(p.w) * 4, &p.px[size_t(y) * size_t(p.w) * 4]);
    return p;
}

bool writePng(const std::string& path, int w, int h, std::vector<unsigned char>& px) {
    Image img{px.data(), w, h, 1, PIXELFORMAT_UNCOMPRESSED_R8G8B8A8};
    int bytes = 0;
    unsigned char* png = ExportImageToMemory(img, ".png", &bytes);
    if (!png || bytes <= 0) return false;
    const bool ok = writeBytes(path, png, size_t(bytes));
    MemFree(png);
    return ok;
}

struct Figure {
    CharId id;
    const char* display;
    float scale;    // as the play state draws it (issue #36: as large as FNF's cast)
    bool faceLeft;  // Hype is yours, on the right, looking left (flip_x, as BF's file)
};
const Figure kFigures[] = {
    {CharId::Herald, "Hype", 1.2f, true},
    {CharId::Principality, "Principal P", 1.2f, false},
    {CharId::Hand, "DJ Hand", 1.2f, false},
    {CharId::Demise, "D-Mize", 1.14f, false},
};

// The poses written out: Psych's animation name, its frames' name in the
// atlas, what starts it (0 a beat, 1 a note, 2 a miss), the direction, frames.
struct Pose {
    const char* anim;
    const char* frames;
    int kind, dir, count;
};
// danceLeft and danceRight are the same bounce: the figures bounce on every
// beat, and Psych has a character with both dance on every beat.
const Pose kPoses[] = {
    {"danceLeft", "idle", 0, -1, 10},          {"danceRight", "idle", 0, -1, 10},
    {"singLEFT", "singLEFT", 1, 0, 6},         {"singDOWN", "singDOWN", 1, 1, 6},
    {"singUP", "singUP", 1, 2, 6},             {"singRIGHT", "singRIGHT", 1, 3, 6},
    {"singLEFTmiss", "singLEFTmiss", 2, 0, 6}, {"singDOWNmiss", "singDOWNmiss", 2, 1, 6},
    {"singUPmiss", "singUPmiss", 2, 2, 6},     {"singRIGHTmiss", "singRIGHTmiss", 2, 3, 6},
};

std::string num(long long v) { return std::to_string(v); }

}  // namespace

bool exportCast(const std::string& dirIn, std::string& report, const std::function<void(const std::string&, double)>& progress) {
    std::string dir = dirIn;
    if (!dir.empty() && dir.back() != '/' && dir.back() != '\\') dir += '/';
    report.clear();
    RenderTexture2D rt = LoadRenderTexture(kAreaW * kSuper, kAreaH * kSuper);
    RenderTexture2D iconRt = LoadRenderTexture(kIconW * kSuper, kIconH * kSuper);
    if (!rt.id || !iconRt.id) {
        report = "the graphics card could not draw the figures";
        return false;
    }
    setFigureSurroundings(false);
    bool ok = true;
    std::vector<std::string> written;
    const int figures = int(std::size(kFigures));
    for (int fi = 0; fi < figures && ok; ++fi) {
        const Figure& fig = kFigures[fi];
        const std::string name = castFileName(int(fig.id));
        if (progress) progress(fig.display, double(fi) / figures);
        // Every frame of every pose, the same picture kept once.
        std::vector<Pic> pics;
        std::unordered_map<std::string, std::vector<int>> byBytes;  // a picture's pixels -> its indices
        std::vector<std::vector<int>> poseFrames(std::size(kPoses));
        for (size_t pi = 0; pi < std::size(kPoses); ++pi) {
            const Pose& pose = kPoses[pi];
            if (pi > 0 && std::string(pose.frames) == kPoses[pi - 1].frames) {  // danceRight: danceLeft's frames
                poseFrames[pi] = poseFrames[pi - 1];
                continue;
            }
            for (int k = 0; k < pose.count; ++k) {
                CharacterState st;
                st.id = fig.id;
                st.tint = charColor(fig.id);
                if (pose.kind == 0) st.beat(kT0);
                else if (pose.kind == 1) st.sing(pose.dir, kT0, 0.0);
                else st.miss(pose.dir, kT0);
                const double t = kT0 + k / kFps;
                Pic p = capture(rt, kAreaW, kAreaH, [&] { drawCharacter(st, {kFeetX, kFeetY}, fig.scale, t, fig.faceLeft); }, true);
                std::string key(reinterpret_cast<const char*>(p.px.data()), p.px.size());
                key += num(p.w) + "x" + num(p.h) + "@" + num(p.x) + "," + num(p.y);
                int index = -1;
                for (int j : byBytes[key]) index = j;
                if (index < 0) {
                    index = int(pics.size());
                    byBytes[key].push_back(index);
                    pics.push_back(std::move(p));
                }
                poseFrames[pi].push_back(index);
            }
        }
        // The frame every pose shares (Psych sizes a character from its first
        // frame; all of the same size, no pose needs an offset).
        int ux0 = kAreaW, uy0 = kAreaH, ux1 = 0, uy1 = 0;
        for (const Pic& p : pics) {
            ux0 = std::min(ux0, p.x);
            uy0 = std::min(uy0, p.y);
            ux1 = std::max(ux1, p.x + p.w);
            uy1 = std::max(uy1, p.y + p.h);
        }
        if (ux0 <= 0 || uy0 <= 0 || ux1 >= kAreaW || uy1 >= kAreaH)
            report += std::string(fig.display) + ": a pose reaches the edge of the space drawn; ";
        // Packed in rows, tallest first, two pixels apart.
        std::vector<int> order(pics.size());
        std::iota(order.begin(), order.end(), 0);
        std::sort(order.begin(), order.end(), [&](int a, int b) { return pics[size_t(a)].h != pics[size_t(b)].h ? pics[size_t(a)].h > pics[size_t(b)].h : a < b; });
        std::vector<std::pair<int, int>> at(pics.size());
        auto pack = [&](int width) {
            int x = 0, y = 0, rowH = 0;
            for (int i : order) {
                const Pic& p = pics[size_t(i)];
                if (x > 0 && x + p.w > width) {
                    x = 0;
                    y += rowH + 2;
                    rowH = 0;
                }
                at[size_t(i)] = {x, y};
                x += p.w + 2;
                rowH = std::max(rowH, p.h);
            }
            return y + rowH;
        };
        int atlasW = 2048, atlasH = pack(atlasW);
        if (atlasH > 4096) {
            atlasW = 4096;
            atlasH = pack(atlasW);
        }
        atlasH = std::max(1, atlasH);
        std::vector<unsigned char> atlas(size_t(atlasW) * size_t(atlasH) * 4, 0);
        for (size_t i = 0; i < pics.size(); ++i) {
            const Pic& p = pics[i];
            for (int y = 0; y < p.h; ++y)
                std::copy_n(&p.px[size_t(y) * size_t(p.w) * 4], size_t(p.w) * 4,
                            &atlas[(size_t(at[i].second + y) * size_t(atlasW) + size_t(at[i].first)) * 4]);
        }
        const std::string png = dir + "images/characters/" + name + ".png";
        if (!writePng(png, atlasW, atlasH, atlas)) {
            report = "could not write " + png;
            ok = false;
            break;
        }
        // Sparrow's atlas, as Adobe Animate writes it.
        std::string xml = "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n<TextureAtlas imagePath=\"" + name + ".png\">\n";
        xml += std::string("\t<!-- ") + fig.display + ", one of Pulseforge Rewrite's own figures, written out by the game "
                                                       "(Options > Characters...). -->\n";
        for (size_t pi = 0; pi < std::size(kPoses); ++pi) {
            if (pi > 0 && std::string(kPoses[pi].frames) == kPoses[pi - 1].frames) continue;
            for (size_t k = 0; k < poseFrames[pi].size(); ++k) {
                const int i = poseFrames[pi][k];
                const Pic& p = pics[size_t(i)];
                xml += std::string("\t<SubTexture name=\"") + kPoses[pi].frames + TextFormat("%04d", int(k)) + "\" x=\"" +
                       num(at[size_t(i)].first) + "\" y=\"" + num(at[size_t(i)].second) + "\" width=\"" + num(p.w) + "\" height=\"" +
                       num(p.h) + "\" frameX=\"" + num(-(p.x - ux0)) + "\" frameY=\"" + num(-(p.y - uy0)) + "\" frameWidth=\"" +
                       num(ux1 - ux0) + "\" frameHeight=\"" + num(uy1 - uy0) + "\"/>\n";
            }
        }
        xml += "</TextureAtlas>\n";
        const std::string xmlPath = dir + "images/characters/" + name + ".xml";
        if (!writeText(xmlPath, xml)) {
            report = "could not write " + xmlPath;
            ok = false;
            break;
        }
        // Psych 0.7.3's character file. On Psych's stages the feet come where
        // BF's and Daddy Dearest's are (765 pixels under the stage's place for
        // them, about 210 in from its left).
        const Color bar = charColor(fig.id);
        std::string json = "{\n\t\"animations\": [\n";
        for (size_t pi = 0; pi < std::size(kPoses); ++pi) {
            json += std::string("\t\t{\n\t\t\t\"loop\": false,\n\t\t\t\"offsets\": [0, 0],\n\t\t\t\"anim\": \"") + kPoses[pi].anim +
                    "\",\n\t\t\t\"fps\": 24,\n\t\t\t\"name\": \"" + kPoses[pi].frames + "0\",\n\t\t\t\"indices\": []\n\t\t}" +
                    (pi + 1 < std::size(kPoses) ? ",\n" : "\n");
        }
        json += "\t],\n";
        json += "\t\"vocals_file\": \"\",\n";
        json += "\t\"no_antialiasing\": false,\n";
        json += "\t\"image\": \"characters/" + name + "\",\n";
        json += "\t\"position\": [" + num(std::lround(210 - (kFeetX - ux0))) + ", " + num(std::lround(765 - (kFeetY - uy0))) + "],\n";
        json += "\t\"healthicon\": \"" + name + "\",\n";
        json += std::string("\t\"flip_x\": ") + (fig.faceLeft ? "true" : "false") + ",\n";
        json += "\t\"healthbar_colors\": [" + num(bar.r) + ", " + num(bar.g) + ", " + num(bar.b) + "],\n";
        json += "\t\"camera_position\": [0, 0],\n";
        json += "\t\"sing_duration\": 4,\n";
        json += "\t\"scale\": 1,\n";
        json += std::string("\t\"_editor_isPlayer\": ") + (fig.faceLeft ? "true" : "false") + "\n";
        json += "}\n";
        const std::string jsonPath = dir + "characters/" + name + ".json";
        if (!writeText(jsonPath, json)) {
            report = "could not write " + jsonPath;
            ok = false;
            break;
        }
        // The health bar's picture: the head, then the head losing.
        Pic icon = capture(
            iconRt, kIconW, kIconH,
            [&] {
                for (int i = 0; i < 2; ++i) drawIcon(fig.id, charColor(fig.id), {75.0f + 150.0f * float(i), 75.0f}, 115.0f, i == 1, kT0, false);
            },
            false);
        const std::string iconPath = dir + "images/icons/icon-" + name + ".png";
        if (!writePng(iconPath, icon.w, icon.h, icon.px)) {
            report = "could not write " + iconPath;
            ok = false;
            break;
        }
        written.push_back(name);
    }
    setFigureSurroundings(true);
    UnloadRenderTexture(rt);
    UnloadRenderTexture(iconRt);
    if (!ok) return false;
    if (progress) progress("", 1.0);
    const std::string pack =
        "{\n\t\"name\": \"Pulseforge Cast\",\n"
        "\t\"description\": \"Pulseforge Rewrite's own figures as Psych Engine characters. Change their pictures and files: the "
        "game's songs draw them as changed.\",\n"
        "\t\"restart\": false,\n\t\"runsGlobally\": false,\n\t\"color\": [48, 182, 240]\n}\n";
    const std::string readme =
        "Pulseforge Rewrite's own figures as Psych Engine characters (Options > Characters... wrote them here):\n"
        "hype (Hype), principal-p (Principal P), dj-hand (DJ Hand) and d-mize (D-Mize).\n\n"
        "images/characters/<name>.png and .xml  their poses: a Sparrow atlas, as Adobe Animate and Psych Engine make them.\n"
        "    Change the picture in any picture editor; a pose that grows past its rectangle needs the .xml's numbers changed too.\n"
        "characters/<name>.json  Psych Engine's character file: animations, offsets, scale, health bar colour.\n"
        "    The game's Character Editor (Editors) changes it.\n"
        "images/icons/icon-<name>.png  the health bar's picture: normal on the left, losing on the right.\n\n"
        "While this mod is on (Mods menu), the game's own songs draw the figures from these files, as changed, and\n"
        "Options > Characters... lists them for any song without characters of its own. Written out again, they are replaced.\n";
    if (!writeText(dir + "pack.json", pack) || !writeText(dir + "README.txt", readme)) {
        report = "could not write " + dir + "pack.json";
        return false;
    }
    std::string list;
    for (const std::string& n : written) list += (list.empty() ? "" : ", ") + n;
    report = (report.empty() ? std::string() : report) + "written: " + list + " in " + dir;
    return true;
}

}  // namespace gh
