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

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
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
    // Disable loudness (issue #173): the loudness held too, not just the
    // peaks - no 400 ms of the sound louder than loudnessLufs - and nothing
    // made louder (a gain over 0 dB not applied).
    bool disableLoudness = false;
    float loudnessLufs = -14.0f;
    // Shotcut's Limiter (issue #176): as the filter of the Shotcut video
    // editor (SWH's Fast Lookahead Limiter) limits - its Input gain, Limit
    // (ceilingDb) and Release, a look-ahead of 5 ms, the samples' peaks held
    // under the Limit, both channels at one gain falling in a straight line
    // to each peak. Its release (issue #184, measured on Shotcut's own
    // filter) brings the gain back as Shotcut's does: what is left of the
    // reduction shrinks to 37% every Release (0.51 s: 0.5 s after a hit
    // held 6 dB down, still 1.8 dB; after 1 s, 0.65 dB), so the echoes of a
    // loud part stay down with it for seconds, not for one Release.
    bool shotcut = false;
    static constexpr float kShotcutLookMs = 5.0f;
    // The wave between the samples (what the video's AAC decoder rebuilds)
    // held under this too (issue #184: the Shotcut style, whose Limit holds
    // the samples alone; 0: not held). -1 dBTP is the room the encoder needs:
    // at a Limit of 0 dB the video's sound went 0.6 dB past full scale.
    float truePeakRoomDb = 0;
    static constexpr float kEncoderRoomDb = -1.0f;
    // Brickwall (issue #189): the hold - the gain kept down this long after
    // a peak before it comes back over the release - and the type's own
    // parts: a soft knee (the limiting starting kneeDb under the ceiling,
    // gently, never past it) and a clipper before the limiter (each sample
    // past clipDb bent toward it, 1, or cut off at it, 2).
    float holdMs = 0;
    float kneeDb = 0;
    int clip = 0;
    float clipDb = 0;
    bool operator==(const LimiterSettings&) const = default;
    // The Brickwall style's types (Options > Render mode > Brickwall type).
    enum BrickType { HardLimit = 0, SoftLimit = 1, SoftClip = 2, HardClip = 3 };
    static constexpr float kBrickLookMs = 5.0f;   // its look-ahead: the gain is down before a peak comes
    static constexpr float kBrickKneeDb = 6.0f;   // Soft limit's knee
    // The Brickwall style's settings for the limiter: its type, Input gain,
    // Limit (dB: the loudest the sound goes, its true peak), Hold and Release
    // (ms) and Make-up gain (the sound raised by as much as the Limit is
    // under 0 dB, toward full scale). The wave between the samples is held
    // under -1 dB too (the encoder's room); the loudness settings are game's.
    static LimiterSettings forBrickwall(const LimiterSettings& game, int type, float gainDb, float limitDb, float holdMs,
                                        float releaseMs, bool makeup) {
        LimiterSettings s = game;
        const float limit = std::min(0.0f, limitDb);
        s.gainDb = gainDb + (makeup ? -limit : 0.0f);  // made up: the limit at full scale, the sound as much louder
        s.ceilingDb = makeup ? 0.0f : limit;
        s.truePeak = type == HardLimit || type == SoftLimit;  // the clippers hold the samples (and the room the wave)
        s.truePeakRoomDb = kEncoderRoomDb;
        s.lookMs = kBrickLookMs;
        s.holdMs = holdMs;
        s.releaseMs = releaseMs;
        s.kneeDb = type == SoftLimit ? kBrickKneeDb : 0.0f;
        s.clip = type == SoftClip ? 1 : type == HardClip ? 2 : 0;
        s.clipDb = s.ceilingDb;
        return s;
    }
    // The Limiter style setting's (0: the game's, 1: Shotcut's) settings for the limiter.
    static LimiterSettings forStyle(int style, const LimiterSettings& game, float shotcutGainDb, float shotcutLimitDb,
                                    float shotcutReleaseS) {
        LimiterSettings s = game;
        if (style != 1) return s;
        s.shotcut = true;
        s.gainDb = shotcutGainDb;
        s.ceilingDb = shotcutLimitDb;
        s.releaseMs = shotcutReleaseS * 1000.0f;
        s.lookMs = kShotcutLookMs;
        s.truePeak = false;
        s.truePeakRoomDb = kEncoderRoomDb;
        return s;
    }
};

