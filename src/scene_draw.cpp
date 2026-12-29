// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

#include "scene_draw.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <map>
#include <memory>
#include <thread>

#include <cstdarg>
#include <cstdio>

#include "common.hpp"
#include "gfx.hpp"
#include "platform.hpp"
#include "rlgl.h"
#include "shader_glsl.hpp"

namespace gh {

using scene::Cam;
using scene::Camera;
using scene::Sprite;

namespace {
Color argbColor(uint32_t argb, float alphaMul = 1.0f) {
    const float a = float((argb >> 24) & 255) * alphaMul;
    return Color{(unsigned char)((argb >> 16) & 255), (unsigned char)((argb >> 8) & 255), (unsigned char)(argb & 255),
                 (unsigned char)clampv(a, 0.0f, 255.0f)};
}

struct Xf {  // 2x3 affine transform
    float a = 1, b = 0, c = 0, d = 1, tx = 0, ty = 0;
    Vector2 apply(float x, float y) const { return {a * x + c * y + tx, b * x + d * y + ty}; }
};

// Camera: zoom and rotation about the view centre, then shake and position.
Vector2 camPoint(const Camera& cam, float px, float py) {
    const float cx = scene::kW * 0.5f, cy = scene::kH * 0.5f;
    float dx = (px - cx) * cam.zoom, dy = (py - cy) * cam.zoom;
    if (cam.angle != 0) {
        const float r = cam.angle * float(kPi) / 180.0f, cs = std::cos(r), sn = std::sin(r);
        const float rx = dx * cs - dy * sn, ry = dx * sn + dy * cs;
        dx = rx;
        dy = ry;
    }
    return {cx + dx + cam.shakeX + cam.x, cy + dy + cam.shakeY + cam.y};
}

// 0 normal, 1 add, 2 multiply, 3 screen, 4 subtract (a sprite's blend, its
// colours as they are); 5 to 9 the same for a premultiplied picture - a
// shader's output, as OpenFL blends it (issue #175: a sprite with a shader
// of its own kept its blend mode only as normal).
void setBlend(int& cur, int want) {
    if (cur == want) return;
    rlDrawRenderBatchActive();
    switch (want) {
        case 1: rlSetBlendMode(BLEND_ADDITIVE); break;
        case 2: rlSetBlendMode(BLEND_MULTIPLIED); break;
        case 3: rlSetBlendMode(BLEND_ADD_COLORS); break;
        case 4:  // Flixel's subtract: the background less the sprite
            rlSetBlendFactors(RL_SRC_ALPHA, RL_ONE, RL_FUNC_REVERSE_SUBTRACT);
            rlSetBlendMode(BLEND_CUSTOM);
            break;
        case 5: rlSetBlendMode(BLEND_ALPHA_PREMULTIPLY); break;
        case 6:
            rlSetBlendFactors(RL_ONE, RL_ONE, RL_FUNC_ADD);
            rlSetBlendMode(BLEND_CUSTOM);
            break;
        case 7: rlSetBlendMode(BLEND_MULTIPLIED); break;  // (dst colour, 1 - src alpha): OpenFL's own
        case 8:
            rlSetBlendFactors(RL_ONE, RL_ONE_MINUS_SRC_COLOR, RL_FUNC_ADD);
            rlSetBlendMode(BLEND_CUSTOM);
            break;
        case 9:
            rlSetBlendFactors(RL_ONE, RL_ONE, RL_FUNC_REVERSE_SUBTRACT);
            rlSetBlendMode(BLEND_CUSTOM);
            break;
        default: rlSetBlendMode(BLEND_ALPHA); break;
    }
    cur = want;
}

// The blend of a premultiplied picture of a sprite whose blend mode is b.
int premulBlend(int b) { return b >= 1 && b <= 4 ? 5 + b : 5; }

std::string* g_shaderLog = nullptr;
void captureLog(int level, const char* text, va_list args) {
    if (!g_shaderLog || level < LOG_WARNING) return;
    char buf[2048];
    std::vsnprintf(buf, sizeof buf, text, args);
    *g_shaderLog += buf;
    *g_shaderLog += '\n';
}

// raylib's vertex shader in GLSL ES 3.00: the two stages of a program share a version.
constexpr const char* kVertexEs3 = R"GLSL(#version 300 es
in vec3 vertexPosition;
in vec2 vertexTexCoord;
in vec4 vertexColor;
out vec2 fragTexCoord;
out vec4 fragColor;
uniform mat4 mvp;
void main() {
    fragTexCoord = vertexTexCoord;
    fragColor = vertexColor;
    gl_Position = mvp * vec4(vertexPosition, 1.0);
}
)GLSL";

Shader loadQuiet(const char* vs, const char* fs, std::string& log) {
    g_shaderLog = &log;
    SetTraceLogCallback(captureLog);
    Shader sh = LoadShaderFromMemory(vs, fs);
    SetTraceLogCallback(nullptr);
    g_shaderLog = nullptr;
    return sh;
}

bool compiled(const Shader& sh) { return sh.id != 0 && sh.id != rlGetShaderIdDefault(); }

// Does this OpenGL ES context take GLSL ES 3.00? raylib asks Android for
// ES 2 and the drivers of nearly every device give an ES 3 context, which
// does. Tried once.
bool es3Shaders() {
    static int state = -1;
    if (state < 0) {
        std::string ignored;
        Shader t = loadQuiet(kVertexEs3,
                             "#version 300 es\nprecision mediump float;\nin vec2 fragTexCoord;\nin vec4 fragColor;\n"
                             "out vec4 o;\nvoid main() { o = fragColor; }\n",
                             ignored);
        state = compiled(t) ? 1 : 0;
        if (state) UnloadShader(t);
    }
    return state == 1;
}
}  // namespace

Shader loadOpenflShader(const std::string& frag, std::vector<UniformDefault>* defaults, std::string* log) {
    const int gl = rlGetVersion();
    struct Try {
        Glsl target;
        bool types;
    };
    std::vector<Try> tries;
    if (gl == RL_OPENGL_ES_20 || gl == RL_OPENGL_ES_30) {
        if (es3Shaders()) tries.push_back({Glsl::Es300, true});
        tries.push_back({Glsl::Es100, true});
        tries.push_back({Glsl::Es100, false});
    } else {
        tries.push_back({gl == RL_OPENGL_21 ? Glsl::Legacy120 : Glsl::Core330, false});
    }
    Shader sh{};
    std::string first;
    for (const Try& t : tries)
        for (const bool turnTrig : {true, false}) {
            std::vector<UniformDefault> defs;
            const std::string glsl = translateShader(frag, t.target, &defs, t.types, turnTrig);
            std::string msg;
            sh = loadQuiet(t.target == Glsl::Es300 ? kVertexEs3 : nullptr, glsl.c_str(), msg);
            if (compiled(sh)) {
                if (defaults) *defaults = std::move(defs);
                if (log) log->clear();
                return sh;
            }
            if (first.empty()) first = std::move(msg);
            // Issue #261's full-precision sin and cos: tried without only where
            // the shader has them (a macro with sin in a const's value).
            if (glsl.find("gh_sinTurn") == std::string::npos && glsl.find("gh_cosTurn") == std::string::npos) break;
        }
    if (log) *log = std::move(first);
    return sh;
}

SceneRenderer::~SceneRenderer() { clear(); }

SceneRenderer::CompiledShader* SceneRenderer::shaderFor(const scene::Scene& sc, const std::string& name) {
    auto it = shaders_.find(name);
    if (it != shaders_.end()) return &it->second;
    CompiledShader& cs = shaders_[name];
    auto src = sc.shaderSources.find(name);
    if (src == sc.shaderSources.end() || src->second.frag.empty()) {
        errors.push_back("shader " + name + ": no fragment shader");
        return &cs;
    }
    compile(cs, name, src->second.frag);
    return &cs;
}

SceneRenderer::CompiledShader* SceneRenderer::colorTransformShader() {
    static const std::string kName = "\x01" "colorTransform";  // no mod's shader file has this name
    auto it = shaders_.find(kName);
    if (it != shaders_.end()) return it->second.ok ? &it->second : nullptr;
    CompiledShader& cs = shaders_[kName];
    compile(cs, "colorTransform", "#pragma header\nvoid main() { gl_FragColor = flixel_texture2D(bitmap, openfl_TextureCoordv); }\n");
    return cs.ok ? &cs : nullptr;
}

