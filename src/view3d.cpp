// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

#include "view3d.hpp"
#include "vfs.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <set>

#include "common.hpp"
#include "gfx.hpp"
#include "raymath.h"
#include "rlgl.h"
#include "scene.hpp"
#include "scene_draw.hpp"

namespace gh {

namespace {

// Lambert light: the ambient light, and the sun on each face by how much it
// faces it. Written once for OpenGL 3.3, ES 2 and 2.1 (the words they spell
// differently are macros).
const char* kLitVs = R"GLSL(
GH_IN vec3 vertexPosition;
GH_IN vec2 vertexTexCoord;
GH_IN vec3 vertexNormal;
GH_IN vec4 vertexColor;
uniform mat4 mvp;
uniform mat4 matNormal;
GH_OUT vec2 fragTexCoord;
GH_OUT vec4 fragColor;
GH_OUT vec3 fragNormal;
void main() {
    fragTexCoord = vertexTexCoord;
    fragColor = vertexColor;
    fragNormal = vec3(matNormal * vec4(vertexNormal, 0.0));
    gl_Position = mvp * vec4(vertexPosition, 1.0);
}
)GLSL";

const char* kLitFs = R"GLSL(
GH_VARYING vec2 fragTexCoord;
GH_VARYING vec4 fragColor;
GH_VARYING vec3 fragNormal;
uniform sampler2D texture0;
uniform vec4 colDiffuse;
uniform vec3 lightDir;
uniform vec3 lightColor;
uniform vec3 ambient;
uniform float litMix;
void main() {
    vec4 c = GH_TEX(texture0, fragTexCoord) * colDiffuse * fragColor;
    float l = length(fragNormal);
    float d = l > 0.0 ? max(dot(fragNormal / l, -lightDir), 0.0) : 1.0;
    vec3 light = ambient + lightColor * d;
    GH_FRAG = vec4(c.rgb * mix(vec3(1.0), light, litMix), c.a);
}
)GLSL";

Shader loadLitShader() {
    std::string vs, fs;
    switch (rlGetVersion()) {
        case RL_OPENGL_ES_20:
            vs = "#version 100\n#define GH_IN attribute\n#define GH_OUT varying\n";
            fs = "#version 100\nprecision mediump float;\n#define GH_VARYING varying\n#define GH_TEX texture2D\n#define GH_FRAG gl_FragColor\n";
            break;
        case RL_OPENGL_21:
            vs = "#version 120\n#define GH_IN attribute\n#define GH_OUT varying\n";
            fs = "#version 120\n#define GH_VARYING varying\n#define GH_TEX texture2D\n#define GH_FRAG gl_FragColor\n";
            break;
        default:
            vs = "#version 330\n#define GH_IN in\n#define GH_OUT out\n";
            fs = "#version 330\n#define GH_VARYING in\n#define GH_TEX texture\nout vec4 gh_frag;\n#define GH_FRAG gh_frag\n";
            break;
    }
    vs += kLitVs;
    fs += kLitFs;
    Shader sh = LoadShaderFromMemory(vs.c_str(), fs.c_str());
    if (sh.id == rlGetShaderIdDefault()) sh.id = 0;  // raylib's own instead: not this one
    return sh;
}

Color rgbColor(uint32_t rgb, float alpha) {
    return {(unsigned char)((rgb >> 16) & 255), (unsigned char)((rgb >> 8) & 255), (unsigned char)(rgb & 255),
            (unsigned char)std::clamp(alpha * 255.0f + 0.5f, 0.0f, 255.0f)};
}
void rgbFloats(uint32_t rgb, float out[3]) {
    for (int i = 0; i < 3; ++i) out[i] = float((rgb >> (16 - 8 * i)) & 255) / 255.0f;
}

