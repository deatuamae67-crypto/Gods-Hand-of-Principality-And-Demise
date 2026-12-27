// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

// The system's own decoders (issue #219: every audio and video format), for
// what the game's decoders cannot read: Android's MediaCodec (AAC, Opus,
// AMR, H.264, H.265, VP8, VP9, AV1... in MP4, WebM, MKV, 3GP, TS...) and
// Windows' Media Foundation (AAC, WMA, ALAC, H.264, H.265, WMV... in MP4,
// MOV, M4A, WMA, WMV, AVI, ASF, 3GP, and MKV and WebM where Windows has them).
// Elsewhere (Linux, Windows Vista, Windows without its media features) there
// are none: the game converts such files with ffmpeg, when it is installed.
#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace gh::sysmedia {

// A file's first sound track as interleaved float frames.
class AudioReader {
public:
    virtual ~AudioReader() = default;
    unsigned rate = 0, channels = 0;
    uint64_t frames = 0;  // from the file's duration: a few milliseconds off at most
    virtual size_t read(float* out, size_t frames) = 0;
    virtual bool seek(uint64_t frame) = 0;
};

// A file's first picture track as RGBA frames of width x height.
class VideoReader {
public:
    virtual ~VideoReader() = default;
    int width = 0, height = 0;
    double duration = 0;  // seconds (0 when the file does not say)
    // The next frame and its time (seconds); false at the end.
    virtual bool next(std::vector<uint8_t>& rgba, double& seconds) = 0;
    // Back to the key frame at or before `seconds`: next() goes on from there.
    virtual bool seek(double seconds) = 0;
};

// True where the system has decoders (Android; Windows 7 and later).
bool available();
// nullptr when the system has no decoder for it (or no decoders at all).
std::unique_ptr<AudioReader> openAudio(const std::string& path);
std::unique_ptr<VideoReader> openVideo(const std::string& path);

}  // namespace gh::sysmedia
