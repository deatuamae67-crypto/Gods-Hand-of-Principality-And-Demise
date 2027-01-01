// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

#include "flp_import.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

#include "common.hpp"
#include "json_merge.hpp"

namespace gh {

namespace {

uint16_t rd16(const unsigned char* p) { return uint16_t(p[0] | p[1] << 8); }
uint32_t rd32(const unsigned char* p) { return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24; }

}  // namespace

// FL Studio 12 and later write names in UTF-16, ending in a 16-bit zero;
// older versions in ASCII. Latin text in UTF-16 also has a zero in nearly
// every other byte (a name saved without its ending zero).
std::string flpText(const unsigned char* p, size_t n) {
    size_t odd = 0, oddZero = 0;
    for (size_t i = 1; i < n; i += 2) {
        ++odd;
        oddZero += p[i] == 0;
    }
    const bool wide = n >= 2 && n % 2 == 0 && ((p[n - 1] == 0 && p[n - 2] == 0) || (n >= 4 && oddZero * 4 >= odd * 3));
    std::string out;
    if (wide) {
        for (size_t i = 0; i + 1 < n; i += 2) {
            const unsigned c = unsigned(p[i]) | unsigned(p[i + 1]) << 8;
            if (c == 0) break;
            if (c < 0x80) out += char(c);
            else if (c < 0x800) { out += char(0xC0 | (c >> 6)); out += char(0x80 | (c & 63)); }
            else { out += char(0xE0 | (c >> 12)); out += char(0x80 | ((c >> 6) & 63)); out += char(0x80 | (c & 63)); }
        }
    } else {
        for (size_t i = 0; i < n && p[i]; ++i) out += char(p[i]);
    }
    return trim(out);
}

namespace {

enum : uint8_t {
    kGenChannel = 0x40,  // word: a channel of the rack starts
    kPatStart = 0x41,    // word: the pattern the next events belong to
    kOldTempo = 0x42,    // word: tempo of old versions
    kTempo = 0x9C,       // dword: tempo x 1000
    kStepsPerBeat = 0x12,  // byte: the time signature's steps per beat (4 unless changed)
    kPatName = 0xC1,
    kTitle = 0xC2,
    kPlugName = 0xC9,
    kNoteData = 0xE0,
    kChanNameOld = 0xC0,  // a channel's name (old versions)
    kSampleFile = 0xC4,   // a sampler channel's file
    kChanName = 0xCB,     // a channel's (or plugin's) name, as the user set it
    kPlaylist = 0xE9,     // the arrangement: an array of clips
    kMixerParams = 0xE1,  // the mixer: no more channels after it
    kFl25Text = 0xAC,     // FL Studio 25+: a dword, then a string a byte long (not a plain dword)
};

constexpr size_t kNoteSize = 24;

}  // namespace

// Where a pattern clip starts in its pattern (ticks): FL Studio 20 and later
// keep whole ticks, -1 for "from its start"; older projects a float.
double flpClipOffset(const unsigned char* p) {
    int32_t iv;
    std::memcpy(&iv, p, 4);
    if (iv == -1) return 0;
    if (iv >= 0 && iv < (1 << 28)) return double(iv);
    float fv;
    std::memcpy(&fv, p, 4);
    return std::isfinite(fv) && fv > 0 ? double(fv) : 0.0;
}

namespace {

bool isSpecial(uint32_t pitch) { return pitch == 53 || pitch == 54 || pitch == 56 || pitch == 57 || pitch == 58; }
bool isChartPitch(uint32_t pitch) { return (pitch >= 48 && pitch <= 51) || (pitch >= 60 && pitch <= 63); }

}  // namespace

bool readFlp(std::string_view bytes, FlpProject& out, std::string& err) {
    out = FlpProject();
    const auto* b = reinterpret_cast<const unsigned char*>(bytes.data());
    const size_t n = bytes.size();
    if (n < 22 || std::memcmp(b, "FLhd", 4) != 0) { err = "not an FL Studio file"; return false; }
    const uint32_t headLen = rd32(b + 4);
    if (headLen >= 6) out.ppqn = std::max<int>(1, rd16(b + 12));
    size_t i = 8 + size_t(headLen);
    if (i + 8 > n || std::memcmp(b + i, "FLdt", 4) != 0) { err = "FL Studio file without data"; return false; }
    const size_t end = std::min(n, i + 8 + size_t(rd32(b + i + 4)));
    i += 8;
    int prevId = -1;
    uint32_t prevValue = 0, lastChannel = 0;
    bool fpcFound = false, inMixer = false; 
    int arrangement=0, selected=-1;
    std::vector<std::pair<int,std::vector<FlpClip>>> lists;
    // A channel's name: the one the user gave it, else its plugin's, else its sample's.
    std::vector<int> nameRank;
    auto nameChannel = [&](const std::string& name, int rank) {
        if (inMixer || name.empty() || out.channels.empty()) return;
        FlpChannel& ch = out.channels.back();
        int& r = nameRank.back();
        if (rank > r) {
            ch.name = name;
            r = rank;
        }
    };
    auto pattern = [&](int number) -> FlpPattern& {
        for (FlpPattern& p : out.patterns)
            if (p.number == number) return p;
        out.patterns.push_back(FlpPattern{number, {}, {}});
        return out.patterns.back();
    };
    while (i < end) {
        const uint8_t id = b[i++];
        uint32_t value = 0;
        const unsigned char* data = nullptr;
        size_t len = 0;
        if (id == kFl25Text) {  // FL Studio 25 and 26: a dword, a length byte, UTF-16 text
            if (i + 5 > end) break;
            value = rd32(b + i);
            len = b[i + 4];
            i += 5;
            if (i + len > end) break;
            data = b + i;
            i += len;
        } else if (id < 64) {
            if (i + 1 > end) break;
            value = b[i];
            i += 1;
        } else if (id < 128) {
            if (i + 2 > end) break;
            value = rd16(b + i);
            i += 2;
        } else if (id < 192) {
            if (i + 4 > end) break;
            value = rd32(b + i);
            i += 4;
        } else {
            size_t shift = 0;
            for (;;) {  // length: 7 bits per byte, high bit = more
                if (i >= end) break;
                const uint8_t c = b[i++];
                len |= size_t(c & 0x7F) << shift;
                shift += 7;
                if (!(c & 0x80) || shift > 28) break;
            }
            if (i + len > end) break;
            data = b + i;
            i += len;
        }
        switch (id) {
            case kGenChannel:
                lastChannel = value;
                if (!inMixer) {
                    out.channels.push_back(FlpChannel{int(value), {}});
                    nameRank.push_back(0);
                }
                break;
            case kMixerParams: inMixer = true; break;
            case kChanNameOld: nameChannel(flpText(data, len), 3); break;
            case kChanName: nameChannel(flpText(data, len), 3); break;
            case kSampleFile: {
                std::string f = flpText(data, len);
                const size_t slash = f.find_last_of("/\\");
                if (slash != std::string::npos) f = f.substr(slash + 1);
                nameChannel(f, 1);
                break;
            }
            case 0x63: arrangement=int(value); break;
            case 0x64: selected=int(value); break;
            case kPlaylist:
                if (data) {
                    // Clips of 32 bytes (60 from FL Studio 21, 88 in FL Studio
                    // 26), each with 20480 in its bytes 4-5: the size whose
                    // clips all have it.
                    for (size_t size : {size_t(88), size_t(60), size_t(32)}) {
                        if (len == 0 || len % size) continue;
                        bool all = true;
                        for (size_t k = 0; k + size <= len && all; k += size) all = rd16(data + k + 4) == 20480;
                        if (!all) continue;
                        out.hasPlaylist = true;
                        lists.emplace_back(); lists.back().first=arrangement;
                        for (size_t k = 0; k + size <= len; k += size) {
                            const unsigned char* r = data + k;
                            const uint16_t item = rd16(r + 6);
                            if (item <= 20480) continue;  // an audio clip, not a pattern
                            FlpClip c;
                            c.position = rd32(r);
                            c.pattern = int(item - 20480);
                            c.length = rd32(r + 8);
                            c.track = 499 - int(rd16(r + 12));
                            c.start = flpClipOffset(r + 24);
                            c.muted = (rd16(r + 18) & 0x2000) != 0;
                            lists.back().second.push_back(c);
                        }
                        break;
                    }
                }
                break;
            case kTempo: out.bpm = value / 1000.0; break;
            case kStepsPerBeat: if (value >= 1 && value <= 64) out.stepsPerBeat = int(value); break;
            case kOldTempo: if (out.bpm <= 0) out.bpm = value; break;
            case kTitle: out.title = flpText(data, len); break;
            case kPlugName: {
                const std::string plug = flpText(data, len);
                if (!fpcFound && !inMixer && plug == "FPC") {
                    out.chartChannel = int(lastChannel);
                    out.chartChannelFpc = true;
                    fpcFound = true;
                }
                nameChannel(plug, 2);
                break;
            }
            case kPatName:
                if (prevId == kPatStart) pattern(int(prevValue)).name = flpText(data, len);
                break;
            case kNoteData: {
                FlpPattern& p = pattern(prevId == kPatStart ? int(prevValue) : 0);
                for (size_t k = 0; k + kNoteSize <= len; k += kNoteSize) {
                    const unsigned char* r = data + k;
                    FlpNote note;
                    note.time = rd32(r);
                    note.channel = rd16(r + 6);
                    note.duration = rd32(r + 8);
                    note.pitch = rd32(r + 12);
                    note.flags = r[19];
                    note.velocity = r[21];
                    p.notes.push_back(note);
                }
                break;
            }
            default: break;
        }
        prevId = id;
        prevValue = value;
    }
    if (!lists.empty()) {
        auto* chosen=&lists.front();
        for(auto& list:lists) if(list.first==selected) chosen=&list;
        out.playlist=std::move(chosen->second);
    }
    std::sort(out.patterns.begin(), out.patterns.end(), [](const FlpPattern& a, const FlpPattern& c) { return a.number < c.number; });
    return true;
}

std::vector<FlpNote> flpSongNotes(const FlpProject& p, int channel, bool flpAccurate) {
    std::vector<FlpNote> out;
    auto patternOf = [&](int number) -> const FlpPattern* {
        for (const FlpPattern& q : p.patterns)
            if (q.number == number) return &q;
        return nullptr;
    };
    if (!p.arranged()) {
        for (const FlpPattern& q : p.patterns)
            for (const FlpNote& n : q.notes)
                if (channel < 0 || n.channel == channel) out.push_back(n);
    } else if (flpAccurate) {
        std::vector<FlpClip> ordered = p.playlist;
        std::sort(ordered.begin(), ordered.end(), [](const FlpClip& a, const FlpClip& b) {
            if (a.pattern != b.pattern) return a.pattern < b.pattern;
            if (a.position != b.position) return a.position < b.position;
            return a.length > b.length;
        });
        size_t i = 0;
        while (i < ordered.size()) {
            const int pat = ordered[i].pattern;
            const FlpPattern* q = patternOf(pat);
            int64_t prev = -1;
            while (i < ordered.size() && ordered[i].pattern == pat) {
                const FlpClip& c = ordered[i++];
                if (c.muted) continue;
                const int64_t fromPos = int64_t(c.position), toPos = fromPos + int64_t(c.length), eff = std::max(fromPos, prev);
                if (q && toPos > eff) {
                    const double startOff = std::ceil(c.start);
                    const double from = startOff + double(eff - fromPos), to = startOff + double(c.length);
                    for (const FlpNote& n : q->notes) {
                        if (channel >= 0 && n.channel != channel) continue;
                        if (double(n.time) < from || double(n.time) >= to) continue;
                        FlpNote m = n;
                        m.time = uint32_t(std::min<double>(UINT32_MAX, double(eff) + double(n.time) - from));
                        out.push_back(m);
                    }
                }
                prev = std::max(prev, toPos);
            }
        }
    } else {
        for (const FlpClip& c : p.playlist) {
            const FlpPattern* q = patternOf(c.pattern);
            if (!q) continue;
            const double from = c.start, to = c.start + double(c.length);
            for (const FlpNote& n : q->notes) {
                if (channel >= 0 && n.channel != channel) continue;
                if (double(n.time) < from || double(n.time) >= to) continue;
                FlpNote m = n;
                m.time = uint32_t(double(c.position) + double(n.time) - from);
                out.push_back(m);
            }
        }
    }
    std::stable_sort(out.begin(), out.end(), [](const FlpNote& a, const FlpNote& b) { return a.time < b.time; });
    return out;
}

bool flpChartPitch(uint32_t pitch) { return isChartPitch(pitch); }
bool flpMarkPitch(uint32_t pitch) { return isSpecial(pitch); }

bool readMidi(std::string_view bytes, FlpProject& out, std::string& err, bool tracks) {
    out = FlpProject();
    const auto* b = reinterpret_cast<const unsigned char*>(bytes.data());
    const size_t n = bytes.size();
    auto be32 = [&](size_t i) { return uint32_t(b[i]) << 24 | uint32_t(b[i + 1]) << 16 | uint32_t(b[i + 2]) << 8 | b[i + 3]; };
    auto be16 = [&](size_t i) { return uint32_t(b[i]) << 8 | b[i + 1]; };
    if (n < 14 || std::memcmp(b, "MThd", 4) != 0 || be32(4) < 6) { err = "not a MIDI file"; return false; }
    const uint32_t division = be16(12);
    if (division & 0x8000) { err = "a MIDI file timed in SMPTE frames (not beats)"; return false; }
    out.ppqn = int(std::max<uint32_t>(1, division));
    out.stepsPerBeat = 4;  // MIDI's beat is the quarter note
    out.patterns.push_back(FlpPattern{1, "", {}});
    out.channels.push_back(FlpChannel{0, "MIDI"});
    std::vector<FlpNote>& notes = out.patterns.back().notes;
    std::vector<std::string> trackNames;  // tracks: each track's own name
    int trackNo = -1;
    size_t i = 8 + be32(4);
    while (i + 8 <= n) {
        const uint32_t len = be32(i + 4);
        const bool track = std::memcmp(b + i, "MTrk", 4) == 0;
        size_t p = i + 8;
        const size_t end = std::min(n, p + size_t(len));
        i = p + size_t(len);
        if (!track) continue;
        ++trackNo;
        trackNames.emplace_back();
        // tracks: a note's channel is its track's and MIDI channel's (16 a track).
        const uint16_t base = uint16_t(std::min(trackNo, 4095) * 16);
        uint64_t t = 0;
        uint8_t status = 0;
        std::vector<std::vector<std::pair<uint64_t, uint8_t>>> on(16 * 128);  // channel x key: (start, velocity)
        auto vlq = [&](uint64_t& v) {
            v = 0;
            for (int k = 0; k < 5 && p < end; ++k) {
                const uint8_t c = b[p++];
                v = v << 7 | (c & 0x7F);
                if (!(c & 0x80)) return true;
            }
            return false;
        };
        while (p < end) {
            uint64_t dt = 0;
            if (!vlq(dt)) break;
            t += dt;
            if (p >= end) break;
            uint8_t st = b[p];
            if (st & 0x80) ++p;
            else if (status) st = status;  // running status
            else break;
            if (st == 0xFF) {  // meta: its type, its length, its data
                if (p >= end) break;
                const uint8_t type = b[p++];
                uint64_t ml = 0;
                if (!vlq(ml) || p + ml > end) break;
                if (type == 0x51 && ml == 3) {  // the tempo: microseconds a quarter note (SNIFF takes the first)
                    const uint32_t us = uint32_t(b[p]) << 16 | uint32_t(b[p + 1]) << 8 | b[p + 2];
                    if (us) {
                        if (out.bpm <= 0) out.bpm = 60000000.0 / us;
                        out.tempoChanges.push_back({t, 60000000.0 / us});  // and the rest, a tempo map (issue #233)
                    }
                } else if ((type == 0x03 || type == 0x01) && out.title.empty() && ml > 0 && ml < 200) {
                    out.title.assign(reinterpret_cast<const char*>(b + p), size_t(ml));
                }
                if (type == 0x03 && trackNames.back().empty() && ml > 0 && ml < 200)
                    trackNames.back().assign(reinterpret_cast<const char*>(b + p), size_t(ml));
                p += size_t(ml);
                continue;
            }
            if (st == 0xF0 || st == 0xF7) {  // system exclusive
                uint64_t sl = 0;
                if (!vlq(sl) || p + sl > end) break;
                p += size_t(sl);
                continue;
            }
            status = st;
            const uint8_t kind = st & 0xF0, ch = st & 0x0F;
            const int dataBytes = kind == 0xC0 || kind == 0xD0 ? 1 : 2;
            if (p + size_t(dataBytes) > end) break;
            const uint8_t d1 = b[p], d2 = dataBytes > 1 ? b[p + 1] : 0;
            p += size_t(dataBytes);
            if (kind == 0x90 && d2 > 0) {
                on[size_t(ch) * 128 + (d1 & 0x7F)].push_back({t, d2});
            } else if (kind == 0x80 || kind == 0x90) {  // note off (or on at velocity 0): the oldest note of that key ends
                auto& v = on[size_t(ch) * 128 + (d1 & 0x7F)];
                if (v.empty()) continue;
                FlpNote fn;
                fn.time = uint32_t(std::min<uint64_t>(v.front().first, UINT32_MAX));
                fn.duration = uint32_t(std::min<uint64_t>(t - v.front().first, UINT32_MAX));
                fn.pitch = d1 & 0x7F;
                fn.velocity = uint8_t(std::min<int>(128, v.front().second));
                if (tracks) fn.channel = uint16_t(base + ch);
                notes.push_back(fn);
                v.erase(v.begin());
            }
        }
        for (size_t k = 0; k < on.size(); ++k)  // notes never let go: to the track's end
            for (const auto& [start, vel] : on[k]) {
                FlpNote fn;
                fn.time = uint32_t(std::min<uint64_t>(start, UINT32_MAX));
                fn.duration = uint32_t(std::min<uint64_t>(t - start, UINT32_MAX));
                fn.pitch = uint32_t(k % 128);
                fn.velocity = vel;
                if (tracks) fn.channel = uint16_t(base + k / 128);
                notes.push_back(fn);
            }
    }
    std::stable_sort(notes.begin(), notes.end(), [](const FlpNote& a, const FlpNote& c) { return a.time < c.time; });
    std::stable_sort(out.tempoChanges.begin(), out.tempoChanges.end(), [](const auto& a, const auto& c) { return a.first < c.first; });
    if (notes.empty()) { err = "no notes in the MIDI file"; return false; }
    if (!(out.bpm > 0)) out.bpm = 120;  // MIDI's own default
    if (tracks) {
        // The rack: a channel for each track's MIDI channel with notes, in
        // order, named as its track (and its MIDI channel, when it has more).
        std::vector<uint16_t> keys;
        keys.reserve(notes.size());
        for (const FlpNote& fn : notes) keys.push_back(fn.channel);
        std::sort(keys.begin(), keys.end());
        keys.erase(std::unique(keys.begin(), keys.end()), keys.end());
        out.channels.clear();
        for (size_t k = 0; k < keys.size(); ++k) {
            const int tr = keys[k] / 16, ch = keys[k] % 16;
            const bool more = (k > 0 && keys[k - 1] / 16 == tr) || (k + 1 < keys.size() && keys[k + 1] / 16 == tr);
            std::string name = tr < int(trackNames.size()) && !trim(trackNames[size_t(tr)]).empty() ? trim(trackNames[size_t(tr)])
                                                                                                   : "Track " + std::to_string(tr + 1);
            if (more) name += " (channel " + std::to_string(ch + 1) + ")";
            out.channels.push_back(FlpChannel{int(k), name});
        }
        for (FlpNote& fn : notes) fn.channel = uint16_t(std::lower_bound(keys.begin(), keys.end(), fn.channel) - keys.begin());
        out.chartChannel = 0;
    }
    return true;
}

bool readFlpFile(const std::string& path, FlpProject& out, std::string& err, bool midiTracks) {
    std::string bytes;
    if (path == "-") {  // standard input
#ifdef _WIN32
        _setmode(_fileno(stdin), _O_BINARY);
#endif
        char buf[1 << 16];
        for (size_t n; (n = std::fread(buf, 1, sizeof buf, stdin)) > 0;) bytes.append(buf, n);
    } else if (!readTextFile(path, bytes)) {
        err = "cannot read " + path;
        return false;
    }
    // A MIDI file (SNIFF's own input; what FL Studio Mobile exports), by what it holds.
    if (bytes.size() >= 4 && std::memcmp(bytes.data(), "MThd", 4) == 0) return readMidi(bytes, out, err, midiTracks);
    return readFlp(bytes, out, err);
}

std::vector<int> flpChartPatterns(const FlpProject& p, bool strict) {
    std::vector<int> out;
    for (const FlpPattern& pat : p.patterns) {
        size_t onChannel = 0, sniffKeys = 0, lanes = 0;
        for (const FlpNote& n : pat.notes) {
            if (n.channel != p.chartChannel) continue;
            ++onChannel;
            sniffKeys += isChartPitch(n.pitch) || isSpecial(n.pitch);
            lanes += isChartPitch(n.pitch);
        }
        if (lanes > 0 && (!strict || sniffKeys * 10 >= onChannel * 9)) out.push_back(pat.number);
    }
    return out;
}

std::string flpPatternLabel(const FlpProject& p, int number) {
    for (const FlpPattern& pat : p.patterns)
        if (pat.number == number && !pat.name.empty()) return prettyName(pat.name);
    return "Pattern " + std::to_string(number);
}

bool flpToChart(const FlpProject& p, int pattern, Chart& out, std::string& err, double bpmIn) {
    out = Chart();
    if (pattern < 0) {
        std::vector<int> list = flpChartPatterns(p, true);
        if (list.empty()) list = flpChartPatterns(p, false);  // asked for this file: any notes in the lanes
        if (list.empty()) { err = "no notes in the chart lanes (C3-D#3, C4-D#4)"; return false; }
        pattern = list.front();
    }
    const FlpPattern* pat = nullptr;
    for (const FlpPattern& q : p.patterns)
        if (q.number == pattern) pat = &q;
    if (!pat) { err = "no pattern " + std::to_string(pattern); return false; }
    const double bpm = bpmIn > 0 ? bpmIn : p.bpm > 0 ? p.bpm : 120.0;
    const double msPerTick = 60000.0 / (bpm * p.ticksPerBeat());

    std::vector<FlpNote> notes;
    for (const FlpNote& n : pat->notes)
        if (n.channel == p.chartChannel) notes.push_back(n);
    // By time; at the same time the section markers come first (SNIFF).
    std::stable_sort(notes.begin(), notes.end(), [](const FlpNote& a, const FlpNote& b) {
        if (a.time != b.time) return a.time < b.time;
        return isSpecial(a.pitch) && !isSpecial(b.pitch);
    });

    const uint32_t sectionTicks = std::max<uint32_t>(1, uint32_t(std::lround(p.ticksPerBeat() * 4)));
    struct Sec { bool mustHit = true, altOpp = false, altPlayer = false; };
    std::vector<Sec> secs;
    bool mustHit = true;
    auto secAt = [&](uint32_t t) -> Sec& {
        const size_t s = t / sectionTicks;
        while (secs.size() <= s) {
            Sec next;
            next.mustHit = mustHit;
            secs.push_back(next);
        }
        return secs[s];
    };
    struct Pending { Note n; size_t sec; };
    std::vector<Pending> pending;
    for (const FlpNote& n : notes) {
        Sec& sec = secAt(n.time);
        switch (n.pitch) {
            case 53: mustHit = sec.mustHit = true; continue;   // camera on the player
            case 54: mustHit = sec.mustHit = false; continue;  // camera on the opponent
            case 57: sec.altOpp = true; continue;
            case 58: sec.altPlayer = true; continue;
            case 56: continue;  // a tempo change: SNIFF asks for the new tempo, the chart keeps one
            default: break;
        }
        if (!isChartPitch(n.pitch)) continue;
        Note note;
        note.time = n.time * msPerTick;
        note.side = n.pitch <= 51 ? 1 : 0;
        note.lane = uint8_t(n.pitch <= 51 ? n.pitch - 48 : n.pitch - 60);
        if (n.velocity < 0x40 || n.duration >= uint32_t(p.ppqn))
            note.length = std::max(0.0, (double(n.duration) - p.ppqn / 4.0) * msPerTick);
        pending.push_back({note, n.time / sectionTicks});
    }
    if (pending.empty()) { err = "no notes in the chart lanes (C3-D#3, C4-D#4)"; return false; }
    for (Pending& pn : pending) {
        const Sec& sec = secs[pn.sec];
        if ((pn.n.side == 0 && sec.altOpp) || (pn.n.side == 1 && sec.altPlayer)) pn.n.flags |= kFlagAlt;
        out.notes.push_back(pn.n);
    }
    const double sectionMs = 4 * 60000.0 / bpm;
    for (size_t s = 0; s < secs.size(); ++s) {
        out.sections.push_back({double(s) * sectionMs, secs[s].mustHit, false, secs[s].altOpp, 4, bpm, {}});
        const uint8_t side = secs[s].mustHit ? 1 : 0;
        if (out.focus.empty() || out.focus.back().side != side) out.focus.push_back({double(s) * sectionMs, side});
    }
    out.title = p.title;
    out.keys = 4;
    out.speed = clampv(bpm / 50.0, 0.5, 6.0);  // SNIFF's default scroll speed
    out.tempo.push_back({0, bpm, 0});
    out.rawNoteCount = out.notes.size();
    out.finalize(bpm);
    for (Note& n : out.notes)
        if (n.length > 0 && n.length < out.stepMs(n.time) * 0.999) n.length = 0;
    return true;
}

bool flpFilesToChart(const std::vector<std::string>& files, const std::string& diff, double bpm, int mode, Chart& out,
                     std::string& err, bool* appended) {
    out = Chart();
    if (files.empty()) {
        err = "no FL Studio files";
        return false;
    }
    std::vector<MergePart> info;
    for (const std::string& f : files) {
        MergePart m;
        m.path = f;
        const auto fn = std::filesystem::path(std::u8string(f.begin(), f.end())).filename().u8string();
        m.name = std::string(fn.begin(), fn.end());
        info.push_back(m);
    }
    orderParts(info);
    std::vector<Chart> parts(info.size());
    for (size_t i = 0; i < info.size(); ++i) {
        FlpProject p;
        if (!readFlpFile(info[i].path, p, err)) {
            err = info[i].name + ": " + err;
            return false;
        }
        int pattern = -1;
        for (const FlpPattern& pat : p.patterns)
            if (!diff.empty() && equalsI(pat.name, diff)) pattern = pat.number;
        Chart& c = parts[i];
        if (!flpToChart(p, pattern, c, err, p.bpm > 0 ? 0.0 : bpm)) {
            err = info[i].name + ": " + err;
            return false;
        }
        MergePart& m = info[i];
        m.sections = c.sections.size();
        for (const Note& n : c.notes) {
            m.firstMs = m.notes ? std::min(m.firstMs, n.time) : n.time;
            m.lastMs = m.notes ? std::max(m.lastMs, n.time) : n.time;
            ++m.notes;
        }
        if (!c.sections.empty()) {
            const SectionInfo& last = c.sections.back();
            m.spanMs = last.timeMs + (last.beats > 0 ? last.beats : 4) * 60000.0 / (last.bpm > 0 ? last.bpm : c.bpmAt(last.timeMs));
        }
        m.ok = true;
    }
    const MergeMode how = mode == 1 ? MergeMode::Overlay : mode == 2 ? MergeMode::Append : detectMergeMode(info);
    if (appended) *appended = how == MergeMode::Append;
    const double tempo = parts.front().bpmAt(0);
    out.keys = 4;
    out.tempo.push_back({0, tempo, 0});
    out.speed = parts.front().speed;
    out.player = "bf";
    out.opponent = "dad";
    out.gf = "gf";
    double end = 0, lastEnd = 0;
    for (size_t i = 0; i < parts.size(); ++i) {
        // A file starting again from 0 goes where the ones before it end.
        const double shift = how == MergeMode::Append && i > 0 && info[i].notes && info[i].firstMs < end - 1.0 ? end : 0.0;
        for (const Note& n : parts[i].notes) {
            Note m = n;
            m.flags &= ~kFlagBigCount;
            m.time += shift;
            out.notes.push_back(m);
            out.setCount(out.notes.back(), parts[i].countOf(n));
            lastEnd = std::max(lastEnd, m.time + m.length);
        }
        end = std::max(end, shift + std::max(info[i].spanMs, info[i].lastMs));
    }
    std::stable_sort(out.notes.begin(), out.notes.end(), [](const Note& a, const Note& b) { return a.time < b.time; });
    // Sections of four beats over it all, the camera on the side with more notes.
    const double secMs = 4 * 60000.0 / tempo;
    const size_t secs = size_t(std::max(1.0, std::ceil((std::max(end, lastEnd) + 1.0) / secMs)));
    std::vector<std::array<Count, 2>> per(secs);
    for (const Note& n : out.notes) per[std::min(secs - 1, size_t(std::max(0.0, n.time) / secMs))][n.side & 1] += out.countOf(n);
    for (size_t s = 0; s < secs; ++s) out.sections.push_back({double(s) * secMs, !(per[s][0] > per[s][1]), false, false, 4, tempo, {}});
    out.rawNoteCount = out.notes.size();
    out.finalize(tempo);
    return true;
}

bool flpChartPath(const std::string& chartPath, std::string& file, int& pattern) {
    file = chartPath;
    pattern = -1;
    const size_t hash = chartPath.rfind('#');
    std::string base = hash == std::string::npos ? chartPath : chartPath.substr(0, hash);
    // "-": a project on standard input ("-#playlist": its whole song), as a
    // decompressor gives it - a project too big to unpack (issue #36's 467 GB one).
    auto isFlpName = [](const std::string& b) {
        return b == "-" || endsWithI(b, ".flp") || endsWithI(b, ".fsc") || endsWithI(b, ".mid") || endsWithI(b, ".midi");
    };
    if (!isFlpName(base)) return false;
    if (hash != std::string::npos) {
        const std::string num = chartPath.substr(hash + 1);
        if (equalsI(num, "playlist")) {  // the whole song: every clip of the playlist, every note
            file = base;
            pattern = kFlpWholeSong;
            return true;
        }
        if (num.empty() || !std::all_of(num.begin(), num.end(), [](char c) { return std::isdigit((unsigned char)c); })) {
            base = chartPath;  // a '#' in the file name itself
            if (!isFlpName(base)) return false;
        } else {
            pattern = std::atoi(num.c_str());
        }
    }
    file = base;
    return true;
}

}  // namespace gh