// A video in another shape than the game's 16:9 (a Custom size, issue #188):
// the game is drawn into a 16:9 picture, then put in the video. Stretch: all
// of it, stretched to the video's shape (no bars, nothing cut). Fill: it
// covers the video, its edges cut where the shapes differ. BlurredBars: all
// of it, the rest of the video a blurred, darker copy of it. BlackBars: all of
// it, with black bars (2.9.1's: drawn straight into the video).
// Fit (issue #216): the game drawn straight into the video in the video's
// own shape - all of the 16:9 canvas in its middle, as big as it fits, and
// the world seen past its edges where Black bars has bars: nothing
// stretched, nothing of the HUD cut.
enum class FrameFit { Stretch = 0, Fill = 1, BlurredBars = 2, BlackBars = 3, Fit = 4 };
constexpr int kFrameFitLast = 4;
constexpr int kFitMaxSide = 8192;  // the widest picture a graphics card is asked for
// The 16:9 picture's size for a w x h video, as fine as the video in both
// directions (BlurredBars: as big as it is shown); 0 x 0 when there is none
// (a 16:9 video, BlackBars or Fit: drawn straight into the video).
void fitCanvasSize(int w, int h, FrameFit fit, int& cw, int& ch);
// The part of a cw x ch picture the video shows (src: its pixels, counted
// from the top) and where it goes in the w x h video (dst).
void fitRects(int w, int h, int cw, int ch, FrameFit fit, Rectangle& src, Rectangle& dst);
// The sizes of the copies BlurredBars makes small, half the size each time.
std::vector<std::pair<int, int>> fitBlurSizes(int cw, int ch);

enum RenderSpeed : int { kRenderFaster, kRenderBalanced, kRenderSmaller, kRenderSpeedCount };

struct RenderOptions {
    int width = 1280, height = 720;
    int fps = 60;
    int encoder = 0;  // index into renderEncoders()
    int bitrateMbps = 20;  // 0: lossless
    // How hard the encoder works (Options > Encoding speed): kRenderFaster,
    // kRenderBalanced (as before) or kRenderSmaller (smaller files, slower).
    int speed = 1;
    bool audio = true;
    bool limiter = true;   // the sound under full scale by AudioLimiter (off: past it, cut off)
    LimiterSettings limit;
    int fit = 0;  // a video of another shape than 16:9 (issue #188): gfx::FrameFit
    // Options > Render: Adjust Delay (issue #231): the audio offset, this
    // many milliseconds (negative: sooner)...
    double audioDelayMs = 0;
    // ...and what it moves (Adjust Delay moves): kRenderDelayNotes (issue
    // #260), the notes, the events, the camera and the hit sounds as in a
    // song played with that offset - the game's clock that much behind the
    // song's sound, which is recorded as it is (the play state does it, the
    // recording changes nothing); kRenderDelayPicture (issue #256), the whole
    // video moved in sync - later: its first frame held (silence with it),
    // sooner: its first frames left out with their sound; kRenderDelaySound,
    // only the sound moves (3.0.2 to 3.0.4).
    int delayMoves = 0;
};
constexpr int kRenderDelayNotes = 0, kRenderDelayPicture = 1, kRenderDelaySound = 2;
// How far behind the song's sound the game's clock runs while recording:
// Adjust Delay moving the notes, its offset (scaled by the song's speed, as
// in a song played with it); anything else, nothing.
double renderClockOffsetMs(const RenderOptions& o, double rate);

