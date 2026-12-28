// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

#include "render_mode.hpp"
#include "sysinfo.hpp"

#include <algorithm>
#include <cctype>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <system_error>
#include <thread>

#include "android_encoder.hpp"
#include "platform.hpp"
#include "rlgl.h"

#if defined(GH_IOS)
// iOS: SDL makes raylib's OpenGL ES context, so the functions come from SDL.
extern "C" void* SDL_GL_GetProcAddress(const char* proc);
#elif !defined(__ANDROID__)
// raylib's GLFW: where the OpenGL functions raylib does not wrap come from.
typedef void (*GhGlProc)(void);
extern "C" GhGlProc glfwGetProcAddress(const char* procname);
#endif

namespace gh {

namespace fs = std::filesystem;

namespace {

#if !defined(__ANDROID__)
// OpenGL 3.x functions for reading frames back without waiting (PBOs).
struct GlPbo {
    void (*GenBuffers)(int, unsigned*) = nullptr;
    void (*DeleteBuffers)(int, const unsigned*) = nullptr;
    void (*BindBuffer)(unsigned, unsigned) = nullptr;
    void (*BufferData)(unsigned, std::ptrdiff_t, const void*, unsigned) = nullptr;
    void* (*MapBufferRange)(unsigned, std::ptrdiff_t, std::ptrdiff_t, unsigned) = nullptr;
    unsigned char (*UnmapBuffer)(unsigned) = nullptr;
    void (*BindFramebuffer)(unsigned, unsigned) = nullptr;
    void (*ReadPixels)(int, int, int, int, unsigned, unsigned, void*) = nullptr;
    bool ok = false;
};
constexpr unsigned kPixelPackBuffer = 0x88EB, kStreamRead = 0x88E1, kMapRead = 0x0001, kReadFramebuffer = 0x8CA8,
                   kRgba = 0x1908, kUnsignedByte = 0x1401;

const GlPbo& glPbo() {
    static const GlPbo g = [] {
        GlPbo f;
#if defined(GH_IOS)
        auto get = [](const char* n) { return SDL_GL_GetProcAddress(n); };
#else
        auto get = [](const char* n) { return reinterpret_cast<void*>(glfwGetProcAddress(n)); };
#endif
        f.GenBuffers = reinterpret_cast<decltype(f.GenBuffers)>(get("glGenBuffers"));
        f.DeleteBuffers = reinterpret_cast<decltype(f.DeleteBuffers)>(get("glDeleteBuffers"));
        f.BindBuffer = reinterpret_cast<decltype(f.BindBuffer)>(get("glBindBuffer"));
        f.BufferData = reinterpret_cast<decltype(f.BufferData)>(get("glBufferData"));
        f.MapBufferRange = reinterpret_cast<decltype(f.MapBufferRange)>(get("glMapBufferRange"));
        f.UnmapBuffer = reinterpret_cast<decltype(f.UnmapBuffer)>(get("glUnmapBuffer"));
        f.BindFramebuffer = reinterpret_cast<decltype(f.BindFramebuffer)>(get("glBindFramebuffer"));
        f.ReadPixels = reinterpret_cast<decltype(f.ReadPixels)>(get("glReadPixels"));
        f.ok = f.GenBuffers && f.DeleteBuffers && f.BindBuffer && f.BufferData && f.MapBufferRange && f.UnmapBuffer &&
               f.BindFramebuffer && f.ReadPixels;
        return f;
    }();
    return g;
}
#endif

fs::path u8path(const std::string& s) { return fs::path(std::u8string(s.begin(), s.end())); }

std::atomic<int> g_busy{0};
std::mutex g_msgMtx;
std::string g_message;

void setMessage(const std::string& m) {
    std::lock_guard<std::mutex> lk(g_msgMtx);
    g_message = m;
}

void removeFile(const std::string& p) {
    std::error_code ec;
    fs::remove(u8path(p), ec);
}

bool moveFile(const std::string& from, const std::string& to) {
    std::error_code ec;
    fs::rename(u8path(from), u8path(to), ec);
    if (!ec) return true;
    fs::copy_file(u8path(from), u8path(to), fs::copy_options::overwrite_existing, ec);
    if (ec) return false;
    removeFile(from);
    return true;
}

void put32(FILE* f, uint32_t v) { std::fwrite(&v, 4, 1, f); }
void put16(FILE* f, uint16_t v) { std::fwrite(&v, 2, 1, f); }

}  // namespace

const std::vector<RenderEncoder>& renderEncoders() {
    static const std::vector<RenderEncoder> list = {
        {"H.264 (x264)", "mp4"}, {"H.265 (x265)", "mp4"}, {"VP9 (WebM)", "webm"}, {"H.264 NVIDIA", "mp4"},
        {"H.265 NVIDIA", "mp4"}, {"H.264 AMD", "mp4"},    {"H.264 Intel", "mp4"}, {"Auto", "mp4"},
    };
    return list;
}

// Auto: the graphics card's own H.264 encoder (NVIDIA NVENC, AMD AMF, Intel
// Quick Sync) when ffmpeg can really open it on this computer (a short test
// encode, once), else x264 on the processor.
int bestRenderEncoder(const std::string& ffmpeg) {
    static int best = -1;
    if (best >= 0) return best;
    best = 0;
    std::string card = sysinfo::hardware().gpu;
    for (char& c : card) c = char(std::tolower(static_cast<unsigned char>(c)));
    std::vector<int> tries;
    if (card.find("nvidia") != std::string::npos || card.find("geforce") != std::string::npos) tries = {3};
    else if (card.find("amd") != std::string::npos || card.find("radeon") != std::string::npos) tries = {5};
    else if (card.find("intel") != std::string::npos) tries = {6};
    static const char* const kCodec[] = {"libx264", "libx265", "libvpx-vp9", "h264_nvenc", "hevc_nvenc", "h264_amf", "h264_qsv"};
    for (int e : tries) {
        const std::vector<std::string> args = {"-hide_banner", "-loglevel", "error", "-f", "lavfi", "-i",
                                               "color=c=black:s=320x240:r=30:d=0.2", "-frames:v", "4", "-c:v", kCodec[e],
                                               "-f", "null", "-"};
        if (runProcess(ffmpeg, args) == 0) {
            best = e;
            break;
        }
    }
    return best;
}

std::vector<std::string> renderVideoArgs(const RenderOptions& o, const std::string& out) {
    const std::string br = std::to_string(std::max(1, o.bitrateMbps)) + "M";
    // Options > Encoding speed: each encoder's own presets, Balanced the ones
    // used before it was an option.
    const int sp = std::clamp(o.speed, 0, int(kRenderSpeedCount) - 1);
    auto pick = [sp](const char* faster, const char* balanced, const char* smaller) {
        return std::string(sp == kRenderFaster ? faster : sp == kRenderSmaller ? smaller : balanced);
    };
    const std::string x264 = pick("ultrafast", "veryfast", "medium"), x265 = pick("ultrafast", "fast", "medium");
    const std::string vpxDeadline = pick("realtime", "realtime", "good"), vpxCpu = pick("8", "8", "3");
    std::vector<std::string> a = {"-hide_banner", "-loglevel", "error", "-y", "-f", "rawvideo", "-pix_fmt", "rgba", "-s",
                                  std::to_string(o.width) + "x" + std::to_string(o.height), "-r", std::to_string(o.fps), "-i", "-",
                                  "-vf", "vflip"};
    if (o.bitrateMbps <= 0) {
        // Lossless (issue #94): every pixel as drawn, in RGB (no colour
        // conversion or halved colour), by the processor's encoder of the
        // chosen format - graphics cards' encoders have no reliable lossless.
        switch (o.encoder) {
            case 1:
            case 4:
                a.insert(a.end(), {"-c:v", "libx265", "-preset", x265, "-x265-params", "lossless=1:log-level=error", "-pix_fmt",
                                   "gbrp", "-tag:v", "hvc1"});
                break;
            case 2:
                a.insert(a.end(), {"-c:v", "libvpx-vp9", "-lossless", "1", "-deadline", vpxDeadline, "-cpu-used", vpxCpu, "-row-mt",
                                   "1", "-pix_fmt", "gbrp"});
                break;
            default: a.insert(a.end(), {"-c:v", "libx264rgb", "-preset", x264, "-qp", "0", "-pix_fmt", "bgr0"}); break;
        }
        a.push_back(out);
        return a;
    }
    switch (o.encoder) {
        case 1: a.insert(a.end(), {"-c:v", "libx265", "-preset", x265, "-b:v", br, "-pix_fmt", "yuv420p", "-tag:v", "hvc1"}); break;
        case 2:
            a.insert(a.end(), {"-c:v", "libvpx-vp9", "-b:v", br, "-deadline", vpxDeadline, "-cpu-used", vpxCpu, "-row-mt", "1",
                               "-pix_fmt", "yuv420p"});
            break;
        case 3: a.insert(a.end(), {"-c:v", "h264_nvenc", "-preset", pick("p1", "p4", "p7"), "-b:v", br, "-pix_fmt", "yuv420p"}); break;
        case 4:
            a.insert(a.end(), {"-c:v", "hevc_nvenc", "-preset", pick("p1", "p4", "p7"), "-b:v", br, "-pix_fmt", "yuv420p", "-tag:v",
                               "hvc1"});
            break;
        case 5:
            a.insert(a.end(), {"-c:v", "h264_amf"});
            if (sp != kRenderBalanced) a.insert(a.end(), {"-quality", pick("speed", "balanced", "quality")});
            a.insert(a.end(), {"-b:v", br, "-pix_fmt", "yuv420p"});
            break;
        case 6:
            a.insert(a.end(), {"-c:v", "h264_qsv"});
            if (sp != kRenderBalanced) a.insert(a.end(), {"-preset", pick("veryfast", "medium", "veryslow")});
            a.insert(a.end(), {"-b:v", br, "-pix_fmt", "nv12"});
            break;
        default:
            a.insert(a.end(), {"-c:v", "libx264", "-preset", x264, "-b:v", br, "-maxrate", br, "-bufsize",
                               std::to_string(std::max(1, o.bitrateMbps) * 2) + "M", "-pix_fmt", "yuv420p"});
            break;
    }
    a.push_back(out);
    return a;
}

std::vector<std::string> renderMuxArgs(const RenderOptions& o, const std::string& video, const std::string& wav,
                                       const std::string& out) {
    const bool webm = o.encoder == 2;
    std::vector<std::string> a = {"-hide_banner", "-loglevel", "error", "-y", "-i", video, "-i", wav, "-map", "0:v", "-map", "1:a",
                                  "-c:v", "copy"};
    const bool lossless = o.bitrateMbps <= 0;  // the sound too: Apple Lossless (a WebM holds only Opus)
    if (webm) a.insert(a.end(), {"-c:a", "libopus", "-b:a", lossless ? "320k" : "160k"});
    else if (lossless) a.insert(a.end(), {"-c:a", "alac", "-movflags", "+faststart"});
    else a.insert(a.end(), {"-c:a", "aac", "-b:a", "320k", "-movflags", "+faststart"});  // loud songs stay clean (issue #165)
    a.insert(a.end(), {"-shortest", out});
    return a;
}

VideoRenderer::VideoRenderer() = default;

VideoRenderer::~VideoRenderer() {
    std::string err;
    if (active_) finish(err);
}

bool VideoRenderer::start(const std::string& ffmpeg, const std::string& outBase, const RenderOptions& o, std::string& err) {
    if (active_) finish(err);
    err.clear();
    opt_ = o;
    opt_.width = std::clamp(o.width & ~1, 16, kMaxSide);  // the encoders want even sizes
    opt_.height = std::clamp(o.height & ~1, 16, kMaxSide);
    opt_.fps = std::clamp(o.fps, 1, 1000);
    if (opt_.encoder < 0 || opt_.encoder >= int(renderEncoders().size())) opt_.encoder = 0;
    if (platform::kAndroid) opt_.encoder = 0;  // the phone's H.264 encoder, in an .mp4
    else if (opt_.encoder == 7) {
        opt_.encoder = bestRenderEncoder(ffmpeg);
        // The graphics cards' H.264 encoders stop at 4096 pixels a side: a
        // bigger video (a Custom size, issue #185) is the processor's.
        if (std::max(opt_.width, opt_.height) > 4096) opt_.encoder = 0;
    }
    const std::string ext = renderEncoders()[size_t(opt_.encoder)].ext;
    ffmpeg_ = ffmpeg;
    outBase_ = outBase;
    final_ = outBase + "." + ext;
    videoTmp_ = outBase + ".tmp." + ext;
    wavTmp_ = outBase + ".tmp.wav";
    log_ = outBase + ".log";
    std::error_code ec;
    fs::create_directories(u8path(outBase).parent_path(), ec);
    rt_ = LoadRenderTexture(opt_.width, opt_.height);
    // A picture bigger than the graphics card can draw into is made but left
    // incomplete (raylib keeps its id): refused here, not recorded black.
    if (!rt_.id || !rlFramebufferComplete(rt_.id)) {
        releaseTargets();
        err = "could not make a " + std::to_string(opt_.width) + "x" + std::to_string(opt_.height) +
              " picture to record (the graphics card's largest is smaller: try a smaller video size)";
        return false;
    }
    SetTextureFilter(rt_.texture, TEXTURE_FILTER_BILINEAR);
    makeCanvas();
    frames_ = 0;
    audioFrames_ = 0;
    failed_ = false;
    limiter_.reset();
    if (opt_.audio && opt_.limiter) limiter_ = std::make_unique<AudioLimiter>(opt_.limit);
    const double delayMs = std::clamp(opt_.audioDelayMs, -10000.0, 10000.0);
    // Adjust Delay with the picture (issue #256): whole frames, sound and picture together.
    const long long shift = opt_.delayMoves == kRenderDelayPicture ? renderShiftFrames(delayMs, opt_.fps) : 0;
    holdFrames_ = shift > 0 ? shift : 0;
    dropFrames_ = shift < 0 ? -shift : 0;
    repeat_ = 0;
    silence_ = 0;
    dropAudio_ = false;
    // ...or the sound alone (issue #231); moving the notes (issue #260) is the game's clock's.
    delay_.reset(opt_.audio && opt_.delayMoves == kRenderDelaySound ? std::llround(delayMs * 44.1) : 0);
    if (platform::kAndroid) {
        // Straight into the finished .mp4, sound included.
        android_ = std::make_unique<AndroidEncoder>();
        if (!android_->start(final_, opt_.width, opt_.height, opt_.fps, opt_.bitrateMbps, opt_.audio, err)) {
            android_.reset();
            releaseTargets();
            removeFile(final_);
            return false;
        }
        galleryName_ = u8path(final_).filename().string();
        startWorker();
        active_ = true;
        return true;
    }
    if (!proc_.start(ffmpeg, renderVideoArgs(opt_, videoTmp_), log_)) {
        releaseTargets();
        err = "could not start ffmpeg";
        return false;
    }
    usePbo_ = initPbo();
    startWorker();
    if (opt_.audio) {
        wav_ = std::fopen(wavTmp_.c_str(), "wb");
        if (wav_) {
            std::fwrite("RIFF", 1, 4, wav_);
            put32(wav_, 36);  // sizes written at the end
            std::fwrite("WAVEfmt ", 1, 8, wav_);
            put32(wav_, 16);
            put16(wav_, 1);
            put16(wav_, 2);
            put32(wav_, 44100);
            put32(wav_, 44100 * 4);
            put16(wav_, 4);
            put16(wav_, 16);
            std::fwrite("data", 1, 4, wav_);
            put32(wav_, 0);
        }
    }
    active_ = true;
    return true;
}

// ------------------------------------------- a Custom size's shape (#188) --

void fitCanvasSize(int w, int h, FrameFit fit, int& cw, int& ch) {
    cw = ch = 0;
    if (w <= 0 || h <= 0 || fit == FrameFit::BlackBars || fit == FrameFit::Fit || int64_t(w) * 9 == int64_t(h) * 16) return;
    const double sx = double(w) / 1280.0, sy = double(h) / 720.0;
    const double s = std::min(fit == FrameFit::BlurredBars ? std::min(sx, sy) : std::max(sx, sy), double(kFitMaxSide) / 1280.0);
    cw = std::max(16, int(std::lround(1280.0 * s)));
    ch = std::max(9, int(std::lround(720.0 * s)));
}

void fitRects(int w, int h, int cw, int ch, FrameFit fit, Rectangle& src, Rectangle& dst) {
    src = {0, 0, float(cw), float(ch)};
    dst = {0, 0, float(w), float(h)};
    if (w <= 0 || h <= 0 || cw <= 0 || ch <= 0) return;
    if (fit == FrameFit::Fill) {
        // The middle of the picture, in the video's shape.
        const double shape = double(w) / h;
        if (shape > double(cw) / ch) {
            src.height = float(cw / shape);
            src.y = (float(ch) - src.height) * 0.5f;
        } else {
            src.width = float(ch * shape);
            src.x = (float(cw) - src.width) * 0.5f;
        }
    } else if (fit != FrameFit::Stretch) {
        const float s = std::min(float(w) / float(cw), float(h) / float(ch));
        dst = {(float(w) - float(cw) * s) * 0.5f, (float(h) - float(ch) * s) * 0.5f, float(cw) * s, float(ch) * s};
    }
}

std::vector<std::pair<int, int>> fitBlurSizes(int cw, int ch) {
    std::vector<std::pair<int, int>> out;
    for (int bw = cw / 2, bh = ch / 2; bw >= 8 && bh >= 4; bw /= 2, bh /= 2) {
        out.push_back({bw, bh});
        if (bw <= 96) break;  // a few dozen pixels across: blurred enough
    }
    return out;
}

// A Custom size of another shape than 16:9 (issue #188): the game drawn into
// a 16:9 picture of its own, put in the video as Custom picture says. One the
// graphics card cannot make: drawn straight into the video (black bars).
void VideoRenderer::makeCanvas() {
    const FrameFit fit = FrameFit(std::clamp(opt_.fit, 0, kFrameFitLast));
    int cw = 0, ch = 0;
    fitCanvasSize(opt_.width, opt_.height, fit, cw, ch);
    if (!cw) return;
    canvas_ = LoadRenderTexture(cw, ch);
    if (!canvas_.id || !rlFramebufferComplete(canvas_.id)) {
        if (canvas_.id) UnloadRenderTexture(canvas_);
        canvas_ = {};
        return;
    }
    SetTextureFilter(canvas_.texture, TEXTURE_FILTER_BILINEAR);
    if (fit != FrameFit::BlurredBars) return;
    for (const auto& [bw, bh] : fitBlurSizes(cw, ch)) {
        RenderTexture2D b = LoadRenderTexture(bw, bh);
        if (!b.id || !rlFramebufferComplete(b.id)) {
            if (b.id) UnloadRenderTexture(b);
            break;
        }
        SetTextureFilter(b.texture, TEXTURE_FILTER_BILINEAR);
        blur_.push_back(b);
    }
}

// Render textures are kept bottom row first: each one is drawn flipped.
void VideoRenderer::compose() {
    if (!canvas_.id || !rt_.id) return;
    const FrameFit fit = FrameFit(std::clamp(opt_.fit, 0, kFrameFitLast));
    const Texture2D& t = canvas_.texture;
    const int w = rt_.texture.width, h = rt_.texture.height;
    Rectangle src, dst;
    fitRects(w, h, t.width, t.height, fit, src, dst);
    // Its alpha back to 1 everywhere (blending lowered it in places), its
    // colours as they are: drawn over what is there as it is.
    BeginTextureMode(canvas_);
    rlSetBlendFactorsSeparate(RL_ZERO, RL_ONE, RL_ONE, RL_ZERO, RL_FUNC_ADD, RL_FUNC_ADD);
    BeginBlendMode(BLEND_CUSTOM_SEPARATE);
    DrawRectangle(0, 0, t.width, t.height, BLACK);
    EndBlendMode();
    EndTextureMode();
    const RenderTexture2D* small = nullptr;
    if (fit == FrameFit::BlurredBars) {
        // The picture made small, half its size at a time (each pixel the
        // average of four), then drawn big behind it: blurred.
        const RenderTexture2D* at = &canvas_;
        for (const RenderTexture2D& b : blur_) {
            const Texture2D& a = at->texture;
            BeginTextureMode(b);
            DrawTexturePro(a, {0, 0, float(a.width), -float(a.height)}, {0, 0, float(b.texture.width), float(b.texture.height)}, {0, 0},
                           0, WHITE);
            EndTextureMode();
            at = &b;
        }
        if (at != &canvas_) small = at;
    }
    BeginTextureMode(rt_);
    ClearBackground(BLACK);
    if (small) {
        const Texture2D& a = small->texture;
        const float s = std::max(float(w) / float(a.width), float(h) / float(a.height));
        DrawTexturePro(a, {0, 0, float(a.width), -float(a.height)},
                       {(float(w) - float(a.width) * s) * 0.5f, (float(h) - float(a.height) * s) * 0.5f, float(a.width) * s,
                        float(a.height) * s},
                       {0, 0}, 0, Color{105, 105, 105, 255});  // darker: the picture stands out
    }
    DrawTexturePro(t, {src.x, float(t.height) - src.y - src.height, src.width, -src.height}, dst, {0, 0}, 0, WHITE);
    EndTextureMode();
}

void VideoRenderer::releaseTargets() {
    for (RenderTexture2D& b : blur_)
        if (b.id) UnloadRenderTexture(b);
    blur_.clear();
    if (canvas_.id) UnloadRenderTexture(canvas_);
    canvas_ = {};
    if (rt_.id) UnloadRenderTexture(rt_);
    rt_ = {};
}

// ------------------------------------------------- the encoder's thread --

void VideoRenderer::startWorker() {
    stopWorker_ = false;
    queuedFrames_ = 0;
    jobs_.clear();
    worker_ = std::thread([this] { workerLoop(); });
}

void VideoRenderer::stopWorker() {
    if (!worker_.joinable()) return;
    {
        std::lock_guard<std::mutex> lk(qm_);
        stopWorker_ = true;  // after what is queued
    }
    qcv_.notify_all();
    worker_.join();
    spare_.clear();
}

void VideoRenderer::workerLoop() {
    for (;;) {
        Job j;
        {
            std::unique_lock<std::mutex> lk(qm_);
            qcv_.wait(lk, [&] { return !jobs_.empty() || stopWorker_; });
            if (jobs_.empty()) return;
            j = std::move(jobs_.front());
            jobs_.pop_front();
        }
        if (!failed_) {
            if (android_) {
                if (!j.px.empty() && !android_->video(j.px.data())) failed_ = true;
                if (!j.pcm.empty()) android_->audio(j.pcm.data(), j.pcm.size() / 2);
            } else if (!j.px.empty() && !proc_.write(j.px.data(), j.px.size())) {
                failed_ = true;  // ffmpeg stopped
            }
        }
        std::lock_guard<std::mutex> lk(qm_);
        if (!j.px.empty()) {
            --queuedFrames_;
            if (spare_.size() < size_t(kQueued) + 1) spare_.push_back(std::move(j.px));
        }
        qcv_.notify_all();
    }
}

void VideoRenderer::post(Job&& j) {
    std::unique_lock<std::mutex> lk(qm_);
    const bool frame = !j.px.empty();
    // The game waits only when the encoder is kQueued frames behind.
    qcv_.wait(lk, [&] { return !frame || queuedFrames_ < kQueued || failed_; });
    if (frame) ++queuedFrames_;
    jobs_.push_back(std::move(j));
    qcv_.notify_all();
}

void VideoRenderer::postFrame(Job&& j) {
    for (; repeat_ > 0 && !failed_; --repeat_) {  // Adjust Delay, later (issue #256): the first frame held
        Job c;
        c.px = takeBuffer(j.px.size());
        std::memcpy(c.px.data(), j.px.data(), j.px.size());
        post(std::move(c));
    }
    repeat_ = 0;
    post(std::move(j));
}

std::vector<uint8_t> VideoRenderer::takeBuffer(size_t bytes) {
    std::vector<uint8_t> b;
    {
        std::lock_guard<std::mutex> lk(qm_);
        if (!spare_.empty()) {
            b = std::move(spare_.back());
            spare_.pop_back();
        }
    }
    b.resize(bytes);
    return b;
}

// ------------------------------------------ reading frames back, late --

bool VideoRenderer::initPbo() {
#if defined(__ANDROID__)
    return false;  // OpenGL ES 2 has no pixel buffers
#else
    const GlPbo& gl = glPbo();
    if (!gl.ok) return false;
    const std::ptrdiff_t bytes = std::ptrdiff_t(opt_.width) * opt_.height * 4;
    gl.GenBuffers(3, pbo_);
    for (unsigned b : pbo_) {
        gl.BindBuffer(kPixelPackBuffer, b);
        gl.BufferData(kPixelPackBuffer, bytes, nullptr, kStreamRead);
    }
    gl.BindBuffer(kPixelPackBuffer, 0);
    pboHead_ = pboPending_ = 0;
    return pbo_[0] && pbo_[1] && pbo_[2];
#endif
}

void VideoRenderer::readPbo() {
#if !defined(__ANDROID__)
    const GlPbo& gl = glPbo();
    gl.BindFramebuffer(kReadFramebuffer, rt_.id);
    gl.BindBuffer(kPixelPackBuffer, pbo_[pboHead_ % 3]);
    gl.ReadPixels(0, 0, opt_.width, opt_.height, kRgba, kUnsignedByte, nullptr);  // into the buffer, no waiting
    gl.BindBuffer(kPixelPackBuffer, 0);
    gl.BindFramebuffer(kReadFramebuffer, 0);
    ++pboHead_;
    ++pboPending_;
#endif
}

void VideoRenderer::collectPbo() {
#if !defined(__ANDROID__)
    if (pboPending_ <= 0) return;
    const GlPbo& gl = glPbo();
    const size_t bytes = size_t(opt_.width) * size_t(opt_.height) * 4;
    gl.BindBuffer(kPixelPackBuffer, pbo_[(pboHead_ - pboPending_) % 3]);
    --pboPending_;
    Job j;
    if (const void* p = gl.MapBufferRange(kPixelPackBuffer, 0, std::ptrdiff_t(bytes), kMapRead)) {
        j.px = takeBuffer(bytes);
        std::memcpy(j.px.data(), p, bytes);
        gl.UnmapBuffer(kPixelPackBuffer);
    } else {
        failed_ = true;
    }
    gl.BindBuffer(kPixelPackBuffer, 0);
    if (!j.px.empty()) postFrame(std::move(j));
#endif
}

void VideoRenderer::freePbo() {
#if !defined(__ANDROID__)
    if (pbo_[0]) glPbo().DeleteBuffers(3, pbo_);
#endif
    pbo_[0] = pbo_[1] = pbo_[2] = 0;
    pboHead_ = pboPending_ = 0;
    usePbo_ = false;
}

unsigned renderAudioFrames(long long frame, int fps) {
    const uint64_t f = uint64_t(std::max(1, fps));
    const uint64_t a = uint64_t(frame) * 44100 / f, b = uint64_t(frame + 1) * 44100 / f;
    return unsigned(b - a);
}

double renderClockOffsetMs(const RenderOptions& o, double rate) {
    if (o.delayMoves != kRenderDelayNotes || !std::isfinite(o.audioDelayMs) || !std::isfinite(rate)) return 0.0;
    return std::clamp(o.audioDelayMs, -10000.0, 10000.0) * rate;
}

long long renderShiftFrames(double delayMs, int fps) {
    if (!std::isfinite(delayMs)) return 0;
    return std::llround(std::clamp(delayMs, -10000.0, 10000.0) * double(std::max(1, fps)) / 1000.0);
}

uint64_t renderSoundOfFrames(long long frames, int fps) {
    return frames > 0 ? uint64_t(frames) * 44100 / uint64_t(std::max(1, fps)) : 0;
}

unsigned VideoRenderer::audioFramesFor(long long frame) const { return renderAudioFrames(frame, opt_.fps); }

bool VideoRenderer::captureFrame() {
    if (!active_ || !rt_.id || failed_) return false;
    if (dropFrames_ > 0) {  // Adjust Delay, sooner (issue #256): this frame left out, its sound too
        --dropFrames_;
        dropAudio_ = true;
        return true;
    }
    if (holdFrames_ > 0) {  // later: the first frame held so long, silence with it
        repeat_ = holdFrames_;
        silence_ = renderSoundOfFrames(holdFrames_, opt_.fps);  // (frames_ is 0: the first frame)
        frames_ += holdFrames_;
        holdFrames_ = 0;
    }
    if (usePbo_) {
        // This frame goes into a pixel buffer; the one from two frames ago,
        // long since copied by the graphics card, goes to the encoder.
        if (pboPending_ >= 3) collectPbo();
        readPbo();
        if (pboPending_ >= 3) collectPbo();
    } else {
        void* px = rlReadTexturePixels(rt_.texture.id, rt_.texture.width, rt_.texture.height, rt_.texture.format);
        if (!px) return false;
        const size_t bytes = size_t(rt_.texture.width) * size_t(rt_.texture.height) * 4;
        Job j;
        j.px = takeBuffer(bytes);
        std::memcpy(j.px.data(), px, bytes);
        MemFree(px);
        postFrame(std::move(j));
    }
    ++frames_;
    return !failed_;
}

AudioLimiter::AudioLimiter(const LimiterSettings& s)
    : ceiling_(float(std::pow(10.0, std::clamp(double(s.ceilingDb), -60.0, 0.0) / 20.0))),
      release_(float(1.0 - std::exp(-1.0 / (std::clamp(double(s.releaseMs), 1.0, 60000.0) / 1000.0 * kRate)))),
      gainIn_(float(std::pow(10.0, std::clamp(double(s.gainDb), -60.0, s.disableLoudness ? 0.0 : 60.0) / 20.0))),
      look_(unsigned(std::clamp(std::lround(double(s.lookMs) * kRate / 1000.0), 1L, long(kRate / 10)))),
      hold_(unsigned(std::clamp(std::lround(double(s.holdMs) * kRate / 1000.0), 0L, long(kRate)))),
      kneeFrom_(s.kneeDb > 0 ? ceiling_ * float(std::pow(10.0, -std::clamp(double(s.kneeDb), 0.1, 40.0) / 20.0)) : 0.0f),
      clip_(s.clip == 1 || s.clip == 2 ? s.clip : 0),
      clipAt_(float(std::pow(10.0, std::clamp(double(s.clipDb), -60.0, 0.0) / 20.0))),
      truePeak_(s.truePeak),
      room_(s.truePeakRoomDb < 0 ? float(std::pow(10.0, std::clamp(double(s.truePeakRoomDb), -60.0, 0.0) / 20.0)) : 0.0f),
      shotcut_(s.shotcut), delay_(size_t(look_ + 1) * 2, 0.0f),
      mins_(look_, 1.0f), minSum_(look_), level_(s.disableLoudness) {
    window_.make(size_t(look_) + hold_ + 2);
    if (!level_) return;
    // BS.1770: loudness = -0.691 + 10 log10(the K-weighted mean square, the
    // channels added); the limit as the sum of the squares over a window.
    const double lufs = std::isfinite(s.loudnessLufs) ? std::clamp(double(s.loudnessLufs), -70.0, 0.0) : -14.0;
    levelTarget_ = std::pow(10.0, (lufs + 0.691) / 10.0) * kLoudWin;
    levelDelay_.assign(size_t(kLoudWin) * 2, 0.0f);
    levelSq_.assign(kLoudWin, 0.0);
    levelRelease_ = float(1.0 - std::exp(-1.0 / (0.5 * kRate)));  // back over half a second
}

// ITU-R BS.1770-4's K-weighting for kRate: a high shelf (+4 dB over about
// 1.5 kHz, the head's effect) and a high-pass at 38 Hz, the coefficients
// worked out as the standard does (at 48 kHz they are its table's).
AudioLimiter::KWeighting::KWeighting() {
    const double pi = 3.14159265358979323846;
    double f0 = 1681.974450955533, q = 0.7071752369554196, k = std::tan(pi * f0 / kRate);
    const double vh = std::pow(10.0, 3.999843853973347 / 20.0), vb = std::pow(vh, 0.4996667741545416);
    double a0 = 1 + k / q + k * k;
    pre[0] = (vh + vb * k / q + k * k) / a0;
    pre[1] = 2 * (k * k - vh) / a0;
    pre[2] = (vh - vb * k / q + k * k) / a0;
    pre[3] = 2 * (k * k - 1) / a0;
    pre[4] = (1 - k / q + k * k) / a0;
    f0 = 38.13547087602444;
    q = 0.5003270373238773;
    k = std::tan(pi * f0 / kRate);
    a0 = 1 + k / q + k * k;
    rlb[0] = 1;
    rlb[1] = -2;
    rlb[2] = 1;
    rlb[3] = 2 * (k * k - 1) / a0;
    rlb[4] = (1 - k / q + k * k) / a0;
}

// One channel's sample through both filters (transposed direct form II).
double AudioLimiter::KWeighting::run(int ch, double x) {
    double* z = s[ch];
    const double y = pre[0] * x + z[0];
    z[0] = pre[1] * x - pre[3] * y + z[1];
    z[1] = pre[2] * x - pre[4] * y;
    const double w = rlb[0] * y + z[2];
    z[2] = rlb[1] * y - rlb[3] * w + z[3];
    z[3] = rlb[2] * y - rlb[4] * w;
    return w;
}

// The loudness stage: frame n in, the K-weighted squares of the last
// kLoudWin frames added up (the window ending at n) and the gain that window
// wants to be at the limit; frame n - kLoudWin + 1 goes out at the least of
// the gains wanted by the windows it is in (the ones ending at it to the one
// ending at n), so no window is past the limit - the gain falling as the
// loud part comes into them, ahead of it, and rising, after it, no faster
// than over half a second.
bool AudioLimiter::level(float& l, float& r) {
    const uint64_t n = levelN_++;
    const size_t at = size_t(n % kLoudWin);
    const double kl = kw_.run(0, l), kr = kw_.run(1, r), q = kl * kl + kr * kr;
    levelSum_ += q - levelSq_[at];
    levelSq_[at] = q;
    levelDelay_[at * 2] = l;
    levelDelay_[at * 2 + 1] = r;
    if ((n & 0xFFFFu) == 0xFFFFu) {  // the running sum, added up afresh now and then
        levelSum_ = 0;
        for (double v : levelSq_) levelSum_ += v;
    }
    const float want = levelSum_ > levelTarget_ ? float(std::sqrt(levelTarget_ / levelSum_)) : 1.0f;
    while (!levelMin_.empty() && levelMin_.back().second >= want) levelMin_.pop_back();
    levelMin_.emplace_back(n, want);
    while (levelMin_.front().first + kLoudWin <= n) levelMin_.pop_front();
    if (n + 1 < kLoudWin) return false;
    const float g = levelMin_.front().second;
    levelGain_ = g < levelGain_ ? g : levelGain_ + (g - levelGain_) * levelRelease_;
    const size_t out = size_t((n + 1) % kLoudWin);  // frame n - kLoudWin + 1
    l = levelDelay_[out * 2] * levelGain_;
    r = levelDelay_[out * 2 + 1] * levelGain_;
    return true;
}

double AudioLimiter::loudness(const float* stereo, size_t frames) {
    KWeighting kw;
    double sum = 0;
    for (size_t i = 0; i < frames; ++i) {
        const double l = kw.run(0, stereo[2 * i]), r = kw.run(1, stereo[2 * i + 1]);
        sum += l * l + r * r;
    }
    return frames && sum > 0 ? -0.691 + 10.0 * std::log10(sum / double(frames)) : -200.0;
}

double AudioLimiter::loudestMomentary(const float* stereo, size_t frames) {
    KWeighting kw;
    std::vector<double> sq(frames + 1, 0.0);  // running sums
    for (size_t i = 0; i < frames; ++i) {
        const double l = kw.run(0, stereo[2 * i]), r = kw.run(1, stereo[2 * i + 1]);
        sq[i + 1] = sq[i] + l * l + r * r;
    }
    double most = 0;
    for (size_t end = std::min<size_t>(kLoudWin, frames);; end += kRate / 100) {
        const size_t e = std::min(end, frames);
        most = std::max(most, sq[e] - sq[e > kLoudWin ? e - kLoudWin : 0]);
        if (e >= frames) break;
    }
    return most > 0 ? -0.691 + 10.0 * std::log10(most / kLoudWin) : -200.0;
}

namespace {
// The points a quarter, a half and three quarters of the way from frame c to
// c + 1: frames c - 5 .. c + 6 weighed by a Lanczos kernel (sinc windowed by a
// wider sinc), each phase's weights adding up to 1.
struct TruePeakFilter {
    float h[3][AudioLimiter::kTaps];
    TruePeakFilter() {
        const double pi = 3.14159265358979323846, a = AudioLimiter::kAhead;
        auto sinc = [&](double x) { return x == 0 ? 1.0 : std::sin(pi * x) / (pi * x); };
        for (int p = 0; p < 3; ++p) {
            double sum = 0, w[AudioLimiter::kTaps];
            for (unsigned k = 0; k < AudioLimiter::kTaps; ++k) {
                const double t = (p + 1) / 4.0 - (double(k) - (a - 1));  // frame c - 5 + k from the point
                w[k] = std::fabs(t) < a ? sinc(t) * sinc(t / a) : 0.0;
                sum += w[k];
            }
            for (unsigned k = 0; k < AudioLimiter::kTaps; ++k) h[p][k] = float(w[k] / sum);
        }
    }
    // The loudest of the three points; x: frames c - 5 .. c + 6 of one channel.
    float between(const float* x) const {
        float m = 0;
        for (const auto& ph : h) {
            float y = 0;
            for (unsigned k = 0; k < AudioLimiter::kTaps; ++k) y += ph[k] * x[k];
            m = std::max(m, std::fabs(y));
        }
        return m;
    }
};
const TruePeakFilter& truePeakFilter() {
    static const TruePeakFilter f;
    return f;
}
}  // namespace

float AudioLimiter::truePeak(const float* stereo, size_t frames) {
    const TruePeakFilter& f = truePeakFilter();
    float m = 0, x[kTaps];
    for (size_t c = kAhead - 1; c + kAhead < frames; ++c)  // the wave from frame c to c + 1, with its neighbours
        for (size_t ch = 0; ch < 2; ++ch) {
            m = std::max(m, std::fabs(stereo[2 * c + ch]));
            for (unsigned k = 0; k < kTaps; ++k) x[k] = stereo[2 * (c - (kAhead - 1) + k) + ch];
            m = std::max(m, f.between(x));
        }
    return m;
}

// Frame n in: frame c = n - kAhead is limited now, with its true peak - its
// samples and the wave between it and its neighbours (frames up to n).
void AudioLimiter::step(float l, float r, std::vector<float>& out) {
    l *= gainIn_;
    r *= gainIn_;
    if (level_ && !level(l, r)) return;  // with Disable loudness: the frame kLoudWin - 1 back, at its gain
    if (clip_) {  // Brickwall's clippers (issue #189): no sample past clipAt_
        const float at = clipAt_, knee = at * 0.5f;
        const auto shape = [&](float x) {
            if (x != x) return 0.0f;
            const float a = std::fabs(x);
            if (clip_ == 2) return a <= at ? x : std::copysign(at, x);  // hard: cut off at it
            if (a <= knee) return x;
            // Soft: over half the level, bent toward it - as steep as the
            // sound where the bend starts, flatter and flatter, never past it.
            return std::copysign(knee + (at - knee) * std::tanh((a - knee) / (at - knee)), x);
        };
        l = shape(l);
        r = shape(r);
    }
    const uint64_t n = in_++;
    ring_[0][n & 15] = l;
    ring_[1][n & 15] = r;
    if (n < kAhead) return;
    const uint64_t c = n - kAhead;
    float seg = 0;  // the wave between the samples (true peak off: the samples alone)
    if (truePeak_ || room_ > 0) {
        const TruePeakFilter& f = truePeakFilter();
        float x[kTaps];
        for (int ch = 0; ch < 2; ++ch) {
            for (unsigned k = 0; k < kTaps; ++k) x[k] = ring_[ch][(c - (kAhead - 1) + k) & 15];  // before frame 0: zeros
            seg = std::max(seg, f.between(x));
        }
    }
    const float cl = ring_[0][c & 15], cr = ring_[1][c & 15];
    const float sample = std::max(std::fabs(cl), std::fabs(cr));
    const float wave = std::max({sample, seg, segBefore_});  // the true peak (the samples alone without it)
    segBefore_ = seg;
    // The gain this frame wants: its peak under the ceiling, and with the
    // encoder's room (the Shotcut style) its true peak under that too.
    const float peak = truePeak_ ? wave : sample;
    float want = peak > ceiling_ ? ceiling_ / peak : 1.0f;
    if (kneeFrom_ > 0 && peak > kneeFrom_) {
        // A soft knee (Brickwall's Soft limit, issue #189): over its start the
        // sound comes out ever nearer the ceiling, never past it - lowered a
        // little at first, then more and more.
        const float span = ceiling_ - kneeFrom_;
        want = std::min(want, (ceiling_ - span * std::exp(-(peak - kneeFrom_) / span)) / peak);
    }
    if (room_ > 0 && wave > room_) want = std::min(want, room_ / wave);
    limit(cl, cr, want, out);
}

// Input frame n: the gain each frame wants (to bring it to the ceiling), its
// minimum over the last look_ + 1 frames, and that averaged over the last
// look_ frames - no more than any wanted in the look_ frames before it, so
// frame n - look_, which goes out now, is under the ceiling, and the gain
// moves smoothly. Rising, it comes back slowly (the release).
void AudioLimiter::limit(float l, float r, float want, std::vector<float>& out) {
    while (!window_.empty() && window_.back().second >= want) window_.pop_back();
    window_.push_back(n_, want);
    while (window_.front().first + look_ + hold_ < n_) window_.pop_front();  // with a hold, a peak's gain kept that long after it
    const size_t m = size_t(n_ % look_);
    minSum_ += double(window_.front().second) - double(mins_[m]);
    mins_[m] = window_.front().second;
    const size_t d = size_t(n_ % (look_ + 1)) * 2;
    delay_[d] = l;
    delay_[d + 1] = r;
    if (n_ >= look_) {  // frame n - look_ goes out
        const float g = float(std::min(1.0, minSum_ / double(look_)));
        // Rising, what is left of the reduction shrinks by the same share
        // every frame (to 37% over one release). Shotcut's (measured on its
        // filter, issue #184) heads for 0 dB all along, a coming peak only
        // holding it under what that peak allows; the game's own heads for
        // what the coming peaks want.
        if (g < gain_) gain_ = g;
        else if (shotcut_) gain_ = std::min(g, gain_ + (1.0f - gain_) * release_);
        else gain_ += (g - gain_) * release_;
        const size_t o = size_t((n_ - look_) % (look_ + 1)) * 2;
        // Nothing past the ceiling (rounding in the running sum aside); a
        // sample that is not a number is silence.
        const auto hold = [c = ceiling_](float x) { return std::fabs(x) <= c ? x : (x != x ? 0.0f : std::copysign(c, x)); };
        out.push_back(hold(delay_[o] * gain_));
        out.push_back(hold(delay_[o + 1] * gain_));
    }
    if ((++n_ & 0xFFFFu) == 0) {  // the running sum, added up afresh now and then
        minSum_ = 0;
        for (float v : mins_) minSum_ += double(v);
    }
}

void AudioLimiter::process(const float* in, unsigned frames, std::vector<float>& out) {
    out.clear();
    out.reserve(size_t(frames) * 2);
    for (unsigned i = 0; i < frames; ++i) step(in[2 * i], in[2 * i + 1], out);
}

void AudioLimiter::reset() {
    std::memset(ring_, 0, sizeof ring_);
    in_ = 0;
    segBefore_ = 0;
    gain_ = 1.0f;
    n_ = 0;
    std::fill(delay_.begin(), delay_.end(), 0.0f);
    std::fill(mins_.begin(), mins_.end(), 1.0f);
    minSum_ = double(look_);
    window_.head = window_.size = 0;
    if (!level_) return;
    kw_ = KWeighting();
    std::fill(levelDelay_.begin(), levelDelay_.end(), 0.0f);
    std::fill(levelSq_.begin(), levelSq_.end(), 0.0);
    levelSum_ = 0;
    levelN_ = 0;
    levelMin_.clear();
    levelGain_ = 1.0f;
}

void AudioLimiter::flush(std::vector<float>& out) {
    out.clear();
    for (unsigned i = 0; i < latency(); ++i) step(0.0f, 0.0f, out);  // as many out in all as came in
}

void VideoRenderer::addAudio(const float* stereo, unsigned frames) {
    if (dropAudio_) {  // the sound of a frame left out (Adjust Delay, sooner: issue #256)
        dropAudio_ = false;
        return;
    }
    if (!active_ || frames == 0 || !(wav_ || (android_ && opt_.audio))) return;
    if (silence_ > 0) {  // the held first frame's silence (Adjust Delay, later)
        const std::vector<float> quiet(size_t(silence_) * 2, 0.0f);
        silence_ = 0;
        limitAndEmit(quiet.data(), unsigned(quiet.size() / 2));
    }
    limitAndEmit(stereo, frames);
}

void VideoRenderer::limitAndEmit(const float* stereo, unsigned frames) {
    if (limiter_) {
        limiter_->process(stereo, frames, limited_);
        if (limited_.empty()) return;
        emitAudio(limited_.data(), unsigned(limited_.size() / 2));
        return;
    }
    emitAudio(stereo, frames);
}

void AudioDelayLine::reset(long long frames) {
    delay_ = frames > 0 ? uint64_t(frames) : 0;
    skipTotal_ = skipLeft_ = frames < 0 ? uint64_t(-frames) : 0;
    held_.assign(size_t(delay_) * 2, 0.0f);  // later: silence first
}

void AudioDelayLine::push(const float* stereo, unsigned frames, std::vector<float>& out) {
    out.clear();
    if (skipLeft_ > 0) {
        const unsigned skip = unsigned(std::min<uint64_t>(skipLeft_, frames));
        skipLeft_ -= skip;
        stereo += size_t(skip) * 2;
        frames -= skip;
    }
    if (frames == 0) return;
    if (delay_ == 0) {
        out.assign(stereo, stereo + size_t(frames) * 2);
        return;
    }
    held_.insert(held_.end(), stereo, stereo + size_t(frames) * 2);
    const size_t ready = held_.size() / 2 - size_t(delay_);
    out.assign(held_.begin(), held_.begin() + std::ptrdiff_t(ready * 2));
    held_.erase(held_.begin(), held_.begin() + std::ptrdiff_t(ready * 2));
}

void AudioDelayLine::finish(std::vector<float>& out) {
    out.assign(size_t(skipTotal_ - skipLeft_) * 2, 0.0f);
    held_.assign(size_t(delay_) * 2, 0.0f);
    skipLeft_ = skipTotal_;
}

void VideoRenderer::emitAudio(const float* stereo, unsigned frames) {
    if (!delay_.active()) {
        writeAudio(stereo, frames);
        return;
    }
    delay_.push(stereo, frames, delayed_);
    if (!delayed_.empty()) writeAudio(delayed_.data(), unsigned(delayed_.size() / 2));
}

void VideoRenderer::writeAudio(const float* stereo, unsigned frames) {
    pcm_.resize(size_t(frames) * 2);
    for (size_t i = 0; i < pcm_.size(); ++i) pcm_[i] = int16_t(std::lround(std::clamp(stereo[i], -1.0f, 1.0f) * 32767.0f));
    audioFrames_ += frames;
    if (android_) {  // encoded with the frames, on the encoder's thread
        Job j;
        j.pcm = pcm_;
        post(std::move(j));
        return;
    }
    std::fwrite(pcm_.data(), 2, pcm_.size(), wav_);
}

void VideoRenderer::closeWav() {
    if (!wav_) return;
    const uint64_t bytes = std::min<uint64_t>(audioFrames_ * 4, 0xFFFFFF00ull);
    std::fseek(wav_, 4, SEEK_SET);
    put32(wav_, uint32_t(36 + bytes));
    std::fseek(wav_, 40, SEEK_SET);
    put32(wav_, uint32_t(bytes));
    std::fclose(wav_);
    wav_ = nullptr;
}

std::string VideoRenderer::finish(std::string& err) {
    err.clear();
    if (!active_) return "";
    if (limiter_ && (wav_ || (android_ && opt_.audio))) {  // the limiter's last frames (its look-ahead)
        limiter_->flush(limited_);
        if (!limited_.empty()) emitAudio(limited_.data(), unsigned(limited_.size() / 2));
    }
    if (delay_.active() && (wav_ || (android_ && opt_.audio))) {  // Adjust Delay, sooner: silence for what was left out
        delay_.finish(delayed_);
        if (!delayed_.empty()) writeAudio(delayed_.data(), unsigned(delayed_.size() / 2));
    }
    delay_.reset(0);
    limiter_.reset();
    active_ = false;
    while (usePbo_ && pboPending_ > 0) collectPbo();  // the last frames, still in pixel buffers
    stopWorker();  // everything queued reaches the encoder
    freePbo();
    if (android_) {
        const bool ok = !failed_ && android_->finish(err);
        android_.reset();
        if (rt_.id) {
            releaseTargets();
        }
        if (!ok || frames_ == 0) {
            if (err.empty()) err = frames_ == 0 ? "nothing was recorded" : "the video encoder stopped";
            removeFile(final_);
            return "";
        }
#if defined(__ANDROID__)
        // Into the phone's Movies/GodsHand folder, where the gallery finds it.
        const std::string shown = platform::publishVideo(final_, galleryName_);
        if (!shown.empty()) {
            removeFile(final_);
            setMessage("Video saved: " + shown);
            return shown;
        }
        setMessage("Video saved: " + platform::displayPath(final_));
#endif
        return final_;
    }
    const int rc = proc_.finish();  // ffmpeg encodes what is left and ends
    if (rt_.id) {
        releaseTargets();
    }
    closeWav();
    if (rc != 0 || frames_ == 0) {
        err = frames_ == 0 ? "nothing was recorded" : "ffmpeg could not make the video (its messages: " + log_ + ")";
        removeFile(videoTmp_);
        removeFile(wavTmp_);
        return "";
    }
    removeFile(log_);
    if (!opt_.audio || audioFrames_ == 0) {
        removeFile(wavTmp_);
        if (!moveFile(videoTmp_, final_)) {
            err = "could not write " + final_;
            return "";
        }
        setMessage("Video saved: " + final_);
        return final_;
    }
    // The audio goes in by copying the video as it is: a few seconds, in the background.
    ++g_busy;
    std::thread([ffmpeg = ffmpeg_, opt = opt_, video = videoTmp_, wav = wavTmp_, out = final_] {
        if (runProcess(ffmpeg, renderMuxArgs(opt, video, wav, out)) == 0) {
            removeFile(video);
            removeFile(wav);
            setMessage("Video saved: " + out);
        } else {
            removeFile(out);
            moveFile(video, out);
            setMessage("Video saved without its audio (ffmpeg could not add it; the audio is in " + wav + "): " + out);
        }
        --g_busy;
    }).detach();
    setMessage("Adding the audio to " + final_ + "...");
    return final_;
}

bool VideoRenderer::busy() { return g_busy.load() > 0; }

void VideoRenderer::waitIdle(double maxSeconds) {
    const auto until = std::chrono::steady_clock::now() + std::chrono::duration<double>(maxSeconds);
    while (busy() && std::chrono::steady_clock::now() < until) std::this_thread::sleep_for(std::chrono::milliseconds(20));
}

std::string VideoRenderer::takeMessage() {
    std::lock_guard<std::mutex> lk(g_msgMtx);
    std::string m;
    m.swap(g_message);
    return m;
}

}  // namespace gh