bool modelFile(const std::string& path) {
    for (const char* e : {".glb", ".gltf", ".obj", ".iqm", ".m3d", ".vox"})
        if (endsWithI(path, e)) return true;
    return false;
}
bool animatedFile(const std::string& path) {
    for (const char* e : {".glb", ".gltf", ".iqm", ".m3d"})
        if (endsWithI(path, e)) return true;
    return false;
}

int axisOf(std::string_view f, std::string_view prefix) {
    if (f.size() != prefix.size() + 1 || f.substr(0, prefix.size()) != prefix) return -1;
    const char c = f.back();
    return c == 'X' || c == 'x' ? 0 : c == 'Y' || c == 'y' ? 1 : c == 'Z' || c == 'z' ? 2 : -1;
}

}  // namespace

Views3D::~Views3D() { clear(); }

void Views3D::clear(SceneRenderer* r) {
    for (auto& [tag, m] : models_) freeModel(*m);
    models_.clear();
    for (auto& [tag, v] : views_) {
        if (r) r->removeDynamicTexture(textureKey(tag));
        if (v.rt.id) UnloadRenderTexture(v.rt);
    }
    views_.clear();
    if (lit_.id) UnloadShader(lit_);
    lit_ = Shader{};
    litTried_ = false;
}

bool Views3D::makeView(const std::string& tag, int w, int h) {
    if (tag.empty() || w <= 0 || h <= 0) return false;
    ViewSlot& v = views_[tag];
    v.w = std::min(w, kMaxSide);
    v.h = std::min(h, kMaxSide);
    v.dirty = true;
    return true;
}

void Views3D::touch(std::string_view view) {
    if (auto it = views_.find(view); it != views_.end()) it->second.dirty = true;
}

Views3D::ModelSlot* Views3D::model(std::string_view tag) {
    auto it = models_.find(tag);
    return it == models_.end() ? nullptr : it->second.get();
}
const Views3D::ModelSlot* Views3D::model(std::string_view tag) const {
    auto it = models_.find(tag);
    return it == models_.end() ? nullptr : it->second.get();
}

void Views3D::freeModel(ModelSlot& m) {
    if (m.anims) UnloadModelAnimations(m.anims, m.animCount);
    m.anims = nullptr;
    m.animCount = 0;
    // UnloadModel leaves the materials' textures (they may be shared): its own
    // and the ones set on it go here, each once.
    for (unsigned id : m.textures) rlUnloadTexture(id);
    m.textures.clear();
    for (int i = 0; i < m.model.materialCount; ++i) m.model.materials[i].shader = Shader{rlGetShaderIdDefault(), rlGetShaderLocsDefault()};
    if (m.model.meshes) UnloadModel(m.model);
    m.model = Model{};
}

void Views3D::useLighting(Model& m) {
    if (!litTried_) {
        litTried_ = true;
        lit_ = loadLitShader();
        if (lit_.id) {
            locDir_ = GetShaderLocation(lit_, "lightDir");
            locLight_ = GetShaderLocation(lit_, "lightColor");
            locAmbient_ = GetShaderLocation(lit_, "ambient");
            locLit_ = GetShaderLocation(lit_, "litMix");
        }
    }
    if (!lit_.id) return;  // no shader: the models' own colours, unlit
    for (int i = 0; i < m.materialCount; ++i) m.materials[i].shader = lit_;
}

bool Views3D::addModel(const std::string& tag, const std::string& view, Model m, std::string& err) {
    int vertices = 0;
    for (int i = 0; i < m.meshCount; ++i) vertices += m.meshes[i].vertexCount;
    if (!IsModelValid(m) || vertices <= 0) {
        if (m.meshes) UnloadModel(m);
        err = "no 3D model in it";
        return false;
    }
    removeModel(tag);
    auto slot = std::make_unique<ModelSlot>();
    slot->view = view;
    slot->model = m;
    slot->base = m.transform;
    std::set<unsigned> ids;
    for (int i = 0; i < m.materialCount; ++i) {
        if (!m.materials[i].maps) continue;
        for (int k = 0; k <= MATERIAL_MAP_BRDF; ++k) {  // raylib's every map (its MAX_MATERIAL_MAPS is not public)
            const unsigned id = m.materials[i].maps[k].texture.id;
            if (id && id != rlGetTextureIdDefault()) ids.insert(id);
        }
    }
    slot->textures.assign(ids.begin(), ids.end());
    useLighting(slot->model);
    ViewSlot& v = views_[view];
    v.order.push_back(tag);
    v.dirty = true;
    models_[tag] = std::move(slot);
    return true;
}