void SceneRenderer::setColorTransform(CompiledShader& cs, const scene::Sprite* s) {
    float mulM1[4] = {0, 0, 0, 0}, off[4] = {0, 0, 0, 0};
    if (s && s->colorTransformed()) {
        // With multipliers of its own, the tint goes in them (the vertex colour is then white).
        if (s->ctOwn)
            for (int c = 0; c < 3; ++c) mulM1[c] = s->ctMul[c] - 1.0f;
        mulM1[3] = s->ctMul[3] - 1.0f;
        for (int c = 0; c < 4; ++c) off[c] = s->ctOff[c] / 255.0f;
    }
    if (int l = loc(cs, "gh_ctMulM1"); l >= 0) SetShaderValue(cs.sh, l, mulM1, SHADER_UNIFORM_VEC4);
    if (int l = loc(cs, "gh_ctOff"); l >= 0) SetShaderValue(cs.sh, l, off, SHADER_UNIFORM_VEC4);
}

void SceneRenderer::compile(CompiledShader& cs, const std::string& name, const std::string& frag) {
    std::vector<UniformDefault> defaults;  // initial values GLSL ES cannot hold
    std::string log;
    cs.sh = loadOpenflShader(frag, &defaults, &log);
    cs.ok = compiled(cs.sh);
    if (cs.ok)
        for (const UniformDefault& d : defaults) {
            const int l = GetShaderLocation(cs.sh, d.name.c_str());
            const int n = int(d.values.size());
            if (l < 0 || n < 1 || n > 4) continue;
            if (d.isInt) {
                int v[4] = {};
                for (int i = 0; i < n; ++i) v[i] = int(d.values[size_t(i)]);
                SetShaderValue(cs.sh, l, v, SHADER_UNIFORM_INT + n - 1);
            } else {
                SetShaderValue(cs.sh, l, d.values.data(), SHADER_UNIFORM_FLOAT + n - 1);
            }
        }
    if (!cs.ok) {
        // Keep the compiler's own message (first error line).
        std::string first;
        size_t p = log.find("ERROR");
        if (p == std::string::npos) p = log.find("error");
        if (p != std::string::npos) first = log.substr(p, log.find('\n', p) - p);
        errors.push_back("shader " + name + " failed to compile" + (first.empty() ? "" : ": " + first));
    }
}

int SceneRenderer::loc(CompiledShader& cs, const std::string& name) {
    auto it = cs.locs.find(name);
    if (it != cs.locs.end()) return it->second;
    const int l = GetShaderLocation(cs.sh, name.c_str());
    cs.locs[name] = l;
    return l;
}

void SceneRenderer::setXform(CompiledShader& cs, Xform x) {
    const int t = x != Xform::None ? 1 : 0, c = x == Xform::Color ? 1 : 0;
    if (int l = loc(cs, "hasTransform"); l >= 0) SetShaderValue(cs.sh, l, &t, SHADER_UNIFORM_INT);
    if (int l = loc(cs, "hasColorTransform"); l >= 0) SetShaderValue(cs.sh, l, &c, SHADER_UNIFORM_INT);
}

void SceneRenderer::applyUniforms(CompiledShader& cs, const scene::ShaderInstance& inst, float texW, float texH,
                                  bool renderTexture, const scene::Scene& sc, Xform x) {
    const float size[2] = {texW, texH};
    if (int l = loc(cs, "openfl_TextureSize"); l >= 0) SetShaderValue(cs.sh, l, size, SHADER_UNIFORM_VEC2);
    const float flip = renderTexture ? 1.0f : 0.0f, premul = renderTexture ? 0.0f : 1.0f;
    if (int l = loc(cs, "gh_flipY"); l >= 0) SetShaderValue(cs.sh, l, &flip, SHADER_UNIFORM_FLOAT);
    if (int l = loc(cs, "gh_premul"); l >= 0) SetShaderValue(cs.sh, l, &premul, SHADER_UNIFORM_FLOAT);
    setXform(cs, x);
    setColorTransform(cs, nullptr);
    for (const auto& [name, v] : inst.floats) {
        const int l = loc(cs, name);
        if (l < 0 || v.empty()) continue;
        static const int types[] = {SHADER_UNIFORM_FLOAT, SHADER_UNIFORM_VEC2, SHADER_UNIFORM_VEC3, SHADER_UNIFORM_VEC4};
        if (v.size() <= 4) SetShaderValue(cs.sh, l, v.data(), types[v.size() - 1]);
        else SetShaderValueV(cs.sh, l, v.data(), SHADER_UNIFORM_FLOAT, int(v.size()));
    }
    for (const auto& [name, v] : inst.ints) {
        const int l = loc(cs, name);
        if (l < 0 || v.empty()) continue;
        static const int types[] = {SHADER_UNIFORM_INT, SHADER_UNIFORM_IVEC2, SHADER_UNIFORM_IVEC3, SHADER_UNIFORM_IVEC4};
        if (v.size() <= 4) SetShaderValue(cs.sh, l, v.data(), types[v.size() - 1]);
        else SetShaderValueV(cs.sh, l, v.data(), SHADER_UNIFORM_INT, int(v.size()));
    }
    for (const auto& [name, key] : inst.samplers) {
        const int l = loc(cs, name);
        if (l < 0) continue;
        scene::GraphicPtr g = const_cast<scene::Scene&>(sc).gfx.image(key);
        if (!g || g->files.empty()) continue;
        if (Texture2D* t = texture(g->files[0])) SetShaderValueTexture(cs.sh, l, *t);
    }
}

void SceneRenderer::drawFiltered(scene::Scene& sc, const std::vector<scene::ShaderPtr>& filters, const RenderTexture2D& src,
                                 Rectangle dest) {
    const float w = float(src.texture.width), h = float(src.texture.height);
    std::vector<CompiledShader*> chain;
    std::vector<const scene::ShaderInstance*> insts;
    for (const scene::ShaderPtr& f : filters) {
        if (!f) continue;
        CompiledShader* cs = shaderFor(sc, f->name);
        if (cs && cs->ok) { chain.push_back(cs); insts.push_back(f.get()); }
    }
    rlDrawRenderBatchActive();
    // Drawn bigger than its picture (Options > Shader resolution): the
    // shaders work on the picture's own pixels, and it is scaled up smoothly
    // once at the end - the last shader drawing straight over the screen ran
    // on every pixel of it, whatever the picture's size.
    const bool scaled = std::fabs(dest.width - w) > 0.5f || std::fabs(dest.height - h) > 0.5f;
    auto present = [&](const Texture2D& t) {
        if (scaled) SetTextureFilter(t, TEXTURE_FILTER_BILINEAR);
        rlSetBlendMode(BLEND_ALPHA_PREMULTIPLY);
        DrawTexturePro(t, {0, 0, w, -h}, dest, {0, 0}, 0, WHITE);
        rlDrawRenderBatchActive();
        rlSetBlendMode(BLEND_ALPHA);
        if (scaled) SetTextureFilter(t, TEXTURE_FILTER_POINT);  // the shaders read whole pixels, as at full size
    };
    if (chain.empty()) {
        present(src.texture);
        return;
    }
    const Texture2D* in = &src.texture;
    int k = 0;
    for (size_t i = 0; i < chain.size(); ++i) {
        const bool toScreen = i + 1 == chain.size() && !scaled;
        if (!toScreen) {
            RenderTexture2D& rt = pingPong_[k];
            if (!rt.id || rt.texture.width != int(w) || rt.texture.height != int(h)) {
                if (rt.id) UnloadRenderTexture(rt);
                rt = LoadRenderTexture(int(w), int(h));
            }
            gfx::beginTexture(rt);
            ClearBackground(BLANK);
        }
        BeginShaderMode(chain[i]->sh);
        applyUniforms(*chain[i], *insts[i], w, h, true, sc, Xform::None);  // a camera's: Flixel's hasTransform false
        rlSetBlendMode(BLEND_ALPHA_PREMULTIPLY);
        DrawTexturePro(*in, {0, 0, w, -h}, toScreen ? dest : Rectangle{0, 0, w, h}, {0, 0}, 0, WHITE);
        rlDrawRenderBatchActive();
        EndShaderMode();
        rlSetBlendMode(BLEND_ALPHA);
        if (!toScreen) {
            gfx::endTexture();
            in = &pingPong_[k].texture;
            k ^= 1;
        }
    }
    if (scaled) present(*in);
}

