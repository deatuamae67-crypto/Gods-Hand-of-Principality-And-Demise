// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

// Rendering mode, as in JS Engine, H-Slice and S2X: a song plays by itself
// with its time cut loose from real time (every frame is one 1/fps step), and
// every frame goes to ffmpeg, so the video is smooth however slowly the
// computer draws it. The game's mixer mixes the song's audio alongside, one
// frame's worth at a time, and it is put into the video at the end.
// Frames are read back from the graphics card a few frames late (no waiting
// for it, OpenGL 3.3) and encoded on a thread of their own while the game
// draws the next ones. Android, which has no ffmpeg, uses the phone's own
// encoders (android_encoder.hpp) and puts the video in Movies/GodsHand.
#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "process.hpp"
#include "raylib.h"

namespace gh {

// The render limiter's settings (issue #166: Options > Render mode, under
// Limiter audio).
struct LimiterSettings {
    float ceilingDb = -1.0f;  // the loudest the sound goes: -1 dBTP leaves room for the encoder's overshoot
    float gainDb = 0;         // the sound's gain on its way in
    float releaseMs = 100;    // back to the sound's own level after a peak
    float lookMs = 3;         // the gain starts falling this long before a peak
    bool truePeak = true;     // the wave between the samples held under the ceiling too (off: the samples alone)
};

struct RenderOptions {
    int width = 1280, height = 720;
    int fps = 60;
    int encoder = 0;  // index into renderEncoders()
    int bitrateMbps = 20;  // 0: lossless
    bool audio = true;
    bool limiter = true;   // the sound under full scale by AudioLimiter (off: past it, cut off)
    LimiterSettings limit;
};

// Render mode videos (issue #104): a look-ahead peak limiter for the video's
// sound. The gain falls over the look-ahead before a peak (3 ms), so no
// sample passes the ceiling and nothing is cut off, and comes back over the
// release (about 100 ms). The peaks it keeps under the ceiling are the true
// ones (issue #165): the wave between the samples too, four times as fine, as
// an AAC decoder rebuilds it, so the encoded sound does not go past full scale
// either. Its sound comes out latency() frames late: the first ones out are
// dropped and flush() gives the last ones, so every sample of the video stays
// in its place. LimiterSettings (issue #166) change its ceiling, input gain,
// release, look-ahead and true peak.
class AudioLimiter {
public:
    static constexpr unsigned kRate = 44100;
    static constexpr unsigned kTaps = 12, kAhead = 6;  // the between-samples filter: 12 frames, 6 of them ahead
    explicit AudioLimiter(const LimiterSettings& s = {});
    // Stereo frames in; `out` gets the ones ready (as many as come in, less
    // the first latency() of all).
    void process(const float* in, unsigned frames, std::vector<float>& out);
    void flush(std::vector<float>& out);  // the last latency() frames
    unsigned latency() const { return look_ + kAhead; }
    float ceiling() const { return ceiling_; }  // linear: 10^(dB / 20)
    float gain() const { return gain_; }   // the last frame's
    // The true peak of a stereo stream (the samples and four points between
    // each two, the first and last kAhead frames read but not measured): what
    // the limiter keeps under its ceiling. For the tests.
    static float truePeak(const float* stereo, size_t frames);

private:
    void step(float l, float r, std::vector<float>& out);
    void limit(float l, float r, float peak, std::vector<float>& out);
    float ceiling_, release_, gainIn_;
    unsigned look_;                // the look-ahead, in frames
    bool truePeak_;
    float ring_[2][16] = {};       // the last kTaps frames in, for the filter
    uint64_t in_ = 0;              // frames in so far
    float segBefore_ = 0;          // the true peak between the frame limited last and the one before it
    float gain_ = 1.0f;
    uint64_t n_ = 0;               // frames in so far
    std::vector<float> delay_;     // the last look_ + 1 frames in (stereo)
    std::vector<float> mins_;      // the last look_ window minima, averaged
    double minSum_ = 0;
    std::deque<std::pair<uint64_t, float>> window_;  // the gains wanted, rising: their sliding minimum
};

// The encoders on offer: the label in the options and the container they use.
struct RenderEncoder {
    const char* label;
    const char* ext;  // "mp4" or "webm"
};
const std::vector<RenderEncoder>& renderEncoders();

// Audio frames (44.1 kHz) that go with video frame `frame` at `fps`: a second
// of video always gets exactly 44100.
unsigned renderAudioFrames(long long frame, int fps);

// The ffmpeg arguments that encode raw RGBA frames read from standard input
// (flipped: render textures are stored bottom row first) into `out`.
std::vector<std::string> renderVideoArgs(const RenderOptions& o, const std::string& out);
// The arguments that put `wav` into the finished video (`video` -> `out`).
std::vector<std::string> renderMuxArgs(const RenderOptions& o, const std::string& video, const std::string& wav,
                                       const std::string& out);

class AndroidEncoder;

class VideoRenderer {
public:
    VideoRenderer();
    VideoRenderer(const VideoRenderer&) = delete;
    VideoRenderer& operator=(const VideoRenderer&) = delete;
    ~VideoRenderer();