bool Views3D::loadModel(const std::string& tag, const std::string& view, const std::string& path, std::string& err) {
    if (tag.empty() || !hasView(view)) {
        err = "no 3D view " + view;
        return false;
    }
    if (!modelFile(path)) {
        err = "not a 3D model (.glb, .gltf, .obj, .iqm, .m3d, .vox)";
        return false;
    }
    if (!vfs::isFile(path)) {  // a mod's zips too: raylib reads it through the game's file callbacks
        err = "not found";
        return false;
    }
    if (!addModel(tag, view, LoadModel(path.c_str()), err)) return false;
    ModelSlot& m = *models_[tag];
    if (animatedFile(path)) {
        int n = 0;
        ModelAnimation* a = LoadModelAnimations(path.c_str(), &n);
        if (a && n > 0) {
            m.anims = a;
            m.animCount = n;
        } else if (a) {
            UnloadModelAnimations(a, n);
        }
        m.animFps = endsWithI(path, ".iqm") ? 30.0f : 1000.0f / 17.0f;  // raylib bakes glTF and M3D at 17 ms a frame
    }
    return true;
}

bool Views3D::makeShape(const std::string& tag, const std::string& view, std::string_view shapeIn, float a, float b, float c,
                        std::string& err) {
    if (tag.empty() || !hasView(view)) {
        err = "no 3D view " + view;
        return false;
    }
    const std::string shape = toLower(std::string(shapeIn));
    auto pos = [](float v, float d) { return v > 0 && std::isfinite(v) ? std::min(v, 1e6f) : d; };
    Mesh mesh{};
    if (shape == "cube" || shape == "box") mesh = GenMeshCube(pos(a, 1), pos(b, pos(a, 1)), pos(c, pos(a, 1)));
    else if (shape == "sphere") mesh = GenMeshSphere(pos(a, 0.5f), 24, 32);
    else if (shape == "hemisphere") mesh = GenMeshHemiSphere(pos(a, 0.5f), 16, 32);
    else if (shape == "plane") mesh = GenMeshPlane(pos(a, 1), pos(b, pos(a, 1)), 1, 1);
    else if (shape == "cylinder") mesh = GenMeshCylinder(pos(a, 0.5f), pos(b, 1), 32);
    else if (shape == "cone") mesh = GenMeshCone(pos(a, 0.5f), pos(b, 1), 32);
    else if (shape == "torus") {  // raylib's: the tube's part of the ring (0.1 to 1), the whole width
        const float ring = pos(a, 0.5f), tube = pos(b, ring * 0.4f);
        mesh = GenMeshTorus(std::clamp(tube / ring, 0.1f, 1.0f), 2 * ring, 32, 24);
    } else if (shape == "knot") {  // raylib's trefoil: 1.6 across at scale 1, its tube 0.05 to 0.3 of that
        mesh = GenMeshKnot(std::clamp(pos(b, 1.5f), 0.5f, 3.0f), pos(a, 1.0f) / 1.6f, 128, 16);
    }
    else {
        err = "no shape " + std::string(shapeIn) + " (cube, sphere, hemisphere, plane, cylinder, cone, torus, knot)";
        return false;
    }
    return addModel(tag, view, LoadModelFromMesh(mesh), err);
}