// ------------------------------------------------- pictures kept uploaded --

namespace {

struct KeptTexture {
    Texture2D tex{};
    int filter = 1;
    uintmax_t size = 0;
    std::filesystem::file_time_type mtime{};
};

std::map<std::string, KeptTexture>& keptTextures() {
    static std::map<std::string, KeptTexture> m;
    return m;
}

// How much stays uploaded between songs: a phone shares its memory with the
// graphics, so less there.
size_t keptBudget() { return platform::kMobile ? (size_t(640) << 20) : (size_t(2048) << 20); }

size_t texBytes(const Texture2D& t) { return size_t(std::max(0, t.width)) * size_t(std::max(0, t.height)) * 4; }

bool fileStamp(const std::string& f, uintmax_t& size, std::filesystem::file_time_type& mtime) {
    std::error_code ec;
    size = std::filesystem::file_size(f, ec);
    if (ec) return false;
    mtime = std::filesystem::last_write_time(f, ec);
    return !ec;
}

}  // namespace

void SceneRenderer::releaseKept() {
    if (IsWindowReady())
        for (auto& kv : keptTextures())
            if (kv.second.tex.id) UnloadTexture(kv.second.tex);
    keptTextures().clear();
}

bool SceneRenderer::takeKept(const std::string& file) {
    auto& kept = keptTextures();
    auto it = kept.find(file);
    if (it == kept.end()) return false;
    uintmax_t size = 0;
    std::filesystem::file_time_type mtime{};
    if (!fileStamp(file, size, mtime) || size != it->second.size || mtime != it->second.mtime) {  // changed since
        if (it->second.tex.id) UnloadTexture(it->second.tex);
        kept.erase(it);
        return false;
    }
    tex_[file] = it->second.tex;
    filter_[file] = it->second.filter;
    kept.erase(it);
    return true;
}

void SceneRenderer::clear() {
    if (!IsWindowReady()) return;
    for (auto& kv : shaders_)
        if (kv.second.ok) UnloadShader(kv.second.sh);
    shaders_.clear();
    for (RenderTexture2D& rt : pingPong_)
        if (rt.id) { UnloadRenderTexture(rt); rt = RenderTexture2D{}; }
    for (auto& kv : layers_)
        for (RenderTexture2D& rt : kv.second.rt)
            if (rt.id) UnloadRenderTexture(rt);
    layers_.clear();
    // The pictures stay uploaded for whatever loads next (see releaseKept).
    auto& kept = keptTextures();
    size_t used = 0;
    for (const auto& kv : kept) used += texBytes(kv.second.tex);
    for (auto& kv : tex_) {
        if (!kv.second.id) continue;
        if (auto old = kept.find(kv.first); old != kept.end()) {
            used -= texBytes(old->second.tex);
            UnloadTexture(old->second.tex);
            kept.erase(old);
        }
        KeptTexture k;
        k.tex = kv.second;
        if (auto f = filter_.find(kv.first); f != filter_.end()) k.filter = f->second;
        const size_t bytes = texBytes(kv.second);
        if (used + bytes <= keptBudget() && fileStamp(kv.first, k.size, k.mtime)) {
            kept[kv.first] = k;
            used += bytes;
        } else {
            UnloadTexture(kv.second);
        }
    }
    tex_.clear();
    filter_.clear();
    for (auto& kv : fonts_)
        if (kv.second.texture.id) UnloadFont(kv.second);
    fonts_.clear();
}

Texture2D* SceneRenderer::texture(const std::string& file) {
    if (auto d = dynamic_.find(file); d != dynamic_.end()) return d->second.id ? &d->second : nullptr;
    if (file.rfind("video:", 0) == 0) return nullptr;
    auto it = tex_.find(file);
    if (it != tex_.end()) return it->second.id ? &it->second : nullptr;
    if (takeKept(file)) return &tex_[file];
    std::string bytes;
    Image img{};
    if (scene::readFile(file, bytes) && !bytes.empty())
        img = LoadImageFromMemory(".png", reinterpret_cast<const unsigned char*>(bytes.data()), int(bytes.size()));
    return store(file, img);
}

Texture2D* SceneRenderer::store(const std::string& file, Image img) {
    Texture2D t{};
    if (img.data) {
        t = LoadTextureFromImage(img);
        UnloadImage(img);
        SetTextureFilter(t, TEXTURE_FILTER_BILINEAR);
    }
    tex_[file] = t;
    filter_[file] = 1;
    return t.id ? &tex_[file] : nullptr;
}

Font* SceneRenderer::font(const std::string& file) {
    if (file.empty()) return nullptr;
    auto it = fonts_.find(file);
    if (it != fonts_.end()) return it->second.texture.id ? &it->second : nullptr;
    Font f{};
    std::string bytes;
    std::string ext = toLower(file.substr(file.find_last_of('.') == std::string::npos ? file.size() : file.find_last_of('.')));
    if (scene::readFile(file, bytes) && !bytes.empty() && (ext == ".ttf" || ext == ".otf"))
        f = LoadFontFromMemory(ext.c_str(), reinterpret_cast<const unsigned char*>(bytes.data()), int(bytes.size()), 64,
                               nullptr, 0);
    if (f.texture.id) SetTextureFilter(f.texture, TEXTURE_FILTER_BILINEAR);
    fonts_[file] = f;
    return f.texture.id ? &fonts_[file] : nullptr;
}

void SceneRenderer::preload(scene::Scene& sc) {
    const auto t0 = std::chrono::steady_clock::now();
    std::vector<std::string> todo;
    int kept = 0;
    for (const std::string& f : sc.gfx.pngFiles()) {
        if (tex_.count(f) || dynamic_.count(f) || f.rfind("video:", 0) == 0) continue;
        if (takeKept(f)) ++kept;
        else todo.push_back(f);
    }
    // What the last song left and this one does not use goes before the new
    // pictures take room.
    releaseKept();
    lastPreloadCount = int(todo.size());
    lastPreloadKept = kept;
    // Reading and decoding a picture is the slow part and needs no graphics
    // context: every core takes the next one; only the upload stays here.
    struct Slot {
        Image img{};
        std::atomic<bool> done{false};
    };
    std::unique_ptr<Slot[]> slots(new Slot[todo.size() ? todo.size() : 1]);
    std::atomic<size_t> next{0};
    const size_t workers = std::min<size_t>(todo.size(), std::clamp(std::thread::hardware_concurrency(), 1u, 8u));
    std::vector<std::thread> pool;
    for (size_t w = 0; w < workers; ++w)
        pool.emplace_back([&] {
            for (size_t i; (i = next.fetch_add(1)) < todo.size();) {
                std::string bytes;
                if (scene::readFile(todo[i], bytes) && !bytes.empty())
                    slots[i].img = LoadImageFromMemory(".png", reinterpret_cast<const unsigned char*>(bytes.data()), int(bytes.size()));
                slots[i].done.store(true, std::memory_order_release);
            }
        });
    for (size_t i = 0; i < todo.size(); ++i) {
        while (!slots[i].done.load(std::memory_order_acquire)) std::this_thread::sleep_for(std::chrono::microseconds(100));
        store(todo[i], slots[i].img);
    }
    for (std::thread& t : pool) t.join();
    lastPreloadMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
}

Vector2 SceneRenderer::toScreen(const Camera& c, float x, float y, float sfx, float sfy) {
    return camPoint(c, x - c.scrollX * sfx, y - c.scrollY * sfy);
}

