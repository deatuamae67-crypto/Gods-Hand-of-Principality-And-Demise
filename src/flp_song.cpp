// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

#include "flp_song.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <map>
#include <unordered_map>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

#include "common.hpp"
#include "flp_import.hpp"

namespace gh {

namespace {

constexpr size_t kNoteBytes = 24;

std::filesystem::path toPath(const std::string& s) { return std::filesystem::path(std::u8string(s.begin(), s.end())); }
std::string pathStr(const std::filesystem::path& p) {
    const std::u8string u = p.u8string();
    return std::string(u.begin(), u.end());
}

FILE* openFile(const std::string& path) {
    if (path == "-") {  // the project on standard input (from a decompressor, say)
#ifdef _WIN32
        _setmode(_fileno(stdin), _O_BINARY);
#endif
        return stdin;
    }
#ifdef _WIN32
    return _wfopen(toPath(path).wstring().c_str(), L"rb");  // names in any alphabet
#else
    return std::fopen(path.c_str(), "rb");
#endif
}
void closeFile(FILE* f) {
    if (f && f != stdin) std::fclose(f);
}

uint16_t rd16(const unsigned char* p) { return uint16_t(p[0] | p[1] << 8); }
uint32_t rd32(const unsigned char* p) { return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24; }

// The project, read a piece at a time (it can be gigabytes).
class Reader {
public:
    explicit Reader(FILE* f) : f_(f), buf_(size_t(8) << 20) {}
    uint64_t pos() const { return pos_; }
    bool get(void* out, size_t n) {
        auto* o = static_cast<unsigned char*>(out);
        while (n) {
            if (at_ == len_ && !fill()) return false;
            const size_t k = std::min(n, len_ - at_);
            std::memcpy(o, buf_.data() + at_, k);
            at_ += k;
            pos_ += k;
            o += k;
            n -= k;
        }
        return true;
    }
    bool skip(uint64_t n) {
        while (n) {
            if (at_ == len_ && !fill()) return false;
            const size_t k = size_t(std::min<uint64_t>(n, len_ - at_));
            at_ += k;
            pos_ += k;
            n -= k;
        }
        return true;
    }
    int byte() {
        if (at_ == len_ && !fill()) return -1;
        ++pos_;
        return buf_[at_++];
    }

private:
    bool fill() {
        len_ = std::fread(buf_.data(), 1, buf_.size(), f_);
        at_ = 0;
        return len_ > 0;
    }
    FILE* f_;
    std::vector<unsigned char> buf_;
    size_t at_ = 0, len_ = 0;
    uint64_t pos_ = 0;
};

// A note as the conversion needs it (what SNIFF reads of a note record).
struct NoteKey {
    uint32_t time, duration;
    uint16_t channel;
    uint8_t pitch, velocity, porta;
    bool operator==(const NoteKey& o) const {
        return time == o.time && duration == o.duration && channel == o.channel && pitch == o.pitch && velocity == o.velocity &&
               porta == o.porta;
    }
};
struct NoteKeyHash {
    size_t operator()(const NoteKey& k) const {
        uint64_t h = (uint64_t(k.time) << 32 | k.duration) * 0x9E3779B97F4A7C15ull;
        h ^= (uint64_t(k.channel) << 24 | uint64_t(k.pitch) << 16 | uint64_t(k.velocity) << 8 | k.porta) + 0x632BE59BD9B4E019ull + (h << 6) + (h >> 2);
        return size_t(h);
    }
};
using PatternNotes = std::unordered_map<NoteKey, uint64_t, NoteKeyHash>;

struct Clip {
    uint64_t position = 0, length = 0;
    int pattern = 0;
    double start = 0;
    uint64_t times = 1;  // the same clip this many times (stacked on the playlist's tracks)
    bool muted = false;
    bool sameAs(const Clip& o) const { return position == o.position && length == o.length && pattern == o.pattern && start == o.start; }
    bool operator<(const Clip& o) const {
        if (pattern != o.pattern) return pattern < o.pattern;
        if (position != o.position) return position < o.position;
        if (start != o.start) return start < o.start;
        return length < o.length;
    }
};

// 128-bit counts: a cell is a pattern's note (up to 2^64 records) times the
// clips that play it (up to 2^64), so the product is held whole.
struct U128 {
    uint64_t lo = 0, hi = 0;
    void add(const U128& o) {
        const uint64_t l = lo + o.lo;
        hi += o.hi + (l < lo ? 1 : 0);
        lo = l;
    }
    static U128 mul(uint64_t a, uint64_t b) {
        const uint64_t a0 = a & 0xFFFFFFFFu, a1 = a >> 32, b0 = b & 0xFFFFFFFFu, b1 = b >> 32;
        const uint64_t p00 = a0 * b0, p01 = a0 * b1, p10 = a1 * b0, p11 = a1 * b1;
        const uint64_t mid = (p00 >> 32) + (p01 & 0xFFFFFFFFu) + (p10 & 0xFFFFFFFFu);
        U128 r;
        r.lo = (p00 & 0xFFFFFFFFu) | mid << 32;
        r.hi = p11 + (p01 >> 32) + (p10 >> 32) + (mid >> 32);
        return r;
    }
    Count count() const {
        Count c(hi);
        c.shiftLeft(64);
        c += Count(lo);
        return c;
    }
};

// One cell of the chart: notes at the same tick, side, lane, hold and alt.
struct Cell {
    uint64_t tick;
    uint32_t hold;   // ticks
    uint16_t lane;
    uint8_t side, alt;
    U128 count;
    bool sameAs(const Cell& o) const { return tick == o.tick && hold == o.hold && lane == o.lane && side == o.side && alt == o.alt; }
    bool operator<(const Cell& o) const {
        if (tick != o.tick) return tick < o.tick;
        if (side != o.side) return side < o.side;
        if (lane != o.lane) return lane < o.lane;
        if (hold != o.hold) return hold < o.hold;
        return alt < o.alt;
    }
};

std::string flText(const std::vector<unsigned char>& d) {
    // UTF-16 (FL Studio 11 and later) or 8-bit text.
    const bool wide = d.size() >= 2 && d.size() % 2 == 0 && d[1] == 0 ? true : (d.size() >= 2 && d[d.size() - 1] == 0 && d[d.size() - 2] == 0);
    std::string out;
    if (wide) {
        for (size_t i = 0; i + 1 < d.size(); i += 2) {
            const unsigned c = unsigned(d[i]) | unsigned(d[i + 1]) << 8;
            if (c == 0) break;
            if (c < 0x80) out += char(c);
            else if (c < 0x800) { out += char(0xC0 | (c >> 6)); out += char(0x80 | (c & 63)); }
            else { out += char(0xE0 | (c >> 12)); out += char(0x80 | ((c >> 6) & 63)); out += char(0x80 | (c & 63)); }
        }
    } else {
        for (unsigned char c : d) {
            if (!c) break;
            out += char(c);
        }
    }
    return trim(out);
}

std::string baseName(std::string n) {
    static const char* alt = " (Alt)";
    if (n.size() >= 6 && n.compare(n.size() - 6, 6, alt) == 0) n.resize(n.size() - 6);
    return trim(n);
}
bool isAltName(const std::string& n) { return n.size() >= 6 && n.compare(n.size() - 6, 6, " (Alt)") == 0; }

}  // namespace

int flpChannelNamedSide(std::string_view name) {
    const std::string base = baseName(std::string(name));
    bool opp = false, player = false;
    for (size_t i = 0; i < base.size();) {
        const unsigned char c = static_cast<unsigned char>(base[i]);
        if (!std::isalpha(c)) {
            ++i;
            continue;
        }
        size_t j = i;
        std::string tok;
        while (j < base.size() && std::isalpha(static_cast<unsigned char>(base[j])))
            tok += char(std::tolower(static_cast<unsigned char>(base[j++])));
        if (tok == "opp" || tok == "opponent" || tok == "dad" || tok == "enemy" || tok == "foe") opp = true;
        else if (tok == "player" || tok == "bf" || tok == "boyfriend") player = true;
        i = j;
    }
    if (opp != player) return opp ? 0 : 1;
    return -1;
}

bool flpSongToChart(const std::string& path, Chart& out, std::string& err, const FlpSongOptions& opt, FlpSongStats* stats,
                    const std::function<void(double)>& progress) {
    out = Chart();
    FlpSongStats st;
    FILE* f = openFile(path);
    if (!f) { err = "cannot read " + path; return false; }
    uint64_t fileBytes = 0;  // 0: not known (standard input)
    if (path != "-") {
        std::error_code fec;
        const auto size = std::filesystem::file_size(toPath(path), fec);
        if (!fec) fileBytes = uint64_t(size);
    }
    Reader in(f);
    unsigned char head[14];
    if (!in.get(head, 8) || std::memcmp(head, "FLhd", 4) != 0) {
        closeFile(f);
        err = "not an FL Studio project";
        return false;
    }
    const uint32_t headLen = rd32(head + 4);
    std::vector<unsigned char> hdr(headLen);
    if (headLen < 6 || !in.get(hdr.data(), headLen)) {
        closeFile(f);
        err = "an FL Studio project cut short";
        return false;
    }
    st.ppq = std::max(1, int(rd16(hdr.data() + 4)));
    unsigned char dt[8];
    if (!in.get(dt, 8) || std::memcmp(dt, "FLdt", 4) != 0) {
        closeFile(f);
        err = "an FL Studio project without data";
        return false;
    }
    // FL Studio keeps the data's length in 32 bits: a project of more than
    // 4 GiB (issue #36's 13 and 467 GB ones) says its length less a multiple
    // of 4 GiB. Its data then runs to the end of the file, when the file's
    // size agrees so, or - read from a pipe - to the end of the stream, whose
    // length must agree the same way.
    const uint64_t dataStart = in.pos();
    const uint32_t dataLen32 = rd32(dt + 4);
    uint64_t dataEnd = dataStart + dataLen32;
    const bool toStreamEnd = fileBytes == 0;
    if (fileBytes > dataEnd && ((fileBytes - dataStart) & 0xFFFFFFFFull) == dataLen32) dataEnd = fileBytes;

    std::map<int, PatternNotes> patterns;
    std::vector<Clip> clips;
    std::vector<std::pair<int,std::vector<Clip>>> lists;
    int arrangement=0, selected=-1;
    std::vector<std::string> channelNames;
    std::vector<int> nameRank;  // 2: the channel's own name, 1: its plugin's
    std::vector<bool> channelUsed;
    int pattern = 0, channel = -1;
    bool inMixer = false, havePlaylist = false;
    std::vector<unsigned char> data, chunk;
    double lastProgress = -1;
    uint64_t lastBytes = 0;
    // How far it is: a part of the file, or - read from a pipe - the bytes read (negative).
    auto report = [&] {
        if (!progress) return;
        const double p = fileBytes ? double(in.pos()) / double(fileBytes) : -double(in.pos());
        if (fileBytes ? p - lastProgress >= 0.01 : in.pos() - lastBytes >= (uint64_t(1) << 30)) {
            progress(p);
            lastProgress = p;
            lastBytes = in.pos();
        }
    };
    // Every note counts: a project that ends before the size its data says
    // (cut short while copying, say) is refused, not converted in part.
    bool cut = false;
    auto stopped = [&] { return opt.stop && opt.stop->load(std::memory_order_relaxed); };
    while ((toStreamEnd || in.pos() < dataEnd) && !cut && !stopped()) {
        const int id = in.byte();
        if (id < 0) {
            if (!toStreamEnd) cut = true;  // a pipe ends where its data does (checked below)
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
        if (isData && id == 0xE0) {  // a pattern's notes: counted, not kept one by one
            PatternNotes& pn = patterns[pattern];
            uint64_t left = len;
            const size_t per = size_t(1) << 20;
            chunk.resize(per * kNoteBytes);
            // A run of the same record (spam: millions of one note at one
            // tick) is counted as it goes, and goes to the table once.
            unsigned char runRec[kNoteBytes];
            uint64_t run = 0;
            auto flushRun = [&] {
                if (!run) return;
                const unsigned char* r = runRec;
                NoteKey key;
                key.time = rd32(r);
                key.channel = rd16(r + 6);
                key.duration = rd32(r + 8);
                key.pitch = r[12];
                key.porta = (r[19] & 0x10) ? 1 : 0;
                key.velocity = r[21];
                pn[key] += run;
                if (key.channel < 4096) {
                    if (channelUsed.size() <= key.channel) channelUsed.resize(size_t(key.channel) + 1, false);
                    channelUsed[key.channel] = true;
                }
                run = 0;
            };
            while (left >= kNoteBytes) {
                if (stopped()) { cut = true; break; }
                const size_t n = size_t(std::min<uint64_t>(left / kNoteBytes, per));
                if (!in.get(chunk.data(), n * kNoteBytes)) { cut = true; break; }
                left -= uint64_t(n) * kNoteBytes;
                for (size_t k = 0; k < n; ++k) {
                    const unsigned char* r = chunk.data() + k * kNoteBytes;
                    if (run && std::memcmp(r, runRec, kNoteBytes) == 0) {
                        ++run;
                        continue;
                    }
                    flushRun();
                    std::memcpy(runRec, r, kNoteBytes);
                    run = 1;
                }
                st.noteRecords += n;
                report();
            }
            flushRun();
            if (!cut && left && !in.skip(left)) cut = true;
            continue;
        }
        if (id==0x63) arrangement=int(value);
        if (id==0x64) selected=int(value);
        if (isData && id == 0xE9) {
            // The playlist (the first arrangement's), a piece at a time: a
            // project of millions of clips (issue #36's 467 GB one) keeps a
            // playlist of gigabytes. Its records are 88 bytes from FL Studio
            // 21 (60 in 20, 32 before), each with 20480 at +4.
            const size_t lcm = 5280;  // of 88, 60 and 32
            const size_t head = size_t(std::min<uint64_t>(len, uint64_t(lcm) * 200));
            data.resize(head);
            if (head && !in.get(data.data(), head)) { cut = true; break; }
            size_t recSize = 0;
            for (size_t size : {size_t(88), size_t(60), size_t(32)}) {
                if (len % size || head < size) continue;
                bool all = true;
                for (size_t k = 0; k + size <= head && all; k += size) all = rd16(data.data() + k + 4) == 20480;
                if (all) { recSize = size; break; }
            }
            if (!recSize) {  // not clips: skip it
                if (len > head && !in.skip(len - head)) cut = true;
                continue;
            }
            auto takeClips = [&](const unsigned char* p, size_t n) {
                for (size_t k = 0; k + recSize <= n; k += recSize) {
                    const unsigned char* r = p + k;
                    const uint16_t item = rd16(r + 6);
                    if (item <= 20480) continue;  // an audio or automation clip
                    Clip c;
                    c.position = rd32(r);
                    c.pattern = int(item - 20480);
                    c.length = rd32(r + 8);
                    c.start = flpClipOffset(r + 24);
                    c.muted = (rd16(r + 18) & 0x2000) != 0;
                    clips.push_back(c);
                }
            };
            takeClips(data.data(), head);
            uint64_t left = len - head;
            clips.reserve(clips.size() + size_t(len / recSize));  // all of them at once, never doubled
            chunk.resize(recSize * 65536);
            while (left && !cut) {
                if (stopped()) { cut = true; break; }
                const size_t n = size_t(std::min<uint64_t>(left, chunk.size()));
                if (!in.get(chunk.data(), n)) { cut = true; break; }
                takeClips(chunk.data(), n);
                left -= n;
                report();
            }
            lists.emplace_back(arrangement,std::move(clips));
            clips.clear();
            havePlaylist = true;
            continue;
        }
        if (isData) {
            if (len > (uint64_t(256) << 20)) {  // nothing else this big is needed
                if (!in.skip(len)) cut = true;
                continue;
            }
            data.resize(size_t(len));
            if (len && !in.get(data.data(), size_t(len))) { cut = true; break; }
        }
        switch (id) {
            case 0x41: pattern = int(value); break;           // the pattern the next events belong to
            case 0x40:                                         // a channel of the rack
                channel = int(value);
                if (!inMixer) {
                    if (channelNames.size() <= size_t(value)) channelNames.resize(size_t(value) + 1);
                }
                break;
            case 0xE1: inMixer = true; break;                  // the mixer: no channels after it
            case 0x9C: st.bpm = value / 1000.0; break;         // tempo x 1000
            case 0x12: if (value >= 1 && value <= 64) st.stepsPerBeat = int(value); break;  // steps per beat
            case 0x42: if (st.bpm <= 0) st.bpm = value; break; // tempo of old versions
            case 0xC7: st.version = flText(data); break;
            case 0xC2: out.title = flText(data); break;
            case 0xCB:  // a channel's name as the user set it
            case 0xC9:  // its plugin's
                // The first of each (a name over a plugin's): FL Studio 26
                // saves the mixer's effects with names of their own before
                // its mixer event, which must not rename the last channel.
                if (!inMixer && channel >= 0 && size_t(channel) < channelNames.size()) {
                    const std::string n = flText(data);
                    if (nameRank.size() < channelNames.size()) nameRank.resize(channelNames.size(), 0);
                    const int rank = id == 0xCB ? 2 : 1;
                    if (!n.empty() && rank > nameRank[size_t(channel)]) {
                        channelNames[size_t(channel)] = n;
                        nameRank[size_t(channel)] = rank;
                    }
                }
                break;
            default: break;
        }
    }
    closeFile(f);
    if (!lists.empty()) {
        auto* chosen=&lists.front();
        for(auto& list:lists) if(list.first==selected) chosen=&list;
        clips=std::move(chosen->second);
        lists.clear();
        st.playlistClips=clips.size();
    }
    if (stopped()) {
        err = "stopped";
        return false;
    }
    if (cut || (toStreamEnd ? ((in.pos() - dataStart) & 0xFFFFFFFFull) != dataLen32 : in.pos() < dataEnd)) {
        err = "an FL Studio project cut short";
        return false;
    }
    if (progress) progress(1.0);
    if (!(st.bpm > 0)) st.bpm = 120;
    st.projectBpm = st.bpm;
    if (opt.bpm > 0) st.bpm = opt.bpm;  // the song's, given (SNIFF's BPM)
    if (!opt.tempo.empty() && std::isfinite(opt.tempo.front().bpm) && opt.tempo.front().bpm > 0) st.bpm = opt.tempo.front().bpm;
    if (patterns.empty()) { err = "no notes in the project"; return false; }

    // Sides and alt by channel: a channel and its "(Alt)" twin are one
    // instrument; the first instrument with notes plays the player's side,
    // the next the opponent's (unless the channels are given).
    const size_t nch = std::max(channelNames.size(), channelUsed.size());
    channelNames.resize(nch);
    channelUsed.resize(nch, false);
    std::vector<uint8_t> side(nch, 1), alt(nch, 0);
    std::vector<std::string> instruments;
    bool firstOpp = false;
    for (size_t c = 0; c < nch; ++c) {
        alt[c] = opt.altByName && isAltName(channelNames[c]) ? 1 : 0;
        if (!channelUsed[c]) continue;
        const std::string b = baseName(channelNames[c].empty() ? "Channel " + std::to_string(c) : channelNames[c]);
        auto it = std::find(instruments.begin(), instruments.end(), b);
        size_t k = size_t(it - instruments.begin());
        if (it == instruments.end()) instruments.push_back(b);
        const int named = flpChannelNamedSide(b);
        if (k == 0 && named == 0) firstOpp = true;
        if (named >= 0) side[c] = uint8_t(named);
        else side[c] = (firstOpp ? k == 0 : k == 1) ? 0 : 1;
    }
    auto listed = [](const std::vector<int>& v, size_t c) { return std::find(v.begin(), v.end(), int(c)) != v.end(); };
    if (!opt.playerChannels.empty() || !opt.opponentChannels.empty())
        for (size_t c = 0; c < nch; ++c) side[c] = listed(opt.opponentChannels, c) ? 0 : listed(opt.playerChannels, c) ? 1 : side[c];
    // The SNIFF screen's rack: channels left out, alt, read with SNIFF's keys.
    std::vector<uint8_t> off(nch, 0), keys(nch, 0);
    for (size_t c = 0; c < nch; ++c) {
        off[c] = listed(opt.offChannels, c) ? 1 : 0;
        keys[c] = listed(opt.keyChannels, c) ? 1 : 0;
        if (listed(opt.altChannels, c)) alt[c] = 1;
    }
    std::vector<uint64_t> records(nch, 0);
    for (const auto& [num, notes] : patterns)
        for (const auto& [k, cnt] : notes) {
            const size_t c = k.channel < nch ? k.channel : 0;
            records[c] = records[c] + cnt < records[c] ? UINT64_MAX : records[c] + cnt;
        }
    for (size_t c = 0; c < nch; ++c)
        if (channelUsed[c]) {
            st.channels.push_back(std::to_string(c) + " " + (channelNames[c].empty() ? std::string("(no name)") : channelNames[c]) +
                                  (off[c] ? " - left out" : keys[c] ? " - SNIFF keys" : side[c] ? " - player" : " - opponent") +
                                  (alt[c] ? ", Alt Animation" : ""));
            st.rack.push_back({int(c), channelNames[c], side[c], isAltName(channelNames[c]), records[c]});
        }

    // A beat, what the tempo counts: ppq * stepsPerBeat / 4 ticks (a step is
    // always a quarter of the PPQ, so 16 steps a beat make a beat 4 PPQs).
    const double beatTicks = double(st.ppq) * double(st.stepsPerBeat) / 4.0;
    const uint64_t secTicks = std::max<uint64_t>(1, uint64_t(std::llround(beatTicks * 4)));  // a section: four beats

    // Each pattern's notes as cells of its own (time in the pattern), sorted by time.
    struct PCell { uint32_t time, hold; uint16_t lane; uint8_t side, alt; uint64_t count; };
    std::map<int, std::vector<PCell>> pcells;
    // Each pattern's end (its last note's tick + 1) from all its notes: a
    // channel left out changes the chart, never where the patterns play.
    std::map<int, uint32_t> patternEnd;
    const uint32_t step = uint32_t(st.ppq / 4);
    // SNIFF's marks on the channels read with its keys, by pattern: F3 / F#3
    // the camera, A3 / A#3 a section's alt (56, a tempo change, is the tempo lane's).
    struct PMark { uint32_t time; uint8_t pitch; };
    std::map<int, std::vector<PMark>> pmarks;
    for (auto& [num, notes] : patterns) {
        std::vector<PCell>& v = pcells[num];
        uint32_t& patEnd = patternEnd[num];
        v.reserve(notes.size());
        for (const auto& [k, cnt] : notes) {
            patEnd = std::max(patEnd, k.time + 1);
            const size_t c = k.channel < nch ? k.channel : 0;
            if (off[c]) continue;
            PCell p;
            p.time = k.time;
            // SNIFF's holds: played softly, or a beat long or more.
            p.hold = (k.velocity < 0x40 || k.duration >= uint32_t(st.ppq)) && k.duration > step ? k.duration - step : 0;
            p.lane = uint16_t(k.pitch % 4);
            p.side = side[c];
            if (keys[c]) {  // SNIFF's keys: C3-D#3 the player's, C4-D#4 the opponent's
                if (k.pitch >= 48 && k.pitch <= 51) p.side = 1, p.lane = uint16_t(k.pitch - 48);
                else if (k.pitch >= 60 && k.pitch <= 63) p.side = 0, p.lane = uint16_t(k.pitch - 60);
                else {
                    if (k.pitch == 53 || k.pitch == 54 || k.pitch == 57 || k.pitch == 58) pmarks[num].push_back({k.time, k.pitch});
                    continue;
                }
            }
            // Portamento: an instrument's alt (SNIFF's keys take theirs from the channel and the A3 / A#3 marks).
            p.alt = (alt[c] || (k.porta && !keys[c])) ? 1 : 0;
            p.count = cnt;
            v.push_back(p);
        }
        notes = PatternNotes();  // its memory back
        std::sort(v.begin(), v.end(), [](const PCell& a, const PCell& b) { return a.time < b.time; });
        if (const auto m = pmarks.find(num); m != pmarks.end())
            std::sort(m->second.begin(), m->second.end(),
                      [](const PMark& a, const PMark& b) { return a.time != b.time ? a.time < b.time : a.pitch < b.pitch; });
    }

    // The playlist plays them: each clip its window of its pattern. A
    // project without a playlist plays its patterns one after another (one
    // whose playlist has no pattern clips plays none of them).
    if (!havePlaylist) {
        uint64_t at = 0;
        for (const auto& [num, end] : patternEnd) {
            Clip c;
            c.position = at;
            c.pattern = num;
            const uint32_t bar = std::max<uint32_t>(1, uint32_t(std::lround(beatTicks * 4)));
            c.length = (end + bar - 1) / bar * bar;
            clips.push_back(c);
            at += c.length;
        }
    }
    if (havePlaylist && opt.flpAccurate) {
        // FL Studio's rule (flp_count.cpp): each pattern plays once at a time;
        // muted clips play nothing, and a clip of the same pattern starting
        // under an earlier one yields until that earlier clip finishes.
        std::sort(clips.begin(), clips.end(), [](const Clip& a, const Clip& b) {
            if (a.pattern != b.pattern) return a.pattern < b.pattern;
            if (a.position != b.position) return a.position < b.position;
            return a.length > b.length;
        });
        std::vector<Clip> acc;
        acc.reserve(clips.size());
        size_t i = 0;
        while (i < clips.size()) {
            const int pat = clips[i].pattern;
            uint64_t prev = 0;
            while (i < clips.size() && clips[i].pattern == pat) {
                const Clip& k = clips[i++];
                if (k.muted) continue;
                const uint64_t from = k.position;
                const uint64_t to = from + uint64_t(k.length);
                const uint64_t eff = std::max(from, prev);
                if (to > eff) {
                    Clip t;
                    t.position = eff;
                    t.length = to - eff;
                    t.pattern = k.pattern;
                    t.start = std::ceil(k.start) + double(eff - from);
                    t.times = 1;
                    acc.push_back(t);
                }
                prev = std::max(prev, to);
            }
        }
        clips.swap(acc);
    } else {
        // The same clip at the same place (stacked on the playlist's tracks):
        // played once, its notes counted as many times.
        std::sort(clips.begin(), clips.end());
        {
            size_t w = 0;
            for (size_t r = 0; r < clips.size(); ++r) {
                if (w && clips[w - 1].sameAs(clips[r])) clips[w - 1].times += clips[r].times;
                else clips[w++] = clips[r];
            }
            clips.resize(w);
        }
    }
    // SNIFF's marks as the playlist plays them, by section: the camera from
    // the section's last F3 / F#3, its alt from A3 (the opponent's) and A#3
    // (the player's) - as sniffToChart reads a project it keeps.
    struct SecMark { uint64_t camTick = 0; int8_t camera = -1; uint8_t alt = 0; };  // alt: 1 the opponent's, 2 the player's
    std::map<uint64_t, SecMark> secMarks;
    auto addSat = [](uint64_t& a, uint64_t b) { a = a + b < a ? UINT64_MAX : a + b; };
    for (const Clip& c : clips) {
        const auto it = pmarks.find(c.pattern);
        if (it == pmarks.end()) continue;
        const std::vector<PMark>& v = it->second;
        const double from = c.start, to = c.start + double(c.length);
        auto first = std::lower_bound(v.begin(), v.end(), from, [](const PMark& m, double t) { return double(m.time) < t; });
        for (auto m = first; m != v.end() && double(m->time) < to; ++m) {
            const uint64_t tick = uint64_t(c.position) + uint64_t(double(m->time) - from);
            SecMark& sm = secMarks[tick / secTicks];
            if (m->pitch == 53 || m->pitch == 54) {
                if (sm.camera < 0 || tick >= sm.camTick) sm.camera = m->pitch == 53 ? 1 : 0, sm.camTick = tick;
                addSat(st.cameraMarks, c.times);
            } else {
                sm.alt |= m->pitch == 57 ? 1 : 2;
                addSat(st.altMarks, c.times);
            }
        }
    }
    pmarks.clear();
    std::vector<std::pair<uint64_t, uint8_t>> altSecs;  // the sections with alt marks, for the notes placed below
    for (const auto& [sec, sm] : secMarks)
        if (sm.alt) altSecs.push_back({sec, sm.alt});
    // Each clip's window of its pattern, added up where cells fall on one
    // another - in batches, sorted and merged, so a playlist of tens of
    // millions of clips (issue #36's 467 GB project) never holds all its
    // cells at once.
    std::vector<Cell> cells, batch;
    constexpr size_t kBatch = size_t(1) << 25;  // 32 Mi cells (1 GiB)
    auto mergeBatch = [&] {
        std::sort(batch.begin(), batch.end());
        size_t w = 0;
        for (size_t r = 0; r < batch.size(); ++r) {
            if (w && batch[w - 1].sameAs(batch[r])) batch[w - 1].count.add(batch[r].count);
            else batch[w++] = batch[r];
        }
        batch.resize(w);
        if (cells.empty()) {
            cells.swap(batch);
            batch.clear();
            return;
        }
        std::vector<Cell> merged;
        merged.reserve(cells.size() + batch.size());
        size_t i = 0, j = 0;
        while (i < cells.size() || j < batch.size()) {
            if (j == batch.size() || (i < cells.size() && cells[i] < batch[j])) merged.push_back(cells[i++]);
            else if (i == cells.size() || batch[j] < cells[i]) merged.push_back(batch[j++]);
            else {
                Cell c = cells[i++];
                c.count.add(batch[j++].count);
                merged.push_back(c);
            }
        }
        cells.swap(merged);
        batch.clear();
    };
    {
        uint64_t want = 0;  // the cells to come, for the batch's size
        for (const Clip& c : clips)
            if (const auto it = pcells.find(c.pattern); it != pcells.end()) want += it->second.size();
        batch.reserve(size_t(std::min<uint64_t>(want, kBatch)));
    }
    for (const Clip& c : clips) {
        const auto it = pcells.find(c.pattern);
        if (it == pcells.end()) continue;
        st.clips += c.times;
        const std::vector<PCell>& v = it->second;
        const double from = c.start, to = c.start + double(c.length);
        auto first = std::lower_bound(v.begin(), v.end(), from, [](const PCell& p, double t) { return double(p.time) < t; });
        for (auto p = first; p != v.end() && double(p->time) < to; ++p) {
            const uint64_t tick = uint64_t(c.position) + uint64_t(double(p->time) - from);
            uint8_t alt = p->alt;
            if (!alt && !altSecs.empty()) {
                const auto a = std::lower_bound(altSecs.begin(), altSecs.end(), std::make_pair(tick / secTicks, uint8_t(0)));
                if (a != altSecs.end() && a->first == tick / secTicks && (a->second & (p->side ? 2 : 1))) alt = 1;
            }
            batch.push_back({tick, p->hold, p->lane, p->side, alt, U128::mul(p->count, c.times)});
            if (batch.size() == kBatch) mergeBatch();
        }
    }
    clips = std::vector<Clip>();
    pcells.clear();
    mergeBatch();
    batch = std::vector<Cell>();
    st.cells = cells.size();
    if (cells.empty()) { err = "the playlist plays no notes"; return false; }

    // The chart: one note per cell, counting as all of the cell's notes.
    const double msPerTick = 60000.0 / (st.bpm * beatTicks);
    // The song's BPM changes (opt.tempo), when it has some: times by its grid.
    Chart grid;
    if (opt.tempo.size() > 1) {
        for (const TempoPoint& t : opt.tempo)
            grid.tempo.push_back({std::isfinite(t.timeMs) ? std::max(0.0, t.timeMs) : 0.0,
                                  clampv(std::isfinite(t.bpm) ? t.bpm : st.bpm, 1.0, 100000.0), 0});
        std::stable_sort(grid.tempo.begin(), grid.tempo.end(), [](const TempoPoint& a, const TempoPoint& b) { return a.timeMs < b.timeMs; });
        grid.tempo.front().timeMs = 0;
        grid.tempo.front().bpm = st.bpm;
        grid.finalize(st.bpm);
    }
    const bool changes = grid.tempo.size() > 1;
    auto msAt = [&](uint64_t tick) { return changes ? grid.msAtBeat(double(tick) / beatTicks) : double(tick) * msPerTick; };
    out.keys = 4;
    if (changes) out.tempo = grid.tempo;
    else out.tempo.push_back({0, st.bpm, 0});
    out.speed = clampv(st.bpm / 50.0, 0.5, 6.0);  // SNIFF's default scroll speed
    out.player = "bf";
    out.opponent = "dad";
    out.gf = "gf";
    out.notes.reserve(cells.size());
    std::vector<std::array<Count, 2>> perSection;
    for (const Cell& c : cells) {
        Note n;
        n.time = msAt(c.tick);
        n.length = !changes ? float(double(c.hold) * msPerTick) : c.hold ? float(msAt(c.tick + c.hold) - n.time) : 0.0f;
        n.lane = c.lane;
        n.side = c.side;
        if (c.alt) n.flags |= kFlagAlt;
        out.notes.push_back(n);
        const Count cnt = c.count.count();
        out.setCount(out.notes.back(), cnt);
        (c.side ? st.player : st.opponent) += cnt;
        const size_t s = size_t(c.tick / secTicks);
        if (perSection.size() <= s) perSection.resize(s + 1);
        perSection[s][c.side] += cnt;
    }
    st.notes = st.player + st.opponent;
    // Sections of four beats (to the last note or mark): the camera from the
    // F3 / F#3 marks, or - with none - on the side with more notes in each.
    const double secMs = double(secTicks) * msPerTick;
    if (!secMarks.empty() && perSection.size() <= secMarks.rbegin()->first) perSection.resize(size_t(secMarks.rbegin()->first) + 1);
    const bool marked = st.cameraMarks > 0;
    bool mustHit = true;
    auto mark = secMarks.begin();
    for (size_t s = 0; s < perSection.size(); ++s) {
        while (mark != secMarks.end() && mark->first < s) ++mark;
        const SecMark* sm = mark != secMarks.end() && mark->first == s ? &mark->second : nullptr;
        if (!marked) mustHit = !(perSection[s][0] > perSection[s][1]);
        else if (sm && sm->camera >= 0) mustHit = sm->camera == 1;
        const double at = changes ? msAt(uint64_t(s) * secTicks) : double(s) * secMs;
        out.sections.push_back({at, mustHit, false, sm && (sm->alt & 1), 4, changes ? grid.bpmAt(at) : st.bpm, {}});
        const uint8_t sd = mustHit ? 1 : 0;
        if (out.focus.empty() || out.focus.back().side != sd) out.focus.push_back({at, sd});
    }
    if (out.title.empty() && path != "-") {
        std::string t = pathStr(toPath(path).filename());
        if (endsWithI(t, ".flp")) t.resize(t.size() - 4);
        out.title = t;
    }
    out.rawNoteCount = cells.size();
    out.finalize(st.bpm);
    if (stats) *stats = st;
    return true;
}

}  // namespace gh