void Views3D::removeModel(std::string_view tag) {
    auto it = models_.find(tag);
    if (it == models_.end()) return;
    if (auto v = views_.find(it->second->view); v != views_.end()) {
        auto& o = v->second.order;
        o.erase(std::remove(o.begin(), o.end(), it->first), o.end());
        v->second.dirty = true;
    }
    freeModel(*it->second);
    models_.erase(it);
}

bool Views3D::setTexture(std::string_view tag, const std::string& pngBytes, std::string& err) {
    ModelSlot* m = model(tag);
    if (!m) {
        err = "no 3D model " + std::string(tag);
        return false;
    }
    Image img = LoadImageFromMemory(".png", reinterpret_cast<const unsigned char*>(pngBytes.data()), int(pngBytes.size()));
    if (!img.data) {
        err = "not a PNG picture";
        return false;
    }
    Texture2D t = LoadTextureFromImage(img);
    UnloadImage(img);
    if (!t.id) {
        err = "the picture did not load";
        return false;
    }
    GenTextureMipmaps(&t);
    SetTextureFilter(t, TEXTURE_FILTER_TRILINEAR);
    for (int i = 0; i < m->model.materialCount; ++i)
        if (m->model.materials[i].maps) m->model.materials[i].maps[MATERIAL_MAP_DIFFUSE].texture = t;
    m->textures.push_back(t.id);
    touch(m->view);
    return true;
}

bool Views3D::setModelProp(std::string_view tag, std::string_view f, double v) {
    ModelSlot* m = model(tag);
    if (!m || !std::isfinite(v)) return false;
    const float x = float(std::clamp(v, -1e9, 1e9));
    bool changed = false;  // the same value again (a script setting it each frame) draws nothing new
    auto put = [&](float& to, float val) {
        if (to != val) to = val, changed = true;
    };
    if (f == "x" || f == "y" || f == "z") put(m->pos[f[0] - 'x'], x);
    else if (int a = axisOf(f, "angle"); a >= 0) put(m->rot[a], x);
    else if (int s = axisOf(f, "scale"); s >= 0) put(m->scale[s], x);
    else if (f == "scale") put(m->scale[0], x), put(m->scale[1], x), put(m->scale[2], x);
    else if (f == "alpha") put(m->alpha, std::clamp(x, 0.0f, 1.0f));
    else if (f == "visible") {
        if (m->visible != (v != 0)) m->visible = v != 0, changed = true;
    } else return false;
    if (changed) touch(m->view);
    return true;
}

bool Views3D::getModelProp(std::string_view tag, std::string_view f, double& v) const {
    const ModelSlot* m = model(tag);
    if (!m) return false;
    if (f == "x" || f == "y" || f == "z") v = m->pos[f[0] - 'x'];
    else if (int a = axisOf(f, "angle"); a >= 0) v = m->rot[a];
    else if (int s = axisOf(f, "scale"); s >= 0) v = m->scale[s];
    else if (f == "scale") v = m->scale[0];
    else if (f == "alpha") v = m->alpha;
    else if (f == "visible") v = m->visible ? 1 : 0;
    else if (f == "color") v = double(m->color);
    else if (f == "animations") v = m->animCount;
    else return false;
    return true;
}

bool Views3D::setModelColor(std::string_view tag, uint32_t rgb) {
    ModelSlot* m = model(tag);
    if (!m) return false;
    if (m->color != (rgb & 0xFFFFFF)) m->color = rgb & 0xFFFFFF, touch(m->view);
    return true;
}