void SceneRenderer::drawSprite(const Sprite& s, const Camera& cam) {
    if (!s.repeatAxes) {
        drawSpriteAt(s, cam, 0, 0);
        return;
    }
    // FlxBackdrop (issue #212): copies of the picture over the camera's whole
    // view on its repeat axes, (frame + spacing) * scale apart, as
    // flixel-addons draws one.
    if (!s.graphic || s.graphic->frames.empty() || s.scaleX == 0 || s.scaleY == 0 || cam.zoom == 0) return;
    const float stepX = (s.frameW + s.spacingX) * std::fabs(s.scaleX), stepY = (s.frameH + s.spacingY) * std::fabs(s.scaleY);
    // Where the sprite itself would go, before the camera (as drawSpriteAt places it)...
    const float rad = s.angle * float(kPi) / 180.0f, cs = std::cos(rad), sn = std::sin(rad);
    const float px = s.x - cam.scrollX * s.scrollX - s.offsetX + s.originX;
    const float py = s.y - cam.scrollY * s.scrollY - s.offsetY + s.originY;
    float bx0 = 1e30f, bx1 = -1e30f, by0 = 1e30f, by1 = -1e30f;
    for (int k = 0; k < 4; ++k) {
        const float ux = ((k == 1 || k == 2 ? s.frameW : 0.0f) - s.originX) * s.scaleX;
        const float uy = ((k >= 2 ? s.frameH : 0.0f) - s.originY) * s.scaleY;
        const float wx = px + ux * cs - uy * sn, wy = py + ux * sn + uy * cs;
        bx0 = std::min(bx0, wx), bx1 = std::max(bx1, wx), by0 = std::min(by0, wy), by1 = std::max(by1, wy);
    }
    // ...and the camera's view in the same space: the screen's corners taken
    // back through the camera's zoom, angle, shake and position.
    const float cx = scene::kW * 0.5f, cy = scene::kH * 0.5f;
    const float car = -cam.angle * float(kPi) / 180.0f, cc = std::cos(car), csn = std::sin(car);
    float vx0 = 1e30f, vx1 = -1e30f, vy0 = 1e30f, vy1 = -1e30f;
    for (int k = 0; k < 4; ++k) {
        const float dx = (k == 1 || k == 2 ? float(scene::kW) : 0.0f) - cx - cam.shakeX - cam.x;
        const float dy = (k >= 2 ? float(scene::kH) : 0.0f) - cy - cam.shakeY - cam.y;
        const float wx = cx + (dx * cc - dy * csn) / cam.zoom, wy = cy + (dx * csn + dy * cc) / cam.zoom;
        vx0 = std::min(vx0, wx), vx1 = std::max(vx1, wx), vy0 = std::min(vy0, wy), vy1 = std::max(vy1, wy);
    }
    double i0 = 0, i1 = 0, j0 = 0, j1 = 0;
    if ((s.repeatAxes & 1) && stepX > 0.5f) {
        i0 = std::ceil((double(vx0) - bx1) / stepX);
        i1 = std::floor((double(vx1) - bx0) / stepX);
    }
    if ((s.repeatAxes & 2) && stepY > 0.5f) {
        j0 = std::ceil((double(vy0) - by1) / stepY);
        j1 = std::floor((double(vy1) - by0) / stepY);
    }
    if (i1 < i0 || j1 < j0) return;  // no copy in view
    // At most 4096 copies (a picture a few pixels wide on a far zoomed-out camera).
    const double cols = std::min(i1 - i0 + 1, 4096.0);
    i1 = i0 + cols - 1;
    j1 = j0 + std::min(j1 - j0 + 1, std::floor(4096.0 / cols)) - 1;
    for (double j = j0; j <= j1; ++j)
        for (double i = i0; i <= i1; ++i) drawSpriteAt(s, cam, float(i * stepX), float(j * stepY));
}

// Codename Engine's zoomFactor: the sprite drawn as if the camera's zoom
// were 1 + (zoom - 1) * zoomFactor, by scaling it and its scroll factor.
static void zoomFactored(const Sprite& s, const Camera& cam, float& sclX, float& sclY, float& sfX, float& sfY) {
    if (s.zoomFactor == 1 || !(cam.zoom > 0)) return;
    const float want = 1 + (cam.zoom - 1) * s.zoomFactor, diff = want / cam.zoom;
    if (!(diff > 0) || !std::isfinite(diff)) return;
    sclX *= diff, sclY *= diff, sfX /= diff, sfY /= diff;
}

void SceneRenderer::drawSpriteAt(const Sprite& s, const Camera& cam, float addX, float addY) {
    if (!s.graphic || s.graphic->frames.empty()) return;
    const float alpha = s.alpha * cam.alpha;
    if (alpha <= 0.002f || s.scaleX == 0 || s.scaleY == 0) return;
    const scene::Graphic& g = *s.graphic;
    const psych::AtlasFrame& f = g.frames[size_t(clampv(s.frame, 0, int(g.frames.size()) - 1))];
    if (g.animate) {
        drawAnimate(s, cam, addX, addY, size_t(clampv(s.frame, 0, int(g.frames.size()) - 1)), alpha);
        return;
    }

    Texture2D* tex = nullptr;
    bool upsideDown = false;  // a 3D view's render texture
    if (!g.solid) {
        if (f.tex >= g.files.size()) return;
        const std::string& file = g.files[f.tex];
        tex = texture(file);
        if (!tex) return;
        upsideDown = !upsideDown_.empty() && upsideDown_.count(file);
        const int want = s.antialiasing && smoothScaling ? 1 : 0;
        int& cur = filter_[file];
        if (cur != want) {
            rlDrawRenderBatchActive();
            SetTextureFilter(*tex, want ? TEXTURE_FILTER_BILINEAR : TEXTURE_FILTER_POINT);
            cur = want;
        }
    }

    // The frame's rectangle in the image, cut to the image as Flixel's
    // FlxFramesCollection.checkFrame does: atlases whose last frames run past
    // the image's edge would otherwise show the opposite side of the image.
    float rx = f.x, ry = f.y, rw = f.w, rh = f.h;
    if (tex) {
        const float tw = float(tex->width), th = float(tex->height);
        const float x0 = clampv(rx, 0.0f, tw), y0 = clampv(ry, 0.0f, th);
        rw = clampv(rx + rw, 0.0f, tw) - x0;
        rh = clampv(ry + rh, 0.0f, th) - y0;
        rx = x0;
        ry = y0;
        if (rw <= 0 || rh <= 0) return;
    }

    // Frame-local rectangle (inside the untrimmed source box), with flips.
    const float dw = f.rotated ? rh : rw, dh = f.rotated ? rw : rh;
    const float ox = -f.fx, oy = -f.fy;
    float lx[4] = {ox, ox + dw, ox + dw, ox};  // TL, TR, BR, BL
    float ly[4] = {oy, oy, oy + dh, oy + dh};
    if (s.flipX)
        for (float& v : lx) v = f.fw - v;
    if (s.flipY)
        for (float& v : ly) v = f.fh - v;

    // Sprite transform (Flixel drawComplex), then the camera.
    const float rad = s.angle * float(kPi) / 180.0f, cs = std::cos(rad), sn = std::sin(rad);
    float sclX = s.scaleX, sclY = s.scaleY, sfX = s.scrollX, sfY = s.scrollY;
    zoomFactored(s, cam, sclX, sclY, sfX, sfY);
    const float px = s.x + addX - cam.scrollX * sfX - s.offsetX + s.originX;
    const float py = s.y + addY - cam.scrollY * sfY - s.offsetY + s.originY;
    Vector2 pts[4];
    for (int i = 0; i < 4; ++i) {
        const float ux = (lx[i] - s.originX) * sclX, uy = (ly[i] - s.originY) * sclY;
        pts[i] = camPoint(cam, px + ux * cs - uy * sn, py + ux * sn + uy * cs);
    }

    // Texture coordinates for TL, TR, BR, BL of the displayed frame.
    float u[4], v[4];
    if (tex) {
        const float tw = float(tex->width), th = float(tex->height);
        const float x0 = rx / tw, y0 = ry / th, x1 = (rx + rw) / tw, y1 = (ry + rh) / th;
        if (!f.rotated) {
            u[0] = x0; v[0] = y0; u[1] = x1; v[1] = y0; u[2] = x1; v[2] = y1; u[3] = x0; v[3] = y1;
        } else {  // stored rotated 90 degrees clockwise
            u[0] = x1; v[0] = y0; u[1] = x1; v[1] = y1; u[2] = x0; v[2] = y1; u[3] = x0; v[3] = y0;
        }
        if (upsideDown)
            for (float& t : v) t = 1.0f - t;
    } else {
        // makeGraphic: a bitmap of its own in Flixel, so a shader on it sees
        // openfl_TextureCoordv run from 0 to 1 across the sprite (sampling the
        // 1x1 white texture anywhere gives the same colour).
        u[0] = 0; v[0] = 0; u[1] = 1; v[1] = 0; u[2] = 1; v[2] = 1; u[3] = 0; v[3] = 1;
    }

    // Shader layers: the picture prepareShaderLayers made this frame, drawn
    // where the frame goes (premultiplied, the camera's alpha on top).
    if (!s.moreShaders.empty()) {
        auto it = layers_.find(&s);
        if (it != layers_.end() && it->second.frame == layerFrame_ && it->second.result >= 0) {
            const Texture2D& lt = it->second.rt[it->second.result].texture;
            const unsigned char ca = (unsigned char)clampv(cam.alpha * 255.0f, 0.0f, 255.0f);
            const float lu[4] = {0, 1, 1, 0}, lv[4] = {1, 1, 0, 0};  // a render texture is upside down
            setBlend(blend_, premulBlend(s.blend));
            rlSetTexture(lt.id);
            rlBegin(RL_QUADS);
            rlColor4ub(ca, ca, ca, ca);
            rlNormal3f(0, 0, 1);
            const int order[4] = {0, 3, 2, 1};
            for (int k : order) {
                rlTexCoord2f(lu[k], lv[k]);
                rlVertex2f(pts[k].x, pts[k].y);
            }
            rlEnd();
            rlSetTexture(0);
            return;
        }
    }

    // A colour transform with multipliers of its own carries the tint itself.
    const bool ct = s.colorTransformed();
    uint32_t tint = ct && s.ctOwn ? 0xFFFFFFu : s.color & 0xFFFFFF;
    Color col;
    if (g.solid) {
        const uint32_t sc = g.solidColor;
        auto mul = [&](int sh) { return (unsigned char)(((sc >> sh) & 255) * ((tint >> sh) & 255) / 255); };
        col = Color{mul(16), mul(8), mul(0), (unsigned char)clampv(float((sc >> 24) & 255) * alpha, 0.0f, 255.0f)};
    } else {
        col = argbColor(0xFF000000u | tint, alpha);
    }
    CompiledShader* shp = nullptr;
    if (s.shader && sc_) {
        shp = shaderFor(*sc_, s.shader->name);
        if (shp && !shp->ok) shp = nullptr;
    }
    if (shp) {
        // Shader output is premultiplied (OpenFL style).
        rlDrawRenderBatchActive();
        BeginShaderMode(shp->sh);
        // openfl_TextureSize: the bitmap's size (a makeGraphic's own width and height).
        // As Flixel: the whole colour transform only for a sprite with a colour
        // (its tint, its solid colour, its colorTransform), else its alpha.
        const bool coloured = ct || col.r != 255 || col.g != 255 || col.b != 255;
        applyUniforms(*shp, *s.shader, tex ? float(tex->width) : std::max(1.0f, f.w), tex ? float(tex->height) : std::max(1.0f, f.h),
                      false, *sc_, coloured ? Xform::Color : Xform::Alpha);
        if (ct) setColorTransform(*shp, &s);
        setBlend(blend_, premulBlend(s.blend));
    } else if (CompiledShader* cts = ct ? colorTransformShader() : nullptr) {
        // No shader of its own: the colour transform's, premultiplied as a mod's shader is.
        shp = cts;
        rlDrawRenderBatchActive();
        BeginShaderMode(shp->sh);
        const float premul = 1.0f;
        if (int l = loc(*shp, "gh_premul"); l >= 0) SetShaderValue(shp->sh, l, &premul, SHADER_UNIFORM_FLOAT);
        setXform(*shp, Xform::Color);
        setColorTransform(*shp, &s);
        setBlend(blend_, premulBlend(s.blend));
    } else {
        setBlend(blend_, s.blend);
    }
    rlSetTexture(tex ? tex->id : rlGetTextureIdDefault());
    rlBegin(RL_QUADS);
    rlColor4ub(col.r, col.g, col.b, col.a);
    rlNormal3f(0, 0, 1);
    const int order[4] = {0, 3, 2, 1};  // TL, BL, BR, TR (raylib's winding)
    for (int k : order) {
        rlTexCoord2f(u[k], v[k]);
        rlVertex2f(pts[k].x, pts[k].y);
    }
    rlEnd();
    rlSetTexture(0);
    if (shp) {
        rlDrawRenderBatchActive();
        EndShaderMode();
    }
}

