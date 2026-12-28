// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

// Shared helpers used by every module (no raylib dependency).
#pragma once

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cmath>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>
#include "count.hpp"

namespace gh {

constexpr double kPi = 3.14159265358979323846;

// How far the game's clock is moved from the steady clock: the Render Mode
// plays in video time, and when a video ends the game's clock goes on from
// there (App::stopRender), for every thread alike (issue #66: the audio
// thread, the keys and the touches kept the steady clock, and a song after a
// stopped recording ran behind its own audio).
inline std::atomic<double>& clockShift() {
    static std::atomic<double> shift{0.0};
    return shift;
}
// Monotonic clock in seconds. Used by input timestamps, the audio thread and
// the song clock so that all of them share one time base.
inline double nowSec() {
    using namespace std::chrono;
    return duration<double>(steady_clock::now().time_since_epoch()).count() + clockShift().load(std::memory_order_relaxed);
}

template <class T> inline T clampv(T v, T lo, T hi) { return v < lo ? lo : (v > hi ? hi : v); }
inline float lerpf(float a, float b, float t) { return a + (b - a) * t; }
inline double lerpd(double a, double b, double t) { return a + (b - a) * t; }
inline float saturate(float v) { return clampv(v, 0.0f, 1.0f); }
inline float easeOutCubic(float t) { t = saturate(t); float u = 1.0f - t; return 1.0f - u * u * u; }
inline float easeOutBack(float t) {
    t = saturate(t);
    const float c1 = 1.70158f, c3 = c1 + 1.0f;
    return 1.0f + c3 * std::pow(t - 1.0f, 3.0f) + c1 * std::pow(t - 1.0f, 2.0f);
}
inline float easeInOutSine(float t) { return -(std::cos(float(kPi) * saturate(t)) - 1.0f) * 0.5f; }
// Frame-rate independent exponential approach.
inline float approach(float cur, float target, float rate, float dt) {
    return target + (cur - target) * std::exp(-rate * dt);
}

// H-Slice+JS's camera (issue #241): it follows the characters and its zoom
// goes back sqrt(BPM / 120) times as fast as Psych's - as fast at 120 BPM,
// twice at 480, half at 30. A step of stepMs: BPM 15000 / stepMs.
inline double camBpmFactor(double stepMs) {
    if (!(stepMs > 0) || !std::isfinite(stepMs)) return 1.0;
    return std::sqrt(15000.0 / stepMs / 120.0);
}

// Small deterministic PRNG (xorshift64*). Same seed -> same song/chart on every platform.
struct Rng {
    uint64_t s;
    explicit Rng(uint64_t seed = 0x9E3779B97F4A7C15ull) : s(seed ? seed : 0x9E3779B97F4A7C15ull) { next(); next(); }
    uint64_t next() {
        s ^= s >> 12; s ^= s << 25; s ^= s >> 27;
        return s * 0x2545F4914F6CDD1Dull;
    }
    double uniform() { return double(next() >> 11) * (1.0 / 9007199254740992.0); }
    int range(int lo, int hi) { return lo + int(next() % uint64_t(hi - lo + 1)); }  // inclusive
    bool chance(double p) { return uniform() < p; }
    template <class T> const T& pick(const std::vector<T>& v) { return v[size_t(next() % v.size())]; }
};

inline std::string toLower(std::string_view s) {
    std::string r(s);
    for (auto& c : r) c = char(std::tolower((unsigned char)c));
    return r;
}
inline std::string trim(std::string_view s) {
    size_t a = 0, b = s.size();
    while (a < b && std::isspace((unsigned char)s[a])) ++a;
    while (b > a && std::isspace((unsigned char)s[b - 1])) --b;
    return std::string(s.substr(a, b - a));
}
inline bool endsWithI(std::string_view s, std::string_view suf) {
    if (suf.size() > s.size()) return false;
    for (size_t i = 0; i < suf.size(); ++i)
        if (std::tolower((unsigned char)s[s.size() - suf.size() + i]) != std::tolower((unsigned char)suf[i])) return false;
    return true;
}
inline bool equalsI(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i)
        if (std::tolower((unsigned char)a[i]) != std::tolower((unsigned char)b[i])) return false;
    return true;
}
// Psych-style song path: lower case, spaces -> '-'.
inline std::string songPathName(std::string_view s) {
    std::string r = toLower(trim(s));
    for (auto& c : r) if (c == ' ') c = '-';
    return r;
}
// "my-cool_song" -> "My Cool Song"
inline std::string prettyName(std::string_view s) {
    std::string r;
    bool up = true;
    for (char c : s) {
        if (c == '-' || c == '_') { r += ' '; up = true; continue; }
        r += up ? char(std::toupper((unsigned char)c)) : c;
        up = (c == ' ');
    }
    return r;
}
// Keep clock counters in the exact consecutive-integer range of double,
// with headroom for countdown/catch-up arithmetic. Never narrow unchecked.
inline constexpr double kClockIndexLimit=9007199254740992.0-1024.0;
inline int64_t clockIndex(double value){
    if(!std::isfinite(value)||std::abs(value)>kClockIndexLimit)
        throw std::runtime_error("clock counter outside exact numeric range");
    return static_cast<int64_t>(std::floor(value));
}
// clockIndex held to the range it counts in (a chart's own numbers: an
// event's step), never past it.
// The beats in dt ms at bpm, dt * bpm / 60000 as the game has always worked
// it out - or, only where that product passes a double's range (a tempo past
// 10^303 BPM for seconds, issue #251), dt / 60000 * bpm, the same beats.
inline double beatsIn(double dt, double bpm) {
    const double b = dt * bpm / 60000.0;
    if (std::isfinite(b) || !std::isfinite(dt) || !std::isfinite(bpm)) return b;
    return dt / 60000.0 * bpm;
}
// And back: the ms that `beats` take at bpm (beats * 60000 / bpm, the other
// way round only where that passes a double's range).
inline double msIn(double beats, double bpm) {
    const double t = beats * 60000.0 / bpm;
    if (std::isfinite(t) || !std::isfinite(beats) || !std::isfinite(bpm)) return t;
    return beats / bpm * 60000.0;
}
inline int64_t clockIndexHeld(double value){
    if(std::isnan(value))return 0;
    return clockIndex(std::clamp(value,-kClockIndexLimit,kClockIndexLimit));
}
// The song's beat and step clocks past 2^53 (issue #251: spam at 10^24 BPM
// and more). The tempo change's beats and the beats since it are each a
// double - whole numbers, that big - so the beat they make is known to the
// one, though no double holds it. From kFarClock up a clock is that beat
// modulo 2^60: it goes on by one a beat (the song's 505 BPM after its spam
// as before it), and b % 4 - any power of two to 2^60 - is the beat's own.
// Past 2^53 beats since the tempo change (inside such a spam) a double's
// beats go up by 2 and more at a time, so there the clock only goes up with
// them (farLocal), every frame. Below kClockIndexLimit a clock is the plain
// floor, as it always was.
inline constexpr int64_t kFarClock=int64_t(1)<<62;
inline constexpr uint64_t kFarClockMask=(uint64_t(1)<<60)-1;
// x modulo 2^60 for a whole number x that a double holds (x < 0 too).
inline uint64_t foldWhole(double x){
    int e=0;
    const double m=std::frexp(std::fabs(x),&e);     // |x| = m 2^e, m in [0.5, 1)
    const uint64_t M=uint64_t(std::ldexp(m,53));     // |x| = M 2^(e - 53)
    const int sh=e-53;
    const uint64_t r=(sh<=-64||sh>=60?0:sh<=0?(M>>-sh):(M<<sh))&kFarClockMask;
    return x<0?(uint64_t(0)-r)&kFarClockMask:r;
}
// The share of a far clock of the beats since the tempo change (L = local
// beats * mul): while a double holds them to the one (below 2^53), they
// themselves, modulo 2^60. Past that they go up 2, 4 ... 2^970 at a time, and
// modulo 2^60 they would jump about - each frame of 10^24 BPM is 2^68 beats,
// so about every other frame the clock would seem to go back and give no
// beat - and from 2^112 on stay 0, giving none at all (10^97 and 10^305 BPM):
// there the share only goes up as they do - 2^53, then 2^50 for each
// doubling, and their leading 50 bits - so the song beats on, at most 4
// beats and 9 steps a frame, as at any tempo. Under 2^60 for every double.
inline uint64_t farLocal(double L){
    if(!(L>=9007199254740992.0))return foldWhole(std::floor(L));
    int e=0;
    const double m=std::frexp(L,&e);  // L = m 2^e, m in [0.5, 1), e from 54 to 1024
    return (uint64_t(1)<<53)+uint64_t(e-54)*(uint64_t(1)<<50)+uint64_t(std::ldexp(m,50));
}
// The clock at base + local beats (mul 1: beats; mul 4: steps): base the
// tempo change's beat, local the beats since it.
inline int64_t songClock(double base,double local,double mul){
    const double v=(base+local)*mul;
    if(std::isfinite(v)&&std::fabs(v)<=kClockIndexLimit)return static_cast<int64_t>(std::floor(v));
    if(!(v>0))return -static_cast<int64_t>(kClockIndexLimit);  // far before the song (or no number)
    const double P=base*mul,L=local*mul;  // mul a power of two: exact
    if(!std::isfinite(P)||!std::isfinite(L))return kFarClock;
    const double Pi=std::floor(P),Li=std::floor(L);
    const uint64_t carry=(P-Pi)+(L-Li)>=1.0?1:0;
    return kFarClock+static_cast<int64_t>((foldWhole(Pi)+farLocal(L)+carry)&kFarClockMask);
}
inline int64_t clockPrev(int64_t c){
    return c>=kFarClock?kFarClock+static_cast<int64_t>((uint64_t(c-kFarClock)-1)&kFarClockMask):c-1;
}
// A beat's last step (4b + 3), on the far clock too.
inline int64_t clockLastStepOfBeat(int64_t b){
    if(b>=kFarClock)return kFarClock+static_cast<int64_t>((uint64_t(b-kFarClock)*4+3)&kFarClockMask);
    const double v=double(b)*4.0+3.0;
    if(std::fabs(v)<=kClockIndexLimit)return static_cast<int64_t>(std::floor(v));
    if(v<0)return -static_cast<int64_t>(kClockIndexLimit);
    return kFarClock+static_cast<int64_t>((uint64_t(b)*4+3)&kFarClockMask);
}
// The first of the ticks from `last` (gone by) to `now`: the latest `most`
// of them; none when the far clock goes round.
inline int64_t clockFirstTick(int64_t last,int64_t now,int64_t most){
    const int64_t from=std::max(last+1,now-(most-1));
    return now>=kFarClock?std::max(from,kFarClock):from;
}
// b's place in each k beats (Psych's curBeat % camZoomingFreq): exact on the
// far clock where k is a power of two.
inline double clockMod(int64_t b,double k){
    if(b<kFarClock)return std::fmod(double(b),k);
    const uint64_t r=uint64_t(b-kFarClock);
    if(k>=1&&k<=4294967296.0&&k==std::floor(k))return double(r%uint64_t(k));
    return std::fmod(double(r),k);
}
// What scripts see of a clock: itself; on the far clock, the song's beat (or
// step) `at` as near as a double holds it.
inline double clockShown(int64_t c,double at){return c<kFarClock?double(c):std::floor(at);}
inline std::string fmtTime(double sec) {
    if(!std::isfinite(sec))return "--:--";
    if(sec<0)sec=0;
    if(sec>kClockIndexLimit)return "--:--";
    const auto s=clockIndex(sec);
    char buf[32];
    std::snprintf(buf,sizeof buf,"%lld:%02lld",static_cast<long long>(s/60),static_cast<long long>(s%60));
    return buf;
}
// A time that may run to hours (how long a render takes): "4:05", "1:02:09".
inline std::string fmtDuration(double sec) {
    if (!(sec > 0)) sec = 0;
    const long long s = sec > 3.6e9 ? 3600000000LL : (long long)sec;
    char buf[48];
    if (s < 3600) std::snprintf(buf, sizeof buf, "%lld:%02lld", s / 60, s % 60);
    else std::snprintf(buf, sizeof buf, "%lld:%02lld:%02lld", s / 3600, s / 60 % 60, s % 60);
    return buf;
}
// Counts for the screen, as the options say (Count style, Three digit
// delimiter; count.hpp's fmtCount).
inline std::string fmtThousands(const Count& v) { return fmtCount(v); }
inline std::string fmtThousands(const ScoreCount& v) { return fmtScore(v); }
inline std::string fmtThousands(long long v) { return fmtCountLL(v); }

}  // namespace gh