    // ffmpeg: its path; outBase: the video's path without an extension.
    bool start(const std::string& ffmpeg, const std::string& outBase, const RenderOptions& o, std::string& err);
    bool active() const { return active_; }
    double frameTime() const { return 1.0 / opt_.fps; }
    long long frames() const { return frames_; }
    const RenderOptions& options() const { return opt_; }
    const RenderTexture2D& target() const { return rt_; }
    // Audio frames (44.1 kHz) that go with video frame `frame`.
    unsigned audioFramesFor(long long frame) const;
    // The frame drawn into target() goes to ffmpeg; false once ffmpeg stopped.
    bool captureFrame();
    void addAudio(const float* stereo, unsigned frames);
    // Ends the video. Its audio is added in the background: the message from
    // takeMessage() says when the file is ready. Returns the final path, or ""
    // with the reason in `err`.
    std::string finish(std::string& err);

    static bool busy();                      // a video is still being finished
    static void waitIdle(double maxSeconds);  // game exit
    static std::string takeMessage();         // "Video saved: ..." (once)

private:
    bool active_ = false;
    RenderOptions opt_;
    std::string ffmpeg_, outBase_, videoTmp_, wavTmp_, final_, log_;
    PipeProcess proc_;
    RenderTexture2D rt_{};
    long long frames_ = 0;
    FILE* wav_ = nullptr;
    uint64_t audioFrames_ = 0;
    std::vector<int16_t> pcm_;
    std::unique_ptr<AudioLimiter> limiter_;
    std::vector<float> limited_;
    void writeAudio(const float* stereo, unsigned frames);
    void closeWav();

    // The encoder's thread: frames (and, on Android, sound) wait here, at
    // most kQueued frames, so the game draws while the encoder works.
    struct Job {
        std::vector<uint8_t> px;    // a frame, RGBA, bottom row first
        std::vector<int16_t> pcm;   // or stereo sound (Android)
    };
    static constexpr int kQueued = 3;
    std::thread worker_;
    std::mutex qm_;
    std::condition_variable qcv_;
    std::deque<Job> jobs_;
    std::vector<std::vector<uint8_t>> spare_;  // frame buffers to use again
    int queuedFrames_ = 0;
    bool stopWorker_ = false;
    std::atomic<bool> failed_{false};
    void startWorker();
    void stopWorker();
    void workerLoop();
    void post(Job&& j);
    std::vector<uint8_t> takeBuffer(size_t bytes);

    // Pixel buffer objects: glReadPixels into one, read it two frames later.
    unsigned pbo_[3] = {};
    int pboHead_ = 0, pboPending_ = 0;
    bool usePbo_ = false;
    bool initPbo();
    void readPbo();         // this frame into the next buffer
    void collectPbo();      // the oldest buffer to the encoder
    void freePbo();

    std::unique_ptr<AndroidEncoder> android_;
    std::string galleryName_;
};

}  // namespace gh