bool Views3D::setViewProp(std::string_view tag, std::string_view f, double v) {
    auto it = views_.find(tag);
    if (it == views_.end() || !std::isfinite(v)) return false;
    ViewSlot& w = it->second;
    const float x = float(std::clamp(v, -1e9, 1e9));
    bool changed = false;
    auto put = [&](float& to, float val) {
        if (to != val) to = val, changed = true;
    };
    auto flag = [&](bool& to, bool val) {
        if (to != val) to = val, changed = true;
    };
    if (int a = axisOf(f, "cam"); a >= 0) put(w.cam[a], x);
    else if (int t = axisOf(f, "target"); t >= 0) put(w.target[t], x);
    else if (int u = axisOf(f, "up"); u >= 0) put(w.up[u], x);
    else if (int l = axisOf(f, "light"); l >= 0) put(w.lightDir[l], x);
    else if (f == "fov") put(w.fov, std::clamp(x, 0.01f, w.ortho ? 1e9f : 179.0f));
    else if (f == "ortho") flag(w.ortho, v != 0);
    else if (f == "lit") flag(w.lit, v != 0);
    else return false;
    if (changed) w.dirty = true;
    return true;
}

bool Views3D::getViewProp(std::string_view tag, std::string_view f, double& v) const {
    auto it = views_.find(tag);
    if (it == views_.end()) return false;
    const ViewSlot& w = it->second;
    if (int a = axisOf(f, "cam"); a >= 0) v = w.cam[a];
    else if (int t = axisOf(f, "target"); t >= 0) v = w.target[t];
    else if (int u = axisOf(f, "up"); u >= 0) v = w.up[u];
    else if (int l = axisOf(f, "light"); l >= 0) v = w.lightDir[l];
    else if (f == "fov") v = w.fov;
    else if (f == "ortho") v = w.ortho ? 1 : 0;
    else if (f == "lit") v = w.lit ? 1 : 0;
    else if (f == "width") v = w.w;
    else if (f == "height") v = w.h;
    else return false;
    return true;
}

bool Views3D::setViewColor(std::string_view tag, std::string_view which, uint32_t argb) {
    auto it = views_.find(tag);
    if (it == views_.end()) return false;
    ViewSlot& w = it->second;
    uint32_t* to = which == "background" ? &w.background : which == "light" ? &w.light : which == "ambient" ? &w.ambient : nullptr;
    if (!to) return false;
    const uint32_t val = which == "background" ? argb : argb & 0xFFFFFF;
    if (*to != val) *to = val, w.dirty = true;
    return true;
}

std::vector<std::string> Views3D::animations(std::string_view tag) const {
    std::vector<std::string> out;
    if (const ModelSlot* m = model(tag))
        for (int i = 0; i < m->animCount; ++i) out.emplace_back(m->anims[i].name, strnlen(m->anims[i].name, sizeof m->anims[i].name));
    return out;
}

bool Views3D::playAnimation(std::string_view tag, const std::string& which, bool loop, float fps) {
    ModelSlot* m = model(tag);
    if (!m || m->animCount <= 0) return false;
    int found = -1;
    for (int i = 0; i < m->animCount && found < 0; ++i)
        if (which == std::string(m->anims[i].name, strnlen(m->anims[i].name, sizeof m->anims[i].name))) found = i;
    if (found < 0 && !which.empty() && std::all_of(which.begin(), which.end(), [](char c) { return c >= '0' && c <= '9'; }) &&
        which.size() < 9)
        found = std::atoi(which.c_str());
    if (found < 0 || found >= m->animCount || !IsModelAnimationValid(m->model, m->anims[found])) return false;
    m->anim = found;
    m->animTime = 0;
    m->animFrame = -1;
    m->animLoop = loop;
    m->animDone = false;
    if (fps > 0 && std::isfinite(fps)) m->animFps = std::min(fps, 1000.0f);
    return true;
}

void Views3D::stopAnimation(std::string_view tag) {
    if (ModelSlot* m = model(tag)) m->anim = -1;
}

bool Views3D::animationFinished(std::string_view tag) const {
    const ModelSlot* m = model(tag);
    return !m || m->anim < 0 || m->animDone;
}

