// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

#include "video.hpp"
#include "vfs.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <deque>
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

#include "common.hpp"
#include "media_files.hpp"
#include "process.hpp"
#include "system_media.hpp"


#define PL_MPEG_IMPLEMENTATION
#include "pl_mpeg.h"

namespace gh {

namespace fs = std::filesystem;

namespace {
fs::path toPath(const std::string& s) { return fs::path(std::u8string(s.begin(), s.end())); }
std::string pathStr(const fs::path& p) {
    auto s = p.u8string();
    return std::string(s.begin(), s.end());
}

FILE* openRead(const std::string& path) {
#if defined(_WIN32)
    return _wfopen(toPath(path).wstring().c_str(), L"rb");
#else
    return std::fopen(path.c_str(), "rb");
#endif
}

// A video stored in a mod's zip (2.9.1), read where it lies: its bytes there
// as pl_mpeg's "file" (loads, seeks and tells inside the entry).
struct ZipSlice {
    FILE* f = nullptr;
    uint64_t base = 0, size = 0, pos = 0;
    ~ZipSlice() {
        if (f) std::fclose(f);
    }
};
bool seekTo(FILE* f, uint64_t at) {
#if defined(_WIN32)
    return _fseeki64(f, int64_t(at), SEEK_SET) == 0;
#else
    return fseeko(f, off_t(at), SEEK_SET) == 0;
#endif
}
void sliceLoad(plm_buffer_t* self, void* user) {
    ZipSlice* z = static_cast<ZipSlice*>(user);
    if (self->discard_read_bytes) plm_buffer_discard_read_bytes(self);
    const size_t room = self->capacity - self->length;
    const size_t want = size_t(std::min<uint64_t>(room, z->size - std::min(z->pos, z->size)));
    size_t got = 0;
    if (want && seekTo(z->f, z->base + z->pos)) got = std::fread(self->bytes + self->length, 1, want, z->f);
    z->pos += got;
    self->length += got;
    if (got == 0) self->has_ended = TRUE;
}
void sliceSeek(plm_buffer_t*, size_t offset, void* user) {
    ZipSlice* z = static_cast<ZipSlice*>(user);
    z->pos = std::min<uint64_t>(offset, z->size);
}
size_t sliceTell(plm_buffer_t*, void* user) { return size_t(static_cast<ZipSlice*>(user)->pos); }

constexpr int kAudioBuffer = 2048;  // frames per device buffer
std::atomic<bool> g_exactFrames{false};
}  // namespace

void VideoPlayer::setExactFrames(bool on) { g_exactFrames.store(on, std::memory_order_relaxed); }

// pl_mpeg's thread: once it starts, it alone uses plm. Pictures are put in
// RGBA and queued in order, a few ahead of the player's clock; what is
// already behind the clock is decoded (the next pictures need it) but not
// converted, except the last one. Samples wait for the sound device.
struct VideoPlayer::Ahead {
    struct Picture {
        double t = 0, raw = 0;  // its time with the loops before it added; pl_mpeg's own
        bool sought = false;    // a seek's: shown whatever the clock says
        std::vector<uint8_t> rgba;
    };
    plm_t* plm = nullptr;
    int w = 0, h = 0;
    double frameDur = 1.0 / 30.0;
    size_t keep = 3;  // pictures decoded ahead at most

    std::mutex m;
    std::condition_variable wake;  // to the thread: room in the queue, a seek, stop
    std::condition_variable got;   // to the player: a picture, a seek done, the end
    std::deque<Picture> ready;
    std::vector<std::vector<uint8_t>> spare;
    std::vector<float> sound;  // decoded samples (stereo) not taken yet
    bool stop = false, ended = false, failed = false, seekWanted = false;
    double seekT = 0;
    uint64_t seeksAsked = 0, seeksDone = 0;
    std::atomic<double> want{0.0};  // the player's clock
    std::thread th;

