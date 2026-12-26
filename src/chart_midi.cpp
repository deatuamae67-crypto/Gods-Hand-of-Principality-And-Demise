// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

#include "chart_midi.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <iterator>
#include <queue>
#include <vector>

#include "common.hpp"
#include "count.hpp"
#include "ghx_chart.hpp"

namespace gh {

namespace {

std::atomic<int> g_ppq{kMidiPpqDefault};

constexpr uint64_t kTrackCut = 0xF0000000ull;     // a new track before a track's 32-bit length runs out
constexpr uint64_t kMaxDelta = 0x0FFFFFFFull;     // a delta time is at most four bytes
constexpr uint64_t kReportEvery = uint64_t(1) << 22;

bool seekTo(std::FILE* f, uint64_t at) {
#ifdef _WIN32
    return _fseeki64(f, (long long)at, SEEK_SET) == 0;
#else
    return fseeko(f, off_t(at), SEEK_SET) == 0;
#endif
}

// The file, written as it goes; the lengths written first are filled in after.
struct Out {
    std::FILE* f = nullptr;
    bool ok = true;
    uint64_t pos = 0;
    std::string buf;
    void flush() {
        if (ok && !buf.empty()) ok = std::fwrite(buf.data(), 1, buf.size(), f) == buf.size();
        buf.clear();
    }
    void put(const void* p, size_t n) {
        buf.append(static_cast<const char*>(p), n);
        pos += n;
        if (buf.size() >= (size_t(1) << 20)) flush();
    }
    void byte(uint8_t b) {
        buf.push_back(char(b));
        ++pos;
        if (buf.size() >= (size_t(1) << 20)) flush();
    }
    void be(uint64_t v, int bytes) {
        for (int i = bytes - 1; i >= 0; --i) byte(uint8_t(v >> (8 * i)));
    }
    // Writes `v` (`bytes` long, big-endian) where the file was at `at`.
    void patch(uint64_t at, uint64_t v, int bytes) {
        flush();
        if (!ok) return;
        unsigned char b[8];
        for (int i = 0; i < bytes; ++i) b[i] = uint8_t(v >> (8 * (bytes - 1 - i)));
        ok = seekTo(f, at) && std::fwrite(b, 1, size_t(bytes), f) == size_t(bytes) && seekTo(f, pos);
    }
};

// A track: events by absolute tick (never going back), running status kept.
class Track {
public:
    Track(Out& o, const std::string& name) : o_(&o) {
        o_->put("MTrk", 4);
        lenAt_ = o_->pos;
        o_->be(0, 4);
        start_ = o_->pos;
        if (!name.empty()) meta(0, 0x03, name);
    }
    uint64_t bytes() const { return o_->pos - start_; }
    void meta(uint64_t tick, uint8_t type, const std::string& data) {
        delta(tick);
        o_->byte(0xFF);
        o_->byte(type);
        vlq(data.size());
        o_->put(data.data(), data.size());
        status_ = 0;  // a meta event ends running status
    }
    // A note-on (velocity > 0) or note-off (a note-on at velocity 0: the
    // running status goes on).
    void note(uint64_t tick, uint8_t channel, uint8_t pitch, uint8_t velocity) {
        delta(tick);
        const uint8_t st = uint8_t(0x90 | (channel & 0x0F));
        if (st != status_) {
            o_->byte(st);
            status_ = st;
        }
        o_->byte(pitch & 0x7F);
        o_->byte(velocity & 0x7F);
    }
    void end() {
        meta(last_, 0x2F, std::string());
        o_->patch(lenAt_, bytes(), 4);
    }

private:
    void vlq(uint64_t v) {
        unsigned char b[10];
        int n = 0;
        b[n++] = uint8_t(v & 0x7F);
        while (v >>= 7) b[n++] = uint8_t(0x80 | (v & 0x7F));
        while (n) o_->byte(b[--n]);
    }
    void delta(uint64_t tick) {
        uint64_t d = tick > last_ ? tick - last_ : 0;
        while (d > kMaxDelta) {  // a gap past four bytes of delta: an empty text event in between
            vlq(kMaxDelta);
            o_->byte(0xFF);
            o_->byte(0x01);
            o_->byte(0x00);
            status_ = 0;
            d -= kMaxDelta;
        }
        vlq(d);
        last_ = std::max(last_, tick);
    }

