// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

// Video playback for cutscenes (startVideo) and video sprites
// (makeVideoSprite). MPEG-1 files (.mpg) play directly through pl_mpeg; other
// formats (.mp4, .webm, .mov...) through the system's decoders where there
// are some (issue #219: Android, Windows), else converted once to MPEG-1 with
// ffmpeg when it is installed (on the PATH or next to the game), into cache/videos/.
#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "raylib.h"
#include "scene.hpp"
#include "system_media.hpp"

typedef struct plm_t plm_t;

namespace gh {


class VideoPlayer {
public:
    VideoPlayer() = default;
    ~VideoPlayer();
    VideoPlayer(const VideoPlayer&) = delete;
    VideoPlayer& operator=(const VideoPlayer&) = delete;

    bool open(const std::string& mpgPath, bool loop, bool withAudio = true);
    void update(double dt);  // decodes up to the new time and uploads the frame
    // Shows the frame at `seconds` (a song's clock): decodes up to it, or
    // seeks when the clock jumped (a restart, a seek, a long hitch).
    void syncTo(double seconds);
    bool ended() const;
    const Texture2D& texture() const { return tex_; }
    int width() const { return w_; }
    int height() const { return h_; }
    double duration() const;
    void setVolume(float v);
    void close();
    // The media player (issue #114): where it is, a jump, and a pause (the
    // sound stops with the picture; update() is not called meanwhile).
    double time() const;
    void seek(double seconds);
    void pause(bool on);

    // pl_mpeg callbacks
    void onVideo(void* frame);
    void onAudio(const float* interleaved, unsigned frames);

private:
    // A video the system decodes (issue #219), pl_mpeg's place taken: its
    // next frame decoded ahead, the clock it plays by, its sound.
    bool openSystem(const std::string& path, bool loop, bool withAudio);
    void sysAdvance(double t, int maxFrames);  // the last frame at or before t
    void sysShow();                            // the shown frame to the texture
    void sysSound();                           // the sound device fed
    std::unique_ptr<sysmedia::VideoReader> sys_;
    std::unique_ptr<sysmedia::AudioReader> sysAudio_;
    std::vector<uint8_t> sysNext_;
    double sysNextT_ = -1, sysClock_ = 0, sysShownT_ = 0;
    int sysNextW_ = 0, sysNextH_ = 0;
    bool sysEnded_ = false, sysLoop_ = false;

    plm_t* plm_ = nullptr;
    std::shared_ptr<void> source_;  // a video in a mod's zip: where pl_mpeg reads it
    Texture2D tex_{};
    std::vector<uint8_t> rgba_;
    bool frameDirty_ = false;
    bool primed_ = false;  // a frame decoded since open (until then the texture is blank)
    int w_ = 0, h_ = 0;
    AudioStream stream_{};
    bool audio_ = false;
    std::vector<float> pending_;  // decoded samples waiting for the device (stereo)
    float volume_ = 1.0f;
};

// Finds videos/<name> in the mod. `playable` is an .mpg to open now; while a
// conversion runs, `converting` is true (ask again later); `error` says why
// the video cannot play.
struct VideoSource {
    std::string playable, error;
    bool converting = false;
};
VideoSource findVideo(const scene::Files& files, const std::string& name, const std::string& baseDir);

// A file of the media player (issue #114) as it can play: itself, or a copy
// converted once with ffmpeg into cache/ (a video into MPEG-1, a song into
// Ogg Vorbis), as findVideo's.
VideoSource playableMedia(const std::string& path, bool video, const std::string& baseDir);

// A song's track in a format nothing else reads (issue #219), converted by
// ffmpeg into cache/audio/ as FLAC (fast, and nothing lost): the copy's
// path, after waiting for it; "" without ffmpeg or when it fails.
std::string convertedSongAudio(const std::string& path, const std::string& baseDir);

// A song's background video: Background.mpg (or .mpeg, any letter case) in
// the folder of one of `places` (a song's audio file, its chart folder...).
// Empty when there is none.
std::string findBackgroundVideo(const std::vector<std::string>& places);

}  // namespace gh