void SceneRenderer::drawAnimate(const Sprite& s, const Camera& cam, float addX, float addY, size_t frame, float alpha) {
    const scene::Graphic& g = *s.graphic;
    if (frame >= g.pieces.size() || frame >= g.frames.size() || g.pieces[frame].empty()) return;
    const psych::AnimateAtlas& atlas = *g.animate;
    const psych::AtlasFrame& box = g.frames[frame];
    const std::vector<psych::AnimatePiece>& pieces = g.pieces[frame];

    // The sprite's colour (as a sprite's), each piece's multipliers on it.
    const bool ct = s.colorTransformed();
    const uint32_t tint = ct && s.ctOwn ? 0xFFFFFFu : s.color & 0xFFFFFF;
    const float tc[3] = {float((tint >> 16) & 255), float((tint >> 8) & 255), float(tint & 255)};
    CompiledShader* shp = nullptr;
    if (s.shader && sc_) {
        shp = shaderFor(*sc_, s.shader->name);
        if (shp && !shp->ok) shp = nullptr;
    }
    if (shp) {
        rlDrawRenderBatchActive();
        BeginShaderMode(shp->sh);
        const std::pair<int, int> ts = g.sizes.empty() ? std::pair<int, int>{1, 1} : g.sizes[0];
        const bool coloured = ct || tint != 0xFFFFFFu;
        applyUniforms(*shp, *s.shader, float(ts.first), float(ts.second), false, *sc_, coloured ? Xform::Color : Xform::Alpha);
        if (ct) setColorTransform(*shp, &s);
        setBlend(blend_, premulBlend(s.blend));
    } else if (CompiledShader* cts = ct ? colorTransformShader() : nullptr) {
        shp = cts;
        rlDrawRenderBatchActive();
        BeginShaderMode(shp->sh);
        const float premul = 1.0f;
        if (int l = loc(*shp, "gh_premul"); l >= 0) SetShaderValue(shp->sh, l, &premul, SHADER_UNIFORM_FLOAT);
        setXform(*shp, Xform::Color);
        setColorTransform(*shp, &s);
        setBlend(blend_, premulBlend(s.blend));
    } else {
        setBlend(blend_, s.blend);
    }

    const float rad = s.angle * float(kPi) / 180.0f, cs = std::cos(rad), sn = std::sin(rad);
    float sclX = s.scaleX, sclY = s.scaleY, sfX = s.scrollX, sfY = s.scrollY;
    zoomFactored(s, cam, sclX, sclY, sfX, sfY);
    const float px = s.x + addX - cam.scrollX * sfX - s.offsetX + s.originX;
    const float py = s.y + addY - cam.scrollY * sfY - s.offsetY + s.originY;
    const int want = s.antialiasing && smoothScaling ? 1 : 0;
    for (const psych::AnimatePiece& p : pieces) {
        if (p.sprite >= atlas.sprites.size()) continue;
        const psych::AtlasFrame& sp = atlas.sprites[p.sprite];
        if (sp.tex >= g.files.size()) continue;
        const std::string& file = g.files[sp.tex];
        Texture2D* tex = texture(file);
        if (!tex) continue;
        int& cur = filter_[file];
        if (cur != want) {
            rlDrawRenderBatchActive();
            SetTextureFilter(*tex, want ? TEXTURE_FILTER_BILINEAR : TEXTURE_FILTER_POINT);
            cur = want;
        }
        // The piece upright (fw by fh), through its matrix into the symbol's
        // space, where the frame's box starts at (-fx, -fy) and the symbol's
        // (0, 0) is the sprite's place; flipped within that box (it stays
        // where it is), then scaled and turned as a sprite's frame.
        const float lx[4] = {0, sp.fw, sp.fw, 0}, ly[4] = {0, 0, sp.fh, sp.fh};
        Vector2 pts[4];
        for (int k = 0; k < 4; ++k) {
            float bx = p.m[0] * lx[k] + p.m[2] * ly[k] + p.m[4], by = p.m[1] * lx[k] + p.m[3] * ly[k] + p.m[5];
            if (s.flipX) bx = box.fw - 2 * box.fx - bx;
            if (s.flipY) by = box.fh - 2 * box.fy - by;
            const float ux = (bx - s.originX) * sclX, uy = (by - s.originY) * sclY;
            pts[k] = camPoint(cam, px + ux * cs - uy * sn, py + ux * sn + uy * cs);
        }
        const float tw = float(tex->width), th = float(tex->height);
        const float x0 = sp.x / tw, y0 = sp.y / th, x1 = (sp.x + sp.w) / tw, y1 = (sp.y + sp.h) / th;
        float u[4], v[4];
        if (!sp.rotated) {
            u[0] = x0; v[0] = y0; u[1] = x1; v[1] = y0; u[2] = x1; v[2] = y1; u[3] = x0; v[3] = y1;
        } else {  // stored turned a quarter clockwise, as a Sparrow frame
            u[0] = x1; v[0] = y0; u[1] = x1; v[1] = y1; u[2] = x0; v[2] = y1; u[3] = x0; v[3] = y0;
        }
        auto byte = [](float x) { return (unsigned char)clampv(x, 0.0f, 255.0f); };
        rlSetTexture(tex->id);
        rlBegin(RL_QUADS);
        rlColor4ub(byte(tc[0] * p.mul[0]), byte(tc[1] * p.mul[1]), byte(tc[2] * p.mul[2]), byte(255.0f * alpha * p.mul[3]));
        rlNormal3f(0, 0, 1);
        const int order[4] = {0, 3, 2, 1};  // TL, BL, BR, TR (raylib's winding)
        for (int k : order) {
            rlTexCoord2f(u[k], v[k]);
            rlVertex2f(pts[k].x, pts[k].y);
        }
        rlEnd();
    }
    rlSetTexture(0);
    if (shp) {
        rlDrawRenderBatchActive();
        EndShaderMode();
    }
}

