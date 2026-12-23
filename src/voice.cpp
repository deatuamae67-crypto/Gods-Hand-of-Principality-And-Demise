// Pulseforge Rewrite. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

#include "voice.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <map>
#include <mutex>

#include "mp_room.hpp"
#include "platform.hpp"
#include "raylib.h"
#include "voice_codec.hpp"

// cmake/raudio_capture.c.in (in raylib's raudio.c).
extern "C" {
int GhCaptureStart(unsigned int sampleRate, unsigned int periodMs, void (*sink)(const short*, unsigned int, void*), void* user);
void GhCaptureStop(void);
}

namespace gh::voice {

namespace {

// The microphone's samples, from its thread to the game's (one writer, one reader).
struct Ring {
    static constexpr size_t kSize = 1 << 15;  // 2 s at 16 kHz
    int16_t data[kSize];
    std::atomic<size_t> head{0}, tail{0};
    void push(const int16_t* s, size_t n) {
        size_t h = head.load(std::memory_order_relaxed);
        const size_t t = tail.load(std::memory_order_acquire);
        for (size_t i = 0; i < n; ++i) {
            if (h - t >= kSize) break;  // full: the newest wait (the reader drops old ones)
            data[h & (kSize - 1)] = s[i];
            ++h;
        }
        head.store(h, std::memory_order_release);
    }
    size_t size() const { return head.load(std::memory_order_acquire) - tail.load(std::memory_order_relaxed); }
    void pop(int16_t* out, size_t n) {
        size_t t = tail.load(std::memory_order_relaxed);
        for (size_t i = 0; i < n; ++i) out[i] = data[(t + i) & (kSize - 1)];
        tail.store(t + n, std::memory_order_release);
    }
    void skip(size_t n) { tail.store(tail.load(std::memory_order_relaxed) + n, std::memory_order_release); }
};
Ring gRing;

void onCapture(const short* samples, unsigned int frames, void*) { gRing.push(samples, frames); }

// The others' voices: a buffer each, read by the voices' stream.
struct Speaker {
    std::vector<float> buf;  // waiting samples
    size_t at = 0;           // read up to here
    bool primed = false;     // enough came to start (and keep going without gaps)
    float gain = 1;
    size_t waiting() const { return buf.size() - at; }
};
constexpr size_t kStart = size_t(kRate) * 60 / 1000;  // 60 ms gathered before a voice plays
constexpr size_t kMax = size_t(kRate) * 400 / 1000;   // more than 400 ms behind: caught up to 120 ms
constexpr size_t kCatchUp = size_t(kRate) * 120 / 1000;

std::mutex gMix;  // the speakers (game's thread and the audio's)
std::map<uint32_t, Speaker> gSpeakers;
std::atomic<float> gVolume{1.0f};

void mixCallback(void* buffer, unsigned int frames) {
    float* out = static_cast<float*>(buffer);
    std::memset(out, 0, size_t(frames) * sizeof(float));
    std::lock_guard<std::mutex> lk(gMix);  // the game's thread holds it for microseconds, never around raylib's calls
    const float vol = gVolume.load();
    for (auto& [id, s] : gSpeakers) {
        if (!s.primed) {
            if (s.waiting() < kStart) continue;
            s.primed = true;
        }
        const size_t n = std::min<size_t>(frames, s.waiting());
        const float g = s.gain * vol;
        for (size_t i = 0; i < n; ++i) out[i] += s.buf[s.at + i] * g;
        s.at += n;
        if (n < frames) s.primed = false;  // ran dry: gathers again
        if (s.at > 4096) {
            s.buf.erase(s.buf.begin(), s.buf.begin() + std::ptrdiff_t(s.at));
            s.at = 0;
        }
    }
    for (unsigned i = 0; i < frames; ++i) out[i] = std::clamp(out[i], -1.0f, 1.0f);
}

struct State {
    bool micOn = false, micFailed = false, streamOn = false;
    AudioStream stream{};
    Encoder enc;
    bool sending = false;
    double lastLoudAt = -10;
    float level = 0;
    Mode failedMode = Mode::Off;  // the microphone is not asked for again until the mode changes
    bool asked = false, permissionWait = false;  // Android: the player was asked; not answered yet
    double permissionAt = -10;
    std::map<uint32_t, float> volumes;
    std::map<uint32_t, bool> muted;
    std::map<uint32_t, double> heardAt;
};
State& st() {
    static State s;
    return s;
}

void openStream() {
    State& s = st();
    if (s.streamOn || !IsAudioDeviceReady()) return;
    s.stream = LoadAudioStream(uint32_t(kRate), 32, 1);
    if (!IsAudioStreamValid(s.stream)) return;
    SetAudioStreamCallback(s.stream, mixCallback);
    PlayAudioStream(s.stream);
    s.streamOn = true;
}

void closeStream() {
    State& s = st();
    if (!s.streamOn) return;
    StopAudioStream(s.stream);
    UnloadAudioStream(s.stream);
    s.streamOn = false;
    std::lock_guard<std::mutex> lk(gMix);
    gSpeakers.clear();
}

void closeMic() {
    State& s = st();
    if (s.micOn) GhCaptureStop();
    s.micOn = false;
    s.sending = false;
    s.level = 0;
}
}  // namespace

float gateFor(int sensitivity) {
    const int k = std::clamp(sensitivity, 1, 10);
    return 0.1f * std::pow(0.6f, float(k - 1));
}

void update(const Want& w) {
    State& s = st();
    // The microphone: open in a room, unless voice is off (or it failed for this mode).
    const bool wantMic = w.inRoom && w.mode != Mode::Off && !(s.micFailed && s.failedMode == w.mode && !s.permissionWait);
    const double t = mp::steadyNow();
    if (wantMic && !s.micOn && (!s.permissionWait || t - s.permissionAt > 1.0)) {
        gRing.skip(gRing.size());
        // Android: the player is asked once; until they answer, looked at again each second.
        s.permissionAt = t;
        if (!platform::micAllowed(!s.asked)) {
            s.asked = true;
            s.permissionWait = true;
            s.micFailed = true;
            s.failedMode = w.mode;
        } else if (GhCaptureStart(unsigned(kRate), 20, onCapture, nullptr)) {
            s.permissionWait = false;
            s.micOn = true;
            s.micFailed = false;
        } else {
            s.permissionWait = false;
            s.micFailed = true;
            s.failedMode = w.mode;
        }
    } else if (!wantMic && s.micOn) {
        closeMic();
    }
    if (!w.inRoom) {
        s.micFailed = s.permissionWait = false;
        closeStream();
        return;
    }
    openStream();
    gVolume = std::clamp(w.volume, 0.0f, 2.0f);
    const double now = mp::steadyNow();

    // What was said, in 20 ms frames.
    if (s.micOn) {
        if (gRing.size() > size_t(kRate) / 4) gRing.skip(gRing.size() - size_t(kFrame) * 2);  // the game was busy: old voice is not sent
        int16_t frame[kFrame];
        while (gRing.size() >= size_t(kFrame)) {
            gRing.pop(frame, size_t(kFrame));
            const float lv = level(frame, kFrame);
            s.level = s.level * 0.8f + lv * 0.2f;
            bool send = false;
            if (w.mode == Mode::PushToTalk) {
                send = w.talkHeld;
            } else if (w.mode == Mode::OpenMic) {
                if (lv >= w.gate) s.lastLoudAt = now;
                send = now - s.lastLoudAt < 0.4;  // a moment after the voice stops, so words' ends are not cut
            }
            s.sending = send;
            if (send) mp::client().voice(s.enc.encode(frame, kFrame));
        }
    } else {
        s.sending = false;
    }

    // What the others said.
    uint32_t from = 0;
    std::string f;
    std::vector<int16_t> pcm;
    std::vector<std::pair<uint32_t, std::vector<int16_t>>> got;
    while (mp::client().takeVoice(from, f)) {
        s.heardAt[from] = now;
        if (s.muted.count(from) && s.muted[from]) continue;
        if (!decode(f, pcm)) continue;
        got.emplace_back(from, pcm);
    }
    {
        std::lock_guard<std::mutex> lk(gMix);
        for (auto& [id, samples] : got) {
            Speaker& sp = gSpeakers[id];
            for (const int16_t v : samples) sp.buf.push_back(float(v) / 32768.0f);
            if (sp.waiting() > kMax) {  // too far behind: the oldest dropped
                sp.at = sp.buf.size() - kCatchUp;
            }
        }
        for (auto& [id, sp] : gSpeakers) {
            auto it = s.volumes.find(id);
            sp.gain = it == s.volumes.end() ? 1.0f : it->second;
            if (s.muted.count(id) && s.muted[id]) {
                sp.buf.clear();
                sp.at = 0;
                sp.primed = false;
            }
        }
    }
}

void shutdown() {
    closeMic();
    closeStream();
}

bool micOpen() { return st().micOn; }
bool micFailed() { return st().micFailed; }
bool talking() { return st().micOn && st().sending; }
float micLevel() { return st().micOn ? st().level : 0.0f; }

void setPeerVolume(uint32_t id, float v) { st().volumes[id] = std::clamp(v, 0.0f, 2.0f); }
float peerVolume(uint32_t id) {
    auto it = st().volumes.find(id);
    return it == st().volumes.end() ? 1.0f : it->second;
}
void setPeerMuted(uint32_t id, bool m) { st().muted[id] = m; }
bool peerMuted(uint32_t id) {
    auto it = st().muted.find(id);
    return it != st().muted.end() && it->second;
}
bool peerTalking(uint32_t id) {
    auto it = st().heardAt.find(id);
    return it != st().heardAt.end() && mp::steadyNow() - it->second < 0.3 && !peerMuted(id);
}

}  // namespace gh::voice