void Views3D::update(double dt) {
    for (auto& [tag, mp] : models_) {
        ModelSlot& m = *mp;
        if (m.anim < 0 || m.anim >= m.animCount || m.animDone) continue;
        const ModelAnimation& a = m.anims[m.anim];
        if (a.frameCount <= 0) continue;
        m.animTime += dt;
        long long f = (long long)(m.animTime * m.animFps);
        if (m.animLoop) {
            f %= a.frameCount;
        } else if (f >= a.frameCount) {
            f = a.frameCount - 1;
            m.animDone = true;
        }
        if (int(f) != m.animFrame) {
            UpdateModelAnimation(m.model, a, int(f));
            m.animFrame = int(f);
            touch(m.view);
        }
    }
}

void Views3D::render(const scene::Scene& sc, SceneRenderer& r) {
    for (auto& [tag, v] : views_) {
        auto it = sc.objects.find(tag);
        if (it == sc.objects.end() || !it->second->inScene || !it->second->visible || it->second->alpha <= 0) continue;
        if (!v.rt.id || v.rt.texture.width != v.w || v.rt.texture.height != v.h) {
            if (v.rt.id) UnloadRenderTexture(v.rt);
            v.rt = LoadRenderTexture(v.w, v.h);  // (it leaves the window's framebuffer bound)
            gfx::resumeTarget();
            if (!v.rt.id) continue;
            SetTextureFilter(v.rt.texture, TEXTURE_FILTER_BILINEAR);
            v.dirty = true;
        }
        r.setDynamicTexture(textureKey(tag), v.rt.texture, true);
        if (!v.dirty) continue;  // the same picture as last frame
        v.dirty = false;
        gfx::beginTexture(v.rt);
        ClearBackground(Color{(unsigned char)((v.background >> 16) & 255), (unsigned char)((v.background >> 8) & 255),
                              (unsigned char)(v.background & 255), (unsigned char)(v.background >> 24)});
        if (lit_.id) {
            Vector3 d = Vector3Normalize({v.lightDir[0], v.lightDir[1], v.lightDir[2]});
            if (Vector3Length(d) < 0.5f) d = {0, -1, 0};
            float light[3], amb[3];
            rgbFloats(v.light, light);
            rgbFloats(v.ambient, amb);
            const float mix = v.lit ? 1.0f : 0.0f;
            SetShaderValue(lit_, locDir_, &d, SHADER_UNIFORM_VEC3);
            SetShaderValue(lit_, locLight_, light, SHADER_UNIFORM_VEC3);
            SetShaderValue(lit_, locAmbient_, amb, SHADER_UNIFORM_VEC3);
            SetShaderValue(lit_, locLit_, &mix, SHADER_UNIFORM_FLOAT);
        }
        Camera3D cam{};
        cam.position = {v.cam[0], v.cam[1], v.cam[2]};
        cam.target = {v.target[0], v.target[1], v.target[2]};
        cam.up = {v.up[0], v.up[1], v.up[2]};
        cam.fovy = v.fov;
        cam.projection = v.ortho ? CAMERA_ORTHOGRAPHIC : CAMERA_PERSPECTIVE;
        BeginMode3D(cam);
        for (const std::string& mt : v.order) {
            ModelSlot* m = model(mt);
            if (!m || !m->visible || m->alpha <= 0) continue;
            const Matrix s = MatrixScale(m->scale[0], m->scale[1], m->scale[2]);
            const Matrix rot = MatrixRotateXYZ({m->rot[0] * DEG2RAD, m->rot[1] * DEG2RAD, m->rot[2] * DEG2RAD});
            const Matrix t = MatrixTranslate(m->pos[0], m->pos[1], m->pos[2]);
            m->model.transform = MatrixMultiply(MatrixMultiply(MatrixMultiply(m->base, s), rot), t);
            DrawModel(m->model, {0, 0, 0}, 1.0f, rgbColor(m->color, m->alpha));
        }
        EndMode3D();
        gfx::endTexture();
    }
}

}  // namespace gh