void SceneRenderer::drawLoose(const Sprite& s) {
    if (!s.visible) return;
    drawSprite(s, scene::Camera{});
    setBlend(blend_, 0);
}

void SceneRenderer::prepareShaderLayers(scene::Scene& sc) {
    sc_ = &sc;
    ++layerFrame_;
    bool any = false;
    for (const scene::SpritePtr& sp : sc.order) {
        if (sp->kind == scene::Kind::Text) {
            if (sp->visible && (sp->shader || !sp->moreShaders.empty())) prepareTextLayers(sc, *sp, any);
            continue;
        }
        Sprite& s = *sp;
        if (s.moreShaders.empty() || !s.visible || s.kind == scene::Kind::Marker) continue;
        scene::checkEmptyFrame(s);  // issue #121
        if (!s.graphic || s.graphic->frames.empty()) continue;
        std::vector<std::pair<CompiledShader*, const scene::ShaderInstance*>> chain;
        auto addLayer = [&](const scene::ShaderPtr& p) {
            if (!p) return;
            CompiledShader* cs = shaderFor(sc, p->name);
            if (cs && cs->ok) chain.push_back({cs, p.get()});
        };
        addLayer(s.shader);
        for (const scene::ShaderPtr& p : s.moreShaders) addLayer(p);
        if (chain.empty()) continue;
        const scene::Graphic& g = *s.graphic;
        const psych::AtlasFrame& f = g.frames[size_t(clampv(s.frame, 0, int(g.frames.size()) - 1))];
        Texture2D* tex = nullptr;
        bool upsideDown = false;
        if (!g.solid) {
            if (f.tex >= g.files.size()) continue;
            tex = texture(g.files[f.tex]);
            if (!tex) continue;
            upsideDown = !upsideDown_.empty() && upsideDown_.count(g.files[f.tex]);
        }
        // The frame's part of the image (cut to it, as drawSprite does).
        float rx = f.x, ry = f.y, rw = f.w, rh = f.h;
        if (tex) {
            const float tw = float(tex->width), th = float(tex->height);
            const float x0 = clampv(rx, 0.0f, tw), y0 = clampv(ry, 0.0f, th);
            rw = clampv(rx + rw, 0.0f, tw) - x0;
            rh = clampv(ry + rh, 0.0f, th) - y0;
            rx = x0;
            ry = y0;
        }
        if (rw <= 0 || rh <= 0) continue;
        const float dw = f.rotated ? rh : rw, dh = f.rotated ? rw : rh;
        const int w = std::max(1, int(std::ceil(dw))), h = std::max(1, int(std::ceil(dh)));
        if (!any) {
            rlDrawRenderBatchActive();
            any = true;
        }
        LayerTarget& lt = layers_[&s];
        for (RenderTexture2D& rt : lt.rt)
            if (!rt.id || rt.texture.width != w || rt.texture.height != h) {
                if (rt.id) UnloadRenderTexture(rt);
                rt = LoadRenderTexture(w, h);
            }
        const int filter = s.antialiasing && smoothScaling ? TEXTURE_FILTER_BILINEAR : TEXTURE_FILTER_POINT;
        for (RenderTexture2D& rt : lt.rt) SetTextureFilter(rt.texture, filter);
        // The first layer: the frame from its image, with the sprite's colour.
        float u[4], v[4];
        if (tex) {
            const float tw = float(tex->width), th = float(tex->height);
            const float x0 = rx / tw, y0 = ry / th, x1 = (rx + rw) / tw, y1 = (ry + rh) / th;
            if (!f.rotated) {
                u[0] = x0; v[0] = y0; u[1] = x1; v[1] = y0; u[2] = x1; v[2] = y1; u[3] = x0; v[3] = y1;
            } else {
                u[0] = x1; v[0] = y0; u[1] = x1; v[1] = y1; u[2] = x0; v[2] = y1; u[3] = x0; v[3] = y0;
            }
            if (upsideDown)
                for (float& t : v) t = 1.0f - t;
        } else {
            u[0] = 0; v[0] = 0; u[1] = 1; v[1] = 0; u[2] = 1; v[2] = 1; u[3] = 0; v[3] = 1;
        }
        Color col;
        // As drawSprite does: a colour transform with multipliers of its own
        // carries the tint itself (its uniforms are set below).
        const bool ct = s.colorTransformed();
        const uint32_t tint = ct && s.ctOwn ? 0xFFFFFFu : s.color & 0xFFFFFF;
        if (g.solid) {
            const uint32_t c = g.solidColor;
            auto mul = [&](int sh) { return (unsigned char)(((c >> sh) & 255) * ((tint >> sh) & 255) / 255); };
            col = Color{mul(16), mul(8), mul(0), (unsigned char)clampv(float((c >> 24) & 255) * s.alpha, 0.0f, 255.0f)};
        } else {
            col = argbColor(0xFF000000u | tint, s.alpha);
        }
        gfx::beginTexture(lt.rt[0]);
        ClearBackground(BLANK);
        BeginShaderMode(chain[0].first->sh);
        applyUniforms(*chain[0].first, *chain[0].second, tex ? float(tex->width) : std::max(1.0f, f.w),
                      tex ? float(tex->height) : std::max(1.0f, f.h), false, sc,
                      ct || col.r != 255 || col.g != 255 || col.b != 255 ? Xform::Color : Xform::Alpha);
        if (ct) setColorTransform(*chain[0].first, &s);  // applyUniforms cleared it
        rlSetBlendMode(BLEND_ALPHA_PREMULTIPLY);
        rlSetTexture(tex ? tex->id : rlGetTextureIdDefault());
        rlBegin(RL_QUADS);
        rlColor4ub(col.r, col.g, col.b, col.a);
        rlNormal3f(0, 0, 1);
        const float qx[4] = {0, float(w), float(w), 0}, qy[4] = {0, 0, float(h), float(h)};
        const int order[4] = {0, 3, 2, 1};
        for (int k : order) {
            rlTexCoord2f(u[k], v[k]);
            rlVertex2f(qx[k], qy[k]);
        }
        rlEnd();
        rlSetTexture(0);
        rlDrawRenderBatchActive();
        EndShaderMode();
        rlSetBlendMode(BLEND_ALPHA);
        gfx::endTexture();
        // The next layers, each on the picture before it.
        int cur = 0;
        for (size_t i = 1; i < chain.size(); ++i) {
            const int nxt = cur ^ 1;
            gfx::beginTexture(lt.rt[nxt]);
            ClearBackground(BLANK);
            BeginShaderMode(chain[i].first->sh);
            applyUniforms(*chain[i].first, *chain[i].second, float(w), float(h), true, sc, Xform::None);
            rlSetBlendMode(BLEND_ALPHA_PREMULTIPLY);
            DrawTexturePro(lt.rt[cur].texture, {0, 0, float(w), -float(h)}, {0, 0, float(w), float(h)}, {0, 0}, 0, WHITE);
            rlDrawRenderBatchActive();
            EndShaderMode();
            rlSetBlendMode(BLEND_ALPHA);
            gfx::endTexture();
            cur = nxt;
        }
        lt.result = cur;
        lt.frame = layerFrame_;
    }
    // Pictures of sprites gone or without layers for a while.
    for (auto it = layers_.begin(); it != layers_.end();) {
        if (layerFrame_ - it->second.frame > 120) {
            for (RenderTexture2D& rt : it->second.rt)
                if (rt.id) UnloadRenderTexture(rt);
            if (it->second.text.id) UnloadRenderTexture(it->second.text);
            it = layers_.erase(it);
        } else {
            ++it;
        }
    }
}

