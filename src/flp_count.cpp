// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

#include "flp_count.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <map>
#include <unordered_set>

#include "common.hpp"
#include "flp_import.hpp"
#include "i18n.hpp"
#include "sha256.hpp"

namespace gh {

namespace {

constexpr size_t kNoteBytes = 24;
constexpr uint16_t kPatternBase = 20480;  // a playlist record's bytes 4-5; an item past it is a pattern
constexpr uint16_t kMutedClip = 0x2000;   // a playlist record's flags (bytes 18-19): the clip is muted

uint16_t rd16(const unsigned char* p) { return uint16_t(p[0] | p[1] << 8); }
uint32_t rd32(const unsigned char* p) { return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24; }

std::filesystem::path toPath(const std::string& s) { return std::filesystem::path(std::u8string(s.begin(), s.end())); }

// The project, a piece at a time, jumping over what is not read.
class File {
public:
    explicit File(const std::string& path) : buf_(size_t(4) << 20) {
#ifdef _WIN32
        f_ = _wfopen(toPath(path).wstring().c_str(), L"rb");  // names in any alphabet
#else
        f_ = std::fopen(path.c_str(), "rb");
#endif
        std::error_code ec;
        const auto n = std::filesystem::file_size(toPath(path), ec);
        size_ = ec ? 0 : uint64_t(n);
    }
    ~File() {
        if (f_) std::fclose(f_);
    }
    File(const File&) = delete;
    File& operator=(const File&) = delete;
    bool ok() const { return f_ != nullptr; }
    uint64_t size() const { return size_; }
    uint64_t pos() const { return from_ + at_; }
    bool seek(uint64_t off) {
        if (off >= from_ && off <= from_ + len_) {  // still in the buffer
            at_ = size_t(off - from_);
            return true;
        }
        from_ = off;
        at_ = len_ = 0;
#ifdef _WIN32
        return _fseeki64(f_, (long long)off, SEEK_SET) == 0;
#else
        return fseeko(f_, off_t(off), SEEK_SET) == 0;
#endif
    }
    bool skip(uint64_t n) { return seek(pos() + n); }
    bool get(void* out, size_t n) {
        auto* o = static_cast<unsigned char*>(out);
        while (n) {
            if (at_ == len_ && !fill()) return false;
            const size_t k = std::min(n, len_ - at_);
            std::memcpy(o, buf_.data() + at_, k);
            at_ += k;
            o += k;
            n -= k;
        }
        return true;
    }
    int byte() {
        if (at_ == len_ && !fill()) return -1;
        return buf_[at_++];
    }

private:
    bool fill() {
        from_ += len_;
        at_ = 0;
        len_ = std::fread(buf_.data(), 1, buf_.size(), f_);
        return len_ > 0;
    }
    FILE* f_ = nullptr;
    std::vector<unsigned char> buf_;
    uint64_t from_ = 0, size_ = 0;  // the buffer holds the file from from_
    size_t at_ = 0, len_ = 0;
};

struct PatternAt {
    std::string name;
    uint64_t notes = 0;
    std::vector<std::pair<uint64_t, uint64_t>> blocks;  // its note events: where in the file, how many bytes
};

struct PlaylistAt {
    uint64_t off = 0, len = 0;
    int arrangement = 0;
};

struct Clip {
    uint32_t position, length, start;  // ticks: on the playlist, long, from where in the pattern
    uint16_t pattern;
    uint8_t muted;
};

// A window of a pattern some clips play, [lo, hi) in its ticks, and how many.
struct Window {
    uint64_t lo, hi, times;
};

void mergeWindows(std::vector<Window>& w) {
    std::sort(w.begin(), w.end(), [](const Window& a, const Window& b) { return a.lo != b.lo ? a.lo < b.lo : a.hi < b.hi; });
    size_t k = 0;
    for (size_t i = 0; i < w.size(); ++i) {
        if (k && w[k - 1].lo == w[i].lo && w[k - 1].hi == w[i].hi) w[k - 1].times += w[i].times;
        else w[k++] = w[i];
    }
    w.resize(k);
}

std::string bytesText(uint64_t n) {
    char buf[64];
    if (n >= (uint64_t(1) << 30)) std::snprintf(buf, sizeof buf, "%.2f GiB", double(n) / double(uint64_t(1) << 30));
    else if (n >= (uint64_t(1) << 20)) std::snprintf(buf, sizeof buf, "%.2f MiB", double(n) / double(uint64_t(1) << 20));
    else std::snprintf(buf, sizeof buf, "%.1f KiB", double(n) / 1024.0);
    return buf;
}

// A line of the report in the game's language (the command line's: English).
template <class... A>
std::string fmt(const char* english, A... a) {
    const char* f = i18n::trf(english);
    const int n = std::snprintf(nullptr, 0, f, a...);
    if (n <= 0) return {};
    std::string s(size_t(n), '\0');
    std::snprintf(s.data(), s.size() + 1, f, a...);
    return s;
}

std::string numbersText(const std::vector<int>& v) {
    std::string s;
    const size_t shown = std::min<size_t>(v.size(), 24);
    for (size_t i = 0; i < shown; ++i) s += (i ? ", " : "") + std::to_string(v[i]);
    if (v.size() > shown) s += fmt(" and %d more", int(v.size() - shown));
    return s;
}

}  // namespace

bool flpCountNotes(const std::string& path, FlpCountResult& out, std::string& err, const FlpCountOptions& opt,
                   const std::function<void(double)>& progress) {
    const auto t0 = std::chrono::steady_clock::now();
    out = FlpCountResult();
    out.skipMuted = opt.skipMuted;
    auto stopped = [&] { return opt.stop && opt.stop->load(std::memory_order_relaxed); };
    double lastProgress = -1;
    auto report = [&](double p) {
        if (progress && (p - lastProgress >= 0.005 || p >= 1.0)) {
            progress(std::min(1.0, p));
            lastProgress = p;
        }
    };
    File in(path);
    if (!in.ok()) {
        err = "cannot read the file";
        return false;
    }
    out.fileBytes = in.size();
    unsigned char head[8];
    if (!in.get(head, 8) || std::memcmp(head, "FLhd", 4) != 0) {
        err = "not an FL Studio project";
        return false;
    }
    const uint32_t headLen = rd32(head + 4);
    std::vector<unsigned char> hdr(headLen);
    if (headLen < 6 || !in.get(hdr.data(), headLen)) {
        err = "an FL Studio project cut short";
        return false;
    }
    out.ppq = std::max(1, int(rd16(hdr.data() + 4)));
    unsigned char dt[8];
    if (!in.get(dt, 8) || std::memcmp(dt, "FLdt", 4) != 0) {
        err = "an FL Studio project without data";
        return false;
    }
    // A project past 4 GiB says its data's length less a multiple of 4 GiB
    // (FL Studio keeps it in 32 bits): its data then runs to the file's end.
    const uint64_t dataStart = in.pos();
    const uint32_t dataLen32 = rd32(dt + 4);
    uint64_t dataEnd = dataStart + dataLen32;
    if (out.fileBytes > dataEnd && ((out.fileBytes - dataStart) & 0xFFFFFFFFull) == dataLen32) dataEnd = out.fileBytes;

    // The first reading: where each pattern's notes are, the playlists, the
    // arrangement FL Studio has open, the names and the time signature.
    std::map<int, PatternAt> pats;
    std::vector<PlaylistAt> lists;
    int pattern = 0, arrangement = 0, current = -1, stepsPerBeat = 4, beatsPerBar = 4;
    std::vector<unsigned char> data;
    bool cut = false;
    while (in.pos() < dataEnd) {
        if (stopped()) {
            err = "stopped";
            return false;
        }
        const int id = in.byte();
        if (id < 0) {
            cut = true;
            break;
        }
        uint32_t value = 0;
        bool isData = false;
        uint64_t len = 0;
        if (id == 0xAC) {  // FL Studio 25+: a dword, then a string a byte long
            unsigned char b5[5];
            if (!in.get(b5, 5)) { cut = true; break; }
            value = rd32(b5);
            len = b5[4];
            isData = true;
        } else if (id < 64) {
            const int v = in.byte();
            if (v < 0) { cut = true; break; }
            value = uint32_t(v);
        } else if (id < 128) {
            unsigned char b2[2];
            if (!in.get(b2, 2)) { cut = true; break; }
            value = rd16(b2);
        } else if (id < 192) {
            unsigned char b4[4];
            if (!in.get(b4, 4)) { cut = true; break; }
            value = rd32(b4);
        } else {
            int shift = 0;
            for (;;) {
                const int c = in.byte();
                if (c < 0) { cut = true; break; }
                len |= uint64_t(c & 0x7F) << shift;
                shift += 7;
                if (!(c & 0x80) || shift > 56) break;
            }
            if (cut) break;
            isData = true;
        }
        if (isData) {
            const uint64_t at = in.pos();
            if (len > dataEnd - std::min(dataEnd, at)) { cut = true; break; }  // runs past the data
            if (id == 0xE0) {  // a pattern's notes, 24 bytes each: noted, read later
                PatternAt& p = pats[pattern];
                p.notes += len / kNoteBytes;
                p.blocks.push_back({at, len});
            } else if (id == 0xE9) {  // an arrangement's playlist
                lists.push_back({at, len, arrangement});
            } else if ((id == 0xC7 || id == 0xC1) && len <= 4096) {  // FL Studio's version, a pattern's name
                data.resize(size_t(len));
                if (len && !in.get(data.data(), size_t(len))) { cut = true; break; }
                (id == 0xC7 ? out.version : pats[pattern].name) = flpText(data.data(), data.size());
                continue;
            }
            if (!in.skip(len)) { cut = true; break; }
            if (out.fileBytes) report(0.05 * double(in.pos()) / double(out.fileBytes));
            continue;
        }
        switch (id) {
            case 0x41: pattern = int(value); break;      // the pattern the next events belong to
            case 0x63: arrangement = int(value); break;  // an arrangement starts (FL Studio 20+)
            case 0x64: current = int(value); break;      // the arrangement FL Studio has open
            case 0x11: if (value >= 1 && value <= 64) beatsPerBar = int(value); break;   // time signature: beats per bar
            case 0x12: if (value >= 1 && value <= 64) stepsPerBeat = int(value); break;  // and steps per beat
            case 0x9C: if (value >= 10000 && value <= 999000000) out.bpm = value / 1000.0; break;  // tempo x 1000
            case 0x42: if (out.bpm <= 0 && value >= 10 && value <= 999) out.bpm = value; break;    // old versions' whole tempo
            default: break;
        }
    }
    if (cut) {
        err = "an FL Studio project cut short";
        return false;
    }
    for (const auto& [n, p] : pats) out.noteRecords += p.notes;
    // A beat is ppq * stepsPerBeat / 4 ticks (as the whole-song conversion reads it), a bar beatsPerBar of them.
    const uint64_t bar = std::max<uint64_t>(1, uint64_t(std::llround(double(out.ppq) * stepsPerBeat / 4.0 * beatsPerBar)));

    // The playlist counted: the open arrangement's, else the first. One with
    // no clips at all is no playlist (each pattern once, as SNIFF reads it).
    out.arrangements = int(lists.size());
    const PlaylistAt* list = nullptr;
    for (const PlaylistAt& l : lists)
        if (l.arrangement == current) list = &l;
    if (!list && !lists.empty()) list = &lists.front();
    out.arrangement = list ? int(list - lists.data()) : 0;
    std::vector<Clip> clips;
    if (list && list->len) {
        // Its records: 88 bytes from FL Studio 21, 60 in 20, 32 before (and,
        // for versions to come, any size up to 256 whose records all start so).
        const size_t headBytes = size_t(std::min<uint64_t>(list->len, 256 * 1024));
        data.resize(headBytes);
        if (!in.seek(list->off) || !in.get(data.data(), headBytes)) {
            err = "an FL Studio project cut short";
            return false;
        }
        std::vector<size_t> sizes = {88, 60, 32};
        for (size_t s = 36; s <= 256; s += 4)
            if (s != 60 && s != 88) sizes.push_back(s);
        size_t rec = 0;
        for (size_t s : sizes) {
            if (list->len % s || headBytes < s) continue;
            bool all = true;
            for (size_t k = 0; k + s <= headBytes && all; k += s) all = rd16(data.data() + k + 4) == kPatternBase;
            if (all) {
                rec = s;
                break;
            }
        }
        if (!rec) {
            err = "the playlist's clips are of a size this version does not know";
            return false;
        }
        out.playlist = true;
        out.clipRecord = rec;
        clips.reserve(size_t(std::min<uint64_t>(list->len / rec, uint64_t(1) << 31)));
        std::vector<unsigned char> chunk(rec * 65536);
        uint64_t left = list->len;
        if (!in.seek(list->off)) {
            err = "an FL Studio project cut short";
            return false;
        }
        while (left) {
            if (stopped()) {
                err = "stopped";
                return false;
            }
            const size_t n = size_t(std::min<uint64_t>(left, chunk.size()));
            if (!in.get(chunk.data(), n)) {
                err = "an FL Studio project cut short";
                return false;
            }
            left -= n;
            for (size_t k = 0; k + rec <= n; k += rec) {
                const unsigned char* r = chunk.data() + k;
                const uint16_t item = rd16(r + 6);
                if (item <= kPatternBase) {  // an audio or automation clip
                    ++out.otherClips;
                    continue;
                }
                // Where it starts in its pattern: notes sit on whole ticks, so
                // a window from x takes the notes from ceil(x) - exact for the
                // fractions of FL Studio before 20.
                const double from = std::ceil(flpClipOffset(r + 24));
                clips.push_back({rd32(r), rd32(r + 8), uint32_t(std::min(from, 4294967295.0)), uint16_t(item - kPatternBase),
                                 uint8_t((rd16(r + 18) & kMutedClip) ? 1 : 0)});
            }
            report(0.05 + 0.05 * (1.0 - double(left) / double(list->len)));
        }
        // By pattern, then by place - the longer first where two start together.
        std::sort(clips.begin(), clips.end(), [](const Clip& a, const Clip& b) {
            if (a.pattern != b.pattern) return a.pattern < b.pattern;
            if (a.position != b.position) return a.position < b.position;
            return a.length > b.length;
        });
    }

    // The patterns to count: with notes, or with clips.
    std::vector<int> numbers;
    for (const auto& [n, p] : pats)
        if (p.notes) numbers.push_back(n);
    for (size_t i = 0; i < clips.size(); ++i)
        if (i == 0 || clips[i].pattern != clips[i - 1].pattern) numbers.push_back(clips[i].pattern);
    std::sort(numbers.begin(), numbers.end());
    numbers.erase(std::unique(numbers.begin(), numbers.end()), numbers.end());

    // The notes to read (the played patterns'), for the progress.
    uint64_t toRead = 0, read = 0;
    {
        size_t c = 0;
        for (int n : numbers) {
            while (c < clips.size() && clips[c].pattern < n) ++c;
            const bool played = !out.playlist || (c < clips.size() && clips[c].pattern == n);
            const auto it = pats.find(n);
            if (played && it != pats.end())
                for (const auto& b : it->second.blocks) toRead += b.second / kNoteBytes * kNoteBytes;
        }
    }

    // The second reading: each pattern's notes past the windows its clips play.
    constexpr size_t kChunkNotes = size_t(1) << 18;
    std::vector<unsigned char> chunk(kChunkNotes * kNoteBytes);
    std::vector<Window> fl, whole;
    std::vector<uint64_t> bounds, cnt, ucnt;
    std::unordered_set<uint64_t> seen;
    uint64_t endTick = 0, songTicks = 0;  // the end of the last clip that plays; with no playlist, the patterns one after another
    size_t c = 0;
    for (int n : numbers) {
        FlpPatternCount pc;
        pc.number = n;
        const auto it = pats.find(n);
        if (it != pats.end()) {
            pc.name = it->second.name;
            pc.notes = it->second.notes;
        }
        while (c < clips.size() && clips[c].pattern < n) ++c;
        const size_t a = c;
        while (c < clips.size() && clips[c].pattern == n) ++c;
        fl.clear();
        whole.clear();
        uint64_t audible = 0;
        if (!out.playlist) {
            fl.push_back({0, uint64_t(1) << 32, 1});  // the whole pattern, once
            whole = fl;
        } else {
            int64_t prev = -1;  // where the clips of it so far end
            for (size_t i = a; i < c; ++i) {
                const Clip& k = clips[i];
                ++pc.clips;
                if (k.length) whole.push_back({k.start, uint64_t(k.start) + k.length, 1});
                if (k.muted) {
                    ++pc.muted;
                    if (opt.skipMuted) continue;
                }
                const int64_t from = int64_t(k.position), to = from + int64_t(k.length), eff = std::max(from, prev);
                if (to > eff) {
                    if (eff > from) ++pc.cut;
                    fl.push_back({uint64_t(k.start) + uint64_t(eff - from), uint64_t(k.start) + k.length, 1});
                    ++audible;
                    endTick = std::max(endTick, uint64_t(to));
                } else {
                    ++pc.silent;
                }
                prev = std::max(prev, to);
            }
            mergeWindows(fl);
            mergeWindows(whole);
        }
        // Not played at all: its notes are not read.
        if (!fl.empty() || !whole.empty()) {
            bounds.clear();
            for (const Window& w : fl) bounds.push_back(w.lo), bounds.push_back(w.hi);
            for (const Window& w : whole) bounds.push_back(w.lo), bounds.push_back(w.hi);
            std::sort(bounds.begin(), bounds.end());
            bounds.erase(std::unique(bounds.begin(), bounds.end()), bounds.end());
            cnt.assign(bounds.size() + 1, 0);
            ucnt.assign(bounds.size() + 1, 0);
            size_t hint = 0;  // notes come mostly in order: the last bucket first
            auto bucket = [&](uint64_t p) {
                if (hint > 0 && bounds[hint - 1] > p) hint = size_t(std::upper_bound(bounds.begin(), bounds.begin() + long(hint), p) - bounds.begin());
                else if (hint < bounds.size() && bounds[hint] <= p) hint = size_t(std::upper_bound(bounds.begin() + long(hint), bounds.end(), p) - bounds.begin());
                return hint;
            };
            // Stacked copies: the notes at one tick with the same channel, key and length.
            uint64_t groupAt = UINT64_MAX, first = 0, last = 0, maxEnd = 0;
            bool many = false;
            if (it != pats.end()) {
                for (const auto& [off, bytes] : it->second.blocks) {
                    uint64_t left = bytes / kNoteBytes;
                    if (!in.seek(off)) {
                        err = "an FL Studio project cut short";
                        return false;
                    }
                    while (left) {
                        if (stopped()) {
                            err = "stopped";
                            return false;
                        }
                        const size_t k = size_t(std::min<uint64_t>(left, kChunkNotes));
                        if (!in.get(chunk.data(), k * kNoteBytes)) {
                            err = "an FL Studio project cut short";
                            return false;
                        }
                        left -= k;
                        for (size_t j = 0; j < k; ++j) {
                            const unsigned char* r = chunk.data() + j * kNoteBytes;
                            const uint64_t at = rd32(r), length = rd32(r + 8);
                            maxEnd = std::max(maxEnd, at + length);
                            const size_t h = bucket(at);
                            ++cnt[h];
                            const uint64_t id = uint64_t(rd16(r + 6)) << 48 | uint64_t(rd16(r + 12)) << 32 | length;
                            if (at != groupAt) {
                                groupAt = at;
                                first = last = id;
                                if (many) {  // a set grown by a big chord is let go, not swept every tick
                                    if (seen.bucket_count() > 4096) seen = std::unordered_set<uint64_t>();
                                    else seen.clear();
                                    many = false;
                                }
                                ++ucnt[h];
                                ++pc.unique;
                            } else if (id != last && id != first) {
                                if (!many) {
                                    seen.insert(first);
                                    many = true;
                                }
                                if (seen.insert(id).second) {
                                    ++ucnt[h];
                                    ++pc.unique;
                                }
                                last = id;
                            }
                        }
                        read += uint64_t(k) * kNoteBytes;
                        if (toRead) report(0.1 + 0.9 * double(read) / double(toRead));
                    }
                }
            }
            if (seen.bucket_count() > 4096) seen = std::unordered_set<uint64_t>();
            else seen.clear();
            // F(x): the notes before tick x, at each bound.
            for (size_t i = 1; i < cnt.size(); ++i) cnt[i] += cnt[i - 1], ucnt[i] += ucnt[i - 1];
            auto before = [&](const std::vector<uint64_t>& f, uint64_t x) {
                return f[size_t(std::lower_bound(bounds.begin(), bounds.end(), x) - bounds.begin())];
            };
            const uint64_t extent = maxEnd ? (maxEnd + bar - 1) / bar * bar : 0;  // the pattern, to its last bar
            for (const Window& w : fl) {
                pc.played.addTimes(Count(before(cnt, w.hi) - before(cnt, w.lo)), w.times);
                pc.uniquePlayed.addTimes(Count(before(ucnt, w.hi) - before(ucnt, w.lo)), w.times);
                if (out.playlist && extent && w.hi > extent) pc.longer += w.times;
            }
            for (const Window& w : whole) pc.everyClip.addTimes(Count(before(cnt, w.hi) - before(cnt, w.lo)), w.times);
            if (!out.playlist) songTicks += extent;
        }
        if (out.playlist && pc.notes && !audible) out.unused.push_back(n);
        if (!pc.notes && audible) out.emptyPlayed.push_back(n);
        out.clips += pc.clips;
        out.muted += pc.muted;
        out.silent += pc.silent;
        out.cut += pc.cut;
        out.longer += pc.longer;
        out.played += pc.played;
        out.uniquePlayed += pc.uniquePlayed;
        out.everyClip += pc.everyClip;
        out.timesClips.addTimes(Count(pc.notes), out.playlist ? pc.clips : 1);
        out.patterns.push_back(std::move(pc));
    }
    const uint64_t ticks = out.playlist ? endTick : songTicks;
    out.bars = (ticks + bar - 1) / bar;
    out.ticks = ticks;
    out.barTicks = bar;
    out.beatsPerBar = beatsPerBar;
    if (opt.sha256 && !sha256File(path, out.sha256, &err)) return false;
    report(1.0);
    out.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    return true;
}

const char* flpOrderName(FlpOrder o) {
    static const char* names[] = {"pattern number",          "pattern name A-Z",       "notes low to high",
                                  "notes high to low",       "clips low to high",      "clips high to low",
                                  "notes x clips low to high", "notes x clips high to low", "notes played low to high",
                                  "notes played high to low"};
    const int i = int(o);
    return i >= 0 && i < int(FlpOrder::kCount) ? names[i] : names[0];
}

void flpSortPatterns(std::vector<FlpPatternCount>& v, FlpOrder o) {
    auto lower = [](std::string s) {
        for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
        return s;
    };
    auto times = [](const FlpPatternCount& p) {
        Count c;
        c.addTimes(Count(p.notes), p.clips);
        return c;
    };
    // Ties keep the pattern numbers' order.
    std::stable_sort(v.begin(), v.end(), [&](const FlpPatternCount& a, const FlpPatternCount& b) {
        switch (o) {
            case FlpOrder::Name: {
                const std::string x = lower(a.name), y = lower(b.name);
                if (x.empty() != y.empty()) return y.empty();  // the named ones first
                return x < y;
            }
            case FlpOrder::NotesUp: return a.notes < b.notes;
            case FlpOrder::NotesDown: return b.notes < a.notes;
            case FlpOrder::ClipsUp: return a.clips < b.clips;
            case FlpOrder::ClipsDown: return b.clips < a.clips;
            case FlpOrder::TimesUp: return times(a) < times(b);
            case FlpOrder::TimesDown: return times(b) < times(a);
            case FlpOrder::PlayedUp: return a.played < b.played;
            case FlpOrder::PlayedDown: return b.played < a.played;
            default: return a.number < b.number;
        }
    });
}

std::vector<std::string> flpCountReport(const FlpCountResult& r, const std::string& fileName, bool perPattern, FlpOrder order) {
    std::vector<std::string> v;
    auto num = [](const Count& c) { return c.shown(80, ','); };
    auto n64 = [](uint64_t x) { return Count(x).grouped(','); };
    uint64_t withNotes = 0;
    for (const FlpPatternCount& p : r.patterns) withNotes += p.notes ? 1 : 0;
    const std::string size = bytesText(r.fileBytes);
    v.push_back(r.version.empty() ? fmt("%s: FL Studio project, %s, PPQ %d", fileName.c_str(), size.c_str(), r.ppq)
                                  : fmt("%s: FL Studio %s project, %s, PPQ %d", fileName.c_str(), r.version.c_str(), size.c_str(), r.ppq));
    v.push_back(fmt("Notes in the patterns: %s (%s patterns with notes)", n64(r.noteRecords).c_str(), n64(withNotes).c_str()));
    if (r.playlist) {
        std::string pl = fmt("Playlist: %s pattern clips", n64(r.clips).c_str());
        if (r.otherClips) pl += fmt(" (and %s audio and automation clips)", n64(r.otherClips).c_str());
        if (r.arrangements > 1) pl += fmt(", arrangement %d of %d (the one FL Studio has open)", r.arrangement + 1, r.arrangements);
        v.push_back(pl);
        if (r.muted)
            v.push_back(fmt(r.skipMuted ? "Muted clips: %s (left out, as FL Studio leaves them)" : "Muted clips: %s (counted as if they played)",
                            n64(r.muted).c_str()));
        if (r.silent || r.cut)
            v.push_back(fmt("Clips under an earlier clip of their pattern: %s play nothing, %s play only past it (a pattern plays once at a time)",
                            n64(r.silent).c_str(), n64(r.cut).c_str()));
        if (r.longer) v.push_back(fmt("Clips reaching past their pattern's last bar: %s (counted to the pattern's end)", n64(r.longer).c_str()));
        v.push_back(fmt("Notes FL Studio plays: %s", num(r.played).c_str()));
    } else {
        v.push_back(std::string(i18n::tr("No playlist: each pattern counted once, one after another")));
        v.push_back(fmt("Notes: %s", num(r.played).c_str()));
    }
    const Count copies = r.played - r.uniquePlayed;
    std::string unique = fmt("Unique notes: %s", num(r.uniquePlayed).c_str());
    if (!copies.isZero()) unique += fmt(" (%s stacked copies - the same channel, key and length at one tick - left out)", num(copies).c_str());
    v.push_back(unique);
    if (r.playlist && r.everyClip != r.played)
        v.push_back(fmt("Every clip counted whole, muted and stacked ones too (as SNIFF's whole-song conversion reads the playlist): %s",
                        num(r.everyClip).c_str()));
    if (r.playlist && r.timesClips != r.everyClip)
        v.push_back(fmt("Each pattern's notes times its clips (trims left out): %s", num(r.timesClips).c_str()));
    {
        const double beats = double(r.ticks) / std::max(1.0, double(r.barTicks)) * double(r.beatsPerBar);
        std::string len = fmt(r.bars == 1 ? "Length: %s bar" : "Length: %s bars", n64(r.bars).c_str());
        if (r.ticks) len += fmt(" (%.2f beats, %s ticks)", beats, n64(r.ticks).c_str());
        v.push_back(len);
    }
    if (r.bpm > 0) v.push_back(fmt("Tempo: %.6g BPM", r.bpm));
    if (!r.unused.empty()) v.push_back(fmt("Patterns with notes that never play: %s", numbersText(r.unused).c_str()));
    if (!r.emptyPlayed.empty()) v.push_back(fmt("Patterns played with no notes: %s", numbersText(r.emptyPlayed).c_str()));
    if (!r.sha256.empty()) v.push_back("SHA-256: " + r.sha256);
    v.push_back(fmt("Counted in %.2f s", r.seconds));
    std::vector<FlpPatternCount> sorted;
    if (perPattern && order != FlpOrder::Number) {
        sorted = r.patterns;
        flpSortPatterns(sorted, order);
    }
    if (perPattern)
        for (const FlpPatternCount& p : order != FlpOrder::Number ? sorted : r.patterns) {
            std::string l = fmt("Pattern %d", p.number);
            if (!p.name.empty()) l += " \"" + p.name + "\"";
            l += fmt(": %s notes", n64(p.notes).c_str());
            if (p.unique && p.unique != p.notes) l += fmt(" (%s unique)", n64(p.unique).c_str());
            if (r.playlist) {
                l += fmt(p.clips == 1 ? ", %s clip" : ", %s clips", n64(p.clips).c_str());
                if (p.muted) l += fmt(", %s muted", n64(p.muted).c_str());
                if (p.silent) l += fmt(", %s silent", n64(p.silent).c_str());
                if (p.cut) l += fmt(", %s cut", n64(p.cut).c_str());
            }
            if (r.playlist && p.clips > 1 && p.notes) {
                Count t;
                t.addTimes(Count(p.notes), p.clips);
                l += fmt(" (x clips: %s)", num(t).c_str());
            }
            l += fmt(" - plays %s", num(p.played).c_str());
            if (p.uniquePlayed != p.played) l += fmt(" (%s unique)", num(p.uniquePlayed).c_str());
            v.push_back(l);
        }
    return v;
}

}  // namespace gh
