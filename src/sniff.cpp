// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

#include "sniff.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <map>
#include <unordered_map>

#include "common.hpp"
#include "flp_song.hpp"
#include "json_merge.hpp"

namespace gh {

namespace {

std::filesystem::path toPath(const std::string& s) { return std::filesystem::path(std::u8string(s.begin(), s.end())); }
std::string pathStr(const std::filesystem::path& p) {
    const std::u8string u = p.u8string();
    return std::string(u.begin(), u.end());
}

FILE* openWrite(const std::string& path) {
#ifdef _WIN32
    return _wfopen(toPath(path).wstring().c_str(), L"wb");  // names in any alphabet
#else
    return std::fopen(path.c_str(), "wb");
#endif
}

// SNIFF's holds: a note played softly (velocity under 64) or a beat long or
// more holds for its length less a step (in ticks; 0: a tap).
double holdTicks(const FlpNote& n, int ppqn) {
    if (!(n.velocity < 0x40 || n.duration >= uint32_t(ppqn))) return 0;
    return std::max(0.0, double(n.duration) - ppqn / 4.0);
}

// Every note of the project's pattern (or of the whole song: the playlist's
// clips in place - none, when it places audio clips alone - or, with no
// playlist, the patterns one after another, each to the end of its last bar,
// as flp_song.cpp plays them), by time.
std::vector<FlpNote> notesOf(const FlpProject& p, int pattern) {
    std::vector<FlpNote> out;
    if (pattern != kFlpWholeSong) {
        for (const FlpPattern& q : p.patterns)
            if (q.number == pattern) out = q.notes;
    } else if (p.arranged()) {
        out = flpSongNotes(p, -1);
    } else {
        const uint64_t bar = std::max<uint64_t>(1, uint64_t(std::llround(p.ticksPerBeat() * 4)));
        uint64_t at = 0;
        for (const FlpPattern& q : p.patterns) {
            uint64_t end = 0;
            for (const FlpNote& n : q.notes) end = std::max<uint64_t>(end, uint64_t(n.time) + 1);
            if (!end) continue;
            for (const FlpNote& n : q.notes) {
                FlpNote m = n;
                m.time = uint32_t(std::min<uint64_t>(at + n.time, UINT32_MAX));
                out.push_back(m);
            }
            at += (end + bar - 1) / bar * bar;
        }
    }
    std::stable_sort(out.begin(), out.end(), [](const FlpNote& a, const FlpNote& b) { return a.time < b.time; });
    return out;
}

// Nearly all (90%) of these notes are SNIFF's keys, and some are on its lanes.
bool sniffKeys(const std::vector<const std::vector<FlpNote>*>& lists) {
    size_t all = 0, keys = 0, lanes = 0;
    for (const auto* v : lists)
        for (const FlpNote& n : *v) {
            ++all;
            keys += flpChartPitch(n.pitch) || flpMarkPitch(n.pitch);
            lanes += flpChartPitch(n.pitch);
        }
    return lanes > 0 && keys * 10 >= all * 9;
}

// A SNIFF chart: the FPC channel (SNIFF's) in SNIFF's keys, or - with no
// FPC - the first channel in SNIFF's keys with its camera or alt marks
// (an instrument's part seldom plays F3, F#3, A3 or A#3 among them all).
bool sniffChart(const FlpProject& p, const std::vector<FlpNote>& notes) {
    if (!sniffKeys({&notes})) return false;
    if (p.chartChannelFpc) return true;
    return std::any_of(notes.begin(), notes.end(), [](const FlpNote& n) { return flpMarkPitch(n.pitch) && n.pitch != 56; });
}

std::string baseName(const std::string& n) {
    return n.size() >= 6 && n.compare(n.size() - 6, 6, " (Alt)") == 0 ? trim(n.substr(0, n.size() - 6)) : trim(n);
}
bool altName(const std::string& n) { return n.size() >= 6 && n.compare(n.size() - 6, 6, " (Alt)") == 0; }

std::string num(double v) {
    char b[48];
    std::snprintf(b, sizeof b, "%.6f", v);
    std::string s = b;
    while (!s.empty() && s.back() == '0') s.pop_back();
    if (!s.empty() && s.back() == '.') s.pop_back();
    return s == "-0" ? "0" : s;
}
std::string esc(const std::string& s) {
    std::string o = "\"";
    for (unsigned char c : s) {
        if (c == '"' || c == '\\') { o += '\\'; o += char(c); }
        else if (c < 0x20) {
            char b[8];
            std::snprintf(b, sizeof b, "\\u%04x", c);
            o += b;
        } else o += char(c);
    }
    return o + "\"";
}

}  // namespace

const char* sniffRoleName(SniffRole r) {
    switch (r) {
        case SniffRole::Player: return "PLAYER";
        case SniffRole::Opponent: return "OPPONENT";
        case SniffRole::Keys: return "SNIFF KEYS";
        default: return "OFF";
    }
}

double SniffSource::lengthBeats() const {
    const double tpb = std::max(1.0, ticksPerBeat());
    double end = 0;
    for (const SniffChannel& c : channels)
        if (c.notes)
            for (const FlpNote& n : *c.notes) end = std::max(end, (double(n.time) + double(std::max<uint32_t>(n.duration, 1))) / tpb);
    return std::ceil(end / 4.0 - 1e-9) * 4.0;
}

std::vector<TempoPoint> SniffSource::tempoMap() const {
    std::vector<TempoPoint> out;
    if (!project || project->tempoChanges.size() < 2) {
        if (bpm() > 0) out.push_back({0, bpm(), 0});
        return out;
    }
    // The first tempo from the start (as SNIFF takes it), each next one at its tick.
    const double tpb = std::max(1.0, ticksPerBeat());
    for (const auto& [tick, b] : project->tempoChanges) {
        if (!(b > 0) || !std::isfinite(b)) continue;
        const double beat = out.empty() ? 0.0 : double(tick) / tpb;
        if (!out.empty() && beat - out.back().beat < 1e-9) {  // two at one tick: the later one
            out.back().bpm = b;
            continue;
        }
        if (!out.empty() && out.back().bpm == b) continue;
        const double ms = out.empty() ? 0.0 : out.back().timeMs + (beat - out.back().beat) * 60000.0 / out.back().bpm;
        out.push_back({ms, b, beat});
    }
    return out;
}

std::vector<int> sniffPatterns(const SniffSource& s) {
    std::vector<int> out = {kFlpWholeSong};
    if (!s.project || s.midi) return out;
    for (const FlpPattern& p : s.project->patterns)
        if (!p.notes.empty()) out.push_back(p.number);
    return out;
}

std::string sniffPatternLabel(const SniffSource& s, int pattern) {
    if (pattern == kFlpWholeSong || !s.project) return s.project && s.project->arranged() ? "Whole song (playlist)" : "Whole song";
    return flpPatternLabel(*s.project, pattern);
}

void sniffUsePattern(SniffSource& s, int pattern) {
    if (!s.project) return;
    std::map<int, std::pair<SniffRole, bool>> kept;
    for (const SniffChannel& c : s.channels) kept[c.index] = {c.role, c.alt};
    s.pattern = pattern;
    const std::vector<FlpNote> all = notesOf(*s.project, pattern);
    std::map<int, std::vector<FlpNote>> by;
    for (const FlpNote& n : all) by[n.channel].push_back(n);
    s.channels.clear();
    auto add = [&](int index, const std::string& name) {
        auto it = by.find(index);
        if (it == by.end()) return;
        SniffChannel c;
        c.index = index;
        c.name = name.empty() ? "Channel " + std::to_string(index + 1) : name;
        c.notes = std::make_shared<const std::vector<FlpNote>>(std::move(it->second));
        if (auto k = kept.find(index); k != kept.end()) {
            c.role = k->second.first;
            c.alt = k->second.second;
        }
        s.channels.push_back(std::move(c));
        by.erase(it);
    };
    for (const FlpChannel& ch : s.project->channels) add(ch.index, ch.name);  // the rack's order
    while (!by.empty()) add(by.begin()->first, "");                          // notes of channels the rack does not name
}

void sniffDefaultRoles(SniffSource& s) {
    for (SniffChannel& c : s.channels) {
        c.role = SniffRole::Off;
        c.alt = false;
    }
    if (s.channels.empty()) return;
    // SNIFF's chart: the FPC channel (every MIDI track, the file as one) in SNIFF's keys.
    if (s.midi) {
        std::vector<const std::vector<FlpNote>*> all;
        for (const SniffChannel& c : s.channels)
            if (c.notes) all.push_back(c.notes.get());
        if (sniffKeys(all)) {
            for (SniffChannel& c : s.channels) c.role = SniffRole::Keys;
            return;
        }
    } else if (s.project) {
        for (SniffChannel& c : s.channels)
            if (c.index == s.project->chartChannel && c.notes && sniffChart(*s.project, *c.notes)) {
                c.role = SniffRole::Keys;
                return;
            }
    }
    // Named channels (Opp/Dad/Enemy vs Player/BF) override positional side;
    // otherwise the first instrument is the player's, the second the opponent's
    // (swapping fallback if instrument 0 already claimed Opponent).
    std::vector<std::string> instruments;
    bool firstOpp = false;
    for (SniffChannel& c : s.channels) {
        const std::string rawBase = baseName(c.name);
        const std::string b = toLower(rawBase);
        auto it = std::find(instruments.begin(), instruments.end(), b);
        const size_t k = size_t(it - instruments.begin());
        if (it == instruments.end()) instruments.push_back(b);
        const int named = flpChannelNamedSide(rawBase);
        if (k == 0 && named == 0) firstOpp = true;
        if (named >= 0) c.role = named == 0 ? SniffRole::Opponent : SniffRole::Player;
        else c.role = (firstOpp ? k == 0 : k == 1) ? SniffRole::Opponent : SniffRole::Player;
        c.alt = altName(c.name);
    }
}

void sniffStreamedRack(SniffSource& s, const std::vector<FlpSongChannel>& rack) {
    std::map<int, std::pair<SniffRole, bool>> kept;
    for (const SniffChannel& c : s.channels) kept[c.index] = {c.role, c.alt};
    s.channels.clear();
    for (const FlpSongChannel& r : rack) {
        SniffChannel c;
        c.index = r.index;
        c.name = r.name.empty() ? "Channel " + std::to_string(r.index + 1) : r.name;
        c.records = r.records;
        c.role = r.side ? SniffRole::Player : SniffRole::Opponent;
        c.alt = r.alt;
        if (auto k = kept.find(r.index); k != kept.end()) {
            c.role = k->second.first;
            c.alt = k->second.second;
        }
        s.channels.push_back(std::move(c));
    }
}

void sniffFileSides(std::vector<SniffSource>& sources, size_t from) {
    for (size_t i = from; i < sources.size(); ++i)
        for (SniffChannel& c : sources[i].channels)
            if (c.role == SniffRole::Player || c.role == SniffRole::Opponent) c.role = i == 1 ? SniffRole::Opponent : SniffRole::Player;
}

bool sniffLoad(const std::string& path, SniffSource& out, std::string& err, const std::string& difficulty) {
    out = SniffSource();
    out.path = path;
    out.name = pathStr(toPath(path).filename());
    std::error_code ec;
    const auto size = std::filesystem::file_size(toPath(path), ec);
    if (ec) {
        err = "cannot read " + out.name;
        return false;
    }
    char head[4] = {};
    if (FILE* f =
#ifdef _WIN32
            _wfopen(toPath(path).wstring().c_str(), L"rb")
#else
            std::fopen(path.c_str(), "rb")
#endif
    ) {
        if (std::fread(head, 1, 4, f) != 4) std::memset(head, 0, 4);
        std::fclose(f);
    }
    out.midi = std::memcmp(head, "MThd", 4) == 0;
    if (!out.midi && std::memcmp(head, "FLhd", 4) == 0 && uint64_t(size) > kSniffStreamBytes) {
        out.streamed = true;  // read as it converts (its rack comes with the first reading)
        return true;
    }
    auto p = std::make_shared<FlpProject>();
    if (!readFlpFile(path, *p, err, true)) {
        err = out.name + ": " + err;
        return false;
    }
    out.project = p;
    // An FL project of SNIFF charts: its chart pattern for this difficulty, else the first.
    int pattern = kFlpWholeSong;
    if (!out.midi) {
        std::vector<int> charts;
        for (int c : flpChartPatterns(*p, true))
            for (const FlpPattern& q : p->patterns) {
                if (q.number != c) continue;
                std::vector<FlpNote> mine;
                for (const FlpNote& n : q.notes)
                    if (n.channel == p->chartChannel) mine.push_back(n);
                if (sniffChart(*p, mine)) charts.push_back(c);
            }
        if (!charts.empty()) {
            pattern = charts.front();
            for (int c : charts)
                if (!difficulty.empty() && equalsI(flpPatternLabel(*p, c), prettyName(difficulty))) pattern = c;
        }
    }
    sniffUsePattern(out, pattern);
    // A playlist of audio clips alone plays no notes: the first pattern with notes (P changes it).
    if (out.channels.empty() && pattern == kFlpWholeSong && !out.midi)
        for (int q : sniffPatterns(out))
            if (q != kFlpWholeSong) {
                sniffUsePattern(out, q);
                break;
            }
    sniffDefaultRoles(out);
    if (out.channels.empty()) {
        err = out.name + ": no notes";
        return false;
    }
    return true;
}

bool sniffToChart(const std::vector<SniffSource>& sources, const SniffOptions& opt, Chart& out, std::string& err, SniffInfo* info) {
    out = Chart();
    SniffInfo inf;
    // The song's tempo (SNIFF asks for it): as given, else the first file's.
    std::vector<TempoPoint> tempo = opt.tempo;
    if (tempo.empty()) {  // the first file's: a MIDI file's every tempo change (issue #233), else its BPM
        for (const SniffSource& s : sources)
            if (!(tempo = s.tempoMap()).empty()) break;
        if (tempo.empty()) tempo.push_back({0, 120.0, 0});
    }
    std::stable_sort(tempo.begin(), tempo.end(), [](const TempoPoint& a, const TempoPoint& b) { return a.timeMs < b.timeMs; });
    tempo.front().timeMs = 0;
    Chart grid;
    for (const TempoPoint& t : tempo) grid.tempo.push_back({t.timeMs, std::clamp(std::isfinite(t.bpm) ? t.bpm : 120.0, 1.0, 100000.0), 0});
    grid.finalize(grid.tempo.front().bpm);

    // When flpAccurate is set, FL Studio whole-song sources skip muted clips and
    // cut overlapping clips of the same pattern instead of stacking them.
    std::vector<std::map<int, std::vector<FlpNote>>> accNotes(sources.size());
    std::vector<bool> useAcc(sources.size(), false);
    if (opt.flpAccurate) {
        for (size_t i = 0; i < sources.size(); ++i) {
            const SniffSource& s = sources[i];
            if (s.midi || s.streamed || !s.project || s.pattern != kFlpWholeSong || !s.project->arranged()) continue;
            useAcc[i] = true;
            for (const auto& channel : s.channels) {
                if (channel.role == SniffRole::Off || channel.index < 0) continue;
                if (!accNotes[i].count(channel.index))
                    accNotes[i].emplace(channel.index, flpSongNotes(*s.project, channel.index, true));
            }
        }
    }
    auto chanNotes = [&](size_t i, const SniffChannel& c) -> const std::vector<FlpNote>* {
        if (useAcc[i]) {
            const auto it = accNotes[i].find(c.index);
            return it == accNotes[i].end() ? nullptr : &it->second;
        }
        return c.notes.get();
    };

    // Where each file starts: overlaid, or one after another.
    inf.startBeat.assign(sources.size(), 0.0);
    std::vector<double> firstBeat(sources.size(), 0), lastBeat(sources.size(), 0), span(sources.size(), 0);
    std::vector<uint64_t> counted(sources.size(), 0);
    for (size_t i = 0; i < sources.size(); ++i) {
        const SniffSource& s = sources[i];
        const double tpb = std::max(1.0, s.ticksPerBeat());
        for (const SniffChannel& c : s.channels) {
            const auto* cn = chanNotes(i, c);
            if (c.role == SniffRole::Off || !cn || cn->empty()) continue;
            const double f = cn->front().time / tpb, l = cn->back().time / tpb;
            firstBeat[i] = counted[i] ? std::min(firstBeat[i], f) : f;
            lastBeat[i] = counted[i] ? std::max(lastBeat[i], l) : l;
            counted[i] += cn->size();
        }
        if (useAcc[i]) {
            double end=0;
            for (const auto& channel : accNotes[i])
                for (const auto& n : channel.second)
                    end=std::max(end,(double(n.time)+double(std::max<uint32_t>(n.duration,1)))/tpb);
            span[i]=std::ceil(end/4.0-1e-9)*4.0;
        } else span[i] = s.lengthBeats();
    }
    if (sources.size() > 1) {
        std::vector<MergePart> parts(sources.size());
        for (size_t i = 0; i < sources.size(); ++i) {
            MergePart& m = parts[i];
            m.path = sources[i].path;
            m.name = sources[i].name;
            m.notes = counted[i];
            m.firstMs = grid.msAtBeat(firstBeat[i]);
            m.lastMs = grid.msAtBeat(lastBeat[i]);
            m.spanMs = grid.msAtBeat(span[i]);
            m.sections = size_t(span[i] / 4.0);
            m.ok = true;
        }
        const MergeMode how = opt.layout == 1 ? MergeMode::Overlay : opt.layout == 2 ? MergeMode::Append : detectMergeMode(parts);
        inf.appended = how == MergeMode::Append;
        double end = 0;
        for (size_t i = 0; i < sources.size(); ++i) {
            // A file starting again from 0 goes where the ones before it end.
            if (inf.appended && i > 0 && counted[i] && firstBeat[i] < end - 1e-6) inf.startBeat[i] = end;
            end = std::max(end, inf.startBeat[i] + std::max(span[i], lastBeat[i]));
        }
    }

    // The OPTIONS (issue #235), each first value SNIFF's own way.
    const int keys = std::clamp(opt.keys, 1, kSniffMaxKeys);
    const int holdsBy = std::clamp(opt.holds, 0, 2);
    const int minVel = std::clamp(opt.minVelocity, 0, 255);
    const double offset = std::isfinite(opt.offsetMs) ? std::clamp(opt.offsetMs, -3600000.0, 3600000.0) : 0.0;
    // A PLAYER or OPPONENT note the velocity cutoff keeps.
    auto kept = [&](const FlpNote& fn) { return minVel <= 1 || fn.velocity >= minVel; };
    // Balanced lanes: each side's pitches by how many notes they have, the
    // most first, each to the side's lane with the fewest notes yet.
    struct LaneTable {
        std::array<int32_t, 256> low;
        std::unordered_map<uint32_t, int32_t> high;
        LaneTable() { low.fill(-1); }
        int32_t find(uint32_t pitch) const {
            if (pitch < 256) return low[pitch];
            const auto it = high.find(pitch);
            return it == high.end() ? -1 : it->second;
        }
    };
    LaneTable table[2];
    if (opt.lanes == 1) {
        std::array<uint64_t, 256> low[2] = {};
        std::unordered_map<uint32_t, uint64_t> high[2];  // pitches past 255 (never in a MIDI file)
        for (size_t i = 0; i < sources.size(); ++i)
            for (const SniffChannel& c : sources[i].channels) {
                const auto* cn = chanNotes(i, c);
                if ((c.role != SniffRole::Player && c.role != SniffRole::Opponent) || !cn) continue;
                const int side = c.role == SniffRole::Player ? 1 : 0;
                for (const FlpNote& fn : *cn) {
                    if (!kept(fn)) continue;
                    if (fn.pitch < 256) ++low[side][fn.pitch];
                    else ++high[side][fn.pitch];
                }
            }
        for (int side = 0; side < 2; ++side) {
            std::vector<std::pair<uint32_t, uint64_t>> by(high[side].begin(), high[side].end());
            for (uint32_t k = 0; k < 256; ++k)
                if (low[side][k]) by.push_back({k, low[side][k]});
            std::sort(by.begin(), by.end(), [](const auto& a, const auto& b) { return a.second != b.second ? a.second > b.second : a.first < b.first; });
            std::vector<uint64_t> load(size_t(keys), 0);
            for (const auto& [pitch, count] : by) {
                const size_t lane = size_t(std::min_element(load.begin(), load.end()) - load.begin());
                load[lane] += count;
                if (pitch < 256) table[side].low[pitch] = int32_t(lane);
                else table[side].high[pitch] = int32_t(lane);
            }
        }
    }

    // The notes, and SNIFF's marks.
    struct Mark { double beat; uint32_t pitch; };
    std::vector<Mark> marks;
    // Each note and where it is, in beats. Until their times are worked out
    // (below), a note's time holds its hold and its length a tick, in beats.
    struct Pending { Note n; double beat; };
    std::vector<Pending> notes;
    double endBeat = 0;
    for (size_t i = 0; i < sources.size(); ++i) {
        const SniffSource& s = sources[i];
        if (s.streamed) {
            err = s.name + ": too big to read with other files (it converts alone)";
            return false;
        }
        const double tpb = std::max(1.0, s.ticksPerBeat());
        const int ppqn = std::max(1, s.ppqn());
        for (const SniffChannel& c : s.channels) {
            const auto* cn = chanNotes(i, c);
            if (c.role == SniffRole::Off || !cn) continue;
            for (const FlpNote& fn : *cn) {
                const double beat = inf.startBeat[i] + fn.time / tpb;
                Note n;
                double hold = 0;
                if (c.role == SniffRole::Keys) {
                    if (flpMarkPitch(fn.pitch)) {
                        if (fn.pitch != 56) marks.push_back({beat, fn.pitch});  // 56: a tempo change (the tempo lane gives those)
                        endBeat = std::max(endBeat, beat);
                        continue;
                    }
                    if (fn.pitch >= 48 && fn.pitch <= 51) n.side = 1, n.lane = uint16_t((fn.pitch - 48) % uint32_t(keys));
                    else if (fn.pitch >= 60 && fn.pitch <= 63) n.side = 0, n.lane = uint16_t((fn.pitch - 60) % uint32_t(keys));
                    else {
                        ++inf.skipped;
                        continue;
                    }
                    hold = holdTicks(fn, ppqn) / tpb;
                } else {
                    if (!kept(fn)) {
                        ++inf.quiet;
                        continue;
                    }
                    n.side = c.role == SniffRole::Player ? 1 : 0;
                    const int32_t mapped = opt.lanes == 1 ? table[n.side].find(fn.pitch) : -1;
                    n.lane = uint16_t(mapped >= 0 ? uint32_t(mapped) : fn.pitch % uint32_t(keys));
                    if (fn.flags & 0x10) n.flags |= kFlagAlt;  // a portamento note (as SNIFF's Rust version marks them)
                    hold = holdsBy == 0 ? holdTicks(fn, ppqn) / tpb : holdsBy == 1 ? double(fn.duration) / tpb : 0.0;
                }
                if (c.alt) n.flags |= kFlagAlt;
                n.time = hold;
                n.length = float(1.0 / tpb);
                notes.push_back({n, beat});
                endBeat = std::max(endBeat, beat + hold);
            }
        }
    }
    if (notes.empty()) {
        err = inf.quiet ? "no notes: every one is softer than the velocity cutoff (OPTIONS)"
                        : "no notes: give a channel with notes a role (PLAYER, OPPONENT or SNIFF KEYS)";
        return false;
    }
    std::stable_sort(marks.begin(), marks.end(), [](const Mark& a, const Mark& b) { return a.beat < b.beat; });
    if (opt.stacks == 1) {
        // Notes on one lane of a side at one tick: spread evenly inside the
        // tick (the first stays on it), so each comes on its own.
        std::stable_sort(notes.begin(), notes.end(), [](const Pending& a, const Pending& b) {
            if (a.beat != b.beat) return a.beat < b.beat;
            if (a.n.side != b.n.side) return a.n.side < b.n.side;
            return a.n.lane < b.n.lane;
        });
        for (size_t a = 0; a < notes.size();) {
            size_t b = a + 1;
            double tick = notes[a].n.length;
            while (b < notes.size() && notes[b].beat == notes[a].beat && notes[b].n.side == notes[a].n.side && notes[b].n.lane == notes[a].n.lane)
                tick = std::min(tick, double(notes[b++].n.length));
            for (size_t k = a + 1; k < b; ++k) notes[k].beat += tick * double(k - a) / double(b - a);
            inf.spread += b - a - 1;
            a = b;
        }
    }
    std::stable_sort(notes.begin(), notes.end(), [](const Pending& a, const Pending& b) { return a.beat < b.beat; });
    // Their times, and the offset (none before 0): a section takes a note by its time.
    for (Pending& p : notes) {
        const double hold = p.n.time;
        const double t0 = grid.msAtBeat(p.beat);
        const double t1 = hold > 0 ? grid.msAtBeat(p.beat + hold) : t0;
        p.n.time = std::max(0.0, t0 + offset);
        p.n.length = hold > 0 ? float(std::max(0.0, t1 + offset - p.n.time)) : 0.0f;
        if (offset != 0) {
            p.beat = grid.beatAt(p.n.time);
            endBeat = std::max(endBeat, grid.beatAt(p.n.time + p.n.length));
        } else {
            endBeat = std::max(endBeat, p.beat + hold);  // a spread note a little past its tick
        }
    }

    // Sections of four beats: the camera from the F3 / F#3 marks (SNIFF), or
    // with none to the side with more notes; A3 / A#3: alt for that section.
    const size_t nsec = size_t(std::floor(endBeat / 4.0 + 1e-9)) + 1;
    std::vector<int8_t> camera(nsec, -1);
    std::vector<uint8_t> altOpp(nsec, 0), altPlayer(nsec, 0);
    std::vector<std::array<uint64_t, 2>> per(nsec, {0, 0});
    auto secOf = [&](double beat) { return std::min(nsec - 1, size_t(std::max(0.0, std::floor(beat / 4.0 + 1e-9)))); };
    for (const Mark& m : marks) {
        const size_t sc = secOf(m.beat);
        switch (m.pitch) {
            case 53: camera[sc] = 1; ++inf.cameraMarks; break;  // F3: the player
            case 54: camera[sc] = 0; ++inf.cameraMarks; break;  // F#3: the opponent
            case 57: altOpp[sc] = 1; ++inf.altMarks; break;     // A3: the opponent's alt
            case 58: altPlayer[sc] = 1; ++inf.altMarks; break;  // A#3: the player's alt
            default: break;
        }
    }
    for (Pending& p : notes) {
        const size_t sc = secOf(p.beat);
        ++per[sc][p.n.side & 1];
        if ((p.n.side == 0 && altOpp[sc]) || (p.n.side == 1 && altPlayer[sc])) p.n.flags |= kFlagAlt;
    }
    const bool marked = inf.cameraMarks > 0;
    bool mustHit = true;
    const double bpm0 = grid.tempo.front().bpm;
    for (size_t sc = 0; sc < nsec; ++sc) {
        if (marked) {
            if (camera[sc] >= 0) mustHit = camera[sc] == 1;
        } else if (per[sc][0] + per[sc][1] > 0 || opt.emptyCamera != 1) {
            mustHit = !(per[sc][0] > per[sc][1]);  // the side with more notes (an empty section the player's, or as before: OPTIONS)
        }
        const double t = grid.msAtBeat(double(sc) * 4.0);
        out.sections.push_back({t, mustHit, false, altOpp[sc] != 0, 4, grid.bpmAt(t + 1e-6), {}});
        const uint8_t side = mustHit ? 1 : 0;
        if (out.focus.empty() || out.focus.back().side != side) out.focus.push_back({t, side});
    }
    out.notes.reserve(notes.size());
    for (const Pending& p : notes) out.notes.push_back(p.n);
    out.title = opt.title;
    out.player = opt.player.empty() ? "bf" : opt.player;
    out.opponent = opt.opponent.empty() ? "dad" : opt.opponent;
    out.gf = opt.gf;
    out.stage = opt.stage;
    out.keys = keys;
    out.speed = opt.speed > 0 ? opt.speed : clampv(bpm0 / 50.0, 0.5, 6.0);  // SNIFF's default scroll speed
    out.tempo = grid.tempo;
    out.rawNoteCount = out.notes.size();
    out.finalize(bpm0);
    // A hold shorter than a step is a tap (SNIFF).
    for (Note& n : out.notes)
        if (n.length > 0 && n.length < out.stepMs(n.time) * 0.999) n.length = 0;
    if (info) *info = std::move(inf);
    return true;
}

bool writeSniffJson(const std::string& path, const Chart& c, std::string& err,
                    const std::function<void(uint64_t)>& progress) {
    const Count listed = c.playerNotes + c.opponentNotes;
    if (listed > Count(uint64_t(1) << 31)) {
        err = listed.shown() + " notes: more than a JSON is written with (save it as .ghx, which lists any number of them)";
        return false;
    }
    // Sections: the chart's own, else four beats each over its length.
    struct Sec { double t0, beats, bpm; bool mustHit, alt, gf; };
    std::vector<Sec> secs;
    const double endMs = c.lengthMs + 1.0;
    if (!c.sections.empty()) {
        for (const SectionInfo& s : c.sections)
            secs.push_back({s.timeMs, s.beats > 0 ? s.beats : 4, s.bpm > 0 ? s.bpm : c.bpmAt(s.timeMs + 1e-6), s.mustHit, s.alt, s.gf});
    } else {
        for (double t = 0; t < endMs;) {
            const double bpm = c.bpmAt(t + 1e-6);
            secs.push_back({t, 4, bpm, c.focusAt(t + 1) == 1, false, false});
            t += 4 * 60000.0 / bpm;
        }
    }
    if (secs.empty()) secs.push_back({0, 4, c.tempo.empty() ? 120.0 : c.tempo.front().bpm, true, false, false});
    const auto close=[](FILE* file){std::fclose(file);};
    std::unique_ptr<FILE,decltype(close)> f(openWrite(path),close);
    if (!f) {
        err = "cannot write " + path;
        return false;
    }
    std::string o;
    o.reserve(1 << 20);
    bool ok = true;
    auto flush = [&](bool force) {
        if (o.size() < (size_t(1) << 20) && !force) return;
        ok = ok && std::fwrite(o.data(), 1, o.size(), f.get()) == o.size();
        o.clear();
    };
    const double bpm0 = secs.front().bpm;
    o += "{\"song\": {\n  \"song\": " + esc(c.title) + ",\n  \"bpm\": " + num(bpm0) + ",\n  \"speed\": " + num(c.speed) +
         ",\n  \"needsVoices\": true,\n  \"player1\": " + esc(c.player.empty() ? "bf" : c.player) + ",\n  \"player2\": " +
         esc(c.opponent.empty() ? "dad" : c.opponent) + ",\n  \"gfVersion\": " + esc(c.gf.empty() ? "gf" : c.gf);
    if (!c.stage.empty()) o += ",\n  \"stage\": " + esc(c.stage);
    // Not four lanes a side: their count, as the chart editor writes it (Leather Engine's keyCount, Extra Keys' mania).
    const int keys = std::max(1, c.keys);
    if (keys != 4) o += ",\n  \"keyCount\": " + std::to_string(keys) + ",\n  \"mania\": " + std::to_string(keys - 1);
    o += ",\n  \"events\": [],\n  \"notes\": [";
    auto at = [&](double ms) {
        return std::lower_bound(c.notes.begin(), c.notes.end(), ms, [](const Note& n, double t) { return n.time < t; });
    };
    uint64_t written=0;
    double prevBpm = bpm0;
    for (size_t i = 0; i < secs.size(); ++i) {
        if(progress && !(i&1023))progress(written);
        const Sec& s = secs[i];
        const bool change = std::fabs(s.bpm - prevBpm) > 1e-9;
        prevBpm = s.bpm;
        o += std::string(i ? "," : "") + "\n    {\"sectionBeats\": " + num(s.beats) + ", \"lengthInSteps\": " +
             std::to_string(int(std::lround(s.beats * 4))) + ", \"mustHitSection\": " + (s.mustHit ? "true" : "false") +
             ", \"changeBPM\": " + (change ? "true" : "false") + ", \"bpm\": " + num(s.bpm) + ", \"altAnim\": " +
             (s.alt ? "true" : "false") + ", \"gfSection\": " + (s.gf ? "true" : "false") + ", \"sectionNotes\": [";
        const auto from = i == 0 ? c.notes.begin() : at(s.t0);
        const auto to = i + 1 == secs.size() ? c.notes.end() : at(secs[i + 1].t0);
        bool first = true;
        for (auto it = from; it < to; ++it) {
            const Note& n = *it;
            const int data = (n.side == 1) == s.mustHit ? n.lane : n.lane + keys;
            std::string one = "[" + num(n.time) + ", " + std::to_string(data) + ", " + num(n.length);
            // Alt animation: the section's for the opponent; a note type otherwise (Psych's "Alt Animation").
            if ((n.flags & kFlagAlt) && !(n.side == 0 && s.alt)) one += ", \"Alt Animation\"";
            one += "]";
            const uint64_t times = std::max<uint64_t>(1, c.countOf(n).sat64());
            for (uint64_t k = 0; k < times; ++k) {
                o += first ? one : ", " + one;
                first = false;
                flush(false);
                if(progress && !(++written&1023))progress(written);
            }
        }
        o += "]}";
        flush(false);
    }
    o += "\n  ]\n}}\n";
    flush(true);
    if (std::fclose(f.release()) != 0) ok = false;
    if(progress)progress(written);
    if (!ok) err = "cannot write " + path;
    return ok;
}

}  // namespace gh