    Out* o_;
    uint64_t lenAt_ = 0, start_ = 0, last_ = 0;
    uint8_t status_ = 0;
};

// Notes waiting for their note-off: by tick, then in the order they began
// (a reader pairing a key's note-offs in order gives each its length).
struct Off {
    uint64_t tick, seq, count;
    uint8_t channel, pitch;
};
struct LaterOff {
    bool operator()(const Off& a, const Off& b) const { return a.tick != b.tick ? a.tick > b.tick : a.seq > b.seq; }
};

struct Writer {
    const Chart& c;
    int ppq;
    Out& o;
    std::string& err;
    uint64_t written = 0, reported = 0, tracks = 0;
    bool stopped = false;

    uint64_t tickAt(double ms) const {
        const double b = c.beatAt(ms) * double(ppq);
        return b > 0 ? uint64_t(std::llround(b)) : 0;
    }

    bool counted(uint64_t n) {
        written += n;
        if (written - reported >= kReportEvery) {
            if (!ghxProgressWritten(written - reported)) stopped = true;
            reported = written;
        }
        return !stopped;
    }

    // One side's notes (or the section marks) in tracks of their own name.
    // A track is cut before its 32-bit length could run out (the notes
    // sounding then let go in it), the rest going on in the next one: a
    // stack of billions of notes too, as many tracks as it takes.
    template <class Each>
    bool notesTracks(const std::string& name, Each&& each) {
        std::priority_queue<Off, std::vector<Off>, LaterOff> offs;
        uint64_t seq = 0, sounding = 0;  // sounding: the note-offs still to write in this track
        int part = 1;
        auto open = [&]() { return Track(o, part == 1 ? name : name + " (" + std::to_string(part) + ")"); };
        Track t = open();
        ++tracks;
        auto flushOffs = [&](uint64_t upTo) {
            while (!offs.empty() && offs.top().tick <= upTo) {
                const Off f = offs.top();
                offs.pop();
                for (uint64_t k = 0; k < f.count; ++k) t.note(f.tick, f.channel, f.pitch, 0);
                sounding -= f.count;
            }
        };
        // What the track will hold once the notes sounding let go (a
        // note-off at most 7 bytes: its delta, status and data).
        auto projected = [&] { return t.bytes() + sounding * 8; };
        // copies: the MIDI notes at that tick, that key; mark: a SNIFF mark, not a note of the chart.
        const bool ok = each([&](uint64_t tick, uint8_t channel, uint8_t pitch, uint8_t velocity, uint64_t length, uint64_t copies,
                                 bool mark) {
            flushOffs(tick);
            uint64_t left = copies;
            while (left) {
                const uint64_t used = projected();
                const uint64_t room = used < kTrackCut ? std::max<uint64_t>(1, (kTrackCut - used) / 16) : 1;
                const uint64_t n = std::min(left, room);
                for (uint64_t k = 0; k < n; ++k) t.note(tick, channel, pitch, velocity);
                offs.push({tick + std::max<uint64_t>(1, length), seq++, n, channel, pitch});
                sounding += n;
                left -= n;
                if ((!mark && !counted(n)) || !o.ok) return false;
                if (projected() >= kTrackCut) {  // on in a new track
                    flushOffs(~0ull);
                    t.end();
                    ++part;
                    t = open();
                    ++tracks;
                }
            }
            return true;
        });
        flushOffs(~0ull);
        t.end();
        return ok && o.ok && !stopped;
    }
};

}  // namespace

void setMidiPpq(int ppq) { g_ppq.store(std::clamp(ppq, kMidiPpqMin, kMidiPpqMax)); }
int midiPpq() { return g_ppq.load(); }

int midiPpqStep(int ppq, int dir, int by) {
    if (by > 0) return std::clamp(ppq + (dir < 0 ? -by : by), kMidiPpqMin, kMidiPpqMax);
    static constexpr int kUsual[] = {96, 120, 192, 240, 384, 480, 768, 960, 1920, 3840, 7680, 15360, 15630};
    if (dir > 0) {
        for (int v : kUsual)
            if (v > ppq) return v;
        return kMidiPpqMax;
    }
    for (int i = int(std::size(kUsual)) - 1; i >= 0; --i)
        if (kUsual[i] < ppq) return kUsual[i];
    return kMidiPpqMin;
}

bool writeChartMidi(const std::string& path, const Chart& c, int ppqIn, std::string& err, MidiWriteStats* st) {
    const int ppq = std::clamp(ppqIn, kMidiPpqMin, kMidiPpqMax);
    const Count total = c.playerNotes + c.opponentNotes;
    if (!total.fits64()) {
        err = "a MIDI file of " + total.grouped() + " notes would not fit on any disk (each note is a MIDI note of its own)";
        return false;
    }
    // About 6 bytes a note (its note-on and note-off): refused before it
    // starts when the disk has no room for it.
    {
        namespace fs = std::filesystem;
        std::error_code ec;
        fs::path dir = fs::path(std::u8string(path.begin(), path.end())).parent_path();
        if (dir.empty()) dir = ".";
        const fs::space_info sp = fs::space(dir, ec);
        const double need = double(total.sat64()) * 6.0 + double(c.notes.size()) * 4.0 + 65536.0;
        if (!ec && need > double(sp.available)) {
            err = "the MIDI file would take about " + Count(uint64_t(need)).grouped() + " bytes and the disk has " +
                  Count(uint64_t(sp.available)).grouped() + " free";
            return false;
        }
    }
    const std::string tmp = path + ".part";
    Out o;
    o.f = std::fopen(tmp.c_str(), "wb");
    if (!o.f) {
        err = "cannot write " + path;
        return false;
    }
    // The header: format 1, its tracks counted at the end, ticks a quarter note.
    o.put("MThd", 4);
    o.be(6, 4);
    o.be(1, 2);
    const uint64_t tracksAt = o.pos;
    o.be(0, 2);
    o.be(uint64_t(ppq), 2);

    Writer w{c, ppq, o, err};
    ghxProgressStart(total.sat64());

    // The tempo map: every tempo change of the chart, 4/4.
    {
        Track t(o, c.title.empty() ? std::string("Chart") : c.title);
        ++w.tracks;
        t.meta(0, 0x58, std::string("\x04\x02\x18\x08", 4));
        std::vector<TempoPoint> tempo = c.tempo;
        if (tempo.empty() && c.sectionTimeline) {  // a native chart's tempo, section by section
            double last = 0;
            for (uint64_t i = 0, n = c.sectionCount(); i < n; ++i) {
                const SectionInfo s = c.sectionInfo(i);
                const TempoPoint p = c.sectionTimeline->tempoAt(s.timeMs);
                if (p.bpm > 0 && p.bpm != last) {
                    tempo.push_back(p);
                    last = p.bpm;
                }
            }
        }
        if (tempo.empty()) tempo.push_back(TempoPoint{0, 120, 0});
        uint64_t lastTick = 0;
        for (const TempoPoint& p : tempo) {
            if (!(p.bpm > 0)) continue;
            const double us = std::clamp(std::round(60000000.0 / p.bpm), 1.0, 16777215.0);
            const uint32_t v = uint32_t(us);
            const uint64_t tick = std::max<uint64_t>(lastTick, p.beat > 0 ? uint64_t(std::llround(p.beat * ppq)) : 0);
            t.meta(tick, 0x51, std::string{char(v >> 16), char(v >> 8), char(v)});
            lastTick = tick;
        }
        t.end();
    }

    const int pk = c.keysOf(1), opk = c.keysOf(0);
    const bool sniff = pk <= 4 && opk <= 4;
    const uint64_t step = uint64_t(std::max(1, (ppq + 3) / 4));  // a step: a quarter of a beat (never under it)
    bool ok = o.ok;
    for (int side : {1, 0}) {  // the player first (SNIFF's first instrument), then the opponent
        if (!ok) break;
        if ((side == 1 ? c.playerNotes : c.opponentNotes).isZero()) continue;
        // Holds on MIDI channels 2 to 16, one free at the hold's start: a
        // hold under another on its key keeps its own length.
        std::vector<std::array<uint64_t, 15>> holdEnds(128);
        for (auto& h : holdEnds) h.fill(0);
        ok = w.notesTracks(side == 1 ? "Player" : "Opponent", [&](auto&& add) {
            for (const Note& n : c.notes) {
                if (n.side != side) continue;
                const uint64_t tick = w.tickAt(n.time);
                const bool hold = n.length > 0;
                uint64_t len = step;
                if (hold) {
                    const uint64_t end = w.tickAt(n.time + double(n.length));
                    len = (end > tick ? end - tick : 0) + step;
                }
                // SNIFF's keys (C3 + lane the player's, C4 + lane the opponent's), else C4 + lane.
                const int v = sniff ? (side == 1 ? 48 : 60) + int(n.lane) : (std::max(pk, opk) <= 68 ? 60 : 0) + int(n.lane);
                const uint8_t pitch = uint8_t(v % 128);
                uint8_t ch = 0;
                if (v >= 128) {
                    ch = uint8_t(std::min(15, v / 128));  // past 128 keys: the next channels
                } else if (hold) {
                    auto& ends = holdEnds[pitch];
                    size_t k = 0;
                    for (size_t j = 1; j < ends.size(); ++j)
                        if (ends[k] > tick && ends[j] < ends[k]) k = j;
                    ch = uint8_t(1 + k);
                    ends[k] = tick + len;
                }
                const uint64_t copies = c.countOf(n).sat64();
                if (!add(tick, ch, pitch, uint8_t(hold ? 50 : 100), len, copies, false)) return false;
            }
            return true;
        });
    }
    // SNIFF's marks, at each section's start: F3 the player's camera, F#3
    // the opponent's, A3 its alt animation.
    if (ok && sniff && c.hasSections()) {
        ok = w.notesTracks("Sections (SNIFF marks)", [&](auto&& add) {
            for (uint64_t i = 0, n = c.sectionCount(); i < n; ++i) {
                const SectionInfo s = c.sectionInfo(i);
                const uint64_t tick = w.tickAt(s.timeMs);
                if (!add(tick, 0, uint8_t(s.mustHit ? 53 : 54), 100, step, 1, true)) return false;
                if (s.alt && !add(tick, 0, 57, 100, step, 1, true)) return false;
            }
            return true;
        });
    }
    if (ok) ghxProgressWritten(w.written - w.reported);
    if (ok && w.tracks > 0xFFFF) {
        ok = false;
        err = "a MIDI file holds at most 65,535 tracks";
    }
    if (ok) o.patch(tracksAt, w.tracks, 2);
    o.flush();
    ok = ok && o.ok;
    ok = std::fclose(o.f) == 0 && ok;
    if (ok) {
        std::remove(path.c_str());
        ok = std::rename(tmp.c_str(), path.c_str()) == 0;
    }
    if (!ok) {
        std::remove(tmp.c_str());
        if (w.stopped) err = kGhxStopped;
        if (err.empty()) err = "cannot write " + path;
        return false;
    }
    if (st) {
        st->notes = w.written;
        st->tracks = w.tracks;
        st->sniffKeys = sniff;
    }
    return true;
}

}  // namespace gh
