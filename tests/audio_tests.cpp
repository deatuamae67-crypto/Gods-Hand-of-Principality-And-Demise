// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

// Song audio decoded while it plays (audio_decode.cpp): the streamed samples
// match the file, resampling, decoding where the song plays first, and long
// tracks keeping only a window in memory. Built when raylib (whose decoders
// these are) is part of the build.
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <thread>
#include <vector>

#include "auto_res.hpp"
#include "audio.hpp"
#include "level_meter.hpp"
#include "audio_tracker.h"
#include "audio_decode.hpp"
#include "media_files.hpp"
#include "gfx.hpp"
#include "process.hpp"
#include "android_encoder.hpp"
#include "render_mode.hpp"
#include "settings.hpp"
#include "sysinfo.hpp"

using namespace gh;
namespace fs = std::filesystem;

extern int g_fail, g_pass;
#define ACHECK(cond)                                                             \
    do {                                                                         \
        if (cond) ++g_pass;                                                      \
        else { ++g_fail; std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } \
    } while (0)

namespace {

int16_t sampleL(size_t k) { return int16_t(int((k * 7) % 65536) - 32768); }
int16_t sampleR(size_t k) { return int16_t(int((k * 13 + 5) % 65536) - 32768); }
int16_t sampleM(size_t k) { return int16_t(int((k * 3) % 20000) - 10000); }

bool writeTestWav(const std::string& path, unsigned rate, unsigned ch, size_t frames, bool stereoPattern) {
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return false;
    const uint32_t bytes = uint32_t(frames * ch * 2);
    auto w32 = [&](uint32_t v) { std::fwrite(&v, 4, 1, f); };
    auto w16 = [&](uint16_t v) { std::fwrite(&v, 2, 1, f); };
    std::fwrite("RIFF", 1, 4, f);
    w32(36 + bytes);
    std::fwrite("WAVEfmt ", 1, 8, f);
    w32(16); w16(1); w16(uint16_t(ch)); w32(rate); w32(rate * ch * 2); w16(uint16_t(ch * 2)); w16(16);
    std::fwrite("data", 1, 4, f);
    w32(bytes);
    std::vector<int16_t> d(frames * ch);
    for (size_t k = 0; k < frames; ++k) {
        if (stereoPattern) {
            d[k * ch] = sampleL(k);
            d[k * ch + 1] = sampleR(k);
        } else {
            d[k * ch] = sampleM(k);
        }
    }
    std::fwrite(d.data(), 2, d.size(), f);
    return std::fclose(f) == 0;
}

// A FLAC file of the stereo pattern (3.0.1): 16-bit at 44.1 kHz, blocks of
// 4096 frames (the last one shorter), each channel a VERBATIM subframe, with
// the CRC-8 of each frame header and the CRC-16 of each frame dr_flac checks.
bool writeTestFlac(const std::string& path, size_t frames) {
    std::vector<uint8_t> o = {'f', 'L', 'a', 'C', 0x80, 0, 0, 34};  // the last metadata block: STREAMINFO
    auto put = [&](uint64_t v, int bytes) {
        for (int i = bytes - 1; i >= 0; --i) o.push_back(uint8_t(v >> (8 * i)));
    };
    const size_t block = 4096;
    put(block, 2); put(block, 2); put(0, 3); put(0, 3);
    // 20 bits of rate, 3 of channels - 1, 5 of bits - 1, 36 of samples: 64 bits.
    put((uint64_t(44100) << 44) | (uint64_t(1) << 41) | (uint64_t(15) << 36) | uint64_t(frames), 8);
    for (int i = 0; i < 16; ++i) o.push_back(0);  // no MD5
    for (size_t first = 0, n = 0; first < frames; first += block, ++n) {
        if (n >= 128) return false;  // the frame number as one byte of UTF-8
        const size_t len = std::min(block, frames - first);
        const size_t start = o.size();
        o.push_back(0xFF); o.push_back(0xF8);  // sync, fixed block size
        o.push_back(0x79);                     // the size (16 bits at the end), 44.1 kHz
        o.push_back(0x18);                     // left and right, 16 bits a sample
        o.push_back(uint8_t(n));
        put(len - 1, 2);
        uint8_t c8 = 0;
        for (size_t i = start; i < o.size(); ++i) {
            c8 ^= o[i];
            for (int b = 0; b < 8; ++b) c8 = uint8_t(c8 & 0x80 ? (c8 << 1) ^ 0x07 : c8 << 1);
        }
        o.push_back(c8);
        for (int ch = 0; ch < 2; ++ch) {
            o.push_back(0x02);  // VERBATIM, no wasted bits
            for (size_t k = first; k < first + len; ++k) put(uint16_t(ch ? sampleR(k) : sampleL(k)), 2);
        }
        uint16_t c16 = 0;
        for (size_t i = start; i < o.size(); ++i) {
            c16 ^= uint16_t(o[i] << 8);
            for (int b = 0; b < 8; ++b) c16 = uint16_t(c16 & 0x8000 ? (c16 << 1) ^ 0x8005 : c16 << 1);
        }
        put(c16, 2);
    }
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return false;
    const bool ok = std::fwrite(o.data(), 1, o.size(), f) == o.size();
    return std::fclose(f) == 0 && ok;
}

// Waits until block b of the stream is decoded (or 5 s pass).
bool waitBlock(const PcmStream& s, size_t b) {
    for (int i = 0; i < 1000; ++i) {
        if (s.get(b)) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return false;
}

bool waitFinished(const PcmStream& s) {
    for (int i = 0; i < 1000 && !s.finished.load(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(5));
    return s.finished.load();
}

void testStreamExact(const std::string& dir) {
    // Stereo at 44.1 kHz: every streamed frame is the file's.
    const std::string path = dir + "/stereo.wav";
    const size_t frames = 100000;
    ACHECK(writeTestWav(path, 44100, 2, frames, true));
    auto pcm = openAudioStream(path, 0.5);
    ACHECK(pcm && pcm->stream);
    if (!pcm || !pcm->stream) return;
    ACHECK(pcm->frames() == frames);
    ACHECK(pcm->channels == 2);
    const PcmStream& s = *pcm->stream;
    // Decoding starts where playing will (half way), then does the rest.
    ACHECK(waitFinished(s));
    bool same = true;
    for (size_t k = 0; k < frames && same; ++k) {
        const size_t b = k / PcmStream::kBlockFrames, o = k % PcmStream::kBlockFrames;
        const int16_t* p = s.get(b);
        same = p && p[o * 2] == sampleL(k) && p[o * 2 + 1] == sampleR(k);
    }
    ACHECK(same);
    ACHECK(s.ready(0, frames));

    // The whole-file decoder gives the same samples.
    Pcm whole;
    std::string err;
    ACHECK(decodeAudioFile(path, whole, err, size_t(1) << 30));
    ACHECK(whole.frames() == frames && whole.channels == 2 && !whole.stream);
    ACHECK(whole.data.size() == frames * 2 && whole.data[2 * 777] == sampleL(777) && whole.data[2 * 777 + 1] == sampleR(777));
    ACHECK(!decodeAudioFile(path, whole, err, 1000) && !err.empty());  // over the limit: refused, with a reason

    // A streamed track written back as WAV is decoded again from its file.
    const std::string back = dir + "/back.wav";
    ACHECK(writeWavFile(back, *pcm));
    Pcm again;
    ACHECK(decodeAudioFile(back, again, err, size_t(1) << 30));
    ACHECK(again.data == whole.data);
}

void testFlac(const std::string& dir) {
    // FLAC (3.0.1, as R-Slice): every frame the file's, streamed and whole,
    // found by its first bytes whatever its name.
    const std::string path = dir + "/song.flac";
    const size_t frames = 10000;
    ACHECK(writeTestFlac(path, frames));
    auto pcm = openAudioStream(path, 0.25);
    ACHECK(pcm && pcm->stream);
    if (!pcm || !pcm->stream) return;
    ACHECK(pcm->frames() == frames && pcm->channels == 2);
    const PcmStream& s = *pcm->stream;
    ACHECK(waitFinished(s));
    bool same = true;
    for (size_t k = 0; k < frames && same; ++k) {
        const int16_t* p = s.get(k / PcmStream::kBlockFrames);
        const size_t o = k % PcmStream::kBlockFrames;
        same = p && p[o * 2] == sampleL(k) && p[o * 2 + 1] == sampleR(k);
    }
    ACHECK(same);
    Pcm whole;
    std::string err;
    ACHECK(decodeAudioFile(path, whole, err, size_t(1) << 30));
    ACHECK(whole.frames() == frames && whole.data.size() == frames * 2 && whole.data[2 * 4097] == sampleL(4097) &&
           whole.data[2 * 9999 + 1] == sampleR(9999));
    const std::string named = dir + "/Inst.ogg";  // a FLAC under another name: read by its bytes
    std::error_code ec;
    fs::copy_file(path, named, fs::copy_options::overwrite_existing, ec);
    Pcm again;
    ACHECK(!ec && decodeAudioFile(named, again, err, size_t(1) << 30) && again.data == whole.data);
    // One byte of a frame changed: its CRC-16 no longer matches, and the frame is not played as it is.
    std::string bytes;
    {
        std::ifstream in(path, std::ios::binary);
        bytes.assign(std::istreambuf_iterator<char>(in), {});
    }
    ACHECK(bytes.size() > 200);
    if (bytes.size() > 200) {
        bytes[120] = char(bytes[120] ^ 0x55);
        const std::string bad = dir + "/bad.flac";
        std::ofstream(bad, std::ios::binary).write(bytes.data(), std::streamsize(bytes.size()));
        Pcm broken;
        const bool read = decodeAudioFile(bad, broken, err, size_t(1) << 30);
        ACHECK(!read || broken.data != whole.data);
    }
}

void testResample(const std::string& dir) {
    // Mono at 22.05 kHz: twice the frames at 44.1 kHz, linearly interpolated.
    const std::string path = dir + "/mono22.wav";
    const size_t frames = 50000;
    ACHECK(writeTestWav(path, 22050, 1, frames, false));
    auto pcm = openAudioStream(path);
    ACHECK(pcm && pcm->stream);
    if (!pcm || !pcm->stream) return;
    ACHECK(pcm->frames() == frames * 2);
    ACHECK(pcm->channels == 1);
    ACHECK(waitFinished(*pcm->stream));
    bool same = true;
    for (size_t o = 0; o + 2 < frames * 2 && same; ++o) {
        const size_t i = o / 2;
        const int a = sampleM(i), b = sampleM(i + 1);
        const int want = (o % 2) ? int(std::lround((a + b) / 2.0)) : a;  // half way, rounded
        const int16_t* p = pcm->stream->get(o / PcmStream::kBlockFrames);
        same = p && p[o % PcmStream::kBlockFrames] == want;
        if (!same) std::printf("  resample differs at %zu: %d vs %d\n", o, p ? p[o % PcmStream::kBlockFrames] : -1, want);
    }
    ACHECK(same);
}

// A float WAV past full scale (issue #165: a song mastered past 0 dBFS). The
// stream keeps its peaks (those blocks at a shift), the mixer's raw sum (what
// Render Mode's limiter gets) has them whole, the mixer's own sum softens
// them under full scale, and a 16-bit decode cuts them off as a 16-bit file would.
void testOverFullScale(const std::string& dir) {
    const std::string path = dir + "/hot.wav";
    const size_t frames = 44100, quiet = 20000;
    auto wave = [&](size_t k) { return float((k < quiet ? 0.5 : 2.5) * std::sin(2 * 3.14159265358979 * 441.0 * double(k) / 44100.0)); };
    {
        FILE* f = std::fopen(path.c_str(), "wb");
        ACHECK(f);
        if (!f) return;
        const uint32_t bytes = uint32_t(frames * 2 * 4);
        auto w32 = [&](uint32_t v) { std::fwrite(&v, 4, 1, f); };
        auto w16 = [&](uint16_t v) { std::fwrite(&v, 2, 1, f); };
        std::fwrite("RIFF", 1, 4, f);
        w32(36 + bytes);
        std::fwrite("WAVEfmt ", 1, 8, f);
        w32(16); w16(3); w16(2); w32(44100); w32(44100 * 8); w16(8); w16(32);  // IEEE float, stereo
        std::fwrite("data", 1, 4, f);
        w32(bytes);
        std::vector<float> d(frames * 2);
        for (size_t k = 0; k < frames; ++k) d[2 * k] = d[2 * k + 1] = wave(k);
        std::fwrite(d.data(), 4, d.size(), f);
        ACHECK(std::fclose(f) == 0);
    }
    auto pcm = openAudioStream(path);
    ACHECK(pcm && pcm->stream);
    if (!pcm || !pcm->stream) return;
    const PcmStream& s = *pcm->stream;
    ACHECK(waitFinished(s));
    ACHECK(s.get(0) && PcmStream::shiftOf(s.get(0)) == 0);  // under full scale: as before
    ACHECK(s.get(2) && PcmStream::shiftOf(s.get(2)) == 2);  // 2.5: kept at a quarter
    bool close = true;
    for (size_t k = 0; k < frames && close; k += 37) {
        const int16_t* p = s.get(k / PcmStream::kBlockFrames);
        const float got = p[(k % PcmStream::kBlockFrames) * 2] * PcmStream::gainOf(p) / 32768.0f;
        close = std::fabs(got - wave(k)) <= 7e-5f;  // half a step at shift 2
    }
    ACHECK(close);

    auto mix = [&](bool raw) {
        Mixer m;  // offline: no sound device needed
        m.setOffline(true);
        m.setRawTracks(raw);
        m.setTracks(pcm, nullptr, nullptr);
        m.play(0);
        std::vector<float> out(frames * 2);
        for (size_t at = 0; at < frames; at += 512) m.mixOffline(out.data() + at * 2, unsigned(std::min<size_t>(512, frames - at)));
        float before = 0, after = 0;
        for (size_t k = 2000; k < frames; ++k) (k < quiet ? before : after) = std::max(k < quiet ? before : after, std::fabs(out[2 * k]));
        return std::pair<float, float>(before, after);
    };
    const auto raw = mix(true), soft = mix(false);
    ACHECK(std::fabs(raw.first - 0.5f) < 0.01f && std::fabs(raw.second - 2.5f) < 0.01f);  // whole, for the limiter
    ACHECK(std::fabs(soft.first - 0.5f) < 0.01f && soft.second > 0.95f && soft.second <= 1.0f);  // softened

    Pcm whole;
    std::string err;
    ACHECK(decodeAudioFile(path, whole, err, size_t(1) << 30));
    const auto mm = std::minmax_element(whole.data.begin(), whole.data.end());
    ACHECK(mm.first != whole.data.end() && *mm.first == -32768 && *mm.second == 32767);
}

void testWindow(const std::string& dir) {
    // A track too long to keep whole: decoded around the play position only.
    const std::string path = dir + "/long.wav";
    const size_t frames = 6000000;  // 367 blocks
    ACHECK(writeTestWav(path, 44100, 1, frames, false));
    auto pcm = openAudioStream(path, 0.0, 1 << 20);
    ACHECK(pcm && pcm->stream && pcm->stream->windowed);
    if (!pcm || !pcm->stream) return;
    PcmStream& s = *pcm->stream;
    const size_t B = PcmStream::kBlockFrames;
    ACHECK(waitBlock(s, PcmStream::kAheadBlocks - 1));  // the window ahead of the start fills...
    std::this_thread::sleep_for(std::chrono::milliseconds(60));
    ACHECK(!s.get(PcmStream::kAheadBlocks + 5));         // ...and stops there
    ACHECK(s.inMemory.load() <= PcmStream::kAheadBlocks + 1);

    // A jump far ahead (a seek): that part comes next.
    s.playPos.store(300 * B + 123);
    ACHECK(waitBlock(s, 300));
    ACHECK(waitBlock(s, s.blocks - 1));
    const int16_t* p = s.get(300);
    ACHECK(p && p[0] == sampleM(300 * B) && p[B - 1] == sampleM(301 * B - 1));
    const int16_t* last = s.get(s.blocks - 1);
    const size_t lastFrames = s.framesIn(s.blocks - 1);
    ACHECK(last && lastFrames == frames - (s.blocks - 1) * B && last[lastFrames - 1] == sampleM(frames - 1));

    // Back to the middle: past the memory budget, the blocks far from the
    // play position (the start, the end) go away.
    s.playPos.store(170 * B);
    ACHECK(waitBlock(s, 299));
    bool evicted = false;
    for (int i = 0; i < 400 && !evicted; ++i) {
        evicted = !s.get(0) && !s.get(s.blocks - 1);
        if (!evicted) std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    ACHECK(evicted);
    ACHECK(s.get(170) && s.get(170 - PcmStream::kBehindBlocks + 1));  // the window stays
    ACHECK(s.inMemory.load() <= PcmStream::kBehindBlocks + PcmStream::kAheadBlocks + 16);

    // Back to the start (a restart): decoded again.
    s.playPos.store(0);
    ACHECK(waitBlock(s, 0));
    p = s.get(0);
    ACHECK(p && p[5] == sampleM(5));
}

void testLoopHold(const std::string& dir) {
    // A long track looping (the Freeplay preview): the loop's start stays in
    // memory while the window moves on, so the jump back never waits.
    const std::string path = dir + "/long.wav";  // written by testWindow
    auto pcm = openAudioStream(path, 0.0, 1 << 20);
    ACHECK(pcm && pcm->stream && pcm->stream->windowed);
    if (!pcm || !pcm->stream) return;
    PcmStream& s = *pcm->stream;
    const size_t B = PcmStream::kBlockFrames;
    s.holdPos.store(2 * B + 100);
    s.playPos.store(300 * B);
    ACHECK(waitBlock(s, 300) && waitBlock(s, s.blocks - 1));
    ACHECK(waitBlock(s, 2) && waitBlock(s, 2 + PcmStream::kHoldBlocks - 1));
    s.playPos.store(170 * B);  // more memory needed: the far blocks go, the held ones stay
    ACHECK(waitBlock(s, 299));
    bool evicted = false;
    for (int i = 0; i < 400 && !evicted; ++i) {
        evicted = !s.get(0) && !s.get(2 + PcmStream::kHoldBlocks);
        if (!evicted) std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    ACHECK(evicted);
    ACHECK(s.get(2) && s.get(2 + PcmStream::kHoldBlocks - 1));
    const int16_t* p = s.get(2);
    ACHECK(p && p[100] == sampleM(2 * B + 100));
}

void testNotAudio(const std::string& dir) {
    const std::string path = dir + "/notes.txt";
    FILE* f = std::fopen(path.c_str(), "wb");
    if (f) {
        std::fputs("not audio at all", f);
        std::fclose(f);
    }
    ACHECK(!openAudioStream(path));
    Pcm p;
    std::string err;
    ACHECK(!decodeAudioFile(path, p, err, size_t(1) << 30) && err.empty());  // not ours: the caller tries raylib
    ACHECK(!openAudioStream(dir + "/missing.ogg"));
}

void testRenderMode(const std::string& dir) {
    // A second of video gets exactly a second of audio, whatever the frame rate.
    for (int fps : {24, 30, 60, 120, 144, 240}) {
        uint64_t sum = 0;
        unsigned lo = ~0u, hi = 0;
        for (long long k = 0; k < fps * 3; ++k) {
            const unsigned n = renderAudioFrames(k, fps);
            sum += n;
            lo = std::min(lo, n);
            hi = std::max(hi, n);
        }
        ACHECK(sum == 3 * 44100);
        ACHECK(hi - lo <= 1);
    }
    RenderOptions o;
    o.width = 1920;
    o.height = 1080;
    o.fps = 60;
    o.bitrateMbps = 20;
    std::vector<std::string> a = renderVideoArgs(o, "out.mp4");
    auto has = [&](const std::string& x) { return std::find(a.begin(), a.end(), x) != a.end(); };
    ACHECK(has("1920x1080") && has("libx264") && has("20M") && has("vflip") && a.back() == "out.mp4");
    o.width = 1080;  // a Custom size (issue #185): upright, as it is
    o.height = 1920;
    a = renderVideoArgs(o, "out.mp4");
    ACHECK(has("1080x1920") && !has("1920x1080"));
    // Its picture (issue #188): the game's 16:9 one, as fine as the video in
    // both directions, put in it stretched, filling it (the middle of it
    // shown), or in whole on its blurred copy; none for a 16:9 video or black
    // bars (drawn straight into the video, as in 2.9.1).
    {
        int cw = -1, ch = -1;
        fitCanvasSize(1920, 1080, FrameFit::Stretch, cw, ch);
        ACHECK(cw == 0 && ch == 0);
        fitCanvasSize(1080, 1920, FrameFit::BlackBars, cw, ch);
        ACHECK(cw == 0 && ch == 0);
        fitCanvasSize(1080, 1920, FrameFit::Stretch, cw, ch);
        ACHECK(cw == 3413 && ch == 1920);
        fitCanvasSize(1080, 1920, FrameFit::Fill, cw, ch);
        ACHECK(cw == 3413 && ch == 1920);
        Rectangle src, dst;
        fitRects(1080, 1920, cw, ch, FrameFit::Fill, src, dst);
        ACHECK(std::fabs(src.width - 1080) < 0.01f && std::fabs(src.height - 1920) < 0.01f && std::fabs(src.x - 1166.5f) < 0.01f &&
               src.y == 0 && dst.x == 0 && dst.y == 0 && dst.width == 1080 && dst.height == 1920);
        fitRects(1080, 1920, cw, ch, FrameFit::Stretch, src, dst);
        ACHECK(src.x == 0 && src.y == 0 && src.width == 3413 && src.height == 1920 && dst.width == 1080 && dst.height == 1920);
        fitCanvasSize(3440, 1440, FrameFit::Fill, cw, ch);  // ultrawide: the top and bottom cut
        fitRects(3440, 1440, cw, ch, FrameFit::Fill, src, dst);
        ACHECK(cw == 3440 && ch == 1935 && std::fabs(src.height - 1440) < 0.01f && std::fabs(src.y - 247.5f) < 0.01f && src.width == 3440);
        fitCanvasSize(1080, 1920, FrameFit::BlurredBars, cw, ch);
        fitRects(1080, 1920, cw, ch, FrameFit::BlurredBars, src, dst);
        ACHECK(cw == 1080 && ch == 608 && dst.x == 0 && dst.y == 656 && dst.width == 1080 && dst.height == 608);
        ACHECK((fitBlurSizes(1080, 608) == std::vector<std::pair<int, int>>{{540, 304}, {270, 152}, {135, 76}, {67, 38}}));
        fitCanvasSize(1080, 7680, FrameFit::Stretch, cw, ch);  // no wider than a graphics card is asked for
        ACHECK(cw == kFitMaxSide && ch == 4608);
        fitCanvasSize(16, 16, FrameFit::BlurredBars, cw, ch);
        ACHECK(cw == 16 && ch == 9 && (fitBlurSizes(cw, ch) == std::vector<std::pair<int, int>>{{8, 4}}));
        // Fit (issue #216): drawn straight into the video in its own shape -
        // no picture of its own; the whole canvas in its middle, as big as it
        // fits, and the world past its edges where the bars were.
        fitCanvasSize(2048, 1080, FrameFit::Fit, cw, ch);
        ACHECK(cw == 0 && ch == 0);
        fitCanvasSize(1080, 1920, FrameFit::Fit, cw, ch);
        ACHECK(cw == 0 && ch == 0);
        auto near = [](float a, float b) { return std::fabs(a - b) < 0.05f; };
        Rectangle v = gfx::shownCanvas(2048, 1080);  // 1.5 times the canvas: 42.7 of its pixels more on each side
        ACHECK(near(v.x, -42.67f) && near(v.y, 0) && near(v.width, 1365.33f) && near(v.height, 720));
        v = gfx::shownCanvas(1080, 1920);  // upright: the canvas across it, the world above and below
        ACHECK(near(v.x, 0) && near(v.y, -777.78f) && near(v.width, 1280) && near(v.height, 2275.56f));
        v = gfx::shownCanvas(1920, 1080);  // 16:9: just the canvas
        ACHECK(near(v.x, 0) && near(v.y, 0) && near(v.width, 1280) && near(v.height, 720));
        v = gfx::shownCanvas(0, 0);
        ACHECK(v.x == 0 && v.y == 0 && v.width == 1280 && v.height == 720);
    }
    o.width = 1920;
    o.height = 1080;
    // Encoding speed: each encoder's presets, Balanced as before.
    {
        auto after = [&](const std::string& flag) {
            auto it = std::find(a.begin(), a.end(), flag);
            return it != a.end() && it + 1 != a.end() ? *(it + 1) : std::string();
        };
        const char* x264[] = {"ultrafast", "veryfast", "medium"};
        const char* nv[] = {"p1", "p4", "p7"};
        for (int sp = 0; sp < 3; ++sp) {
            o.speed = sp;
            o.encoder = 0;
            a = renderVideoArgs(o, "out.mp4");
            ACHECK(after("-preset") == x264[sp]);
            o.encoder = 3;
            a = renderVideoArgs(o, "out.mp4");
            ACHECK(after("-preset") == nv[sp]);
            o.encoder = 2;
            a = renderVideoArgs(o, "out.webm");
            ACHECK(after("-deadline") == (sp == 2 ? "good" : "realtime") && after("-cpu-used") == (sp == 2 ? "3" : "8"));
            o.encoder = 5;
            a = renderVideoArgs(o, "out.mp4");
            ACHECK((sp == 1) == !has("-quality"));
            o.bitrateMbps = 0;
            o.encoder = 0;
            a = renderVideoArgs(o, "out.mp4");
            ACHECK(has("libx264rgb") && after("-preset") == x264[sp]);
            o.bitrateMbps = 20;
        }
        o.speed = kRenderBalanced;
        o.encoder = 0;
    }
    // 100 Mbps (issue #171): x264's top rate with a buffer twice that; a
    // phone's encoder offered it, then the lower choices.
    o.bitrateMbps = 100;
    a = renderVideoArgs(o, "out.mp4");
    ACHECK(has("100M") && has("200M"));
    ACHECK((androidBitrates(100) == std::vector<int>{100, 80, 40, 20, 10, 5}) && (androidBitrates(40) == std::vector<int>{40, 20, 10, 5}));
    ACHECK((androidBitrates(0) == std::vector<int>{150, 100, 80, 40}) && (androidBitrates(5) == std::vector<int>{5}));
    o.bitrateMbps = 20;
    o.encoder = 2;
    a = renderVideoArgs(o, "out.webm");
    ACHECK(has("libvpx-vp9"));
    a = renderMuxArgs(o, "v.webm", "a.wav", "out.webm");
    ACHECK(has("libopus") && has("-shortest") && a.back() == "out.webm");
    ACHECK(renderEncoders().size() == 8 && std::string(renderEncoders()[2].ext) == "webm" && std::string(renderEncoders()[7].label) == "Auto");
    // Lossless (issue #94): RGB by the processor's encoder of each format, the sound in Apple Lossless.
    o.bitrateMbps = 0;
    for (int e : {0, 3, 5, 6}) {
        o.encoder = e;
        a = renderVideoArgs(o, "out.mp4");
        ACHECK(has("libx264rgb") && has("-qp") && has("bgr0") && !has("-b:v") && a.back() == "out.mp4");
    }
    o.encoder = 4;
    a = renderVideoArgs(o, "out.mp4");
    ACHECK(has("libx265") && has("lossless=1:log-level=error") && has("gbrp"));
    o.encoder = 2;
    a = renderVideoArgs(o, "out.webm");
    ACHECK(has("libvpx-vp9") && has("-lossless") && has("gbrp"));
    o.encoder = 0;
    a = renderMuxArgs(o, "v.mp4", "a.wav", "out.mp4");
    ACHECK(has("alac") && !has("aac"));
#if !defined(_WIN32)
    // What is written goes to the program's standard input (here cat, into a file).
    const std::string log = dir + "/pipe.txt";
    PipeProcess p;
    ACHECK(p.start("cat", {}, log));
    ACHECK(p.write("frames go here", 14));
    ACHECK(p.finish() == 0);
    FILE* f = std::fopen(log.c_str(), "rb");
    char buf[32] = {};
    if (f) {
        buf[std::fread(buf, 1, sizeof buf - 1, f)] = 0;
        std::fclose(f);
    }
    ACHECK(std::string(buf) == "frames go here");
    ACHECK(!p.write("x", 1));  // after finish nothing goes anywhere
#endif
}

}  // namespace

// Hitsounds (issue #22): each starts on its note's own sample. In the "cut"
// mode a new one cuts the one still playing (the level does not pile up),
// and a spam of 16 notes a step at 520 BPM sounds as a tone of 554.67 Hz, as
// in FL Studio. Polyphony (issue #36): notes on one tick add up, under a
// limiter or not.
void testHitsounds() {
    Mixer m;  // offline: no sound device needed
    m.setOffline(true);
    m.setHitMode(Mixer::kHitCut);
    auto silent = std::make_shared<Pcm>();
    silent->channels = 2;
    silent->data.assign(size_t(2) * 44100 * 3, 0);
    m.setTracks(silent, nullptr, nullptr);
    std::vector<float> click(400);
    float peak = 0;
    for (size_t i = 0; i < click.size(); ++i) {
        click[i] = float(0.5 * std::sin(2 * 3.14159265358979 * 3000.0 * double(i + 1) / 44100.0) * std::exp(-double(i) / 90.0));
        peak = std::max(peak, std::fabs(click[i]));
    }
    m.setHitSound(click);
    auto render = [&](double seconds) {
        std::vector<float> out(size_t(seconds * 44100) * 2);
        for (size_t at = 0; at < out.size() / 2; at += 512) {
            const unsigned n = unsigned(std::min<size_t>(512, out.size() / 2 - at));
            m.mixOffline(out.data() + at * 2, n);
        }
        return out;
    };
    // One note at 0.5 s: its sound starts on sample 22050, not a buffer later.
    m.play(0);
    m.hitAt(0.5, 0, 1.0f);
    std::vector<float> one = render(1.0);
    size_t first = 0;
    while (first < one.size() / 2 && one[first * 2] == 0) ++first;
    ACHECK(first == 22050);
    // The spam: 16 notes a step at 520 BPM.
    const double stepSec = 60.0 / 520.0 / 4.0, gap = stepSec / 16.0;
    m.play(0);
    for (double t = 0.1; t < 1.9; t += gap) m.hitAt(t, 0, 1.0f);
    std::vector<float> spam = render(2.0);
    float top = 0;
    for (size_t i = 0; i < spam.size(); i += 2) top = std::max(top, std::fabs(spam[i]));
    ACHECK(top <= peak * 1.6f);  // added up, 400-sample sounds every 80 would reach ~5x
    // The strongest frequency between 300 and 900 Hz is the notes' rate.
    double best = 0, bestF = 0;
    for (double f = 300; f <= 900; f += 1.0) {
        double re = 0, im = 0;
        for (size_t k = 22050; k < 77175; ++k) {  // 0.5 s to 1.75 s
            const double ph = 2 * 3.14159265358979 * f * double(k) / 44100.0;
            re += spam[k * 2] * std::cos(ph);
            im += spam[k * 2] * std::sin(ph);
        }
        const double mag = re * re + im * im;
        if (mag > best) {
            best = mag;
            bestF = f;
        }
    }
    std::printf("  hitsounds: 16 notes a step at 520 BPM sound at %.1f Hz (554.67 expected), peak %.2fx one hitsound\n", bestF,
                top / peak);
    ACHECK(std::fabs(bestF - 1.0 / gap) < 2.0);
    // A seek forgets the notes scheduled for where the song was.
    m.play(0);
    m.hitAt(1.5, 1, 1.0f);
    m.seek(0);
    std::vector<float> after = render(2.0);
    ACHECK(std::all_of(after.begin(), after.end(), [](float x) { return x == 0; }));

    // Polyphony. The loudest sample of a short render after a few notes.
    auto loudest = [&](const std::vector<std::pair<double, double>>& notes, float vol) {
        m.play(0);
        m.clearHits();
        for (const auto& [t, count] : notes) m.hitAt(t, 0, vol, count);
        const std::vector<float> o = render(0.4);
        float top = 0;
        for (size_t i = 0; i < o.size(); i += 2) top = std::max(top, std::fabs(o[i]));
        return top;
    };
    m.setHitMode(Mixer::kHitLimiter);
    const float single = loudest({{0.1, 1}}, 0.4f);  // 0.2: under the limiter
    ACHECK(std::fabs(single - peak * 0.4f) < 1e-4f);
    // Two notes on the same tick, or a stack of three: as loud as all of them.
    ACHECK(std::fabs(loudest({{0.1, 1}, {0.1, 1}}, 0.4f) - 2 * single) < 1e-4f);
    ACHECK(std::fabs(loudest({{0.1, 3}}, 0.4f) - 3 * single) < 1e-4f);
    // Notes 100 samples apart: the first still sounds under the second.
    ACHECK(loudest({{0.1, 1}, {0.1 + 100.0 / 44100.0, 1}}, 0.4f) > single * 1.05f);
    // Ten at once: 2.0 together; the limiter keeps it at 1, unlimited does not.
    const float limited = loudest({{0.1, 10}}, 0.4f);
    ACHECK(limited <= 1.0001f && limited > 0.9f);
    m.setHitMode(Mixer::kHitUnlimited);
    ACHECK(std::fabs(loudest({{0.1, 10}}, 0.4f) - 10 * single) < 1e-3f);
    // A seek stops what is sounding as well.
    m.play(0);
    m.hitAt(0.05, 0, 0.4f);
    render(0.06);
    m.seek(0);
    const std::vector<float> stopped = render(0.3);
    ACHECK(std::all_of(stopped.begin(), stopped.end(), [](float x) { return x == 0; }));
    std::printf("  hitsound polyphony: 2 at once %.2fx, 3 stacked %.2fx, 10 at once %.2f limited (%.2f unlimited)\n",
                loudest({{0.1, 1}, {0.1, 1}}, 0.4f) / single, loudest({{0.1, 3}}, 0.4f) / single, limited,
                loudest({{0.1, 10}}, 0.4f));
}

// Compare offline PCM exactly: batching must preserve enqueue order,
 // including out-of-order timestamps, same-sample hits and both sides.
void testHitBatch(){
    std::vector<Mixer::HitRequest> requests;
    for(size_t i=0;i<100000;++i){
        double at=0.1+double((i*37)%12000)/44100.0;
        requests.push_back({at,int(i%2),float(1+(i%3))*0.03f,1});
    }
    requests.push_back({0.2,0,0,1});
    requests.push_back({0.2,1,1,0});
    auto run=[&](int mode,bool batch){
        Mixer m;m.setOffline(true);m.setHitMode(mode);
        auto silent=std::make_shared<Pcm>();silent->channels=2;silent->data.assign(44100*2,0);
        m.setTracks(silent,nullptr,nullptr);
        m.setHitSound({0.125f,-0.0625f,0.03125f});
        m.play(0);
        if(batch)m.hitAtBatch(requests.data(),requests.size());
        else for(const auto& r:requests)m.hitAt(r.songSec,r.side,r.volume,r.count);
        std::vector<float> out(44100*2);
        for(size_t at=0;at<44100;at+=512)
            m.mixOffline(out.data()+at*2,unsigned(std::min<size_t>(512,44100-at)));
        return out;
    };
    for(int mode:{Mixer::kHitLimiter,Mixer::kHitUnlimited,Mixer::kHitCut}){
        auto single=run(mode,false),batch=run(mode,true);
        ACHECK(single==batch);
        ACHECK(std::any_of(single.begin(),single.end(),[](float v){return v!=0;}));
    }
}

// Render mode videos (issue #104): the limiter keeps every sample under its
// ceiling, leaves sound under it as it is and in its place (the 3 ms it holds
// back come out of flush), and moves the gain smoothly.
void testAudioLimiter() {
    const unsigned n = 44100;
    std::vector<float> in(size_t(n) * 2);
    for (unsigned i = 0; i < n; ++i) {
        float v = float(0.5 * std::sin(2 * 3.14159265358979 * 440.0 * double(i) / 44100.0));
        if (i >= 20000 && i < 24000) v *= 3.0f;  // a burst far past full scale
        in[size_t(i) * 2] = v;
        in[size_t(i) * 2 + 1] = -0.8f * v;
    }
    AudioLimiter lim;
    std::vector<float> out, part;
    for (unsigned at = 0; at < n; at += 735) {  // a video frame's worth at a time, as the renderer gives it
        lim.process(in.data() + size_t(at) * 2, std::min(735u, n - at), part);
        out.insert(out.end(), part.begin(), part.end());
    }
    lim.flush(part);
    out.insert(out.end(), part.begin(), part.end());
    ACHECK(out.size() == in.size());
    float most = 0;
    for (float v : out) most = std::max(most, std::fabs(v));
    ACHECK(most <= lim.ceiling() + 1e-4f && most > 0.85f);
    bool same = true;  // before the burst comes near: untouched, sample for sample
    for (size_t i = 0; i < size_t(19000) * 2; ++i) same = same && std::fabs(out[i] - in[i]) < 1e-6f;
    ACHECK(same);
    float jump = 0, last = -1;  // the gain, where there is sound to tell it
    for (unsigned i = 19000; i < 30000; ++i) {
        const float x = in[size_t(i) * 2];
        if (std::fabs(x) < 0.25f) {
            last = -1;
            continue;
        }
        const float g = out[size_t(i) * 2] / x;
        if (last >= 0) jump = std::max(jump, std::fabs(g - last));
        last = g;
    }
    ACHECK(jump < 0.01f);
    // Peaks between the samples (issue #165): a tone at a quarter of the rate
    // whose samples sit at 0.85 and its wave at 1.2 between them. The encoded
    // video's decoder rebuilds that wave, so it is brought under the ceiling.
    const unsigned m = 8000;
    std::vector<float> tone(size_t(m) * 2), toneOut;
    for (unsigned i = 0; i < m; ++i)
        tone[size_t(i) * 2] = tone[size_t(i) * 2 + 1] = float(1.2 * std::sin(3.14159265358979 * (0.5 * i + 0.25)));
    ACHECK(AudioLimiter::truePeak(tone.data() + 200, m - 200) > 1.19f);
    AudioLimiter between;
    between.process(tone.data(), m, part);
    toneOut = part;
    between.flush(part);
    toneOut.insert(toneOut.end(), part.begin(), part.end());
    ACHECK(toneOut.size() == tone.size());
    const float tp = AudioLimiter::truePeak(toneOut.data() + 2000, 4000);
    ACHECK(tp <= between.ceiling() * 1.003f && tp > 0.87f);
    std::printf("  limiter: tone with samples at 0.85 and true peak %.3f comes out at %.3f\n",
                AudioLimiter::truePeak(tone.data() + 200, m - 200), tp);
    // A quiet stream of fewer frames than it holds back still comes out whole.
    AudioLimiter shortOne;
    const float few[6] = {0.1f, 0.1f, 0.2f, 0.2f, 0.3f, 0.3f};
    shortOne.process(few, 3, part);
    ACHECK(part.empty());
    shortOne.flush(part);
    ACHECK(part.size() == 6 && std::fabs(part[4] - 0.3f) < 1e-6f);

    // Its settings (issue #166, Options > Render mode): the ceiling, the gain
    // on the way in, the release, the look-ahead and true peak.
    auto run = [](const LimiterSettings& st, const std::vector<float>& src) {
        AudioLimiter l(st);
        std::vector<float> o, p;
        const size_t frames = src.size() / 2;
        for (size_t at = 0; at < frames; at += 735) {
            l.process(src.data() + at * 2, unsigned(std::min<size_t>(735, frames - at)), p);
            o.insert(o.end(), p.begin(), p.end());
        }
        l.flush(p);
        o.insert(o.end(), p.begin(), p.end());
        return o;
    };
    auto loudest = [](const std::vector<float>& v) {
        float m = 0;
        for (float x : v) m = std::max(m, std::fabs(x));
        return m;
    };
    LimiterSettings low;
    low.ceilingDb = -6;
    const std::vector<float> o6 = run(low, in);
    ACHECK(o6.size() == in.size() && loudest(o6) <= 0.5012f + 1e-4f && loudest(o6) > 0.47f);
    LimiterSettings louder;  // +1.5 dB in: the start (0.5 * 1.19, under the ceiling) that much louder, sample for sample
    louder.gainDb = 1.5f;
    const std::vector<float> og = run(louder, in);
    const float g15 = std::pow(10.0f, 1.5f / 20.0f);
    bool scaled = og.size() == in.size();
    for (size_t i = 0; scaled && i < size_t(19000) * 2; ++i) scaled = std::fabs(og[i] - in[i] * g15) < 1e-5f;
    ACHECK(scaled && loudest(og) <= AudioLimiter().ceiling() + 1e-4f);
    LimiterSettings samples;  // true peak off: the tone's samples (0.85) are under the ceiling, its wave (1.2) is let through
    samples.truePeak = false;
    const std::vector<float> ot = run(samples, tone);
    ACHECK(ot.size() == tone.size() && loudest(ot) <= 0.8913f && AudioLimiter::truePeak(ot.data() + 2000, 4000) > 1.15f);
    for (float ms : {1.0f, 10.0f}) {  // a shorter or longer look-ahead: the burst still held, every sample in its place
        LimiterSettings la;
        la.lookMs = ms;
        const std::vector<float> o = run(la, in);
        bool same2 = o.size() == in.size();
        for (size_t i = 0; same2 && i < size_t(19000) * 2; ++i) same2 = std::fabs(o[i] - in[i]) < 1e-6f;
        ACHECK(same2 && loudest(o) <= AudioLimiter(la).ceiling() + 1e-4f && AudioLimiter(la).latency() > AudioLimiter::kAhead);
    }
    LimiterSettings fast, slow;  // 68 ms after the burst: a 10 ms release is back, an 800 ms one still low
    fast.releaseMs = 10;
    slow.releaseMs = 800;
    const std::vector<float> of = run(fast, in), os = run(slow, in);
    auto gainAt = [&](const std::vector<float>& o, unsigned from) {
        for (unsigned i = from; i < from + 400; ++i)
            if (std::fabs(in[size_t(i) * 2]) > 0.3f) return o[size_t(i) * 2] / in[size_t(i) * 2];
        return 0.0f;
    };
    const float gf = gainAt(of, 27000), gs = gainAt(os, 27000);
    ACHECK(gf > 0.98f && gs > 0.5f && gs < 0.8f);
    std::printf("  limiter settings: -6 dB ceiling %.3f, 68 ms after a burst the gain is %.3f (10 ms release), %.3f (800 ms)\n",
                loudest(o6), gf, gs);

    // Disable loudness (issue #173). The loudness meter first: BS.1770's
    // 1 kHz sine at 0.5 on both channels is -6.02 LUFS (full scale on one, -3.01).
    const unsigned r = AudioLimiter::kRate;
    auto sine = [&](unsigned frames, double amp, double hz, bool bothSides) {
        std::vector<float> v(size_t(frames) * 2);
        for (unsigned i = 0; i < frames; ++i) {
            const float x = float(amp * std::sin(2 * 3.14159265358979 * hz * double(i) / r));
            v[size_t(i) * 2] = x;
            v[size_t(i) * 2 + 1] = bothSides ? x : 0.0f;
        }
        return v;
    };
    const std::vector<float> ref = sine(r * 2, 0.5, 1000, true), refOne = sine(r * 2, 1.0, 1000, false);
    const double lRef = AudioLimiter::loudness(ref.data() + size_t(r) * 2, r), lOne = AudioLimiter::loudness(refOne.data() + size_t(r) * 2, r);
    ACHECK(std::fabs(lRef + 6.02) < 0.05 && std::fabs(lOne + 3.01) < 0.05);
    ACHECK(std::fabs(AudioLimiter::loudestMomentary(ref.data(), r * 2) + 6.02) < 0.05);
    // A quiet second (-26 LUFS), two loud ones (a song mastered loud: 0.95,
    // under 0 LUFS) and a quiet one again.
    std::vector<float> song = sine(r * 4, 0.05, 440, true);
    for (unsigned i = r; i < r * 3; ++i)
        for (int c = 0; c < 2; ++c)
            song[size_t(i) * 2 + c] = float(0.95 * std::sin(2 * 3.14159265358979 * 440.0 * double(i) / r));
    LimiterSettings quiet;
    quiet.disableLoudness = true;
    const std::vector<float> oq = run(quiet, song), op = run(LimiterSettings{}, song);
    const double mq = AudioLimiter::loudestMomentary(oq.data(), r * 4), mp = AudioLimiter::loudestMomentary(op.data(), r * 4);
    ACHECK(oq.size() == song.size() && mq <= -14.0 + 0.05 && mq > -14.6 && mp > -3.0);
    ACHECK(AudioLimiter(quiet).latency() == AudioLimiter().latency() + AudioLimiter::kLoudWin - 1);
    bool before = true;  // more than 400 ms before the loud part: untouched, sample for sample
    for (size_t i = 0; i < size_t(r - AudioLimiter::kLoudWin) * 2; ++i) before = before && std::fabs(oq[i] - song[i]) < 1e-6f;
    ACHECK(before && std::fabs(oq[size_t(r) * 2 - 2]) < std::fabs(song[size_t(r) * 2 - 2]) + 1e-6f);
    // In the loud part, the sound brought down as a whole: the gain steady
    // (a sine's own shape, not squashed) and the loudness at the limit.
    double lo = 9, hi = 0;
    for (unsigned i = r + r / 2; i < r * 5 / 2; ++i) {
        const double x = song[size_t(i) * 2];
        if (std::fabs(x) < 0.3) continue;
        const double g = oq[size_t(i) * 2] / x;
        lo = std::min(lo, g);
        hi = std::max(hi, g);
    }
    ACHECK(hi - lo < 0.002 && std::fabs(AudioLimiter::loudness(oq.data() + size_t(r + r / 2) * 2, r) + 14.0) < 0.1);
    // Nothing made louder: an input gain over 0 dB is not applied (under it, it is).
    LimiterSettings boosted = quiet, softer = quiet;
    boosted.gainDb = 12;
    softer.gainDb = -6;
    const std::vector<float> ob = run(boosted, song), os6 = run(softer, song);
    bool unboosted = ob.size() == oq.size();
    for (size_t i = 0; unboosted && i < ob.size(); ++i) unboosted = std::fabs(ob[i] - oq[i]) < 1e-6f;
    ACHECK(unboosted && std::fabs(os6[1000] - song[1000] * 0.5012f) < 1e-4f);
    // Hit sounds stacked into a buzz at full scale (spam): held at the limit
    // too, and a lower limit is quieter still.
    std::vector<float> buzz(size_t(r) * 3 * 2, 0.0f);
    for (unsigned i = 0; i < r * 3; ++i)
        if (i % 147 < 40) buzz[size_t(i) * 2] = buzz[size_t(i) * 2 + 1] = (i % 147 < 20) ? 1.0f : -1.0f;
    LimiterSettings tv = quiet;
    tv.loudnessLufs = -23;
    const std::vector<float> obz = run(quiet, buzz), otv = run(tv, buzz);
    const double mb = AudioLimiter::loudestMomentary(obz.data(), r * 3), mtv = AudioLimiter::loudestMomentary(otv.data(), r * 3);
    ACHECK(mb <= -14.0 + 0.05 && mb > -14.6 && mtv <= -23.0 + 0.05 && mtv > -23.6 && loudest(obz) <= AudioLimiter().ceiling() + 1e-4f);
    std::printf("  disable loudness: a loud song at %.1f LUFS comes out at %.2f (%.2f without), a full-scale buzz at %.2f "
                "(%.2f with a -23 limit)\n",
                AudioLimiter::loudestMomentary(song.data(), r * 4), mq, mp, mb, mtv);

    // Shotcut's Limiter (issue #176): a loud hit (2.0, +6 dB) and its echoes,
    // each 120 ms after the last and 0.7 of it (the third, 0.98, is under full
    // scale), on a quiet sine; both channels at one gain.
    std::vector<float> echo = sine(r * 3, 0.01, 220, true);
    for (int k = 0; k < 6; ++k) {
        const unsigned at = r / 2 + unsigned(k) * (r * 12 / 100);
        const double amp = 2.0 * std::pow(0.7, k);
        for (unsigned i = 0; i < r / 50; ++i) {  // 20 ms of 880 Hz
            const double x = amp * std::sin(2 * 3.14159265358979 * 880.0 * i / r) * (1.0 - double(i) / (r / 50));
            echo[size_t(at + i) * 2] += float(x);
            echo[size_t(at + i) * 2 + 1] += float(-0.5 * x);
        }
    }
    const LimiterSettings shot = LimiterSettings::forStyle(1, LimiterSettings{}, 0.0f, 0.0f, 0.51f);
    ACHECK(shot.shotcut && !shot.truePeak && shot.lookMs == 5.0f && shot.ceilingDb == 0.0f && shot.releaseMs > 509.0f &&
           shot.truePeakRoomDb == -1.0f && !LimiterSettings::forStyle(0, LimiterSettings{}, 0, 0, 0.51f).shotcut &&
           LimiterSettings::forStyle(0, LimiterSettings{}, 0, 0, 0.51f).truePeakRoomDb == 0.0f);
    const std::vector<float> oe = run(shot, echo);
    // At a Limit of 0 dB the wave between the samples stays 1 dB under full
    // scale (issue #184: the room the video's AAC encoder needs).
    const float room = std::pow(10.0f, -1.0f / 20.0f);
    ACHECK(oe.size() == echo.size() && loudest(oe) <= room && loudest(oe) > 0.85f &&
           AudioLimiter::truePeak(oe.data(), oe.size() / 2) <= room * 1.002f);
    // The lines in and out as one: the left at the gain the right gets too.
    bool linked = true;
    for (size_t i = 0; linked && i < echo.size(); i += 2)
        if (std::fabs(echo[i]) > 0.2f) linked = std::fabs(oe[i + 1] / oe[i] - echo[i + 1] / echo[i]) < 1e-3f;
    ACHECK(linked);
    auto gainNear = [&](const std::vector<float>& o, unsigned from) {  // the gain on the loudest sample of 20 ms from `from`
        unsigned best = from;
        for (unsigned i = from; i < from + r / 50; ++i)
            if (std::fabs(echo[size_t(i) * 2]) > std::fabs(echo[size_t(best) * 2])) best = i;
        return o[size_t(best) * 2] / echo[size_t(best) * 2];
    };
    // The fourth echo (360 ms after the hit, 0.69: under the limit) held down
    // with the hit by Shotcut's 0.51 s release; with a 10 ms release it is not.
    const float g2 = gainNear(oe, r / 2 + r * 36 / 100);
    const std::vector<float> oeFast = run(LimiterSettings::forStyle(1, LimiterSettings{}, 0.0f, 0.0f, 0.01f), echo);
    const float g2fast = gainNear(oeFast, r / 2 + r * 36 / 100);
    ACHECK(g2 > 0.6f && g2 < 0.85f && g2fast > 0.99f && loudest(oeFast) <= room);
    // Shotcut's release, as its filter (SWH's Fast Lookahead Limiter) was
    // measured doing (issue #184): after a hit held 6 dB down, what is left
    // of the reduction is 38% of it 0.5 s later and 14% 1 s later at its
    // 0.5075 s Release (Shotcut: 0.81 and 0.928 of the gain), not 0 dB once
    // one Release is over - the echoes of a loud part stay down with it.
    std::vector<float> dc(size_t(r) * 4 * 2, 0.1f);
    for (unsigned i = r / 2; i < r / 2 + r / 100; ++i) dc[size_t(i) * 2] = dc[size_t(i) * 2 + 1] = 2.0f;
    LimiterSettings swh = LimiterSettings::forStyle(1, LimiterSettings{}, 0.0f, -1.0f, 0.5075f);
    const std::vector<float> od = run(swh, dc);
    const unsigned after = r / 2 + r / 100;  // the hit's end
    const float g0 = od[size_t(after - 1) * 2] / 2.0f;
    auto left = [&](double sec) { return (1.0 - od[size_t(after + unsigned(sec * r)) * 2] / 0.1) / (1.0 - g0); };
    const double l05 = left(0.5), l1 = left(1.0), l3 = left(3.0);
    // (the hit's gain: its Limit of -1 dB over 2.0, a little lower where the
    // wave overshoots at the step's edge)
    ACHECK(g0 > 0.38f && g0 <= 0.4457f && l05 > 0.34 && l05 < 0.42 && l1 > 0.12 && l1 < 0.17 && l3 < 0.01);
    // Nearly back by the end: the quiet sine 1.7 s after the last echo
    // wanting less, within 3% of itself.
    bool back = true;
    for (unsigned i = r * 28 / 10; i < r * 3 - r / 20; ++i)
        back = back && std::fabs(oe[size_t(i) * 2] - echo[size_t(i) * 2]) <= 0.03f * std::fabs(echo[size_t(i) * 2]) + 1e-6f;
    ACHECK(back);
    // Input gain and Limit: +6 dB in and a -6 dB limit: nothing past 0.501.
    const std::vector<float> oe6 = run(LimiterSettings::forStyle(1, LimiterSettings{}, 6.0f, -6.0f, 0.51f), echo);
    ACHECK(loudest(oe6) <= 0.50119f && loudest(oe6) > 0.48f);
    std::printf("  Shotcut limiter: an echo 360 ms after a +6 dB hit at gain %.3f (0.51 s release), %.3f (0.01 s); "
                "loudest %.4f, %.4f at a -6 dB limit; a reduction %.0f%% left 0.5 s on, %.0f%% 1 s on\n", g2, g2fast,
                loudest(oe), loudest(oe6), l05 * 100, l1 * 100);
    std::printf("  Shotcut limiter: the hit's gain %.4f, %.2f%% of its reduction left 3 s on\n", g0, l3 * 100);

    // Brickwall (issue #189): its four types, Input gain, Limit, Hold,
    // Release and Make-up gain; the wave between the samples under -1 dB in all.
    using BT = LimiterSettings::BrickType;
    auto brick = [](int type, float gainDb, float limitDb, float holdMs, float releaseMs, bool makeup) {
        return LimiterSettings::forBrickwall(LimiterSettings{}, type, gainDb, limitDb, holdMs, releaseMs, makeup);
    };
    const LimiterSettings bh = brick(BT::HardLimit, 0, -1, 10, 50, false), bs = brick(BT::SoftLimit, 0, -1, 10, 50, false),
                          bsc = brick(BT::SoftClip, 0, -1, 10, 50, false), bhc = brick(BT::HardClip, 0, -6, 10, 50, false),
                          bmk = brick(BT::HardLimit, 2, -6, 10, 50, true);
    ACHECK(bh.truePeak && !bh.shotcut && bh.clip == 0 && bh.kneeDb == 0 && bh.lookMs == 5.0f && bh.holdMs == 10.0f &&
           bh.releaseMs == 50.0f && bh.ceilingDb == -1.0f && bh.truePeakRoomDb == -1.0f && bh.gainDb == 0.0f);
    ACHECK(bs.kneeDb == 6.0f && bs.clip == 0 && bs.truePeak && bsc.clip == 1 && !bsc.truePeak && bhc.clip == 2 &&
           bhc.clipDb == -6.0f && bmk.ceilingDb == 0.0f && bmk.gainDb == 8.0f && bmk.truePeakRoomDb == -1.0f);
    // Hard limit: the loud hit and its echoes, nothing past -1 dB (the true peak).
    const float m1 = std::pow(10.0f, -1.0f / 20.0f);
    const std::vector<float> obh = run(bh, echo);
    ACHECK(obh.size() == echo.size() && AudioLimiter::truePeak(obh.data(), obh.size() / 2) <= m1 * 1.003f && loudest(obh) > 0.85f);
    // The Hold keeps the hit's gain 10 ms after it, then the sound comes back
    // over the 50 ms Release: back to its level 0.3 s on (Shotcut's is still
    // a third down 0.5 s on), where without the Hold it starts back at once.
    const std::vector<float> odb = run(bh, dc), odb0 = run(brick(BT::HardLimit, 0, -1, 0, 50, false), dc);
    const float bg0 = odb[size_t(after - 1) * 2] / 2.0f;
    auto brickGain = [&](const std::vector<float>& o, double sec) { return o[size_t(after + unsigned(sec * r)) * 2] / 0.1f; };
    const float held = brickGain(odb, 0.008), unheld = brickGain(odb0, 0.008), backAt = brickGain(odb, 0.3);
    ACHECK(bg0 > 0.38f && bg0 < 0.4467f && std::fabs(held - bg0) < 0.01f && unheld > held + 0.015f && backAt > 0.99f &&
           brickGain(odb, 0.03) < brickGain(odb0, 0.03));
    // Soft limit: a tone 3 dB down - under the Limit, over the knee's start
    // 6 dB under it - is lowered a little (Hard limit leaves it as it is); a
    // loud one stays under the Limit as with Hard limit.
    const std::vector<float> t3 = sine(r, 0.708, 440, true), t9 = sine(r, 2.0, 440, true);
    const std::vector<float> ot3h = run(bh, t3), ot3s = run(bs, t3), ot9s = run(bs, t9);
    const float soft3 = loudest(ot3s) / loudest(t3);
    ACHECK(std::fabs(loudest(ot3h) - loudest(t3)) < 1e-4f && soft3 < 0.99f && soft3 > 0.85f &&
           AudioLimiter::truePeak(ot9s.data(), ot9s.size() / 2) <= m1 * 1.003f);
    // Soft clip: no lowering - a quiet part of the wave comes out as it went
    // in - only what is over half the Limit bent toward it; nothing past it.
    const std::vector<float> ot9c = run(bsc, t9);
    bool quietSame = true, under = true;
    for (size_t i = size_t(r / 10) * 2; i < t9.size() - size_t(r / 10) * 2; ++i) {
        if (std::fabs(t9[i]) < 0.2f) quietSame = quietSame && std::fabs(ot9c[i] - t9[i]) < 1e-5f;
        under = under && std::fabs(ot9c[i]) <= m1 + 1e-5f;
    }
    ACHECK(quietSame && under && loudest(ot9c) > 0.85f && AudioLimiter::truePeak(ot9c.data(), ot9c.size() / 2) <= m1 * 1.003f);
    // Hard clip at -6 dB: every sample past 0.501 cut off at it, the rest as it was.
    const std::vector<float> ot9h = run(bhc, t9);
    const float c6 = std::pow(10.0f, -6.0f / 20.0f);
    bool clipped = ot9h.size() == t9.size();
    for (size_t i = 0; clipped && i < t9.size(); ++i)
        clipped = std::fabs(ot9h[i] - std::clamp(t9[i], -c6, c6)) < 1e-5f;
    ACHECK(clipped);
    // Make-up gain: +2 dB in at a -6 dB Limit, made up: a quiet tone (-20 dB)
    // comes out 8 dB louder, the loud one at -1 dB (the encoder's room).
    const std::vector<float> tq = sine(r, 0.1, 440, true), otq = run(bmk, tq), ot9m = run(bmk, t9);
    const float g8 = std::pow(10.0f, 8.0f / 20.0f);
    ACHECK(std::fabs(loudest(otq) - 0.1f * g8) < 2e-3f && AudioLimiter::truePeak(ot9m.data(), ot9m.size() / 2) <= m1 * 1.003f &&
           loudest(ot9m) > 0.85f);
    std::printf("  Brickwall: the hit's gain %.4f, %.4f 8 ms on with a 10 ms Hold (%.4f without), %.4f 0.3 s on; Soft limit: a "
                "-3 dB tone at %.3f; Make-up: a -20 dB tone x%.3f\n",
                bg0, held, unheld, backAt, soft3, loudest(otq) / 0.1f);
}

// Cues (issue #104: the countdown in render mode videos): each starts on its
// very sample of the song and plays at its own speed whatever the rate; a
// stop clears them.
// Issue #201: the visualizer's decibels - a sine at half of full scale has
// its peak at -6.02 dB and its RMS level at -9.03 dB, read as the visualizer
// reads the song (the mixer's scope, a frame's worth at a time).
// Issue #209: the game's own sound through the limiter as it plays. Under it,
// nothing changes (the look-ahead it holds back is made up: the sound comes
// out on its own frames, and the song clock is what came out); past it, no
// sample goes over the limit, with the tracks limited together or each on its
// own; hit sounds go through it on their frames; a new setting mid-song keeps
// the clock going.
void testSongLimiter() {
    const size_t frames = 44100;
    auto track = [&](float hz, float amp, bool square) {
        auto p = std::make_shared<Pcm>();
        p->channels = 2;
        p->data.resize(frames * 2);
        for (size_t k = 0; k < frames; ++k) {
            const double ph = std::sin(2 * 3.14159265358979 * hz * double(k) / 44100.0);
            const float v = amp * float(square ? (ph >= 0 ? 1.0 : -1.0) : ph);
            p->data[2 * k] = p->data[2 * k + 1] = int16_t(std::lround(std::clamp(v, -1.0f, 1.0f) * 32767.0f));
        }
        return p;
    };
    const LimiterSettings brick = LimiterSettings::forBrickwall(LimiterSettings{}, LimiterSettings::HardLimit, 0, -1.0f, 10, 50, false);
    const float limit = std::pow(10.0f, -1.0f / 20.0f);
    auto run = [&](int mode, std::shared_ptr<Pcm> a, std::shared_ptr<Pcm> b, double* clock, std::vector<std::pair<double, float>> hits = {}) {
        Mixer m;
        m.setOffline(true);
        m.setSongLimiter(mode, brick);
        m.setHitSound({0.5f, 0.25f});
        m.setTracks(a, b, nullptr);
        m.play(0);
        for (const auto& h : hits) m.hitAt(h.first, 0, h.second);
        std::vector<float> out(frames * 2);
        for (size_t at = 0; at < frames; at += 735) m.mixOffline(out.data() + at * 2, unsigned(std::min<size_t>(735, frames - at)));
        if (clock) *clock = m.time(0);
        return out;
    };
    // Under the limit: the same sound, on the same frames, in every mode.
    double c0 = 0, c1 = 0, c2 = 0;
    const auto quietA = track(440, 0.3f, false), quietB = track(660, 0.25f, false);
    const auto off = run(Mixer::kSongLimitOff, quietA, quietB, &c0);
    const auto whole = run(Mixer::kSongLimitWhole, quietA, quietB, &c1);
    const auto each = run(Mixer::kSongLimitTracks, quietA, quietB, &c2);
    float d1 = 0, d2 = 0;
    for (size_t i = 0; i < off.size(); ++i) {
        d1 = std::max(d1, std::fabs(off[i] - whole[i]));
        d2 = std::max(d2, std::fabs(off[i] - each[i]));
    }
    ACHECK(d1 < 1e-5f && d2 < 1e-5f);
    ACHECK(std::fabs(c0 - 1.0) < 1e-9 && std::fabs(c1 - 1.0) < 1e-9 && std::fabs(c2 - 1.0) < 1e-9);
    // Past it: two loud tracks (1.8 together, one of them a full-scale square).
    const auto loudA = track(220, 1.0f, true), loudB = track(330, 0.8f, false);
    for (int mode : {Mixer::kSongLimitWhole, Mixer::kSongLimitTracks}) {
        const auto out = run(mode, loudA, loudB, nullptr);
        float peak = 0;
        for (float v : out) peak = std::max(peak, std::fabs(v));
        // Hard limit holds the wave between the samples too: a square's
        // overshoots there (about 9%) keep its samples that much under.
        ACHECK(peak <= limit + 1e-4f && peak > limit * 0.88f);
    }
    float rawPeak = 0;
    for (float v : run(Mixer::kSongLimitOff, loudA, loudB, nullptr)) rawPeak = std::max(rawPeak, std::fabs(v));
    ACHECK(rawPeak > 0.95f);  // off: the live mix's own soft clip, past the limit
    // A hit sound on its very frame, through the limiter (each track: its own).
    const auto silent = track(440, 0.0f, false);
    for (int mode : {Mixer::kSongLimitOff, Mixer::kSongLimitWhole, Mixer::kSongLimitTracks}) {
        const auto out = run(mode, silent, nullptr, nullptr, {{0.25, 1.0f}});
        const size_t at = size_t(0.25 * 44100);
        ACHECK(std::fabs(out[2 * at] - 0.5f) < 1e-4f && std::fabs(out[2 * at + 2] - 0.25f) < 1e-4f);
        ACHECK(std::fabs(out[2 * (at - 1)]) < 1e-6f);
    }
    // A new setting while the song plays: the clock goes on from where it was.
    {
        Mixer m;
        m.setOffline(true);
        m.setTracks(quietA, quietB, nullptr);
        m.play(0);
        std::vector<float> out(2 * 735);
        for (int i = 0; i < 10; ++i) m.mixOffline(out.data(), 735);
        ACHECK(std::fabs(m.time(0) - 7350.0 / 44100) < 1e-9);
        m.setSongLimiter(Mixer::kSongLimitTracks, brick);
        m.mixOffline(out.data(), 735);
        ACHECK(m.songLimiterDelay() > 0.009 && m.songLimiterDelay() < 0.012);  // 2 x (5 ms + 6 frames)
        ACHECK(std::fabs(m.time(0) - 8085.0 / 44100) < 1e-9);
        m.setSongLimiter(Mixer::kSongLimitOff, brick);
        m.mixOffline(out.data(), 735);
        ACHECK(m.songLimiterDelay() == 0 && std::fabs(m.time(0) - 8820.0 / 44100) < 1e-9);
    }
}

void testLevelMeter() {
    {
        LevelMeter m;
        std::vector<float> s(441);
        for (int k = 0; k < 200; ++k) {  // 2 seconds of 10 ms
            for (size_t i = 0; i < s.size(); ++i)
                s[i] = 0.5f * float(std::sin(2 * 3.14159265358979 * 1000.0 * double(k * 441 + int(i)) / 44100.0));
            m.feed(s.data(), s.size(), 0.01);
        }
        ACHECK(std::fabs(m.peakDb - (-6.0206f)) < 0.05f);
        ACHECK(std::fabs(m.rmsDb() - (-9.0309f)) < 0.05f);
        m.idle(1.0);  // a second of nothing: the peak 20 dB lower, the level far down
        ACHECK(std::fabs(m.peakDb - (-26.0206f)) < 0.05f);
        ACHECK(m.rmsDb() < -20.0f);
        LevelMeter quiet;
        quiet.idle(0.5);
        ACHECK(quiet.peakDb == LevelMeter::kFloor && quiet.rmsDb() == LevelMeter::kFloor);
        std::vector<float> hot(441, 1.4f);  // past full scale: above 0 dB
        quiet.feed(hot.data(), hot.size(), 0.01);
        ACHECK(quiet.peakDb > 2.9f && quiet.peakDb < 3.0f);
    }
    {
        Mixer mx;
        mx.setOffline(true);
        auto pcm = std::make_shared<Pcm>();
        pcm->channels = 2;
        const size_t frames = 44100 * 3;
        pcm->data.resize(frames * 2);
        for (size_t k = 0; k < frames; ++k)
            pcm->data[2 * k] = pcm->data[2 * k + 1] = int16_t(std::lround(16384.0 * std::sin(2 * 3.14159265358979 * 1000.0 * double(k) / 44100.0)));
        mx.setTracks(pcm, nullptr, nullptr);
        mx.play(0);
        std::vector<float> out(512 * 2), seen(512);
        LevelMeter m;
        for (size_t at = 0; at + 512 <= frames; at += 512) {
            mx.mixOffline(out.data(), 512);
            mx.scope(seen.data(), seen.size(), 0);
            m.feed(seen.data(), seen.size(), 512.0 / 44100.0);
        }
        ACHECK(std::fabs(m.peakDb - (-6.0206f)) < 0.1f);
        ACHECK(std::fabs(m.rmsDb() - (-9.0309f)) < 0.1f);
    }
}

void testCues() {
    auto run = [](double rate, double at, bool clear) {
        Mixer m;
        m.setOffline(true);
        auto silent = std::make_shared<Pcm>();
        silent->channels = 2;
        silent->data.assign(size_t(2) * 44100 * 4, 0);
        m.setTracks(silent, nullptr, nullptr);
        m.setRate(rate);
        m.play(0);
        m.cueAt(at, std::make_shared<const std::vector<float>>(std::vector<float>(100, 0.5f)), 0.5f);
        if (clear) m.clearHits();
        std::vector<float> out(size_t(44100) * 2);
        for (size_t f = 0; f < 44100; f += 512) m.mixOffline(out.data() + f * 2, unsigned(std::min<size_t>(512, 44100 - f)));
        size_t first = 0, count = 0;
        while (first < 44100 && out[first * 2] == 0) ++first;
        for (size_t f = first; f < 44100 && out[f * 2] != 0; ++f) count += std::fabs(out[f * 2] - 0.25f) < 1e-6f;
        return std::make_pair(first, count);
    };
    ACHECK((run(1.0, 0.25, false) == std::make_pair(size_t(11025), size_t(100))));
    ACHECK((run(2.0, 0.5, false) == std::make_pair(size_t(11025), size_t(100))));  // the song twice as fast, the sound as it is
    ACHECK(run(1.0, 0.25, true).first == 44100);  // cleared: nothing
}

// The chart editor's preview window is kept between sessions (issue #36).
// Options > Shader resolution: Auto (issue #114's performance).
void testAutoShaderRes() {
    const double budget = 1.0 / 60.0;
    // Frames whose time `ft` gives from the resolution chosen for them.
    auto run = [](gh::AutoShaderRes& r, double seconds, double budget, auto ft, bool shaders = true) {
        for (double t = 0; t < seconds;) {
            const double d = ft(r.scale());
            r.frame(d, budget, shaders);
            t += d;
        }
    };
    auto onTime = [budget](float) { return budget; };
    gh::AutoShaderRes r;
    run(r, 5, budget, onTime);  // keeping up: every pixel
    ACHECK(r.scale() == 1.0f);
    // Lagging because of the shaders (the frame's time follows the pixels):
    // down to half while still slow...
    run(r, 30, budget, [](float s) { return 0.080 * s * s + 0.004; });
    ACHECK(r.scale() == 0.5f);
    // ...and no further down than it takes to stop lagging (54 frames a second at 0.6).
    gh::AutoShaderRes enough;
    run(enough, 30, budget, [](float s) { return 0.040 * s * s + 0.004; });
    ACHECK(enough.scale() == 0.6f);
    // Lagging because of something else: the step down is taken back.
    gh::AutoShaderRes cpu;
    run(cpu, 30, budget, [](float) { return 0.040; });
    ACHECK(cpu.scale() == 1.0f);
    // Fast again (past the heavy part): back up, step by step.
    run(r, 60, budget, onTime);
    ACHECK(r.scale() == 1.0f);
    // No shaders drawn: nothing measured, nothing changed; a hitch neither.
    gh::AutoShaderRes idle;
    run(idle, 10, budget, [](float) { return 0.040; }, false);
    idle.frame(2.0, budget, true);
    ACHECK(idle.scale() == 1.0f);
    // A frame limit of 30: lagging only under 25 frames a second.
    gh::AutoShaderRes cap30;
    run(cap30, 10, 1.0 / 30.0, [](float) { return 1.0 / 30.0; });
    ACHECK(cap30.scale() == 1.0f);
}

void testEditorPreviewSettings(const std::string& dir) {
    const std::string path = dir + "/settings.cfg";
    Settings a;
    a.editorPreview = 2;
    a.editorPreviewDown = true;
    a.editorPreviewBox[0] = 312;
    a.editorPreviewBox[1] = 190;
    a.editorPreviewBox[2] = 555;
    a.editorPreviewBox[3] = 456;
    ACHECK(a.save(path));
    Settings b;
    ACHECK(b.load(path));
    ACHECK(b.editorPreview == 2 && b.editorPreviewDown);
    ACHECK(b.editorPreviewBox[0] == 312 && b.editorPreviewBox[1] == 190 && b.editorPreviewBox[2] == 555 && b.editorPreviewBox[3] == 456);
    const Settings fresh;
    ACHECK(fresh.editorPreview == 2 && !fresh.editorPreviewDown);  // the song as the game shows it (issue #114)
    {
        // Settings saved before 2.9.0 with the notes-only preview (the old
        // default) get the full one, once; chosen again, it stays.
        std::ofstream old(path, std::ios::binary | std::ios::trunc);
        old << "editorPreview=1\neditorGrid=4\n";
    }
    Settings m;
    ACHECK(m.load(path) && m.editorPreview == 2);
    m.editorPreview = 1;
    ACHECK(m.save(path));
    Settings kept;
    ACHECK(kept.load(path) && kept.editorPreview == 1);
    // Issue #114: the editors look as Psych Engine's (PsychUI) unless the
    // game's own look is chosen, which is kept.
    ACHECK(fresh.editorLook == 0 && kept.editorLook == 0);
    kept.editorLook = 1;
    ACHECK(kept.save(path));
    Settings look;
    ACHECK(look.load(path) && look.editorLook == 1);
    // Shader resolution: Auto by default; settings saved with 720p (the
    // default before) get Auto once, and 720p chosen again stays.
    ACHECK(fresh.shaderRes == 3);
    {
        std::ofstream old(path, std::ios::binary | std::ios::trunc);
        old << "shaderRes=1\neditorGrid=4\n";
    }
    Settings sr;
    ACHECK(sr.load(path) && sr.shaderRes == 3);
    sr.shaderRes = 1;
    ACHECK(sr.save(path));
    Settings srKept;
    ACHECK(srKept.load(path) && srKept.shaderRes == 1);
    {
        std::ofstream old(path, std::ios::binary | std::ios::trunc);
        old << "shaderRes=2\n";
    }
    Settings half;
    ACHECK(half.load(path) && half.shaderRes == 2);
    // Issues #54 and #57: the strum light up style (BPM-Based by default, as
    // asked) and Rainbow's shift speed (JS Engine's 5 s by default), kept.
    ACHECK(fresh.strumLitStyle == 0 && fresh.rainbowTime == 5.0f);
    Settings c;
    c.strumLitStyle = 1;
    c.rainbowTime = 0.0f;  // once a beat
    ACHECK(c.save(path));
    Settings e;
    ACHECK(e.load(path));
    ACHECK(e.strumLitStyle == 1 && e.rainbowTime == 0.0f);
    c.rainbowTime = 37.5f;
    ACHECK(c.save(path));
    ACHECK(e.load(path) && e.rainbowTime == 37.5f);
    // Issue #53: Enable note colors (on by default, as JS Engine's), kept;
    // off, no preset is used whatever is chosen.
    ACHECK(fresh.noteColorsOn && e.noteColorsOn);
    c.notePreset = 4;
    c.noteColorsOn = false;
    ACHECK(c.save(path) && e.load(path) && !e.noteColorsOn && e.notePreset == 4 && e.colorPreset() == 0);
    e.noteColorsOn = true;
    ACHECK(e.colorPreset() == 4);
}

// threadripper's system figures (getCpuUsage, getCpuTemp...): the game's
// processor use from the second look on, a temperature with where it came
// from - or, where the system keeps it, -1 and nothing.
void testSystemFigures() {
    sysinfo::processCpuPercent();
    const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(300);
    volatile double sink = 0;
    while (std::chrono::steady_clock::now() < until) sink = sink + std::sqrt(double(rand()));
    const double cpu = sysinfo::processCpuPercent();
    ACHECK(cpu >= 0 && cpu <= 100);
    std::string src;
    const double t = sysinfo::cpuTemperature(&src);
    ACHECK((t < 0 && src.empty()) || (t > 0 && t < 150 && !src.empty()));
    ACHECK(sysinfo::processMemory() > 0);
}

// Options > Render: Adjust Delay (issue #231): the sound moved by whole
// frames, as many out in all as came in (it ends with the picture).
// Adjust Delay with the picture (issue #256): the video moved by whole
// frames, the held frame's silence exactly as long as those frames' sound.
void testRenderShift() {
    ACHECK(renderShiftFrames(200, 60) == 12 && renderShiftFrames(-100, 60) == -6 && renderShiftFrames(0, 60) == 0);
    ACHECK(renderShiftFrames(200, 24) == 5 && renderShiftFrames(-200, 24) == -5);  // 4.8 frames: the nearest whole one
    ACHECK(renderShiftFrames(1e9, 60) == 600 && renderShiftFrames(-1e9, 60) == -600);  // as far as Adjust Delay goes (10 s)
    ACHECK(renderShiftFrames(std::nan(""), 60) == 0);
    for (const int fps : {24, 30, 60, 120, 144, 240}) {
        for (const long long n : {0LL, 1LL, 5LL, 12LL, 600LL}) {
            uint64_t sum = 0;
            for (long long k = 0; k < n; ++k) sum += renderAudioFrames(k, fps);
            ACHECK(renderSoundOfFrames(n, fps) == sum);
        }
    }
    ACHECK(renderSoundOfFrames(-3, 60) == 0);
    // Adjust Delay moving the notes (issue #260): the game's clock the offset
    // behind the song's sound, as in a song played with it (by the song's
    // speed); the other two leave the clock alone, the recording moves.
    RenderOptions o;
    o.audioDelayMs = 200;
    ACHECK(o.delayMoves == kRenderDelayNotes && renderClockOffsetMs(o, 1.0) == 200.0);
    ACHECK(renderClockOffsetMs(o, 1.5) == 300.0);
    o.audioDelayMs = -100;
    ACHECK(renderClockOffsetMs(o, 1.0) == -100.0);
    o.audioDelayMs = 1e9;
    ACHECK(renderClockOffsetMs(o, 1.0) == 10000.0);  // as far as Adjust Delay goes (10 s)
    o.audioDelayMs = std::nan("");
    ACHECK(renderClockOffsetMs(o, 1.0) == 0.0);
    o.audioDelayMs = 200;
    o.delayMoves = kRenderDelayPicture;
    ACHECK(renderClockOffsetMs(o, 1.0) == 0.0);
    o.delayMoves = kRenderDelaySound;
    ACHECK(renderClockOffsetMs(o, 1.0) == 0.0);
    o.delayMoves = kRenderDelayNotes;
    o.audioDelayMs = 0;  // Adjust Delay off
    ACHECK(renderClockOffsetMs(o, 1.0) == 0.0);
}

void testAudioDelayLine() {
    auto ramp = [](unsigned from, unsigned n) {
        std::vector<float> v;
        for (unsigned i = 0; i < n; ++i) {
            v.push_back(float(from + i));
            v.push_back(-float(from + i));
        }
        return v;
    };
    std::vector<float> out, all;
    auto run = [&](long long shift, unsigned chunk, unsigned total) {
        AudioDelayLine d;
        d.reset(shift);
        all.clear();
        for (unsigned at = 0; at < total; at += chunk) {
            const std::vector<float> in = ramp(at, std::min(chunk, total - at));
            d.push(in.data(), unsigned(in.size() / 2), out);
            all.insert(all.end(), out.begin(), out.end());
        }
        d.finish(out);
        all.insert(all.end(), out.begin(), out.end());
    };
    // Later by 100 frames: 100 of silence, then the sound from its start; the last 100 left out.
    run(100, 735, 4410);
    ACHECK(all.size() == 4410u * 2);
    ACHECK(all[0] == 0.0f && all[199] == 0.0f && all[200] == 0.0f && all[201] == 0.0f && all[202] == 1.0f && all[203] == -1.0f);
    ACHECK(all[2 * 4409] == float(4409 - 100));
    // Sooner by 300 frames, in chunks smaller than it: the first 300 left out, silence for them at the end.
    run(-300, 128, 4410);
    ACHECK(all.size() == 4410u * 2);
    ACHECK(all[0] == 300.0f && all[1] == -300.0f && all[2 * (4409 - 300)] == 4409.0f && all[2 * (4410 - 300)] == 0.0f &&
           all[2 * 4409] == 0.0f);
    // As it is: nothing moved.
    run(0, 500, 1000);
    ACHECK(all.size() == 2000u && all[2 * 999] == 999.0f);
    // A delay longer than the song: all silence, as long as the song.
    run(5000, 600, 1200);
    ACHECK(all.size() == 2400u && std::all_of(all.begin(), all.end(), [](float x) { return x == 0.0f; }));
    // Sooner by more than the song: silence too.
    run(-5000, 600, 1200);
    ACHECK(all.size() == 2400u && std::all_of(all.begin(), all.end(), [](float x) { return x == 0.0f; }));
}

// Issue #219: AIFF (big-endian, the rate as an 80-bit float), read by dr_wav.
bool writeTestAiff(const std::string& path, size_t frames) {
    std::vector<uint8_t> o;
    auto put = [&](uint64_t v, int bytes) {
        for (int i = bytes - 1; i >= 0; --i) o.push_back(uint8_t(v >> (8 * i)));
    };
    auto tag = [&](const char* t) { o.insert(o.end(), t, t + 4); };
    const uint64_t data = uint64_t(frames) * 4;
    tag("FORM"); put(4 + 26 + 16 + data, 4); tag("AIFF");
    tag("COMM"); put(18, 4); put(2, 2); put(frames, 4); put(16, 2);
    for (uint8_t b : {0x40, 0x0E, 0xAC, 0x44, 0, 0, 0, 0, 0, 0}) o.push_back(b);  // 44100
    tag("SSND"); put(8 + data, 4); put(0, 4); put(0, 4);
    for (size_t k = 0; k < frames; ++k) {
        put(uint16_t(sampleL(k)), 2);
        put(uint16_t(sampleR(k)), 2);
    }
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return false;
    const bool ok = std::fwrite(o.data(), 1, o.size(), f) == o.size();
    return std::fclose(f) == 0 && ok;
}

void testAiff(const std::string& dir) {
    const std::string path = dir + "/song.aiff";
    const size_t frames = 30000;
    ACHECK(writeTestAiff(path, frames));
    Pcm whole;
    std::string err;
    ACHECK(decodeAudioFile(path, whole, err, size_t(1) << 30));
    ACHECK(whole.frames() == frames && whole.channels == 2);
    bool same = whole.data.size() == frames * 2;
    for (size_t k = 0; same && k < frames; ++k) same = whole.data[2 * k] == sampleL(k) && whole.data[2 * k + 1] == sampleR(k);
    ACHECK(same);
    auto pcm = openAudioStream(path, 0.5);  // streamed from the middle too
    ACHECK(pcm && pcm->stream && pcm->frames() == frames);
    if (pcm && pcm->stream) ACHECK(waitFinished(*pcm->stream));
}

// Issue #219: a ProTracker MOD, played by raylib's jar_mod through
// audio_tracker.c (jar_mod.h is C alone: MSVC reads a line of it as a C++20
// module declaration). One pattern of 64 rows, a looped saw wave from row 0:
// rows of 6 ticks x 960 samples at 48 kHz (125 BPM), about 7.6 s.
bool writeTestMod(const std::string& path) {
    std::vector<uint8_t> o(1084, 0);
    const char* title = "gh test";
    std::memcpy(o.data(), title, std::strlen(title));
    const size_t s1 = 20;                // sample 1's header
    const uint16_t words = 500;          // 1000 bytes
    o[s1 + 22] = uint8_t(words >> 8);
    o[s1 + 23] = uint8_t(words);
    o[s1 + 25] = 64;                     // volume
    o[s1 + 28] = uint8_t(words >> 8);    // looped whole
    o[s1 + 29] = uint8_t(words);
    for (int i = 1; i < 31; ++i) o[20 + size_t(i) * 30 + 29] = 1;  // the others: no loop
    o[950] = 1;    // one position
    o[951] = 127;
    o[952] = 0;    // pattern 0
    std::memcpy(o.data() + 1080, "M.K.", 4);
    std::vector<uint8_t> pattern(1024, 0);
    const uint16_t period = 428;         // C-2
    pattern[0] = uint8_t((1 & 0xF0) | (period >> 8));
    pattern[1] = uint8_t(period & 0xFF);
    pattern[2] = uint8_t((1 & 0x0F) << 4);
    o.insert(o.end(), pattern.begin(), pattern.end());
    for (int i = 0; i < 2 * words; ++i) o.push_back(uint8_t(int8_t((i % 100) * 2 - 100)));  // a saw, signed 8-bit
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return false;
    const bool ok = std::fwrite(o.data(), 1, o.size(), f) == o.size();
    return std::fclose(f) == 0 && ok;
}

void testMod(const std::string& dir) {
    const std::string path = dir + "/song.mod";
    ACHECK(writeTestMod(path));
    Pcm whole;
    std::string err;
    ACHECK(decodeAudioFile(path, whole, err, size_t(1) << 30));
    // The song's length as jar_mod plays it once through (48 kHz), here at 44.1 kHz.
    unsigned long long n48 = 0;
    gh_mod_song* song = gh_mod_open(path.c_str(), &n48);
    ACHECK(song && n48 > 360000 && n48 <= 368640);  // 63 to 64 rows of 5,760 samples
    gh_mod_close(song);
    const double expect = double(n48) * 44100.0 / 48000.0;
    ACHECK(whole.channels == 2 && std::fabs(double(whole.frames()) - expect) < 3.0);
    int peak = 0;
    for (int16_t v : whole.data) peak = std::max(peak, std::abs(int(v)));
    ACHECK(peak > 1000);  // heard, not silence
    auto pcm = openAudioStream(path, 0.5);  // from the middle (played up to there), then the start
    ACHECK(pcm && pcm->stream && pcm->frames() == whole.frames());
    if (pcm && pcm->stream) ACHECK(waitFinished(*pcm->stream));
    const std::string empty = dir + "/empty.mod";  // nothing jar_mod plays: refused, nothing left open
    FILE* f = std::fopen(empty.c_str(), "wb");
    if (f) std::fclose(f);
    Pcm none;
    ACHECK(!decodeAudioFile(empty, none, err, size_t(1) << 30));
}

// Issue #219: QOA streamed frame by frame (5120 samples each), a seek
// straight to its frame: the same samples as raylib's whole decode.
void testQoa(const std::string& dir) {
    const std::string path = dir + "/song.qoa";
    const unsigned frames = 30000;
    std::vector<int16_t> d(size_t(frames) * 2);
    for (unsigned k = 0; k < frames; ++k) {
        d[2 * k] = int16_t(9000.0 * std::sin(double(k) * 0.0627));
        d[2 * k + 1] = int16_t(7000.0 * std::sin(double(k) * 0.0311 + 1.0));
    }
    Wave w{};
    w.frameCount = frames;
    w.sampleRate = 44100;
    w.sampleSize = 16;
    w.channels = 2;
    w.data = d.data();
    ACHECK(ExportWave(w, path.c_str()));
    Pcm whole;
    std::string err;
    ACHECK(decodeAudioFile(path, whole, err, size_t(1) << 30));
    ACHECK(whole.frames() == frames && whole.channels == 2 && whole.data.size() == size_t(frames) * 2);
    double diff = 0;  // lossy, but close
    for (size_t i = 0; i < whole.data.size() && i < d.size(); ++i) diff += std::abs(double(whole.data[i]) - double(d[i]));
    ACHECK(diff / double(d.size()) < 300.0);
    Wave back = LoadWave(path.c_str());  // raylib's own decode: the same samples
    ACHECK(back.frameCount == frames && back.sampleSize == 16 && back.channels == 2);
    if (back.data && back.frameCount == frames && back.sampleSize == 16) {
        const auto* r = static_cast<const int16_t*>(back.data);
        bool same = true;
        for (size_t i = 0; same && i < whole.data.size(); ++i) same = whole.data[i] == r[i];
        ACHECK(same);
    }
    UnloadWave(back);
    auto pcm = openAudioStream(path, 0.6);  // from a frame in the middle, then the start
    ACHECK(pcm && pcm->stream && pcm->frames() == frames);
    if (pcm && pcm->stream) {
        ACHECK(waitFinished(*pcm->stream));
        bool same = true;
        for (size_t b = 0; same && b < pcm->stream->blocks; ++b) {
            const int16_t* p = pcm->stream->get(b);
            if (!p) {
                same = false;
                break;
            }
            const int sh = PcmStream::shiftOf(p);
            for (size_t f = 0; same && f < pcm->stream->framesIn(b); ++f) {
                const size_t at = (b * PcmStream::kBlockFrames + f) * 2;
                same = int(p[f * 2]) << sh == whole.data[at] && int(p[f * 2 + 1]) << sh == whole.data[at + 1];
            }
        }
        ACHECK(same);
    }
}

// Issue #219: a file no decoder reads goes to the converter (ffmpeg's, set
// by the game on computers) when its name is a sound's; the copy is read.
void testConverterHook(const std::string& dir) {
    const std::string odd = dir + "/Inst.m4a", copy = dir + "/Inst-copy.wav", notSound = dir + "/notes.txt";
    {
        FILE* f = std::fopen(odd.c_str(), "wb");
        ACHECK(f);
        if (f) {
            static const char kHead[] = "\0\0\0 ftypM4A not really";
            std::fwrite(kHead, 1, sizeof kHead - 1, f);
            std::fclose(f);
        }
        f = std::fopen(notSound.c_str(), "wb");
        ACHECK(f);
        if (f) {
            std::fwrite("hello", 1, 5, f);
            std::fclose(f);
        }
    }
    ACHECK(writeTestWav(copy, 44100, 2, 5000, true));
    std::vector<std::string> asked;
    setAudioConverter([&](const std::string& p) {
        asked.push_back(p);
        return p == odd ? copy : std::string();
    });
    Pcm got;
    std::string err;
    ACHECK(decodeAudioFile(odd, got, err, size_t(1) << 30));
    ACHECK(got.frames() == 5000 && got.data.size() == 10000 && got.data[2 * 99] == sampleL(99));
    ACHECK(!decodeAudioFile(notSound, got, err, size_t(1) << 30));
    ACHECK(asked.size() == 1 && asked[0] == odd);  // not asked for a file that is not a sound's
    setAudioConverter(nullptr);
    ACHECK(!decodeAudioFile(odd, got, err, size_t(1) << 30));
    ACHECK(isSongAudioName("Voices.opus") && isSongAudioName("inst.M4A") && isSongAudioName("a.aiff") &&
           !isSongAudioName("chart.json") && !isSongAudioName("bg.mp4"));
}

void runAudioTests() {
    const fs::path dir = fs::temp_directory_path() / "gh_audio_tests";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);
    const std::string d = dir.string();
    startAudioDecoders();
    testStreamExact(d);
    testFlac(d);
    testAiff(d);
    testQoa(d);
    testMod(d);
    testConverterHook(d);
    testResample(d);
    testOverFullScale(d);
    testWindow(d);
    testLoopHold(d);
    testNotAudio(d);
    testRenderMode(d);
    testAudioDelayLine();
    testRenderShift();
    testHitsounds();
    testHitBatch();
    testAudioLimiter();
    testSongLimiter();
    testCues();
    testLevelMeter();
    testEditorPreviewSettings(d);
    testAutoShaderRes();
    testSystemFigures();
    stopAudioDecoders();
    ACHECK(liveAudioDecoders() == 0);
    fs::remove_all(dir, ec);
}