SceneRenderer::TextLayout SceneRenderer::layoutText(Sprite& s) {
    const scene::TextStyle& t = s.text;
    // A script's numbers with the Three digit delimiter (issue #104), when it is on.
    const bool group = t.fromScript && countFormat().grouped;
    if (group && s.text.groupedFrom != t.text) {
        s.text.groupedFrom = t.text;
        s.text.grouped = groupNumbersInText(t.text);
    }
    const std::string& shownText = group ? t.grouped : t.text;
    Font* custom = nullptr;
    if (!t.font.empty() && t.font != "vcr.ttf") {
        // Mods ship fonts in fonts/; the scene's file lookup is not reachable
        // here, so the play state stores resolved paths in the font field.
        custom = font(t.font);
    }
    TextLayout lay;
    lay.fnt = custom ? custom : &gfx::fontOf(gfx::FontId::Ui);
    const Font& fnt = *lay.fnt;
    lay.size = std::max(1.0f, t.size * (custom ? 1.0f : 1.15f));
    // Measure and wrap to the field width.
    std::vector<std::string>& lines = lay.lines;
    if (!shownText.empty()) {
        std::string cur;
        for (char ch : shownText) {
            if (ch == '\n') { lines.push_back(cur); cur.clear(); }
            else cur += ch;
        }
        lines.push_back(cur);
    }
    if (t.fieldWidth > 0) {
        std::vector<std::string> wrapped;
        for (const std::string& line : lines) {
            std::string acc;
            size_t p = 0;
            while (p <= line.size()) {
                size_t sp = line.find(' ', p);
                if (sp == std::string::npos) sp = line.size();
                const std::string word = line.substr(p, sp - p);
                const std::string trial = acc.empty() ? word : acc + " " + word;
                if (!acc.empty() && MeasureTextEx(fnt, trial.c_str(), lay.size, 0).x > t.fieldWidth) {
                    wrapped.push_back(acc);
                    acc = word;
                } else {
                    acc = trial;
                }
                p = sp + 1;
            }
            wrapped.push_back(acc);
        }
        lines.swap(wrapped);
    }
    float maxW = 0;
    for (const std::string& l : lines) {
        lay.widths.push_back(MeasureTextEx(fnt, l.c_str(), lay.size, 0).x);
        maxW = std::max(maxW, lay.widths.back());
    }
    lay.boxW = t.fieldWidth > 0 ? t.fieldWidth : maxW + 4;
    lay.lineH = lay.size * 1.1f;
    lay.boxH = lay.lineH * float(std::max<size_t>(1, lines.size())) + 4;
    // A new bitmap size turns the text about its new centre, as Flixel's
    // regenGraphic does, unless a script moved its origin.
    if (lay.boxW != s.frameW || lay.boxH != s.frameH) {
        const bool centred = std::fabs(s.originX - s.frameW * 0.5f) < 0.01f && std::fabs(s.originY - s.frameH * 0.5f) < 0.01f;
        s.frameW = lay.boxW;
        s.frameH = lay.boxH;
        if (centred) s.centerOrigin();
    }
    s.width = lay.boxW * std::fabs(s.scaleX);
    s.height = lay.boxH * std::fabs(s.scaleY);
    return lay;
}

void SceneRenderer::drawTextLines(const TextLayout& lay, const scene::TextStyle& t, float alpha) {
    const Color fill = argbColor(t.color, alpha);
    const Color border = argbColor(t.borderColor, alpha);
    for (size_t i = 0; i < lay.lines.size(); ++i) {
        if (lay.lines[i].empty()) continue;
        float x = 2;
        if (t.align == 1) x = (lay.boxW - lay.widths[i]) * 0.5f;
        else if (t.align == 2) x = lay.boxW - lay.widths[i] - 2;
        const Vector2 p{x, 2 + lay.lineH * float(i)};
        if (t.borderSize > 0 && border.a > 0) {
            for (int k = 0; k < 8; ++k) {
                const float ang = float(k) * float(kPi) / 4.0f;
                DrawTextEx(*lay.fnt, lay.lines[i].c_str(), {p.x + std::cos(ang) * t.borderSize, p.y + std::sin(ang) * t.borderSize},
                           lay.size, 0, border);
            }
        }
        DrawTextEx(*lay.fnt, lay.lines[i].c_str(), p, lay.size, 0, fill);
    }
}

// A text with shaders (issue #137: NRSM's credits skew theirs): its bitmap
// first, then each shader on the picture before it, as Flixel runs a
// shader over a FlxText's own bitmap.
void SceneRenderer::prepareTextLayers(scene::Scene& sc, Sprite& s, bool& flushed) {
    std::vector<std::pair<CompiledShader*, const scene::ShaderInstance*>> chain;
    auto addLayer = [&](const scene::ShaderPtr& p) {
        if (!p) return;
        CompiledShader* cs = shaderFor(sc, p->name);
        if (cs && cs->ok) chain.push_back({cs, p.get()});
    };
    addLayer(s.shader);
    for (const scene::ShaderPtr& p : s.moreShaders) addLayer(p);
    if (chain.empty()) return;
    const TextLayout lay = layoutText(s);
    if (lay.lines.empty()) return;
    // A bitmap as big as Flixel's, within what a graphics card holds.
    const int w = clampv(int(std::ceil(lay.boxW)), 1, 8192), h = clampv(int(std::ceil(lay.boxH)), 1, 8192);
    if (!flushed) {
        rlDrawRenderBatchActive();
        flushed = true;
    }
    LayerTarget& lt = layers_[&s];
    for (RenderTexture2D* rt : {&lt.text, &lt.rt[0], &lt.rt[1]})
        if (!rt->id || rt->texture.width != w || rt->texture.height != h) {
            if (rt->id) UnloadRenderTexture(*rt);
            *rt = LoadRenderTexture(w, h);
        }
    const int filter = s.antialiasing && smoothScaling ? TEXTURE_FILTER_BILINEAR : TEXTURE_FILTER_POINT;
    for (RenderTexture2D* rt : {&lt.text, &lt.rt[0], &lt.rt[1]}) SetTextureFilter(rt->texture, filter);
    // The bitmap, premultiplied as OpenFL keeps it.
    gfx::beginTexture(lt.text);
    ClearBackground(BLANK);
    rlSetBlendFactorsSeparate(RL_SRC_ALPHA, RL_ONE_MINUS_SRC_ALPHA, RL_ONE, RL_ONE_MINUS_SRC_ALPHA, RL_FUNC_ADD, RL_FUNC_ADD);
    rlSetBlendMode(BLEND_CUSTOM_SEPARATE);
    drawTextLines(lay, s.text, 1.0f);
    rlDrawRenderBatchActive();
    rlSetBlendMode(BLEND_ALPHA);
    gfx::endTexture();
    // The shaders, the first with the text's alpha.
    const Texture2D* in = &lt.text.texture;
    int cur = 0;
    for (size_t i = 0; i < chain.size(); ++i) {
        const int nxt = i == 0 ? 0 : cur ^ 1;
        gfx::beginTexture(lt.rt[nxt]);
        ClearBackground(BLANK);
        BeginShaderMode(chain[i].first->sh);
        // The first carries the text's alpha (its colours are in its bitmap).
        applyUniforms(*chain[i].first, *chain[i].second, float(w), float(h), true, sc, i == 0 ? Xform::Alpha : Xform::None);
        rlSetBlendMode(BLEND_ALPHA_PREMULTIPLY);
        const unsigned char a = i == 0 ? (unsigned char)clampv(s.alpha * 255.0f, 0.0f, 255.0f) : 255;
        DrawTexturePro(*in, {0, 0, float(w), -float(h)}, {0, 0, float(w), float(h)}, {0, 0}, 0, Color{255, 255, 255, a});
        rlDrawRenderBatchActive();
        EndShaderMode();
        rlSetBlendMode(BLEND_ALPHA);
        gfx::endTexture();
        cur = nxt;
        in = &lt.rt[cur].texture;
    }
    lt.result = cur;
    lt.frame = layerFrame_;
}