    // The thread's own.
    double base = 0, lastRaw = -1;  // loops: how long the passes before this one lasted
    plm_frame_t* held = nullptr;    // the newest picture, behind the clock: converted only if it is the last
    double heldT = 0, heldRaw = 0;
    bool seeking = false;

    static void videoCb(plm_t*, plm_frame_t* f, void* user) { static_cast<Ahead*>(user)->onPicture(f); }
    static void audioCb(plm_t*, plm_samples_t* s, void* user) {
        Ahead* a = static_cast<Ahead*>(user);
        std::lock_guard<std::mutex> lk(a->m);
        a->sound.insert(a->sound.end(), s->interleaved, s->interleaved + size_t(s->count) * 2);
        const size_t most = size_t(kAudioBuffer) * 2 * 32;  // nobody takes them: the newest kept
        if (a->sound.size() > most) a->sound.erase(a->sound.begin(), a->sound.end() - std::ptrdiff_t(most / 4));
    }

    void onPicture(plm_frame_t* f) {
        const double raw = f->time;
        if (lastRaw >= 0 && raw + 1e-6 < lastRaw) base += lastRaw + frameDur;  // looped to the start
        lastRaw = raw;
        held = nullptr;  // a newer one is here: the held one is not shown
        const double t = base + raw;
        if (!seeking && t + frameDur <= want.load(std::memory_order_relaxed) - 1e-9) {
            held = f;  // pl_mpeg's until the next picture is decoded
            heldT = t;
            heldRaw = raw;
            return;
        }
        push(f, t, raw, seeking);
    }

    void push(plm_frame_t* f, double t, double raw, bool sought) {
        std::vector<uint8_t> px;
        {
            std::lock_guard<std::mutex> lk(m);
            if (!spare.empty()) {
                px = std::move(spare.back());
                spare.pop_back();
            }
        }
        const size_t bytes = size_t(w) * size_t(h) * 4;
        if (px.size() != bytes) px.assign(bytes, 255);  // plm_frame_to_rgba writes R, G and B: alpha stays opaque
        plm_frame_to_rgba(f, px.data(), w * 4);
        std::lock_guard<std::mutex> lk(m);
        ready.push_back({t, raw, sought, std::move(px)});
        got.notify_all();
    }