// Options > Render: Adjust Delay (issue #231): the video's sound moved by
// the audio offset, as many frames of it out in all as came in, so it ends
// with the picture. Later: silence first, the last moment held back is left
// out; sooner: the first moment left out, silence for it at the end.
class AudioDelayLine {
public:
    void reset(long long frames);  // > 0 later, < 0 sooner, 0 as it is
    // Stereo frames in; what is ready out (none while the start is left out).
    void push(const float* stereo, unsigned frames, std::vector<float>& out);
    // At the end: the silence for what was left out (and what is held back dropped).
    void finish(std::vector<float>& out);
    bool active() const { return delay_ > 0 || skipTotal_ > 0; }

private:
    std::vector<float> held_;
    uint64_t delay_ = 0, skipTotal_ = 0, skipLeft_ = 0;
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
// release, look-ahead and true peak. With Disable loudness (issue #173) the
// sound's loudness is held first: ITU-R BS.1770's (K-weighted, as LUFS, what
// YouTube measures) over every 400 ms, under the limit - each frame at the
// gain the loudest 400 ms around it allows, worked out 400 ms ahead, so a
// loud part comes down before it starts and stays down to its end; the
// gain comes back over half a second, and nothing is made louder.
class AudioLimiter {
public:
    static constexpr unsigned kRate = 44100;
    static constexpr unsigned kTaps = 12, kAhead = 6;  // the between-samples filter: 12 frames, 6 of them ahead
    static constexpr unsigned kLoudWin = kRate * 2 / 5;  // 400 ms: BS.1770's momentary loudness
    explicit AudioLimiter(const LimiterSettings& s = {});
    // Stereo frames in; `out` gets the ones ready (as many as come in, less
    // the first latency() of all).
    void process(const float* in, unsigned frames, std::vector<float>& out);
    void flush(std::vector<float>& out);  // the last latency() frames
    void reset();  // as just made: nothing in it, the gain back at 0 dB (nothing allocated)
    unsigned latency() const { return look_ + kAhead + (level_ ? kLoudWin - 1 : 0); }
    float ceiling() const { return ceiling_; }  // linear: 10^(dB / 20)
    float gain() const { return gain_; }   // the last frame's
    // The true peak of a stereo stream (the samples and four points between
    // each two, the first and last kAhead frames read but not measured): what
    // the limiter keeps under its ceiling. For the tests.
    static float truePeak(const float* stereo, size_t frames);
    // A stereo stream's loudness in LUFS (BS.1770, K-weighted, ungated):
    // all of it, and its loudest 400 ms (every 10 ms). For the tests.
    static double loudness(const float* stereo, size_t frames);
    static double loudestMomentary(const float* stereo, size_t frames);

private:
    void step(float l, float r, std::vector<float>& out);
    bool level(float& l, float& r);  // the loudness stage: false while its window fills
    void limit(float l, float r, float want, std::vector<float>& out);
    float ceiling_, release_, gainIn_;
    unsigned look_;                // the look-ahead, in frames
    unsigned hold_ = 0;            // the gain kept down this many frames after a peak (Brickwall)
    float kneeFrom_ = 0;           // a soft knee's start (linear; 0: none): over it the sound is lowered gently
    int clip_ = 0;                 // the clipper before the limiter: 1 soft, 2 hard (0: none)
    float clipAt_ = 1.0f;          // and its level (linear)
    bool truePeak_;                // the ceiling holds the wave between the samples too
    float room_ = 0;               // and this holds it (linear; 0: off) - the Shotcut style's encoder room
    bool shotcut_ = false;         // Shotcut's release: back toward 0 dB, not toward what the coming peaks want
    float ring_[2][16] = {};       // the last kTaps frames in, for the filter
    uint64_t in_ = 0;              // frames in so far
    float segBefore_ = 0;          // the true peak between the frame limited last and the one before it
    float gain_ = 1.0f;
    uint64_t n_ = 0;               // frames in so far
    std::vector<float> delay_;     // the last look_ + 1 frames in (stereo)
    std::vector<float> mins_;      // the last look_ window minima, averaged
    double minSum_ = 0;
    // The gains wanted, rising: their sliding minimum - a ring as big as the
    // window can get (look_ + hold_ + 2 entries), so nothing is allocated once
    // the limiter is made (the game's own sound runs it on the audio thread,
    // issue #209).
    struct MinRing {
        std::vector<std::pair<uint64_t, float>> v;
        size_t mask = 0, head = 0, size = 0;
        void make(size_t n) {
            size_t c = 1;
            while (c < n) c <<= 1;
            v.assign(c, {});
            mask = c - 1;
            head = size = 0;
        }
        bool empty() const { return size == 0; }
        std::pair<uint64_t, float>& front() { return v[head]; }
        std::pair<uint64_t, float>& back() { return v[(head + size - 1) & mask]; }
        void pop_front() { head = (head + 1) & mask; --size; }
        void pop_back() { --size; }
        void push_back(uint64_t n, float g) { v[(head + size) & mask] = {n, g}; ++size; }
    } window_;
    // The loudness stage (Disable loudness).
    struct KWeighting {  // BS.1770's two filters, both channels
        double pre[5], rlb[5];
        double s[2][4] = {};
        KWeighting();
        double run(int ch, double x);
    };
    bool level_ = false;
    double levelTarget_ = 0;            // the limit as a sum of K-weighted squares over the window
    KWeighting kw_;
    std::vector<float> levelDelay_;     // the last kLoudWin frames in (stereo)
    std::vector<double> levelSq_;       // their K-weighted squares, left and right added
    double levelSum_ = 0;
    uint64_t levelN_ = 0;
    std::deque<std::pair<uint64_t, float>> levelMin_;  // the gains the windows want: their sliding minimum
    float levelGain_ = 1.0f, levelRelease_ = 0;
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
// Adjust Delay with the picture (issue #256): whole video frames the video
// moves by (> 0 its first frame held so many more, < 0 so many left out),
// and the sound of the first `frames` video frames (the silence held with it).
long long renderShiftFrames(double delayMs, int fps);
uint64_t renderSoundOfFrames(long long frames, int fps);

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
    // What the game draws a frame into: the video's frame, or for a video of
    // another shape than 16:9 (issue #188) a 16:9 picture compose() puts in it
    // (raylib's own framebuffer bound after it).
    const RenderTexture2D& drawTarget() const { return canvas_.id ? canvas_ : rt_; }
    // Custom picture Fit (issue #216): the frames drawn in the video's own
    // shape, the world past the canvas' edges instead of bars.
    bool inOwnShape() const {
        return active_ && opt_.fit == int(FrameFit::Fit) && int64_t(rt_.texture.width) * 9 != int64_t(rt_.texture.height) * 16;
    }
    void compose();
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
    RenderTexture2D canvas_{};             // the 16:9 picture (issue #188), when the video has another shape
    std::vector<RenderTexture2D> blur_;    // its small copies (Blurred bars)
    void makeCanvas();
    void releaseTargets();
    long long frames_ = 0;
    FILE* wav_ = nullptr;
    uint64_t audioFrames_ = 0;
    std::vector<int16_t> pcm_;
    std::unique_ptr<AudioLimiter> limiter_;
    std::vector<float> limited_;
    AudioDelayLine delay_;          // Adjust Delay (issue #231)
    std::vector<float> delayed_;
    // Adjust Delay with the picture (issue #256): frames still to hold or
    // leave out at the start, the held frame's copies still to send, the
    // silence that goes with them, and the sound of a frame left out.
    long long holdFrames_ = 0, dropFrames_ = 0, repeat_ = 0;
    uint64_t silence_ = 0;
    bool dropAudio_ = false;
    void limitAndEmit(const float* stereo, unsigned frames);
    void emitAudio(const float* stereo, unsigned frames);
    void writeAudio(const float* stereo, unsigned frames);
    void closeWav();

    // The encoder's thread: frames (and, on Android, sound) wait here, at
    // most kQueued frames, so the game draws while the encoder works.
    struct Job {
        std::vector<uint8_t> px;    // a frame, RGBA, bottom row first
        std::vector<int16_t> pcm;   // or stereo sound (Android)
    };
    void postFrame(Job&& j);  // post(), the held first frame's copies before it
    static constexpr int kQueued = 3;
    static constexpr int kMaxSide = 8192;  // the widest or tallest video (a Custom size: 7680)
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
