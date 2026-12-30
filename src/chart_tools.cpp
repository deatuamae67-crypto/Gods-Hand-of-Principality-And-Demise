// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

#include "chart_tools.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <limits>
#include <map>
#include <numeric>
#include <string>
#include <unordered_set>

#include "chart.hpp"
#include "json.hpp"

namespace gh {
namespace edtools {
namespace {

// The notes from time a (included) to b (left out), as indices.
std::pair<size_t, size_t> span(const Notes& n, double a, double b) {
    auto lo = std::lower_bound(n.begin(), n.end(), a, [](const EdNote& e, double v) { return e.t < v; });
    auto hi = b <= a ? lo : std::lower_bound(lo, n.end(), b, [](const EdNote& e, double v) { return e.t < v; });
    return {size_t(lo - n.begin()), size_t(hi - n.begin())};
}

// The notes [lo, hi) replaced by `repl` (in any order): one merge, not a
// sort of the whole chart (millions of notes stay quick to edit).
void replaceSpan(Notes& notes, size_t lo, size_t hi, Notes& repl) {
    std::stable_sort(repl.begin(), repl.end(), before);
    notes.erase(notes.begin() + std::ptrdiff_t(lo), notes.begin() + std::ptrdiff_t(hi));
    const size_t mid = notes.size();
    notes.insert(notes.end(), repl.begin(), repl.end());
    std::inplace_merge(notes.begin(), notes.begin() + std::ptrdiff_t(mid), notes.end(), before);
}
void addSorted(Notes& notes, Notes& add) { replaceSpan(notes, notes.size(), notes.size(), add); }

// Where notes are (or have been put): a lane and a tenth of a millisecond,
// and the tenths on either side (copies worked out apart land a hair off).
struct Taken {
    std::unordered_set<uint64_t> s;
    static uint64_t key(int64_t tenth, int col) { return (uint64_t(tenth) << 16) | uint64_t(col & 0xFFFF); }
    void add(double t, int col) { s.insert(key(std::llround(t * 10.0), col)); }
    bool has(double t, int col) const {
        const int64_t b = std::llround(t * 10.0);
        for (int64_t d = -1; d <= 1; ++d)
            if (s.count(key(b + d, col))) return true;
        return false;
    }
};

// The same numbers on every system (std's distributions differ between
// libraries): SplitMix64.
struct Rng {
    uint64_t s;
    uint64_t next() {
        uint64_t z = (s += 0x9E3779B97F4A7C15ull);
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
        return z ^ (z >> 31);
    }
    int below(int n) { return n <= 1 ? 0 : int(next() % uint64_t(n)); }
};

// Threadripper's gridUnit: the smallest snap every note sits on.
double gridUnit(const Notes& notes, size_t lo, size_t hi, double start, double crochet) {
    auto fits = [&](double t, int m) {
        const double x = (t - start) / crochet * m;
        return std::fabs(x - std::round(x)) < 0.05;
    };
    static const int kSnaps[] = {1, 2, 3, 4, 6, 8, 12, 16, 24, 32, 48, 64, 96, 192};
    int d = 1;
    for (size_t i = lo; i < hi; ++i) {
        const double t = notes[i].t;
        if (fits(t, d)) continue;
        bool ok = false;
        for (int m : kSnaps) {
            if (!fits(t, m)) continue;
            d = d / std::gcd(d, m) * m;
            ok = 192 % d == 0;
            break;
        }
        if (!ok) return crochet / 192;
    }
    return crochet / d;
}

// Threadripper's randomLanes, for one side's notes (in time order).
std::vector<int> pickLanes(const Notes& notes, const std::vector<size_t>& side, int kc, Rng& rng) {
    const size_t len = side.size();
    std::vector<int> out(len, -1);
    if (len == 0) return out;
    std::vector<int> orig(len);
    for (size_t k = 0; k < len; ++k) orig[k] = notes[side[k]].col % kc;
    std::vector<int> laneCur(size_t(kc), -5), lanePrev(size_t(kc), -5), origCur(size_t(kc), -5), origPrev(size_t(kc), -5);
    std::vector<int> origLaneCur(size_t(kc), -1), origLanePrev(size_t(kc), -1);
    std::vector<double> busy(size_t(kc), -1e300);
    std::vector<int> pool;
    int chord = 0, prev = -1;
    size_t a = 0;
    while (a < len) {
        const double ct = notes[side[a]].t;
        size_t b = a + 1;
        while (b < len && notes[side[b]].t - ct < 0.001) ++b;
        ++chord;
        // The lane of the last chord again: a jack stays a jack.
        for (size_t k = a; k < b; ++k) {
            const int o = orig[k];
            if (prev < 0 || origPrev[size_t(o)] != prev) continue;
            const int lane = origLanePrev[size_t(o)];
            out[k] = lane;
            laneCur[size_t(lane)] = chord;
            origCur[size_t(o)] = chord;
            origLaneCur[size_t(o)] = lane;
        }
        for (size_t k = a; k < b; ++k) {
            if (out[k] >= 0) continue;
            const int o = orig[k];
            int lane = origCur[size_t(o)] == chord ? origLaneCur[size_t(o)] : -1;
            for (int tries = 0; lane < 0 && tries < 6; ++tries) {
                const int r = rng.below(kc);
                if (laneCur[size_t(r)] != chord && lanePrev[size_t(r)] != prev && busy[size_t(r)] <= ct) lane = r;
            }
            if (lane < 0) {
                int best = 1000000;
                pool.clear();
                for (int l = 0; l < kc; ++l) {
                    int c = 0;
                    if (laneCur[size_t(l)] == chord) c += 10000;
                    if (busy[size_t(l)] > ct) c += 1000;
                    if (lanePrev[size_t(l)] == prev) c += 100;
                    if (c < best) {
                        best = c;
                        pool.clear();
                    }
                    if (c == best) pool.push_back(l);
                }
                lane = pool[size_t(rng.below(int(pool.size())))];
            }
            out[k] = lane;
            laneCur[size_t(lane)] = chord;
            origCur[size_t(o)] = chord;
            origLaneCur[size_t(o)] = lane;
        }
        for (size_t k = a; k < b; ++k) {
            const double sl = notes[side[k]].len;
            if (sl >= 1 && ct + sl > busy[size_t(out[k])]) busy[size_t(out[k])] = ct + sl;
        }
        std::swap(lanePrev, laneCur);
        std::swap(origPrev, origCur);
        std::swap(origLanePrev, origLaneCur);
        prev = chord;
        a = b;
    }
    return out;
}

}  // namespace

void sortNotes(Notes& notes) { std::stable_sort(notes.begin(), notes.end(), before); }

std::vector<EdSection> sectionsOf(const Chart& c, double endMs) {
    std::vector<EdSection> out;
    constexpr size_t kMax = 200000;
    if (c.sections.empty()) {
        for (double t = 0; t < endMs && out.size() < kMax;) {
            EdSection s;
            s.bpm = c.bpmAt(t + 0.01);
            s.mustHit = c.focusAt(t + 1) == 1;
            out.push_back(s);
            t += 4 * 60000.0 / s.bpm;
        }
        return out;
    }
    const double first = c.sections.front().timeMs;
    for (double t = 0; t < first - 0.5 && out.size() < kMax;) {
        EdSection s;
        s.bpm = c.bpmAt(t + 0.01);
        s.mustHit = c.focusAt(t + 1) == 1;
        const double beatMs = 60000.0 / s.bpm;
        double end = std::min(first, t + 4 * beatMs);
        for (const TempoPoint& tp : c.tempo)
            if (tp.timeMs > t + 0.5 && tp.timeMs < end - 0.5) {
                end = tp.timeMs;
                break;
            }
        s.beats = (end - t) / beatMs;
        out.push_back(s);
        t = end;
    }
    for (const SectionInfo& si : c.sections) {
        EdSection s;
        s.mustHit = si.mustHit;
        s.gf = si.gf;
        s.altAnim = si.alt;
        s.beats = si.beats > 0 ? si.beats : 4;
        s.bpm = si.bpm > 0 ? si.bpm : c.bpmAt(si.timeMs + 0.01);
        s.extras = si.extras;  // its other keys (JS Engine's crossFade...), written back as they came
        out.push_back(s);
    }
    return out;
}

int Grid::at(double ms) const {
    const int n = count();
    if (n <= 0 || start.size() < size_t(n) + 1) return 0;
    const auto it = std::upper_bound(start.begin(), start.begin() + n, ms);
    return std::clamp(int(it - start.begin()) - 1, 0, n - 1);
}

double Grid::stepMs(int s) const {
    if (bpm.empty()) return 125.0;
    const double b = bpm[size_t(std::clamp(s, 0, count() - 1))];
    return 15000.0 / std::max(1e-6, b);
}

size_t clearSide(Notes& notes, double a, double b, int keys, int side) {
    const auto [lo, hi] = span(notes, a, b);
    const auto first = notes.begin() + std::ptrdiff_t(lo), last = notes.begin() + std::ptrdiff_t(hi);
    const auto keep = std::remove_if(first, last, [&](const EdNote& n) { return onSide(n, keys, side); });
    const size_t gone = size_t(last - keep);
    notes.erase(keep, last);
    return gone;
}

size_t setSideType(Notes& notes, double a, double b, int keys, int side, uint16_t type) {
    const auto [lo, hi] = span(notes, a, b);
    size_t n = 0;
    for (size_t i = lo; i < hi; ++i)
        if (onSide(notes[i], keys, side)) {
            notes[i].type = type;
            ++n;
        }
    return n;
}

size_t duet(Notes& notes, double a, double b, int keys) {
    const auto [lo, hi] = span(notes, a, b);
    Taken taken;
    for (size_t i = lo; i < hi; ++i) taken.add(notes[i].t, notes[i].col);
    Notes add;
    for (size_t i = lo; i < hi; ++i) {
        EdNote c = notes[i];
        c.col = uint16_t(c.col >= keys ? c.col - keys : c.col + keys);
        c.sel = false;
        if (taken.has(c.t, c.col)) continue;
        taken.add(c.t, c.col);
        add.push_back(c);
    }
    addSorted(notes, add);
    return add.size();
}

size_t flip(Notes& notes, double a, double b, double beatMs) {
    const auto [lo, hi] = span(notes, a - 0.5, b - 0.5);
    if (lo == hi || !(beatMs > 0)) return 0;
    const double pivot = a + b - gridUnit(notes, lo, hi, a, beatMs);
    Notes moved(notes.begin() + std::ptrdiff_t(lo), notes.begin() + std::ptrdiff_t(hi));
    for (EdNote& n : moved) n.t = std::max(pivot - n.t - std::max(0.0, n.len), a);
    replaceSpan(notes, lo, hi, moved);
    return moved.size();
}

size_t randomLanes(Notes& notes, double a, double b, int keys, uint64_t seed) {
    if (keys < 2) return 0;
    const auto [lo, hi] = span(notes, a, b);
    std::vector<size_t> left, right;
    for (size_t i = lo; i < hi; ++i)
        if (notes[i].col < 2 * keys) (notes[i].col < keys ? left : right).push_back(i);
    if (left.empty() && right.empty()) return 0;
    Rng rng{seed};
    const std::vector<int> first = pickLanes(notes, left, keys, rng);
    bool duo = left.size() == right.size() && !right.empty();
    for (size_t k = 0; duo && k < right.size(); ++k)
        if (std::fabs(notes[left[k]].t - notes[right[k]].t) > 0.001 || notes[left[k]].col != notes[right[k]].col - keys) duo = false;
    const std::vector<int> second = duo ? first : pickLanes(notes, right, keys, rng);
    Notes moved(notes.begin() + std::ptrdiff_t(lo), notes.begin() + std::ptrdiff_t(hi));
    for (size_t k = 0; k < left.size(); ++k) moved[left[k] - lo].col = uint16_t(first[k]);
    for (size_t k = 0; k < right.size(); ++k) moved[right[k] - lo].col = uint16_t(keys + second[k]);
    replaceSpan(notes, lo, hi, moved);
    return left.size() + right.size();
}

size_t addJacks(Notes& notes, double a, double b, double gapMs, int amount, double endMs) {
    if (amount < 1 || !(gapMs > 0)) return 0;
    const auto [lo, hi] = span(notes, a, b);
    Taken taken;
    const auto [l2, h2] = span(notes, a - 1.0, b + gapMs * amount + 1.0);
    for (size_t i = l2; i < h2; ++i) taken.add(notes[i].t, notes[i].col);
    Notes add;
    for (size_t i = lo; i < hi; ++i)
        for (int j = 1; j <= amount; ++j) {
            EdNote c = notes[i];
            c.t = notes[i].t + gapMs * j;
            c.len = 0;
            c.sel = false;
            if (c.t >= endMs) break;
            if (taken.has(c.t, c.col)) continue;
            taken.add(c.t, c.col);
            add.push_back(c);
        }
    addSorted(notes, add);
    return add.size();
}

size_t stretch(Notes& notes, double a, double b, double by, const Grid& g) {
    if (!(by > 0) || g.count() == 0) return 0;
    const auto [lo, hi] = span(notes, a, b);
    Notes moved(notes.begin() + std::ptrdiff_t(lo), notes.begin() + std::ptrdiff_t(hi));
    for (EdNote& n : moved) {
        const double st = g.start[size_t(g.at(n.t))];
        n.t = std::max(0.0, st + (n.t - st) * by);
        if (n.len > 0) n.len *= by;
    }
    replaceSpan(notes, lo, hi, moved);
    return moved.size();
}

size_t shiftSteps(Notes& notes, double a, double b, double steps, const Grid& g) {
    const auto [lo, hi] = span(notes, a, b);
    Notes moved(notes.begin() + std::ptrdiff_t(lo), notes.begin() + std::ptrdiff_t(hi));
    for (EdNote& n : moved) n.t = std::max(0.0, n.t + steps * g.stepMs(g.at(n.t)));
    replaceSpan(notes, lo, hi, moved);
    return moved.size();
}

size_t shiftLanes(Notes& notes, double a, double b, int by, int keys, bool cap) {
    if (by == 0 || keys < 1) return 0;
    const auto [lo, hi] = span(notes, a, b);
    const long long total = 2LL * keys;
    Notes moved(notes.begin() + std::ptrdiff_t(lo), notes.begin() + std::ptrdiff_t(hi));
    for (EdNote& n : moved) {
        const long long lane = n.col;
        if (cap) {
            const long long side = lane - lane % keys;
            n.col = uint16_t(side + ((lane - side + by) % keys + keys) % keys);
        } else {
            n.col = uint16_t(((lane + by) % total + total) % total);
        }
    }
    replaceSpan(notes, lo, hi, moved);
    return moved.size();
}

size_t duplicate(Notes& notes, double a, double b, long long copies, double steps, const Grid& g, size_t maxAdd) {
    const auto [lo, hi] = span(notes, a, b);
    if (copies < 1 || lo == hi) return 0;
    // Every note the same number of copies: as many as fit in maxAdd.
    copies = std::min<long long>(copies, (long long)(maxAdd / (hi - lo)));
    Notes add;
    for (size_t i = lo; i < hi; ++i) {
        const double gap = steps * g.stepMs(g.at(notes[i].t));
        for (long long c = 1; c <= copies; ++c) {
            EdNote n = notes[i];
            n.t = std::max(0.0, notes[i].t + gap * double(c));
            n.sel = false;
            add.push_back(n);
        }
    }
    addSorted(notes, add);
    return add.size();
}

size_t duplicateSelected(Notes& notes, long long copies, double steps, const Grid& g, size_t maxAdd) {
    size_t sel = 0;
    for (const EdNote& n : notes) sel += n.sel ? 1 : 0;
    if (copies < 1 || sel == 0) return 0;
    copies = std::min<long long>(copies, (long long)(maxAdd / sel));
    Notes add;
    for (const EdNote& src : notes) {
        if (!src.sel) continue;
        const double gap = steps * g.stepMs(g.at(src.t));
        for (long long c = 1; c <= copies; ++c) {
            EdNote n = src;
            n.t = std::max(0.0, src.t + gap * double(c));
            n.sel = false;
            add.push_back(n);
        }
    }
    addSorted(notes, add);
    return add.size();
}

double tuneHz(int semitone, int octave) {
    const int midi = 12 * (octave + 1) + std::clamp(semitone, 0, 11);
    return 440.0 * std::pow(2.0, (midi - 69) / 12.0);
}

std::string tuneName(int semitone, int octave) {
    static const char* names[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
    return std::string(names[std::clamp(semitone, 0, 11)]) + std::to_string(octave);
}

double tunedSpam(Notes& notes, double t0, double lenMs, double hz, int col, size_t maxAdd) {
    if (!(hz > 0) || !(lenMs > 0) || col < 0) return 0;
    const double gap = 1000.0 / hz;
    const double total = std::floor(lenMs / gap - 1e-9) + 1;  // notes from t0 on, before t0 + lenMs
    Notes add;
    double made = 0;
    for (double j = 0; j < total && add.size() < maxAdd;) {
        // The note j and those after it within its millisecond: one stack.
        const double inMs = std::min(total - j, std::floor((1.0 - 1e-9) / gap) + 1);
        EdNote n;
        n.t = t0 + gap * j;
        n.col = uint16_t(col);
        n.stack = uint32_t(inMs);
        add.push_back(n);
        made += inMs;
        j += inMs;
    }
    addSorted(notes, add);
    return made;
}

// ---------------------------------------------------------------- patterns
const std::vector<PatternPreset>& patternPresets() {
    static const std::vector<PatternPreset> kPresets = {
        {"Stairs up", "LDUR"},      {"Stairs down", "RUDL"},      {"Zigzag", "LDURUD"},  {"Cross", "LUDR"},
        {"Split", "LRDU"},          {"Trill", "LR"},              {"Inner trill", "DU"}, {"Jacks", "L"},
        {"Long roll", "LDURLDURLDURLDUR"}, {"Bounce", "LDURRUDL"}, {"Custom", ""},
    };
    return kPresets;
}

bool setPattern(SpamPattern& p, std::string_view letters) {
    int n = 0;
    uint8_t steps[16] = {};
    for (char c : letters) {
        const char u = char(std::toupper((unsigned char)c));
        const int lane = u == 'L' ? 0 : u == 'D' ? 1 : u == 'U' ? 2 : u == 'R' ? 3 : -1;
        if (lane < 0 || n >= 16) continue;
        steps[n++] = uint8_t(lane);
    }
    if (n == 0) return false;
    for (int i = 0; i < 16; ++i) p.steps[i] = steps[i % n];
    p.length = n;
    return true;
}

std::string patternText(const SpamPattern& p) {
    static const char kLetters[] = "LDUR";
    std::string s;
    for (int i = 0; i < std::clamp(p.length, 1, 16); ++i) {
        if (i) s += ' ';
        s += kLetters[p.steps[i] & 3];
    }
    return s;
}

std::string patternLetters(const SpamPattern& p) {
    std::string s = patternText(p);
    s.erase(std::remove(s.begin(), s.end(), ' '), s.end());
    return s;
}

void reversePattern(SpamPattern& p) {
    const int len = std::clamp(p.length, 1, 16);
    std::reverse(p.steps, p.steps + len);
}

void mirrorPattern(SpamPattern& p) {
    for (uint8_t& s : p.steps) s = uint8_t(3 - (s & 3));
}

int patternLane(const SpamPattern& p, int col, int keys, double k) {
    keys = std::max(1, keys);
    const int len = std::clamp(p.length, 1, 16);
    const int side = col / keys, lane0 = col % keys;
    const int step = int(std::fmod(std::max(0.0, std::floor(k)), double(len)));
    const int off = int(p.steps[step] & 3) - int(p.steps[0] & 3);
    return side * keys + ((lane0 + off) % keys + keys) % keys;
}

namespace {
// The ramp's ratio of a gap to the one before, as a logarithm (0: even gaps).
double rampLog(const SpamPattern& p, double intervals) {
    if (!(p.endGapPct > 0) || !(intervals >= 2)) return 0;
    return std::log(std::clamp(p.endGapPct, 1.0, 100.0) / 100.0) / (intervals - 1);
}
// The note whose time after the first is dt (patternTime's inverse), as a real index.
double patternIndex(const SpamPattern& p, double m, double gap, double dt) {
    const double lnd = rampLog(p, m);
    if (lnd == 0) return dt / gap;
    // dt = gap m (e^(k lnd) - 1) / (e^(m lnd) - 1)
    return std::log1p(dt / (gap * m) * std::expm1(m * lnd)) / lnd;
}
}  // namespace

double patternTime(const SpamPattern& p, double m, double gap, double k) {
    const double lnd = rampLog(p, m);
    if (lnd == 0) return gap * k;
    // The gaps g, g d, g d^2 ... over the span gap * m: note k after the first by
    // g (1 - d^k) / (1 - d), expm1 keeping it exact when d is close to 1.
    return gap * m * std::expm1(k * lnd) / std::expm1(m * lnd);
}

double patternSpam(Notes& notes, const EdNote& first, double m, double gap, const SpamPattern& p, int keys, size_t maxAdd,
                   void (*setCount)(EdNote&, double, void*), void* ctx, bool* cut) {
    if (cut) *cut = false;
    if (!(m >= 1) || !(gap > 0) || keys < 1) return 0;
    const int len = std::clamp(p.length, 1, 16);
    const double span = patternTime(p, m, gap, m);
    Notes add;
    double made = 0;
    bool full = false;
    // The notes r, r + len, r + 2 len ...: one step of the pattern, one lane.
    for (int r = 1; r <= len && double(r) <= m && !full; ++r) {
        EdNote n = first;
        n.sel = false;
        n.len = 0;
        n.big = 0;
        n.stack = 1;
        n.col = uint16_t(patternLane(p, first.col, keys, r));
        const double count = std::floor((m - double(r)) / double(len)) + 1;  // the notes of this step
        for (double j = 0; j < count;) {
            if (add.size() >= maxAdd) {
                full = true;
                break;
            }
            const double k = double(r) + double(len) * j;
            const double dt = patternTime(p, m, gap, k);
            // It and this step's notes after it within its millisecond: one stack.
            const double kEnd = dt + 1.0 >= span ? m : patternIndex(p, m, gap, dt + 1.0 - 1e-9);
            const double inMs = std::clamp(std::floor((kEnd - k) / double(len) + 1e-9) + 1, 1.0, count - j);
            n.t = first.t + dt;
            if (setCount) setCount(n, inMs, ctx);
            else n.stack = uint32_t(std::min(inMs, 4294967295.0));
            add.push_back(n);
            made += inMs;
            j += inMs;
        }
    }
    if (cut) *cut = full;
    addSorted(notes, add);
    return made;
}

std::vector<size_t> patternNotes(const Notes& notes, size_t at, double m, double gap, const SpamPattern& p, int keys, int cycles) {
    std::vector<size_t> found;
    if (at >= notes.size() || !(gap > 0)) return found;
    const EdNote& first = notes[at];
    const int len = std::clamp(p.length, 1, 16);
    const double steps = double(std::clamp(cycles, 1, 64)) * double(len);
    const double last = m >= 1 ? std::min(steps - 1, m) : steps - 1;
    const double total = std::max(m, last);  // the spam the times are worked out for
    found.push_back(at);
    for (double k = 1; k <= last; ++k) {
        const double dt = patternTime(p, total, gap, k);
        const double tol = std::max(0.5 * (dt - patternTime(p, total, gap, k - 1)), 1e-6);
        const int col = patternLane(p, first.col, keys, k);
        const double t = first.t + dt;
        const auto [lo, hi] = span(notes, t - tol, t + tol + 1e-9);
        size_t best = notes.size();
        for (size_t i = lo; i < hi; ++i)
            if (notes[i].col == col && std::find(found.begin(), found.end(), i) == found.end() &&
                (best == notes.size() || std::fabs(notes[i].t - t) < std::fabs(notes[best].t - t)))
                best = i;
        if (best != notes.size()) found.push_back(best);
    }
    std::sort(found.begin(), found.end());
    return found;
}

void eraseNotes(Notes& notes, const std::vector<size_t>& sorted) {
    if (sorted.empty()) return;
    size_t w = sorted.front(), k = 0;
    for (size_t i = sorted.front(); i < notes.size(); ++i) {
        if (k < sorted.size() && sorted[k] == i) {
            ++k;
            continue;
        }
        notes[w++] = notes[i];
    }
    notes.resize(w);
}

Unstacked removeStacked(Notes& notes, double a, double b, double ms) {
    Unstacked r;
    const auto [lo, hi] = span(notes, a, b);
    int maxCol = 0;
    for (size_t i = lo; i < hi; ++i) maxCol = std::max(maxCol, int(notes[i].col));
    std::vector<double> last(size_t(maxCol) + 1, -1e300);
    const double gap = std::max(ms, 0.001);
    size_t w = lo;
    for (size_t i = lo; i < hi; ++i) {
        EdNote n = notes[i];
        double& prev = last[n.col];
        if (prev > -1e299 && n.t - prev <= gap) {
            ++r.removed;
            continue;
        }
        prev = n.t;
        if (n.stack != 1) {
            n.stack = 1;
            n.big = 0;
            ++r.flattened;
        }
        notes[w++] = n;
    }
    notes.erase(notes.begin() + std::ptrdiff_t(w), notes.begin() + std::ptrdiff_t(hi));
    return r;
}

bool repeatSections(Notes& notes, std::vector<EdSection>& sections, const Grid& g, int back, int first, int last, int keys,
                    bool swap, int flags) {
    const int n = std::min(g.count(), int(sections.size()));
    if (back < 1 || first - back < 0 || first >= n) return false;
    last = std::min(last, n - 1);
    if (last < first) return false;
    std::map<int, Notes> made;  // the sections filled so far (a later one may copy them)
    for (int at = first; at <= last; ++at) {
        const int src = at - back;
        Notes copy;
        if (auto it = made.find(src); it != made.end()) {
            copy = it->second;
        } else {
            const auto [lo, hi] = span(notes, g.start[size_t(src)] - 0.5, g.start[size_t(src) + 1] - 0.5);
            copy.assign(notes.begin() + std::ptrdiff_t(lo), notes.begin() + std::ptrdiff_t(hi));
        }
        // Timed to this section's tempo: a beat of the source is a beat here.
        const double ratio = g.bpm[size_t(src)] > 0 && g.bpm[size_t(at)] > 0 ? g.bpm[size_t(src)] / g.bpm[size_t(at)] : 1.0;
        for (EdNote& c : copy) {
            c.t = g.start[size_t(at)] + (c.t - g.start[size_t(src)]) * ratio;
            c.len *= ratio;
            c.sel = false;
            if (swap && c.col < 2 * keys) c.col = uint16_t(c.col >= keys ? c.col - keys : c.col + keys);
        }
        made[at] = std::move(copy);
        EdSection& to = sections[size_t(at)];
        const EdSection& from = sections[size_t(src)];
        to.mustHit = flags < 0 ? from.mustHit : (flags & 1) != 0;
        to.gf = flags < 0 ? from.gf : (flags & 2) != 0;
        to.altAnim = from.altAnim;
    }
    const auto [lo, hi] = span(notes, g.start[size_t(first)] - 0.5, g.start[size_t(last) + 1] - 0.5);
    Notes all;
    for (auto& [s, v] : made) all.insert(all.end(), v.begin(), v.end());
    replaceSpan(notes, lo, hi, all);
    return true;
}

namespace {
// The copies' length from source notes in time order.
template <class It>
double echoLengthOf(It lo, It hi, double stepMs, double lengthSteps) {
    if (lo == hi) return 0;
    if (lengthSteps > 0) return lengthSteps * stepMs;
    double minGap = -1;
    for (It i = lo + 1; i < hi; ++i) {
        const double d = i->t - (i - 1)->t;
        if (d > 0.5 && (minGap < 0 || d < minGap)) minGap = d;
    }
    return ((hi - 1)->t - lo->t) + (minGap > 0 ? minGap : stepMs);
}
Notes selectedOf(const Notes& notes) {
    Notes src;
    for (const EdNote& n : notes)
        if (n.sel) src.push_back(n);
    return src;
}
EchoResult echoOf(Notes& notes, const Notes& src, double stepMs, double endMs, int keys, const EchoOptions& o, size_t maxAdd);
}  // namespace

double echoLength(const Notes& notes, double a, double b, double stepMs, double lengthSteps) {
    const auto [lo, hi] = span(notes, a, b);
    return echoLengthOf(notes.begin() + std::ptrdiff_t(lo), notes.begin() + std::ptrdiff_t(hi), stepMs, lengthSteps);
}

double echoLengthSelected(const Notes& notes, double stepMs, double lengthSteps) {
    const Notes src = selectedOf(notes);
    return echoLengthOf(src.begin(), src.end(), stepMs, lengthSteps);
}

EchoResult echo(Notes& notes, double a, double b, double stepMs, double endMs, int keys, const EchoOptions& o, size_t maxAdd) {
    const auto [lo, hi] = span(notes, a, b);
    if (double(hi - lo) * double(std::max(o.copies, 1LL)) > double(maxAdd)) {
        EchoResult r;
        r.source = hi - lo;
        r.tooMany = true;
        return r;
    }
    const Notes src(notes.begin() + std::ptrdiff_t(lo), notes.begin() + std::ptrdiff_t(hi));
    return echoOf(notes, src, stepMs, endMs, keys, o, maxAdd);
}

EchoResult echoSelected(Notes& notes, double stepMs, double endMs, int keys, const EchoOptions& o, size_t maxAdd) {
    const Notes src = selectedOf(notes);
    return echoOf(notes, src, stepMs, endMs, keys, o, maxAdd);
}

namespace {
EchoResult echoOf(Notes& notes, const Notes& src, double stepMs, double endMs, int keys, const EchoOptions& o, size_t maxAdd) {
    EchoResult r;
    r.source = src.size();
    if (src.empty() || o.copies < 1 || keys < 1) return r;
    if (double(r.source) * double(o.copies) > double(maxAdd)) {
        r.tooMany = true;
        return r;
    }
    const double len = echoLengthOf(src.begin(), src.end(), stepMs, o.lengthSteps);
    const double gap = o.gapSteps * stepMs, holdMin = stepMs / 12.0, first = src.front().t;
    const long long k = keys, total = 2LL * keys;
    Taken taken;
    if (o.skipTaken) {  // what is there already, from the first source note to where the echo can end
        double scale = 1, end = first + len;
        for (long long c = 1; c <= o.copies && end < endMs; ++c) {
            scale *= o.ratio;
            end += gap + len * scale;
            if (!(len * scale > 0)) break;
        }
        const auto [l2, h2] = span(notes, first - 1.0, std::min(end, endMs) + 1.0);
        for (size_t i = l2; i < h2; ++i) taken.add(notes[i].t, notes[i].col);
    }
    Notes add;
    double scale = 1, nextStart = first + len;
    for (long long c = 1; c <= o.copies; ++c) {
        const double copyStart = nextStart + gap;
        scale *= o.ratio;
        nextStart = copyStart + len * scale;
        if (!(len * scale > 0)) break;
        const bool odd = c % 2 == 1;
        for (const EdNote& note : src) {
            double t = copyStart + (note.t - first) * scale;
            if (o.snap && o.snapMs > 0) t = o.snapBase + std::round((t - o.snapBase) / o.snapMs) * o.snapMs;
            if (t >= endMs) {
                r.hitEnd = true;
                break;
            }
            long long lane = note.col, local = lane % k;
            const long long side = lane - local;
            if (o.lanes == 1 || (o.lanes == 2 && odd)) local = k - 1 - local;
            else if (o.lanes == 3 && o.cap) local = ((local + (long long)o.shift * c) % k + k) % k;
            lane = side + local;
            if (o.lanes == 3 && !o.cap) lane = ((lane + (long long)o.shift * c) % total + total) % total;
            if (o.side == 1 || (o.side == 2 && odd)) lane = (lane + k) % total;
            if (o.skipTaken) {
                if (taken.has(t, int(lane))) {
                    ++r.skipped;
                    continue;
                }
                taken.add(t, int(lane));
            }
            EdNote n = note;
            n.t = t;
            n.col = uint16_t(lane);
            n.sel = false;
            if (n.len > 0) {
                if (o.holds == 0) {
                    n.len *= scale;
                    if (n.len < holdMin) n.len = 0;
                } else if (o.holds == 1) {
                    const double room = nextStart - t;
                    if (n.len > room) n.len = room > holdMin ? room : 0;
                } else {
                    n.len = 0;
                }
            }
            add.push_back(n);
        }
        r.endMs = nextStart;
        if (r.hitEnd) break;
    }
    addSorted(notes, add);
    r.added = add.size();
    return r;
}
}  // namespace

// ---------------------------------------------------------------- events --
namespace {
using K = FieldKind;
const EventField kHey[] = {{"Who", 1, -1, K::Choice, "Both=|BF|GF", "", false},
                           {"Seconds", 2, -1, K::Seconds, nullptr, "0.6", true}};
const EventField kGfSpeed[] = {{"Beats a bop", 1, -1, K::Number, nullptr, "1", false}};
const EventField kAddZoom[] = {{"Game zoom", 1, -1, K::Number, nullptr, "0.015", false},
                               {"HUD zoom", 2, -1, K::Number, nullptr, "0.03", false}};
const EventField kSetZoom[] = {{"Zoom", 1, -1, K::Text, nullptr, "default", false}};
const EventField kTweenZoom[] = {{"Zoom", 1, -1, K::Text, nullptr, "default", false},
                                 {"Seconds", 2, 0, K::Seconds, nullptr, "0", true},
                                 {"Ease", 2, 1, K::Choice, "", "linear", false}};
const EventField kBopping[] = {{"Beats between", 1, -1, K::Number, nullptr, "4", false},
                               {"Strength", 2, -1, K::Number, nullptr, "1", false}};
const EventField kTwist[] = {{"Strength", 1, -1, K::Number, nullptr, "0", false},
                             {"Twist", 2, -1, K::Choice, "Off=0|On=1", "0", false}};
const EventField kFollow[] = {{"X", 1, -1, K::Number, nullptr, "", false}, {"Y", 2, -1, K::Number, nullptr, "", false}};
const EventField kShake[] = {{"Camera seconds", 1, 0, K::Seconds, nullptr, "0", true},
                             {"Camera strength", 1, 1, K::Number, nullptr, "0", false},
                             {"HUD seconds", 2, 0, K::Seconds, nullptr, "0", false},
                             {"HUD strength", 2, 1, K::Number, nullptr, "0", false}};
const EventField kPlayAnim[] = {{"Animation", 1, -1, K::Text, nullptr, "", false},
                                {"Character", 2, -1, K::Choice, "Dad|BF|GF", "Dad", false}};
const EventField kAltIdle[] = {{"Character", 1, -1, K::Choice, "BF|GF|Dad", "Dad", false},
                               {"Suffix", 2, -1, K::Text, nullptr, "", false}};
const EventField kChangeChar[] = {{"Character", 1, -1, K::Choice, "BF|GF|Dad", "BF", false},
                                  {"New character", 2, -1, K::Text, nullptr, "", false}};
const EventField kScroll[] = {{"Multiplier", 1, -1, K::Number, nullptr, "1", false},
                              {"Seconds", 2, -1, K::Seconds, nullptr, "0", true}};
const EventField kMultiplier[] = {{"Notes a hit", 1, -1, K::Number, nullptr, "1", false},
                                  {"Side", 2, -1, K::Choice, "Both=|Opponent=1|Player=2", "", false}};
const EventField kFakeLen[] = {{"Seconds shown", 1, -1, K::Number, nullptr, "", false},
                               {"Tween", 2, -1, K::Choice, "No=|Yes=true", "", false}};
const EventField kSongName[] = {{"Name", 1, -1, K::Text, nullptr, "", false}};
const EventField kCredits[] = {{"Title", 1, -1, K::Text, nullptr, "", false}, {"Composers", 2, -1, K::Text, nullptr, "", false}};
const EventField kPopup[] = {{"Title", 1, -1, K::Text, nullptr, "", false}, {"Message", 2, -1, K::Text, nullptr, "", false}};
const EventField kRainbow[] = {{"Last step", 1, -1, K::EndStep, nullptr, "0", true}, {"Speed", 2, -1, K::Number, nullptr, "1", false}};
const EventField kBotSpeeds[] = {{"Drain speed", 1, -1, K::Number, nullptr, "1", false},
                                 {"Refill speed", 2, -1, K::Number, nullptr, "1", false}};
const EventField kSetProp[] = {{"Property", 1, -1, K::Text, nullptr, "", false}, {"Value", 2, -1, K::Text, nullptr, "", false}};
const EventField kSound[] = {{"Sound", 1, -1, K::Text, nullptr, "", false}, {"Volume", 2, -1, K::Number, nullptr, "1", false}};
const EventField kPhilly[] = {{"Glow", 1, -1, K::Choice, "Off=0|On=1|New colour=2", "0", false}};
const EventField kSpotlight[] = {{"Light", 1, -1, K::Choice, "Off=0|On=1|Dad=2|BF=3", "0", false}};
const EventField kNone[] = {{"", 0, -1, K::Text, nullptr, "", false}};

struct Schema {
    const char* name;
    const EventField* fields;
    size_t n;
};
#define GH_SCHEMA(name, arr) {name, arr, sizeof(arr) / sizeof(arr[0])}
const Schema kSchemas[] = {
    GH_SCHEMA("Hey!", kHey),
    GH_SCHEMA("Set GF Speed", kGfSpeed),
    GH_SCHEMA("Add Camera Zoom", kAddZoom),
    GH_SCHEMA("Set Camera Zoom", kSetZoom),
    GH_SCHEMA("Tween Camera Zoom", kTweenZoom),
    GH_SCHEMA("Camera Bopping", kBopping),
    {"Enable Camera Bop", kNone, 0},
    {"Disable Camera Bop", kNone, 0},
    GH_SCHEMA("Camera Twist", kTwist),
    GH_SCHEMA("Camera Follow Pos", kFollow),
    GH_SCHEMA("Screen Shake", kShake),
    GH_SCHEMA("Play Animation", kPlayAnim),
    GH_SCHEMA("Alt Idle Animation", kAltIdle),
    GH_SCHEMA("Change Character", kChangeChar),
    GH_SCHEMA("Change Scroll Speed", kScroll),
    GH_SCHEMA("Change Note Multiplier", kMultiplier),
    GH_SCHEMA("Fake Song Length", kFakeLen),
    GH_SCHEMA("Change Song Name", kSongName),
    GH_SCHEMA("Credits Popup", kCredits),
    GH_SCHEMA("Popup", kPopup),
    GH_SCHEMA("Popup (No Pause)", kPopup),
    GH_SCHEMA("Windows Notification", kPopup),
    GH_SCHEMA("Rainbow Eyesore", kRainbow),
    {"Enable Bot Energy", kNone, 0},
    {"Disable Bot Energy", kNone, 0},
    GH_SCHEMA("Set Bot Energy Speeds", kBotSpeeds),
    GH_SCHEMA("Set Property", kSetProp),
    GH_SCHEMA("Play Sound", kSound),
    GH_SCHEMA("Philly Glow", kPhilly),
    {"Kill Henchmen", kNone, 0},
    {"BG Freaks Expression", kNone, 0},
    {"Trigger BG Ghouls", kNone, 0},
    GH_SCHEMA("Dadbattle Spotlight", kSpotlight),
};
#undef GH_SCHEMA

std::string trimmed(std::string_view s) {
    size_t a = 0, b = s.size();
    while (a < b && (s[a] == ' ' || s[a] == '\t')) ++a;
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t')) --b;
    return std::string(s.substr(a, b - a));
}
bool sameNoCase(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        char x = a[i], y = b[i];
        if (x >= 'A' && x <= 'Z') x = char(x - 'A' + 'a');
        if (y >= 'A' && y <= 'Z') y = char(y - 'A' + 'a');
        if (x != y) return false;
    }
    return true;
}
// "Label=value" (or "Label", its own value) options of a Choice.
std::vector<std::pair<std::string, std::string>> options(const EventField& f) {
    std::vector<std::pair<std::string, std::string>> o;
    if (f.kind != FieldKind::Choice) return o;
    if (!f.choices || !*f.choices) {  // the easings
        for (const std::string& e : easeNames()) o.push_back({e, e});
        return o;
    }
    std::string_view s(f.choices);
    while (true) {
        const size_t bar = s.find('|');
        const std::string_view item = s.substr(0, bar);
        const size_t eq = item.find('=');
        if (eq == std::string_view::npos) o.push_back({std::string(item), std::string(item)});
        else o.push_back({std::string(item.substr(0, eq)), std::string(item.substr(eq + 1))});
        if (bar == std::string_view::npos) break;
        s.remove_prefix(bar + 1);
    }
    return o;
}
}  // namespace

const EventField* eventFields(std::string_view name, size_t& n) {
    for (const Schema& s : kSchemas)
        if (name == s.name) {
            n = s.n;
            return s.fields;
        }
    n = 0;
    return nullptr;
}

const EventField* durationField(std::string_view name) {
    size_t n = 0;
    const EventField* f = eventFields(name, n);
    for (size_t i = 0; i < n; ++i)
        if (f[i].duration) return &f[i];
    return nullptr;
}

bool hasPosition(std::string_view name) { return name == "Camera Follow Pos"; }

std::string valuePart(const std::string& v, int part) {
    if (part < 0) return trimmed(v);
    size_t from = 0;
    for (int i = 0; i < part; ++i) {
        const size_t c = v.find(',', from);
        if (c == std::string::npos) return std::string();
        from = c + 1;
    }
    const size_t c = v.find(',', from);
    return trimmed(std::string_view(v).substr(from, c == std::string::npos ? std::string::npos : c - from));
}

void setValuePart(std::string& v, int part, const std::string& text) {
    if (part < 0) {
        v = text;
        return;
    }
    std::vector<std::string> parts;
    size_t from = 0;
    while (true) {
        const size_t c = v.find(',', from);
        parts.push_back(trimmed(std::string_view(v).substr(from, c == std::string::npos ? std::string::npos : c - from)));
        if (c == std::string::npos) break;
        from = c + 1;
    }
    if (v.empty()) parts.clear();
    while (int(parts.size()) <= part) parts.emplace_back();
    parts[size_t(part)] = text;
    while (!parts.empty() && parts.back().empty()) parts.pop_back();  // "1, " is "1"
    v.clear();
    for (size_t i = 0; i < parts.size(); ++i) v += (i ? ", " : "") + parts[i];
}

std::string fieldText(const EventField& f, const std::string& v1, const std::string& v2) {
    return valuePart(f.value == 2 ? v2 : v1, f.part);
}

void setFieldText(const EventField& f, std::string& v1, std::string& v2, const std::string& text) {
    setValuePart(f.value == 2 ? v2 : v1, f.part, text);
}

std::vector<std::string> fieldChoices(const EventField& f) {
    std::vector<std::string> out;
    for (auto& o : options(f)) out.push_back(o.first);
    return out;
}

std::string choiceValue(const EventField& f, size_t idx) {
    const auto o = options(f);
    return idx < o.size() ? o[idx].second : std::string();
}

int choiceIndex(const EventField& f, const std::string& value) {
    const auto o = options(f);
    const std::string v = trimmed(value);
    for (size_t i = 0; i < o.size(); ++i)
        if (sameNoCase(o[i].second, v) || (!v.empty() && sameNoCase(o[i].first, v))) return int(i);
    return -1;
}

const std::vector<std::string>& easeNames() {
    static const std::vector<std::string> names = {
        "linear",    "quadIn",    "quadOut",    "quadInOut",    "cubeIn",    "cubeOut",    "cubeInOut",    "quartIn",
        "quartOut",  "quartInOut", "quintIn",   "quintOut",     "quintInOut", "sineIn",    "sineOut",      "sineInOut",
        "expoIn",    "expoOut",   "expoInOut",  "circIn",       "circOut",   "circInOut",  "backIn",       "backOut",
        "backInOut", "elasticIn", "elasticOut", "elasticInOut", "bounceIn",  "bounceOut",  "bounceInOut",  "smoothStepIn",
        "smoothStepOut", "smoothStepInOut", "smootherStepIn", "smootherStepOut", "smootherStepInOut"};
    return names;
}

// ------------------------------------------------------------- song data --
namespace {

Extras::const_iterator findExtra(const Extras& x, std::string_view key) {
    return std::find_if(x.begin(), x.end(), [&](const auto& kv) { return kv.first == key; });
}

}  // namespace

std::string extraText(const Extras& x, std::string_view key) {
    const auto it = findExtra(x, key);
    if (it == x.end()) return {};
    json::Document d;
    if (!d.parse(it->second)) return it->second;
    const json::Value& r = d.root();
    if (r.type == json::Type::String) return std::string(d.str(r));
    if (r.type == json::Type::Null) return {};
    return it->second;
}

bool extraBool(const Extras& x, std::string_view key, bool def) {
    const auto it = findExtra(x, key);
    if (it == x.end()) return def;
    json::Document d;
    if (!d.parse(it->second)) return def;
    const json::Value& r = d.root();
    if (r.type == json::Type::String) {  // "true" written as text
        const std::string v = trimmed(std::string(d.str(r)));
        return sameNoCase(v, "true") || v == "1";
    }
    return json::Document::boolean(&r, def);
}

double extraNum(const Extras& x, std::string_view key, double def) {
    const auto it = findExtra(x, key);
    if (it == x.end()) return def;
    json::Document d;
    if (!d.parse(it->second)) return def;
    const json::Value& r = d.root();
    if (r.type == json::Type::String) {
        const std::string v(d.str(r));
        char* end = nullptr;
        const double n = std::strtod(v.c_str(), &end);
        return end != v.c_str() && std::isfinite(n) ? n : def;
    }
    const double n = json::Document::num(&r, def);
    return std::isfinite(n) ? n : def;
}

void setExtraJson(Extras& x, std::string_view key, const std::string& json) {
    auto it = std::find_if(x.begin(), x.end(), [&](const auto& kv) { return kv.first == key; });
    if (json.empty()) {
        if (it != x.end()) x.erase(it);
    } else if (it != x.end()) {
        it->second = json;
    } else {
        x.emplace_back(std::string(key), json);
    }
}

void setExtraText(Extras& x, std::string_view key, const std::string& text) {
    std::string j;
    if (!text.empty()) json::Document::dumpString(text, j);
    setExtraJson(x, key, j);
}

void setExtraBool(Extras& x, std::string_view key, bool v, bool def) {
    setExtraJson(x, key, v == def ? std::string() : std::string(v ? "true" : "false"));
}

void setExtraNum(Extras& x, std::string_view key, double v, double def) {
    std::string j;
    if (std::isfinite(v) && v != def) json::Document::dumpNumber(v, j);
    setExtraJson(x, key, j);
}

// ------------------------------------------------ lengths and windows --
namespace {

// An object of the extras (key -> JSON text), its keys in order.
std::vector<std::pair<std::string, std::string>> extraObject(const Extras& x, std::string_view key) {
    std::vector<std::pair<std::string, std::string>> out;
    const auto it = findExtra(x, key);
    if (it == x.end()) return out;
    json::Document d;
    if (!d.parse(it->second) || d.root().type != json::Type::Object) return out;
    for (size_t i = 0; i < d.size(d.root()); ++i) {
        std::string v;
        d.dump(d.valAt(d.root(), i), v);
        out.emplace_back(std::string(d.keyAt(d.root(), i)), std::move(v));
    }
    return out;
}
void setExtraObject(Extras& x, std::string_view key, const std::vector<std::pair<std::string, std::string>>& kv) {
    std::string j;
    if (!kv.empty()) {
        j = "{";
        for (size_t i = 0; i < kv.size(); ++i) {
            if (i) j += ", ";
            json::Document::dumpString(kv[i].first, j);
            j += ": " + kv[i].second;
        }
        j += "}";
    }
    setExtraJson(x, key, j);
}
bool validLengthCode(std::string_view c) {
    return c == "-" || (c.size() == 3 && c[0] == 'v' && (c[1] == '1' || c[1] == '2') && (c[2] == 's' || c[2] == 't'));
}

}  // namespace

std::string describedLength(std::string_view help) {
    auto lower = [](std::string_view s) {
        std::string o(s);
        for (char& c : o) c = (c >= 'A' && c <= 'Z') ? char(c - 'A' + 'a') : c;
        return o;
    };
    const std::string text = lower(help);
    size_t from = 0;
    while (from < text.size()) {
        size_t nl = text.find('\n', from);
        if (nl == std::string::npos) nl = text.size();
        std::string_view line(text.data() + from, nl - from);
        from = nl + 1;
        size_t p = 0;
        while (p < line.size() && (line[p] == ' ' || line[p] == '\t' || line[p] == '-' || line[p] == '*')) ++p;
        line.remove_prefix(p);
        // "Value 1", "value1", "Val 2", "V2", then what it is.
        size_t n = 0;
        for (const char* label : {"value", "val", "v"})
            if (line.substr(0, std::strlen(label)) == label) {
                n = std::strlen(label);
                break;
            }
        if (n == 0) continue;
        while (n < line.size() && line[n] == ' ') ++n;
        if (n >= line.size() || (line[n] != '1' && line[n] != '2')) continue;
        const char which = line[n++];
        if (n < line.size() && line[n] >= '0' && line[n] <= '9') continue;  // "Value 10"
        while (n < line.size() && (line[n] == ' ' || line[n] == ':' || line[n] == '=' || line[n] == '-' || line[n] == ')' ||
                                   line[n] == '.' || line[n] == '\t'))
            ++n;
        const std::string_view what = line.substr(n);
        // Only a description that starts by saying it is a length: "Set 'ease,
        // duration' type" or "Type (step, beat), Length of that type" are not.
        bool len = false;
        for (const char* w : {"duration", "seconds", "second", "secs", "how long", "time in seconds", "length in seconds",
                              "length (s", "time (s"})
            len = len || what.substr(0, std::strlen(w)) == w;
        if (!len) continue;
        const std::string_view head = what.substr(0, 40);
        const bool steps = head.find("step") != std::string_view::npos && head.find("second") == std::string_view::npos;
        return std::string("v") + which + (steps ? "t" : "s");
    }
    return {};
}

std::string eventLengthCode(const Extras& x, std::string_view name) {
    for (const auto& [k, v] : extraObject(x, "ghEventLengths"))
        if (k == name) {
            json::Document d;
            if (!d.parse(v) || d.root().type != json::Type::String) return {};
            const std::string c(d.str(d.root()));
            return validLengthCode(c) ? c : std::string();
        }
    return {};
}

void setEventLengthCode(Extras& x, std::string_view name, const std::string& code) {
    auto kv = extraObject(x, "ghEventLengths");
    kv.erase(std::remove_if(kv.begin(), kv.end(), [&](const auto& p) { return p.first == name; }), kv.end());
    if (validLengthCode(code)) {
        std::string j;
        json::Document::dumpString(code, j);
        kv.emplace_back(std::string(name), std::move(j));
    }
    setExtraObject(x, "ghEventLengths", kv);
}

std::vector<ScriptWindow> scriptWindows(const Extras& x) {
    std::vector<ScriptWindow> out;
    for (const auto& [k, v] : extraObject(x, "ghScriptTimes")) {
        json::Document d;
        if (!d.parse(v) || d.root().type != json::Type::Array || d.size(d.root()) < 1) continue;
        ScriptWindow w;
        w.file = k;
        w.startMs = std::max(0.0, json::Document::num(&d.at(d.root(), 0), 0.0));
        w.endMs = d.size(d.root()) > 1 ? json::Document::num(&d.at(d.root(), 1), -1.0) : -1.0;
        if (!std::isfinite(w.startMs)) w.startMs = 0;
        if (!std::isfinite(w.endMs) || w.endMs < 0) w.endMs = -1;
        out.push_back(std::move(w));
    }
    return out;
}

void setScriptWindows(Extras& x, const std::vector<ScriptWindow>& w) {
    std::vector<std::pair<std::string, std::string>> kv;
    for (const ScriptWindow& s : w) {
        if (s.file.empty() || (s.startMs <= 0 && s.endMs < 0)) continue;  // the whole song: as any engine runs it
        if (std::any_of(kv.begin(), kv.end(), [&](const auto& p) { return p.first == s.file; })) continue;
        std::string j = "[";
        json::Document::dumpNumber(std::max(0.0, s.startMs), j);
        j += ", ";
        json::Document::dumpNumber(s.endMs < 0 ? -1.0 : s.endMs, j);
        j += "]";
        kv.emplace_back(s.file, std::move(j));
    }
    setExtraObject(x, "ghScriptTimes", kv);
}

bool sectionFlag(const std::string& extras, std::string_view key) {
    if (extras.empty()) return false;
    json::Document d;
    if (!d.parse("{" + extras + "}")) return false;
    return json::Document::boolean(d.get(d.root(), key), false);
}

void setSectionFlag(std::string& extras, std::string_view key, bool on) {
    std::string out;
    json::Document d;
    if (!extras.empty() && d.parse("{" + extras + "}")) {
        const json::Value& r = d.root();
        for (size_t i = 0; i < d.size(r); ++i) {
            if (d.keyAt(r, i) == key) continue;
            if (!out.empty()) out += ", ";
            json::Document::dumpString(d.keyAt(r, i), out);
            out += ": ";
            d.dump(d.valAt(r, i), out);
        }
    } else {
        out = extras;  // not readable: kept as it came
    }
    if (on) {
        if (!out.empty()) out += ", ";
        json::Document::dumpString(key, out);
        out += ": true";
    }
    extras = std::move(out);
}

// ----------------------------------------------------------------- views --
// Notes a second held to the largest double: two stacks of 2^1024 notes and
// more (each the largest double, Count::toDouble) make no infinity, so the
// graph's peak stays a number to draw the rest against.
static double npsHeld(double v) {
    constexpr double top = std::numeric_limits<double>::max();
    return v < top ? v : top;
}
NpsGraph npsGraph(const Notes& notes, int keys, double endMs, double slotMs, const std::function<double(const EdNote&)>& big) {
    NpsGraph g;
    if (!(endMs > 0)) return g;
    constexpr size_t kMaxSlots = size_t(1) << 20;  // a long song gets wider slots
    slotMs = std::max(slotMs, endMs / double(kMaxSlots - 1));
    g.slotMs = slotMs;
    const size_t n = size_t(endMs / slotMs) + 1;
    std::vector<double> raw[2] = {std::vector<double>(n, 0.0), std::vector<double>(n, 0.0)};
    for (const EdNote& e : notes) {
        if (e.t < 0 || e.t > endMs) continue;
        const size_t i = std::min(n - 1, size_t(e.t / slotMs));
        double& r = raw[e.col >= keys ? 1 : 0][i];
        r = npsHeld(r + (e.stack ? double(e.stack) : big ? big(e) : 4294967296.0));
    }
    const size_t w = std::max<size_t>(1, size_t(std::lround(1000.0 / slotMs)));
    const double perSec = 1000.0 / (double(w) * slotMs);
    std::vector<double>* out[2] = {&g.opponent, &g.player};
    for (int s = 0; s < 2; ++s) {
        out[s]->resize(n);
        if (w <= 64) {
            // Each second summed on its own (20 slots at most here): in a running
            // sum a stack of 10^306 notes (issue #251) would swallow the small
            // counts beside it, and take them away again when it left.
            for (size_t i = 0; i < n; ++i) {
                double sum = 0;
                for (size_t j = i + 1 > w ? i + 1 - w : 0; j <= i; ++j) sum = npsHeld(sum + raw[s][j]);
                (*out[s])[i] = npsHeld(sum * perSec);
            }
            continue;
        }
        double sum = 0;
        for (size_t i = 0; i < n; ++i) {
            sum = npsHeld(sum + raw[s][i]);
            if (i >= w) sum -= raw[s][i - w];
            (*out[s])[i] = npsHeld(std::max(0.0, sum) * perSec);
        }
    }
    for (size_t i = 0; i < n; ++i)
        if (const double both = npsHeld(g.player[i] + g.opponent[i]); both > g.peak) {
            g.peak = both;
            g.peakMs = double(i + 1) * slotMs;
        }
    return g;
}

Peaks makePeaks(const int16_t* pcm, size_t frames, int channels, size_t binFrames) {
    Peaks p;
    p.binFrames = std::max<size_t>(1, binFrames);
    if (!pcm || channels < 1 || frames == 0) return p;
    const size_t bins = (frames + p.binFrames - 1) / p.binFrames;
    p.lo.resize(bins);
    p.hi.resize(bins);
    for (size_t b = 0; b < bins; ++b) {
        const size_t f0 = b * p.binFrames, f1 = std::min(frames, f0 + p.binFrames);
        int lo = 0, hi = 0;
        for (const int16_t* s = pcm + f0 * size_t(channels); s < pcm + f1 * size_t(channels); ++s) {
            lo = std::min(lo, int(*s));
            hi = std::max(hi, int(*s));
        }
        p.lo[b] = int8_t(std::max(-127, lo / 258));
        p.hi[b] = int8_t(std::min(127, hi / 258));
    }
    return p;
}

// ---------------------------------------------------------------- export --
namespace {

struct JsonOut {
    std::string s;
    void key(const char* k) {
        json::Document::dumpString(k, s);
        s += ": ";
    }
    void str(std::string_view v) { json::Document::dumpString(v, s); }
    void num(double v) { json::Document::dumpNumber(v, s); }
};

// A Psych "seconds, ease" value 2 (Tween Camera Zoom).
void secondsAndEase(const std::string& v2, double& sec, std::string& ease) {
    const std::string a = valuePart(v2, 0), b = valuePart(v2, 1);
    char* end = nullptr;
    const double s = std::strtod(a.c_str(), &end);
    sec = end != a.c_str() && std::isfinite(s) ? s : 1.0;
    ease = b.empty() ? std::string("linear") : b;
}

double numOf(const std::string& v, double def) {
    const std::string t = trimmed(v);
    char* end = nullptr;
    const double n = std::strtod(t.c_str(), &end);
    return end != t.c_str() && std::isfinite(n) ? n : def;
}

}  // namespace

VSliceOut vslice(const VSliceSong& s, const Notes& notes, const std::vector<std::string>& typeNames,
                 const std::vector<EdSection>& sections, const Grid& g, const std::vector<psych::ChartEvent>& events) {
    VSliceOut out;
    if (s.keys != 4) {
        out.error = "V-Slice charts have 4 lanes a side";
        return out;
    }
    uint64_t total = 0;
    for (const EdNote& n : notes) {
        if (n.stack == 0) {
            out.error = "a stack of more than 4,294,967,295 notes does not fit in a V-Slice chart";
            return out;
        }
        total += n.stack;
    }
    if (total > (uint64_t(1) << 24)) {
        out.error = "more than 16,777,216 notes: too many for a V-Slice chart's JSON";
        return out;
    }
    const std::string diff = s.difficulty.empty() ? std::string("normal") : [&] {
        std::string d = s.difficulty;
        for (char& c : d) c = char(std::tolower((unsigned char)c));
        return d;
    }();
    auto stepAt = [&](double t) { return g.stepMs(g.at(t)); };
    // Metadata: the tempo at each section that changes it.
    JsonOut m;
    m.s = "{\n  ";
    m.key("version"), m.str("2.2.4"), m.s += ",\n  ";
    m.key("songName"), m.str(s.title), m.s += ",\n  ";
    m.key("artist"), m.str(s.artist.empty() ? std::string("Unknown") : s.artist), m.s += ",\n  ";
    m.key("timeFormat"), m.str("ms"), m.s += ",\n  ";
    m.key("divisions"), m.num(96), m.s += ",\n  ";
    m.key("looped"), m.s += "false,\n  ";
    m.key("timeChanges"), m.s += "[";
    double prev = -1, beat = 0;
    bool firstTc = true;
    const int count = std::min(g.count(), int(sections.size()));
    for (int i = 0; i < std::max(1, count); ++i) {
        const double bpm = i < count ? g.bpm[size_t(i)] : 120.0, t = i < count ? g.start[size_t(i)] : 0.0;
        if (std::fabs(bpm - prev) > 1e-9) {
            const double beats = i < count ? sections[size_t(i)].beats : 4.0;
            const double n = std::fabs(beats - std::round(beats)) < 1e-9 && beats >= 1 ? std::round(beats) : 4.0;
            m.s += firstTc ? "\n    {" : ",\n    {";
            m.key("t"), m.num(t), m.s += ", ";
            m.key("b"), m.num(beat), m.s += ", ";
            m.key("bpm"), m.num(bpm), m.s += ", ";
            m.key("n"), m.num(n), m.s += ", ";
            m.key("d"), m.num(4), m.s += ", ";
            m.key("bt"), m.s += "[4, 4, 4, 4]}";
            firstTc = false;
            prev = bpm;
        }
        if (i < count) beat += sections[size_t(i)].beats;
    }
    m.s += "\n  ],\n  ";
    m.key("offsets"), m.s += "{\"instrumental\": 0, \"altInstrumentals\": {}, \"vocals\": {}},\n  ";
    m.key("playData"), m.s += "{\n    ";
    m.key("songVariations"), m.s += "[],\n    ";
    m.key("difficulties"), m.s += "[", m.str(diff), m.s += "],\n    ";
    m.key("characters"), m.s += "{";
    m.key("player"), m.str(s.player.empty() ? std::string("bf") : s.player), m.s += ", ";
    m.key("girlfriend"), m.str(s.gf.empty() ? std::string("gf") : s.gf), m.s += ", ";
    m.key("opponent"), m.str(s.opponent.empty() ? std::string("dad") : s.opponent), m.s += "},\n    ";
    m.key("stage"), m.str(s.stage.empty() ? std::string("mainStage") : s.stage), m.s += ",\n    ";
    m.key("noteStyle"), m.str("funkin"), m.s += ",\n    ";
    m.key("ratings"), m.s += "{", m.str(diff), m.s += ": 0},\n    ";
    m.key("album"), m.str("volume1"), m.s += ",\n    ";
    m.key("previewStart"), m.num(0), m.s += ",\n    ";
    m.key("previewEnd"), m.num(15000), m.s += "\n  },\n  ";
    m.key("generatedBy"), m.str(s.generatedBy), m.s += "\n}\n";
    out.metadata = std::move(m.s);

    // Chart: the player's lanes first (0-3), then the opponent's (4-7).
    JsonOut c;
    c.s.reserve(size_t(total) * 40 + 4096);
    c.s = "{\n  ";
    c.key("version"), c.str("2.0.0"), c.s += ",\n  ";
    c.key("scrollSpeed"), c.s += "{", c.str(diff), c.s += ": ", c.num(s.speed), c.s += "},\n  ";
    c.key("events"), c.s += "[";
    bool firstEv = true;
    auto event = [&](double t, const char* kind, const std::string& value) {
        c.s += firstEv ? "\n    {" : ",\n    {";
        c.key("t"), c.num(t), c.s += ", ";
        c.key("e"), c.str(kind), c.s += ", ";
        c.key("v"), c.s += value + "}";
        firstEv = false;
        ++out.events;
    };
    auto obj = [](std::initializer_list<std::pair<const char*, std::string>> kv) {
        std::string o = "{";
        bool first = true;
        for (const auto& [k, v] : kv) {
            if (!first) o += ", ";
            json::Document::dumpString(k, o);
            o += ": " + v;
            first = false;
        }
        return o + "}";
    };
    auto jnum = [](double v) {
        std::string o;
        json::Document::dumpNumber(v, o);
        return o;
    };
    auto jstr = [](std::string_view v) {
        std::string o;
        json::Document::dumpString(v, o);
        return o;
    };
    // Where the camera goes: the chart's own V-Slice focus events when it
    // has them, else each section that turns it.
    const bool ownFocus = std::any_of(events.begin(), events.end(), [](const psych::ChartEvent& e) { return e.name == "__vslice_focus"; });
    std::vector<psych::ChartEvent> evs;
    if (!ownFocus) {
        int last = -2;
        for (int i = 0; i < count; ++i) {
            const int who = sections[size_t(i)].gf ? 2 : sections[size_t(i)].mustHit ? 0 : 1;
            if (who == last) continue;
            psych::ChartEvent e;
            e.timeMs = g.start[size_t(i)];
            e.name = "__focus";
            e.v1 = std::to_string(who);
            evs.push_back(e);
            last = who;
        }
    }
    evs.insert(evs.end(), events.begin(), events.end());
    std::stable_sort(evs.begin(), evs.end(), [](const psych::ChartEvent& a, const psych::ChartEvent& b) { return a.timeMs < b.timeMs; });
    for (const psych::ChartEvent& e : evs) {
        const std::string& n = e.name;
        auto parts = [&](const std::string& v, int i) {
            size_t a = 0;
            for (int k = 0; k < i && a != std::string::npos; ++k) a = v.find('|', a) == std::string::npos ? std::string::npos : v.find('|', a) + 1;
            if (a == std::string::npos) return std::string();
            const size_t b = v.find('|', a);
            return trimmed(v.substr(a, b == std::string::npos ? std::string::npos : b - a));
        };
        if (n == "__focus") {
            event(e.timeMs, "FocusCamera", obj({{"char", e.v1}}));
        } else if (n == "__vslice_focus") {
            event(e.timeMs, "FocusCamera",
                  obj({{"char", jnum(numOf(e.v1, 0))}, {"x", jnum(numOf(parts(e.v2, 0), 0))}, {"y", jnum(numOf(parts(e.v2, 1), 0))},
                       {"duration", jnum(numOf(parts(e.v2, 2), 4))}, {"ease", jstr(parts(e.v2, 3).empty() ? "CLASSIC" : parts(e.v2, 3))}}));
        } else if (n == "Camera Follow Pos") {
            if (trimmed(e.v1).empty() && trimmed(e.v2).empty()) continue;  // back to the sections' camera
            event(e.timeMs, "FocusCamera", obj({{"char", "-1"}, {"x", jnum(numOf(e.v1, 0))}, {"y", jnum(numOf(e.v2, 0))}}));
        } else if (n == "Play Animation") {
            const std::string w = trimmed(e.v2);
            std::string who = "dad";
            if (sameNoCase(w, "bf") || sameNoCase(w, "boyfriend") || w == "1") who = "bf";
            else if (sameNoCase(w, "gf") || sameNoCase(w, "girlfriend") || w == "2") who = "gf";
            event(e.timeMs, "PlayAnimation", obj({{"target", jstr(who)}, {"anim", jstr(trimmed(e.v1))}, {"force", "true"}}));
        } else if (n == "Camera Bopping" || n == "__vslice_bop") {
            event(e.timeMs, "SetCameraBop", obj({{"rate", jnum(numOf(e.v1, 4))}, {"intensity", jnum(numOf(e.v2, 1))}}));
        } else if (n == "Set Camera Zoom") {
            const std::string z = trimmed(e.v1);
            const bool stage = z.empty() || sameNoCase(z, "default");
            event(e.timeMs, "ZoomCamera",
                  obj({{"zoom", jnum(stage ? 1.0 : numOf(z, 1))}, {"duration", "0"}, {"ease", jstr("INSTANT")}, {"mode", jstr(stage ? "stage" : "direct")}}));
        } else if (n == "Tween Camera Zoom") {
            const std::string z = trimmed(e.v1);
            const bool stage = z.empty() || sameNoCase(z, "default");
            double sec = 1;
            std::string ease;
            secondsAndEase(e.v2, sec, ease);
            event(e.timeMs, "ZoomCamera",
                  obj({{"zoom", jnum(stage ? 1.0 : numOf(z, 1))}, {"duration", jnum(sec * 1000.0 / stepAt(e.timeMs))}, {"ease", jstr(ease)},
                       {"mode", jstr(stage ? "stage" : "direct")}}));
        } else if (n == "__vslice_zoom") {
            event(e.timeMs, "ZoomCamera",
                  obj({{"zoom", jnum(numOf(e.v1, 1))}, {"duration", jnum(numOf(parts(e.v2, 0), 4))},
                       {"ease", jstr(parts(e.v2, 1).empty() ? "linear" : parts(e.v2, 1))}, {"mode", jstr(parts(e.v2, 2).empty() ? "stage" : parts(e.v2, 2))}}));
        } else if (n == "Change Scroll Speed") {
            const double sec = numOf(e.v2, 0);
            event(e.timeMs, "ScrollSpeed",
                  obj({{"scroll", jnum(numOf(e.v1, 1))}, {"duration", jnum(sec * 1000.0 / stepAt(e.timeMs))}, {"ease", jstr("linear")}, {"absolute", "false"}}));
        } else if (n == "__vslice_scroll") {
            event(e.timeMs, "ScrollSpeed",
                  obj({{"scroll", jnum(numOf(e.v1, 1))}, {"duration", jnum(numOf(parts(e.v2, 0), 4))},
                       {"ease", jstr(parts(e.v2, 1).empty() ? "linear" : parts(e.v2, 1))}, {"absolute", sameNoCase(parts(e.v2, 2), "true") ? "true" : "false"}}));
        } else {
            ++out.dropped;
        }
    }
    c.s += firstEv ? "],\n  " : "\n  ],\n  ";
    c.key("notes"), c.s += "{", c.str(diff), c.s += ": [";
    bool firstNote = true;
    for (const EdNote& n : notes) {
        if (n.col >= 8) continue;
        const int d = n.col >= 4 ? n.col - 4 : n.col + 4;  // the player's lanes first
        std::string one = "{";
        json::Document::dumpString("t", one);
        one += ": ";
        json::Document::dumpNumber(n.t, one);
        one += ", \"d\": " + std::to_string(d);
        if (n.len > 0) {
            one += ", \"l\": ";
            json::Document::dumpNumber(n.len, one);
        }
        if (n.type && n.type < typeNames.size() && !typeNames[n.type].empty()) {
            one += ", \"k\": ";
            json::Document::dumpString(typeNames[n.type], one);
        }
        one += "}";
        for (uint32_t k = 0; k < n.stack; ++k) {  // stacked notes stay stacked
            c.s += firstNote ? "\n    " : ",\n    ";
            c.s += one;
            firstNote = false;
            ++out.notes;
        }
    }
    c.s += firstNote ? "]},\n  " : "\n  ]},\n  ";
    c.key("generatedBy"), c.str(s.generatedBy), c.s += "\n}\n";
    out.chart = std::move(c.s);
    return out;
}

long noteAt(const Notes& notes, int col, double tm, double boxMs, bool cells, double cellA, double cellB) {
    const bool exact = cellB > cellA;
    const double a = exact ? cellA : cells ? tm - boxMs : tm - boxMs * 0.5;
    const double b = exact ? cellB : cells ? tm : tm + boxMs * 0.5;
    auto it = std::lower_bound(notes.begin(), notes.end(), a, [](const EdNote& n, double v) { return n.t < v; });
    long best = -1;
    double bestD = 1e300;
    for (; it != notes.end() && it->t <= b; ++it) {
        if (it->col != col || (exact && it->t >= b) || (!exact && cells && it->t <= a)) continue;
        const double d = cells && !exact ? tm - it->t : std::fabs(it->t - tm);
        if (d <= bestD) {
            bestD = d;
            best = long(it - notes.begin());
        }
    }
    return best;
}

// ------------------------------------------------ exact times (issue #114) --
PreciseTime ExactTimes::sixDecimals(double ms) {
    char b[400];
    std::snprintf(b, sizeof b, "%.6f", ms);
    PreciseTime p;
    if (!PreciseTime::parse(b, p)) p = PreciseTime::fromDouble(ms);  // past 10^29 ms
    return p;
}
PreciseTime ExactTimes::of(const EdNote& n) const {
    const uint32_t f = n.fine();
    if (f && f <= v_.size() && v_[f - 1].ms == n.t) return v_[f - 1].exact;
    return PreciseTime::fromDouble(n.t);
}
bool ExactTimes::has(const EdNote& n) const {
    const uint32_t f = n.fine();
    return f && f <= v_.size() && v_[f - 1].ms == n.t;
}
bool ExactTimes::set(EdNote& n, const PreciseTime& p) {
    n.t = p.toMs();
    n.setFine(0);
    if (sixDecimals(n.t) == p) return true;  // the chart holds it as it is
    if (v_.size() >= kMax) return false;
    v_.push_back({p, n.t});
    n.setFine(uint32_t(v_.size()));
    return true;
}

std::string exactTimesJson(const Notes& notes, const ExactTimes& ex) {
    std::string o;
    if (!ex.size()) return o;
    for (const EdNote& n : notes)
        if (ex.has(n)) o += std::string(o.empty() ? "[" : ", ") + "[" + std::to_string(n.col) + ", \"" + ex.of(n).str() + "\"]";
    if (!o.empty()) o += "]";
    return o;
}

size_t restoreExactTimes(std::string_view list, Notes& notes, ExactTimes& ex) {
    json::Document d;
    if (!d.parse(list)) return 0;
    const json::Value& r = d.root();
    if (r.type != json::Type::Array) return 0;
    size_t got = 0;
    bool moved = false;
    for (size_t i = 0; i < d.size(r); ++i) {
        const json::Value& e = d.at(r, i);
        if (e.type != json::Type::Array || d.size(e) < 2) continue;
        const json::Value& c = d.at(e, 0);
        const json::Value& s = d.at(e, 1);
        PreciseTime p;
        if (c.type != json::Type::Number || s.type != json::Type::String || !PreciseTime::parse(d.str(s), p) || p.negative()) continue;
        const double ms = p.toMs(), tol = 1e-6 + std::fabs(ms) * 1e-15;
        auto it = std::lower_bound(notes.begin(), notes.end(), ms - tol, [](const EdNote& n, double t) { return n.t < t; });
        EdNote* best = nullptr;
        for (; it != notes.end() && it->t <= ms + tol; ++it)
            if (double(it->col) == c.num && !ex.has(*it) && (!best || std::fabs(it->t - ms) < std::fabs(best->t - ms))) best = &*it;
        if (!best) continue;
        const double was = best->t;
        if (!ex.set(*best, p)) break;
        moved = moved || best->t != was;
        ++got;
    }
    if (moved) sortNotes(notes);
    return got;
}

size_t spamEvents(std::vector<psych::ChartEvent>& events, double startMs, const std::string& name,
                  const std::string& v1, const std::string& v2, double count, double mult,
                  double stepMs, size_t maxAdd) {
    if (maxAdd == 0) return 0;
    const size_t total = std::min(maxAdd, size_t(std::max(1.0, std::floor(count * mult))));
    const double gap = stepMs / std::max(mult, 1e-9);
    events.reserve(events.size() + total);
    for (size_t i = 0; i < total; ++i) {
        psych::ChartEvent ev;
        ev.timeMs = startMs + double(i) * gap;
        ev.name = name;
        ev.v1 = v1;
        ev.v2 = v2;
        events.push_back(std::move(ev));
    }
    std::stable_sort(events.begin(), events.end(),
                     [](const psych::ChartEvent& a, const psych::ChartEvent& b) { return a.timeMs < b.timeMs; });
    return total;
}
}  // namespace edtools
}  // namespace gh