void SceneRenderer::drawText(Sprite& s, const Camera& cam) {
    // Drawn as Flixel draws a text's bitmap: from (x - offset), scaled (a
    // negative scale mirrors it) and turned about its origin, then through
    // the camera. Issue #137: wide credit texts scaled from their left edge
    // ran off the screen.
    const float px = s.x - cam.scrollX * s.scrollX - s.offsetX + s.originX;
    const float py = s.y - cam.scrollY * s.scrollY - s.offsetY + s.originY;
    auto it = layers_.find(&s);
    if (it != layers_.end() && it->second.frame == layerFrame_ && it->second.result >= 0) {
        // Its shaders' picture, made this frame by prepareTextLayers.
        if (cam.alpha <= 0.002f || s.scaleX == 0 || s.scaleY == 0) return;
        const Texture2D& lt = it->second.rt[it->second.result].texture;
        const float rad = s.angle * float(kPi) / 180.0f, cs = std::cos(rad), sn = std::sin(rad);
        const float lx[4] = {0, float(lt.width), float(lt.width), 0}, ly[4] = {0, 0, float(lt.height), float(lt.height)};
        Vector2 pts[4];
        for (int i = 0; i < 4; ++i) {
            const float ux = (lx[i] - s.originX) * s.scaleX, uy = (ly[i] - s.originY) * s.scaleY;
            pts[i] = camPoint(cam, px + ux * cs - uy * sn, py + ux * sn + uy * cs);
        }
        const unsigned char ca = (unsigned char)clampv(cam.alpha * 255.0f, 0.0f, 255.0f);
        const float lu[4] = {0, 1, 1, 0}, lv[4] = {1, 1, 0, 0};  // a render texture is upside down
        setBlend(blend_, 5);
        rlSetTexture(lt.id);
        rlBegin(RL_QUADS);
        rlColor4ub(ca, ca, ca, ca);
        rlNormal3f(0, 0, 1);
        const int order[4] = {0, 3, 2, 1};
        for (int k : order) {
            rlTexCoord2f(lu[k], lv[k]);
            rlVertex2f(pts[k].x, pts[k].y);
        }
        rlEnd();
        rlSetTexture(0);
        return;
    }
    const TextLayout lay = layoutText(s);
    const float alpha = s.alpha * cam.alpha;
    if (alpha <= 0.002f || lay.lines.empty() || s.scaleX == 0 || s.scaleY == 0) return;
    const Vector2 pivot = camPoint(cam, px, py);
    setBlend(blend_, 0);
    rlPushMatrix();
    rlTranslatef(pivot.x, pivot.y, 0);
    rlRotatef(s.angle + cam.angle, 0, 0, 1);
    rlScalef(cam.zoom * s.scaleX, cam.zoom * s.scaleY, 1);
    rlTranslatef(-s.originX, -s.originY, 0);
    drawTextLines(lay, s.text, alpha);
    rlPopMatrix();
}

void SceneRenderer::drawCamera(scene::Scene& sc, Cam which,
                               const std::function<void(const Sprite& marker)>& marker,
                               const std::function<void(const scene::Character& c, Vector2 feet, float scale)>& builtin) {
    const Camera& cam = sc.cam(which);
    if (!cam.visible) return;
    sc_ = &sc;
    rlDrawRenderBatchActive();
    rlDisableBackfaceCulling();
    blend_ = 0;
    // Copy: scripts may reorder while we draw markers.
    const std::vector<scene::SpritePtr> list = sc.order;
    for (const scene::SpritePtr& sp : list) {
        Sprite& s = *sp;
        if (s.kind == scene::Kind::Marker) {
            if (marker) {
                setBlend(blend_, 0);
                marker(s);
            }
            continue;
        }
        // A character's ghosts (issue #74) just behind it, its CrossFade
        // copies under its Double Note Ghost (as JS Engine adds their groups),
        // whether or not the character itself shows.
        if (s.kind == scene::Kind::Character && hideCharacters) continue;
        if (s.kind == scene::Kind::Character && !sc.ghosts.empty())
            for (int pass = 0; pass < 2; ++pass)
                for (const scene::Ghost& g : sc.ghosts)
                    if (g.owner == &s && g.spr.cam == which && (g.group == scene::kGhostDouble) == (pass == 1)) drawSprite(g.spr, cam);
        if (s.cam != which || !s.visible) continue;
        if (s.kind == scene::Kind::Text) {
            drawText(s, cam);
            continue;
        }
        if (hideHealthIcons && which != Cam::Game && s.graphic && s.graphic->healthIcon) continue;
        scene::checkEmptyFrame(s);  // a shader's sprite with no picture (issue #121)
        if (s.kind == scene::Kind::Character) {
            const auto& c = static_cast<const scene::Character&>(s);
            if (c.builtin) {
                if (builtin) {
                    // The game's own figures take color, alpha and colorTransform as a
                    // sprite does (issue #49): the colour transform's shader over their shapes.
                    const float a = c.alpha * cam.alpha;
                    if (a <= 0.002f) continue;
                    CompiledShader* cts = c.colorTransformed() || (c.color & 0xFFFFFF) != 0xFFFFFF || a < 1 ? colorTransformShader() : nullptr;
                    if (cts) {
                        rlDrawRenderBatchActive();
                        BeginShaderMode(cts->sh);
                        const float premul = 1.0f;
                        if (int l = loc(*cts, "gh_premul"); l >= 0) SetShaderValue(cts->sh, l, &premul, SHADER_UNIFORM_FLOAT);
                        setXform(*cts, Xform::Color);
                        float mulM1[4], off[4];
                        for (int k = 0; k < 3; ++k) mulM1[k] = c.ctMultiplier(k) - 1.0f;  // the tint too: the shapes keep their own colours
                        mulM1[3] = c.ctMul[3] * a - 1.0f;
                        for (int k = 0; k < 4; ++k) off[k] = c.ctOff[k] / 255.0f;
                        if (int l = loc(*cts, "gh_ctMulM1"); l >= 0) SetShaderValue(cts->sh, l, mulM1, SHADER_UNIFORM_VEC4);
                        if (int l = loc(*cts, "gh_ctOff"); l >= 0) SetShaderValue(cts->sh, l, off, SHADER_UNIFORM_VEC4);
                        setBlend(blend_, 5);
                    } else {
                        setBlend(blend_, 0);
                    }
                    const Vector2 feet = toScreen(cam, c.x + c.width * 0.5f, c.y + c.height, c.scrollX, c.scrollY);
                    builtin(c, feet, cam.zoom * std::fabs(c.scaleX));
                    if (cts) {
                        rlDrawRenderBatchActive();
                        EndShaderMode();
                    }
                }
                continue;
            }
        }
        drawSprite(s, cam);
    }
    setBlend(blend_, 0);
    rlDrawRenderBatchActive();
    rlEnableBackfaceCulling();
}

void SceneRenderer::drawEffects(const Camera& c) {
    if (c.flashTime > 0 && c.flashDur > 0) {
        Color col = argbColor(c.flashColor, c.flashTime / c.flashDur);
        DrawRectangleRec({-10, -10, scene::kW + 20, scene::kH + 20}, col);
    }
    if (c.fadeDur > 0 && c.fadeAlpha > 0.001f) {
        Color col = argbColor(c.fadeColor, c.fadeAlpha);
        DrawRectangleRec({-10, -10, scene::kW + 20, scene::kH + 20}, col);
    }
}

}  // namespace gh