    void run() {
        try {
            std::unique_lock<std::mutex> lk(m);
            for (;;) {
                wake.wait(lk, [&] { return stop || seekWanted || (!ended && ready.size() < keep); });
                if (stop) return;
                if (seekWanted) {
                    seekWanted = false;
                    const double t = seekT;
                    const uint64_t ask = seeksAsked;
                    for (Picture& p : ready) spare.push_back(std::move(p.rgba));
                    ready.clear();
                    sound.clear();
                    ended = false;
                    lk.unlock();
                    base = 0;
                    lastRaw = -1;
                    held = nullptr;
                    seeking = true;
                    plm_seek(plm, t, 1);
                    seeking = false;
                    lk.lock();
                    seeksDone = ask;
                    got.notify_all();
                    continue;
                }
                lk.unlock();
                plm_decode(plm, frameDur);
                const bool over = plm_has_ended(plm) != 0;
                if (over && held) push(held, heldT, heldRaw, false);  // the last picture
                if (over) held = nullptr;
                lk.lock();
                if (over) {
                    ended = true;
                    got.notify_all();
                }
            }
        } catch (...) {  // out of memory for a picture: the video stops there
            std::lock_guard<std::mutex> lk(m);
            failed = ended = true;
            got.notify_all();
        }
    }
};

VideoPlayer::VideoPlayer() = default;
VideoPlayer::~VideoPlayer() { close(); }

bool VideoPlayer::open(const std::string& path, bool loop, bool withAudio) {
    close();
    // Issue #219: what is not MPEG-1 goes to the system's decoders.
    {
        std::string head;
        const bool named = endsWithI(path, ".mpg") || endsWithI(path, ".mpeg");
        bool mpeg = false;
        if (vfs::readHead(path, head, 4) && head.size() >= 4) {
            const auto* b = reinterpret_cast<const unsigned char*>(head.data());
            mpeg = b[0] == 0 && b[1] == 0 && b[2] == 1 && (b[3] == 0xBA || b[3] == 0xB3);
        }
        if (!mpeg && !named) return openSystem(path, loop, withAudio);
    }
    vfs::Slice sl;
    if (vfs::inZip(path) && vfs::slice(path, sl) && sl.size <= uint64_t(SIZE_MAX)) {
        // Stored in a mod's zip: read where it lies.
        auto z = std::make_shared<ZipSlice>();
        z->f = openRead(sl.file);
        z->base = sl.offset;
        z->size = sl.size;
        if (!z->f) return false;
        plm_buffer_t* buf = plm_buffer_create_with_callbacks(sliceLoad, sliceSeek, sliceTell, size_t(sl.size), z.get());
        plm_ = buf ? plm_create_with_buffer(buf, 1) : nullptr;
        if (!plm_) return false;
        source_ = z;
    } else if (vfs::inZip(path)) {
        // Deflated: in memory when it is small, else from its copy in the cache.
        uint64_t size = 0;
        std::string data;
        if (vfs::fileSize(path, size) && size <= (uint64_t(96) << 20) && vfs::read(path, data)) {
            uint8_t* bytes = static_cast<uint8_t*>(PLM_MALLOC(data.size()));
            if (!bytes) return false;
            std::memcpy(bytes, data.data(), data.size());
            plm_ = plm_create_with_memory(bytes, data.size(), 1);
        } else {
            const std::string local = vfs::localPath(path);
            FILE* f = local.empty() ? nullptr : openRead(local);
            if (!f) return false;
            plm_ = plm_create_with_file(f, 1);
        }
        if (!plm_) return false;
    } else {
        FILE* f = openRead(path);
        if (!f) return false;
        plm_ = plm_create_with_file(f, 1);
        if (!plm_) return false;
    }
    if (!plm_probe(plm_, 5000 * 1024) || plm_get_num_video_streams(plm_) < 1) {
        close();
        return openSystem(path, loop, withAudio);  // another format behind an .mpg name
    }
    w_ = plm_get_width(plm_);
    h_ = plm_get_height(plm_);
    if (w_ <= 0 || h_ <= 0) {
        close();
        return false;
    }
    plm_set_loop(plm_, loop);
    end_ = plm_get_duration(plm_);  // before the thread starts: it reads the file
    auto ahead = std::make_unique<Ahead>();
    ahead->plm = plm_;
    ahead->w = w_;
    ahead->h = h_;
    const double rateV = plm_get_framerate(plm_);
    ahead->frameDur = rateV > 0 ? 1.0 / rateV : 1.0 / 30.0;
    const size_t bytes = size_t(w_) * size_t(h_) * 4;
    ahead->keep = std::clamp<size_t>((size_t(48) << 20) / std::max<size_t>(bytes, 1), 1, 3);  // 3, fewer for huge pictures
    plm_set_video_decode_callback(plm_, &Ahead::videoCb, ahead.get());
    {
        std::vector<uint8_t> blank(bytes, 255);
        Image img{blank.data(), w_, h_, 1, PIXELFORMAT_UNCOMPRESSED_R8G8B8A8};
        tex_ = LoadTextureFromImage(img);
    }
    SetTextureFilter(tex_, TEXTURE_FILTER_BILINEAR);
    const int rate = plm_get_samplerate(plm_);
    audio_ = withAudio && IsAudioDeviceReady() && plm_get_num_audio_streams(plm_) > 0 && rate > 0;
    if (audio_) {
        plm_set_audio_enabled(plm_, 1);
        plm_set_audio_stream(plm_, 0);
        plm_set_audio_decode_callback(plm_, &Ahead::audioCb, ahead.get());
        plm_set_audio_lead_time(plm_, double(kAudioBuffer) / rate);
        SetAudioStreamBufferSizeDefault(kAudioBuffer);
        stream_ = LoadAudioStream(unsigned(rate), 32, 2);
        SetAudioStreamBufferSizeDefault(0);
        SetAudioStreamVolume(stream_, volume_);
        PlayAudioStream(stream_);
    } else {
        plm_set_audio_enabled(plm_, 0);
    }
    clock_ = 0;
    shownT_ = -1;
    shownRaw_ = 0;
    try {
        Ahead* a = ahead.get();
        ahead->th = std::thread([a] { a->run(); });
    } catch (...) {
        close();
        return false;
    }
    ahead_ = std::move(ahead);
    return true;
}

void VideoPlayer::close() {
    if (ahead_) {  // the thread first: it uses plm
        {
            std::lock_guard<std::mutex> lk(ahead_->m);
            ahead_->stop = true;
        }
        ahead_->wake.notify_all();
        if (ahead_->th.joinable()) ahead_->th.join();
        ahead_.reset();
    }
    clock_ = end_ = 0;
    shownT_ = -1;
    shownRaw_ = 0;
    sys_.reset();
    sysAudio_.reset();
    sysNext_.clear();
    sysNextT_ = -1;
    sysClock_ = sysShownT_ = 0;
    sysEnded_ = false;
    if (audio_ && IsAudioStreamValid(stream_)) {
        StopAudioStream(stream_);
        UnloadAudioStream(stream_);
    }
    audio_ = false;
    stream_ = AudioStream{};
    if (tex_.id && IsWindowReady()) UnloadTexture(tex_);
    tex_ = Texture2D{};
    if (plm_) plm_destroy(plm_);
    plm_ = nullptr;
    source_.reset();  // after the decoder: it reads through it to the end
    primed_ = false;
    pending_.clear();
}

void VideoPlayer::aheadShow(bool wait) {
    Ahead& a = *ahead_;
    const bool exact = wait || g_exactFrames.load(std::memory_order_relaxed);
    a.want.store(clock_, std::memory_order_relaxed);
    const double at = clock_ + 1e-9;
    std::unique_lock<std::mutex> lk(a.m);
    for (;;) {
        // Older than the newest picture at or before the clock: not shown.
        while (a.ready.size() >= 2 && a.ready[1].t <= at) {
            a.spare.push_back(std::move(a.ready.front().rgba));
            a.ready.pop_front();
        }
        if (!a.ready.empty() && (a.ready.front().sought || a.ready.front().t <= at)) {
            Ahead::Picture p = std::move(a.ready.front());
            a.ready.pop_front();
            a.wake.notify_one();
            lk.unlock();
            if (tex_.id) UpdateTexture(tex_, p.rgba.data());
            shownT_ = p.t;
            shownRaw_ = p.raw;
            primed_ = true;
            lk.lock();
            a.spare.push_back(std::move(p.rgba));
            continue;  // a newer one may have come meanwhile
        }
        // Waiting: until the picture shown is the one at the clock.
        if (!exact || a.failed || (a.ended && a.ready.empty())) break;
        if (shownT_ >= 0 && clock_ < shownT_ + a.frameDur - 1e-9) break;
        a.wake.notify_one();
        a.got.wait(lk);
    }
}

void VideoPlayer::aheadSeek(double t) {
    Ahead& a = *ahead_;
    clock_ = t;
    a.want.store(t, std::memory_order_relaxed);
    {
        std::unique_lock<std::mutex> lk(a.m);
        a.seekWanted = true;
        a.seekT = t;
        const uint64_t ask = ++a.seeksAsked;
        a.wake.notify_one();
        a.got.wait(lk, [&] { return a.seeksDone >= ask || a.failed; });
    }
    pending_.clear();
    shownT_ = -1;
    aheadShow(false);  // the seek's picture
    if (shownT_ > clock_) clock_ = shownT_;  // as pl_mpeg's: the clock where the picture found is
}

void VideoPlayer::aheadSound() {
    if (!audio_) return;
    {
        std::lock_guard<std::mutex> lk(ahead_->m);
        pending_.insert(pending_.end(), ahead_->sound.begin(), ahead_->sound.end());
        ahead_->sound.clear();
    }
    std::vector<float> chunk;
    while (IsAudioStreamProcessed(stream_)) {
        chunk.assign(size_t(kAudioBuffer) * 2, 0.0f);
        const size_t n = std::min(chunk.size(), pending_.size());
        std::copy(pending_.begin(), pending_.begin() + std::ptrdiff_t(n), chunk.begin());
        pending_.erase(pending_.begin(), pending_.begin() + std::ptrdiff_t(n));
        UpdateAudioStream(stream_, chunk.data(), kAudioBuffer);
    }
    if (pending_.size() > size_t(kAudioBuffer) * 16) pending_.erase(pending_.begin(), pending_.end() - kAudioBuffer * 4);
}

bool VideoPlayer::openSystem(const std::string& path, bool loop, bool withAudio) {
    sys_ = sysmedia::openVideo(path);
    if (!sys_) return false;
    double t0 = 0;
    if (!sys_->next(rgba_, t0) || sys_->width <= 0 || sys_->height <= 0) {
        sys_.reset();
        return false;
    }
    w_ = sys_->width;
    h_ = sys_->height;
    sysLoop_ = loop;
    sysShownT_ = t0;
    Image img{rgba_.data(), w_, h_, 1, PIXELFORMAT_UNCOMPRESSED_R8G8B8A8};
    tex_ = LoadTextureFromImage(img);
    SetTextureFilter(tex_, TEXTURE_FILTER_BILINEAR);
    primed_ = true;
    if (withAudio && IsAudioDeviceReady()) {
        sysAudio_ = sysmedia::openAudio(path);
        if (sysAudio_ && sysAudio_->rate > 0 && sysAudio_->channels > 0) {
            SetAudioStreamBufferSizeDefault(kAudioBuffer);
            stream_ = LoadAudioStream(sysAudio_->rate, 32, 2);
            SetAudioStreamBufferSizeDefault(0);
            SetAudioStreamVolume(stream_, volume_);
            PlayAudioStream(stream_);
            audio_ = true;
        } else {
            sysAudio_.reset();
        }
    }
    return true;
}

void VideoPlayer::sysAdvance(double t, int maxFrames) {
    for (int k = 0; k < maxFrames; ++k) {
        if (sysNextT_ < 0) {
            if (sysEnded_) return;
            if (!sys_->next(sysNext_, sysNextT_)) {
                sysNextT_ = -1;
                sysEnded_ = true;
                return;
            }
            sysNextW_ = sys_->width;
            sysNextH_ = sys_->height;
        }
        if (sysNextT_ > t) return;
        rgba_.swap(sysNext_);
        sysShownT_ = sysNextT_;
        sysNextT_ = -1;
        if (sysNextW_ != w_ || sysNextH_ != h_) {  // the picture changed size
            w_ = sysNextW_;
            h_ = sysNextH_;
            if (tex_.id && IsWindowReady()) UnloadTexture(tex_);
            Image img{rgba_.data(), w_, h_, 1, PIXELFORMAT_UNCOMPRESSED_R8G8B8A8};
            tex_ = LoadTextureFromImage(img);
            SetTextureFilter(tex_, TEXTURE_FILTER_BILINEAR);
            frameDirty_ = false;
        } else {
            frameDirty_ = true;
        }
    }
}

void VideoPlayer::sysShow() {
    if (frameDirty_ && tex_.id && rgba_.size() >= size_t(w_) * size_t(h_) * 4) UpdateTexture(tex_, rgba_.data());
    frameDirty_ = false;
}

void VideoPlayer::sysSound() {
    if (!audio_ || !sysAudio_) return;
    const unsigned ch = sysAudio_->channels;
    std::vector<float> in, chunk;
    while (IsAudioStreamProcessed(stream_)) {
        in.assign(size_t(kAudioBuffer) * ch, 0.0f);
        chunk.assign(size_t(kAudioBuffer) * 2, 0.0f);
        const size_t got = sysAudio_->read(in.data(), kAudioBuffer);
        for (size_t i = 0; i < got; ++i) {
            chunk[2 * i] = in[i * ch];
            chunk[2 * i + 1] = in[i * ch + (ch > 1 ? 1 : 0)];
        }
        UpdateAudioStream(stream_, chunk.data(), kAudioBuffer);
    }
}

void VideoPlayer::update(double dt) {
    if (sys_) {
        sysClock_ += std::min(dt, 0.1);
        sysAdvance(sysClock_, 8);
        if (sysEnded_ && sysNextT_ < 0 && sysLoop_) seek(0);
        sysShow();
        sysSound();
        return;
    }
    if (!ahead_) return;
    // Long frames (loading hitches) would skip a burst of pictures: capped.
    clock_ += std::min(std::max(dt, 0.0), 0.1);
    aheadShow(!primed_);
    aheadSound();
}

void VideoPlayer::syncTo(double t) {
    if (sys_) {
        const double end = sys_->duration;
        t = std::max(0.0, end > 0 ? std::min(t, end) : t);
        if (t < sysShownT_ - 0.05 || t > sysShownT_ + 2.0) seek(t);
        else sysAdvance(t, 8);
        sysClock_ = t;
        sysShow();
        return;
    }
    if (!ahead_) return;
    t = std::max(0.0, end_ > 0 ? std::min(t, end_) : t);
    // A jump (a restart, a seek, a long hitch): a seek. From the start, the
    // pictures the thread decodes from the start come.
    const double shown = std::max(shownT_, 0.0);
    if ((primed_ && t < shownT_ - 0.05) || t > shown + 2.0) {
        aheadSeek(t);
        return;
    }
    clock_ = t;
    aheadShow(!primed_);
}

bool VideoPlayer::ended() const {
    if (sys_) return sysEnded_ && sysNextT_ < 0 && !sysLoop_;
    if (!ahead_) return true;
    std::lock_guard<std::mutex> lk(ahead_->m);
    return ahead_->failed || (ahead_->ended && ahead_->ready.empty() && clock_ >= shownT_ + ahead_->frameDur - 1e-9);
}
double VideoPlayer::time() const {
    if (sys_) return sysClock_;
    if (!ahead_) return 0.0;
    return shownT_ < 0 ? clock_ : std::max(0.0, shownRaw_ + (clock_ - shownT_));
}
double VideoPlayer::pictureTime() const {
    if (sys_) return sysShownT_;
    return shownT_ < 0 ? 0.0 : shownRaw_;
}
void VideoPlayer::seek(double t) {
    if (sys_) {
        const double end = sys_->duration;
        t = std::max(0.0, end > 0 ? std::min(t, end) : t);
        sys_->seek(t);
        sysNextT_ = -1;
        sysEnded_ = false;
        sysClock_ = t;
        sysShownT_ = t;
        sysAdvance(t, 900);  // from the key frame before it up to it
        sysShow();
        if (sysAudio_) sysAudio_->seek(uint64_t(t * double(sysAudio_->rate)));
        return;
    }
    if (!ahead_) return;
    aheadSeek(std::max(0.0, end_ > 0 ? std::min(t, end_) : t));
}
void VideoPlayer::pause(bool on) {
    if (!audio_ || !IsAudioStreamValid(stream_)) return;
    if (on) PauseAudioStream(stream_);
    else ResumeAudioStream(stream_);
}
double VideoPlayer::duration() const {
    if (sys_) return sys_->duration;
    return ahead_ ? end_ : 0.0;
}

void VideoPlayer::setVolume(float v) {
    volume_ = v;
    if (audio_) SetAudioStreamVolume(stream_, v);
}

// ------------------------------------------------------------- conversion --

namespace {

struct Job {
    bool running = true, ok = false;
};
std::mutex g_jobsMtx;
std::map<std::string, std::shared_ptr<Job>> g_jobs;  // by output path

std::string findFfmpeg(const std::string& baseDir) {
    static std::string cached;
    static bool probed = false;
    static std::mutex m;
    std::lock_guard<std::mutex> lk(m);
    if (!probed) cached = findProgram(baseDir, "ffmpeg", "-version");
    probed = true;
    return cached;
}

}  // namespace

std::string findBackgroundVideo(const std::vector<std::string>& places) {
    for (const std::string& place : places) {
        if (place.empty()) continue;
        fs::path dir = toPath(place);
        if (!vfs::isDir(place)) dir = dir.parent_path();
        for (const vfs::Entry& f : vfs::list(pathStr(dir))) {  // a mod's zips too
            const std::string n = toLower(f.name);
            if ((n == "background.mpg" || n == "background.mpeg") && !f.dir) return pathStr(dir / toPath(f.name));
        }
    }
    // Issue #219: Background.mp4, .webm, .mov... (the system's decoders, or ffmpeg's copy)
    for (const std::string& place : places) {
        if (place.empty()) continue;
        fs::path dir = toPath(place);
        if (!vfs::isDir(place)) dir = dir.parent_path();
        for (const vfs::Entry& f : vfs::list(pathStr(dir))) {
            const std::string n = toLower(f.name);
            if (!f.dir && n.rfind("background.", 0) == 0 && mediaKindOf(n) == MediaKind::VideoConvert) return pathStr(dir / toPath(f.name));
        }
    }
    return {};
}

namespace {

// `src` converted once with ffmpeg into baseDir/cache/<sub>/, named by its
// path, size and time (an edited file converts again); `out` ffmpeg's
// options for the copy.
VideoSource ffmpegCopy(const std::string& src, const std::string& shown, const std::string& baseDir, const char* sub,
                       const char* ext, const std::vector<std::string>& out, const char* what) {
    VideoSource res;
    std::error_code ec;
    // (A video in a mod's zip: its entry's size and time; ffmpeg reads its copy in the cache.)
    uint64_t size = 0;
    vfs::fileSize(src, size);
    fs::file_time_type when{};
    vfs::writeTime(src, when);
    // (libc++ counts file times in __int128: narrow it before formatting.)
    const long long time = (long long)when.time_since_epoch().count();
    const size_t key = std::hash<std::string>{}(src + "|" + std::to_string((unsigned long long)size) + "|" + std::to_string(time));
    const fs::path cacheDir = toPath(baseDir) / "cache" / sub;
    char hex[32];
    std::snprintf(hex, sizeof hex, "%016llx", (unsigned long long)key);
    const std::string dest = pathStr(cacheDir / (std::string(hex) + ext));
    {
        std::lock_guard<std::mutex> lk(g_jobsMtx);
        auto it = g_jobs.find(dest);
        if (it != g_jobs.end()) {
            if (it->second->running) { res.converting = true; return res; }
            if (!it->second->ok) { res.error = "could not convert " + shown + " with ffmpeg"; return res; }
            res.playable = dest;
            return res;
        }
    }
    if (fs::exists(toPath(dest), ec)) {
        res.playable = dest;
        return res;
    }
    const std::string ffmpeg = findFfmpeg(baseDir);
    if (ffmpeg.empty()) {
        res.error = std::string(what) + " " + shown + " needs ffmpeg to play (install it or put ffmpeg next to the game)";
        return res;
    }
    fs::create_directories(cacheDir, ec);
    auto job = std::make_shared<Job>();
    {
        std::lock_guard<std::mutex> lk(g_jobsMtx);
        g_jobs[dest] = job;
    }
    std::vector<std::string> args = {"-hide_banner", "-loglevel", "error", "-y", "-i", src};
    args.insert(args.end(), out.begin(), out.end());
    std::thread([ffmpeg, args, dest, job, src]() mutable {
        const std::string part = dest + ".part";
        args.push_back(part);
        if (vfs::inZip(src)) args[5] = vfs::localPath(src);  // "" (no room): ffmpeg fails, said below
        const int rc = args[5].empty() ? -1 : runProcess(ffmpeg, args);
        std::error_code e2;
        bool ok = rc == 0 && fs::exists(toPath(part), e2) && fs::file_size(toPath(part), e2) > 0;
        if (ok) fs::rename(toPath(part), toPath(dest), e2);
        ok = ok && !e2;
        if (!ok) fs::remove(toPath(part), e2);
        std::lock_guard<std::mutex> lk(g_jobsMtx);
        job->ok = ok;
        job->running = false;
    }).detach();
    res.converting = true;
    return res;
}

const std::vector<std::string>& mpegOptions() {
    static const std::vector<std::string> o = {"-vf", "scale='trunc(min(1280,iw)/2)*2':-2", "-r", "30", "-c:v", "mpeg1video", "-q:v", "4",
                                               "-bf", "0", "-c:a", "mp2", "-b:a", "192k", "-ar", "44100", "-ac", "2", "-f", "mpeg"};
    return o;
}

}  // namespace

VideoSource findVideo(const scene::Files& files, const std::string& nameIn, const std::string& baseDir) {
    VideoSource out;
    std::string name = nameIn;
    static const char* const kOthers[] = {".mp4", ".webm", ".mov", ".mkv", ".avi", ".m4v", ".wmv", ".flv", ".3gp", ".ogv", ".ts"};
    if (isVideo(mediaKindOf(name))) name.resize(name.size() - (name.size() - name.rfind('.')));
    for (const char* ext : {".mpg", ".mpeg"})
        if (std::string f = files.find("videos/" + name + ext); !f.empty()) {
            out.playable = f;
            return out;
        }
    std::string src;
    for (const char* ext : kOthers)
        if (src.empty()) src = files.find("videos/" + name + ext);
    if (src.empty() && isVideo(mediaKindOf(nameIn))) src = files.find("videos/" + nameIn);  // any other kind, by its full name
    if (src.empty()) {
        out.error = "video not found: " + nameIn;
        return out;
    }
    // Issue #219: the system's decoders play it as it is (Android, Windows);
    // else ffmpeg's MPEG-1 copy.
    if (sysmedia::available() && sysmedia::openVideo(src)) {
        out.playable = src;
        return out;
    }
    return ffmpegCopy(src, nameIn, baseDir, "videos", ".mpg", mpegOptions(), "video");
}

VideoSource playableMedia(const std::string& path, bool video, const std::string& baseDir) {
    const std::string shown = pathStr(toPath(path).filename());
    if (video) {
        if (endsWithI(path, ".mpg") || endsWithI(path, ".mpeg")) {
            VideoSource out;
            out.playable = path;
            return out;
        }
        return ffmpegCopy(path, shown, baseDir, "videos", ".mpg", mpegOptions(), "video");
    }
    static const std::vector<std::string> ogg = {"-vn", "-c:a", "libvorbis", "-q:a", "6", "-ar", "44100", "-f", "ogg"};
    return ffmpegCopy(path, shown, baseDir, "media", ".ogg", ogg, "song");
}

std::string convertedSongAudio(const std::string& path, const std::string& baseDir) {
    static const std::vector<std::string> flac = {"-vn", "-c:a", "flac", "-compression_level", "0", "-f", "flac"};
    const std::string shown = pathStr(toPath(path).filename());
    for (int i = 0; i < 12000; ++i) {  // ten minutes at most
        const VideoSource s = ffmpegCopy(path, shown, baseDir, "audio", ".flac", flac, "song");
        if (!s.playable.empty()) return s.playable;
        if (!s.converting) return {};
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    return {};
}

}  // namespace gh
