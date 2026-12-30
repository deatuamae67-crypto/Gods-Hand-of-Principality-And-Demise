// Pulseforge Rewrite. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

// The split .ghx's own codec (3.0.5): see ghx_cm.hpp. Written for the game:
// a binary arithmetic coder, adaptive bit counters, logistic mixing and
// secondary estimation, as the literature on context mixing describes them.

#include "ghx_cm.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <stdexcept>
#include <unordered_map>

namespace gh::cm {
namespace {

[[noreturn]] void bad(const char* why) { throw std::runtime_error(why); }

// ---------------------------------------------------------- hashing ----

inline uint32_t mix32(uint32_t h) {
    h ^= h >> 16;
    h *= 0x7FEB352Du;
    h ^= h >> 15;
    h *= 0x846CA68Bu;
    h ^= h >> 16;
    return h;
}
inline uint32_t hh(uint32_t a, uint32_t b) { return mix32(a * 0x9E3779B1u + b + 0x7F4A7C15u); }
inline uint32_t fold(uint64_t v) { return hh(uint32_t(v), uint32_t(v >> 32)); }

int bitLength(uint64_t v) { return v ? 64 - std::countl_zero(v) : 0; }

// --------------------------------------------------------- logistic ----
// A probability is 16 bits (of a 1); its log odds - "stretched" - 128 to a
// nat, -2047 to 2047. The curve from these points (x = 0, 32, ... 2048 of
// 65536 / (1 + e^(-x / 128))), the rest between them: whole numbers alone,
// so every machine builds the same tables.
constexpr int kCurve[65] = {32768, 36843, 40793, 44511, 47911, 50941, 53581, 55834, 57724, 59287, 60565, 61598, 62428,
                            63090, 63615, 64030, 64357, 64614, 64816, 64974, 65097, 65194, 65269, 65328, 65374, 65410,
                            65438, 65459, 65476, 65489, 65500, 65508, 65514, 65519, 65523, 65526, 65528, 65530, 65531,
                            65532, 65533, 65534, 65534, 65535, 65535, 65535, 65535, 65535, 65536, 65536, 65536, 65536,
                            65536, 65536, 65536, 65536, 65536, 65536, 65536, 65536, 65536, 65536, 65536, 65536, 65536};

struct Tables {
    uint16_t squash[4096];   // of d + 2048
    int16_t stretch[4096];   // of a probability's top 12 bits
    int32_t rate[1024];      // a counter's step after n bits: 2 / (2n + 3), 16 bits
    Tables() {
        const auto at = [](int k) { return k >= 64 ? kCurve[k - 64] : 65536 - kCurve[64 - k]; };
        for (int i = 0; i < 4096; ++i) {
            const int k = i >> 5, f = i & 31;
            squash[i] = uint16_t(std::clamp(at(k) + (((at(k + 1) - at(k)) * f) >> 5), 1, 65535));
        }
        int d = 0;
        for (int i = 0; i < 4096; ++i) {
            const int target = i * 16 + 8;
            while (d < 4095 && squash[d] < target) ++d;
            stretch[i] = int16_t(std::clamp(d - 2048, -2047, 2047));
        }
        for (int n = 0; n < 1024; ++n) rate[n] = 131072 / (2 * n + 3);
    }
};
const Tables& tables() {
    static const Tables t;
    return t;
}
inline int squash(int d) { return tables().squash[std::clamp(d, -2047, 2047) + 2048]; }
inline int stretch(int p) { return tables().stretch[std::clamp(p, 0, 65535) >> 4]; }

// ---------------------------------------------------------- counters ----
// An adaptive probability: 22 bits of it, and how many bits it has seen (10
// bits), each new bit counting for less until `limit`.
constexpr uint32_t kHalf = uint32_t(1) << 31;
inline int p16(uint32_t s) { return int(s >> 16); }
inline void learn(uint32_t& s, int y, int limit) {
    const int n = int(s & 1023);
    const int64_t p = int64_t(s >> 10);
    const int64_t target = y ? (int64_t(1) << 22) - 1 : 0;
    const int64_t np = p + (((target - p) * tables().rate[n]) >> 16);
    s = (uint32_t(np) << 10) | uint32_t(n < limit ? n + 1 : limit);
}

// Counters in a table, found by their context's hash.
class Counters {
public:
    explicit Counters(int bits) : t_(size_t(1) << bits, kHalf), mask_((uint32_t(1) << bits) - 1) {}
    uint32_t& at(uint32_t h) { return t_[mix32(h) & mask_]; }

private:
    std::vector<uint32_t> t_;
    uint32_t mask_;
};

// The table's size for a model that sees about `bits` bits.
int tableBits(uint64_t bits, int lo, int hi) {
    int b = 0;
    while (b < 40 && (uint64_t(1) << b) < bits) ++b;
    return std::clamp(b + 1, lo, hi);
}

// ------------------------------------------------------------ mixing ----
// What the contexts say, mixed: a weight for each (16 bits a one), a set of
// weights for each of `sets` contexts, learnt from each bit.
class Mixer {
public:
    Mixer(int inputs, int sets, int lr, int init) : n_(inputs), w_(size_t(inputs) * size_t(sets), init), lr_(lr) {}
    void add(int st) { x_[k_++] = st; }
    int mix(int set) {
        set_ = size_t(set) * size_t(n_);
        int64_t dot = 0;
        for (int i = 0; i < k_; ++i) dot += int64_t(x_[i]) * w_[set_ + size_t(i)];
        pr_ = squash(int(dot >> 16));
        return pr_;
    }
    void update(int y) {
        const int err = (((y << 16) - y) - pr_) * lr_ >> 4;
        for (int i = 0; i < k_; ++i) w_[set_ + size_t(i)] += (x_[i] * err) >> 13;
        k_ = 0;
    }

private:
    int n_;
    std::vector<int32_t> w_;
    int lr_;
    std::array<int, 24> x_{};
    int k_ = 0;
    size_t set_ = 0;
    int pr_ = 32768;
};

// A probability made better by what it was in a context before: 33 steps
// of its log odds for each context, read between the two nearest.
class Apm {
public:
    explicit Apm(int contexts) : t_(size_t(contexts) * 33) {
        for (size_t i = 0; i < t_.size(); ++i) t_[i] = squash((int(i % 33) - 16) * 128);
    }
    int pp(int pr, uint32_t cx) {
        const int s = stretch(pr) + 2048;
        w_ = s & 127;
        i_ = size_t(cx) * 33 + size_t(s >> 7);
        return (t_[i_] * (128 - w_) + t_[i_ + 1] * w_) >> 7;
    }
    void update(int y, int rate) {
        const int g = y ? 65535 : 0;
        t_[i_] += ((g - t_[i_]) * (128 - w_)) >> (rate + 7);
        t_[i_ + 1] += ((g - t_[i_ + 1]) * w_) >> (rate + 7);
    }

private:
    std::vector<int32_t> t_;
    size_t i_ = 0;
    int w_ = 0;
};

// ----------------------------------------------------------- coding ----
// A binary arithmetic coder: 32 bits of range, a byte out when the top
// bytes of its ends agree (carried by nothing).
class Encoder {
public:
    explicit Encoder(std::string& out) : out_(out) {}
    void code(int y, int p) {
        p = std::clamp(p, 1, 65535);
        const uint32_t mid = x1_ + uint32_t((uint64_t(x2_ - x1_) * uint32_t(p)) >> 16);
        if (y) x2_ = mid;
        else x1_ = mid + 1;
        while (((x1_ ^ x2_) & 0xFF000000u) == 0) {
            out_ += char(x2_ >> 24);
            x1_ <<= 8;
            x2_ = (x2_ << 8) | 255;
        }
    }
    void flush() { out_ += char(x1_ >> 24); }  // what follows is read as 255s

private:
    std::string& out_;
    uint32_t x1_ = 0, x2_ = 0xFFFFFFFFu;
};

class Decoder {
public:
    explicit Decoder(std::string_view in)
        : p_(reinterpret_cast<const unsigned char*>(in.data())), e_(p_ + in.size()) {
        for (int i = 0; i < 4; ++i) x_ = (x_ << 8) | next();
    }
    int code(int p) {
        p = std::clamp(p, 1, 65535);
        const uint32_t mid = x1_ + uint32_t((uint64_t(x2_ - x1_) * uint32_t(p)) >> 16);
        const int y = x_ <= mid;
        if (y) x2_ = mid;
        else x1_ = mid + 1;
        while (((x1_ ^ x2_) & 0xFF000000u) == 0) {
            x1_ <<= 8;
            x2_ = (x2_ << 8) | 255;
            x_ = (x_ << 8) | next();
        }
        return y;
    }

    // Exact fast path for a settled v4 continuation context. Stop before
    // either a zero or a byte renormalization; code() handles both.
    uint32_t settledOnes(uint32_t limit) {
        const uint32_t floor = std::max(x_, (x1_ & 0xFF000000u) + 0x01000000u);
        uint32_t distance = x2_ - x1_;
        const uint32_t minimum = floor - x1_;
        uint32_t used = 0;
        while (used < limit) {
            // floor(d * 65535 / 65536) = d - 1 - ((d - 1) >> 16).
            const uint32_t next = (distance - 1) - ((distance - 1) >> 16);
            if (next < minimum) break;
            distance = next;
            ++used;
        }
        x2_ = x1_ + distance;
        return used;
    }

    // Every byte read (and the 255s past them the encoder left out): nothing
    // follows what was coded.
    bool spent() const { return p_ == e_; }

private:
    unsigned next() { return p_ < e_ ? *p_++ : 255u; }
    const unsigned char* p_;
    const unsigned char* e_;
    uint32_t x1_ = 0, x2_ = 0xFFFFFFFFu, x_ = 0;
};

#ifdef GH_CM_TRACE
}  // namespace
double gCost[16];
int gCat = 0;
bool gCostOff = false;
namespace {
#define GH_CM_CAT(n) (gCat = (n))
#else
#define GH_CM_CAT(n) ((void)0)
#endif
// The models' coding written once: packing gives each bit, unpacking gets it.
struct Enc {
    static constexpr bool decoding = false;
    Encoder e;
    int code(int y, int p) {
#ifdef GH_CM_TRACE
        const double q = std::clamp(p, 1, 65535) / 65536.0;
        if (!gCostOff) gCost[gCat & 15] += -std::log2(y ? q : 1 - q);
#endif
        e.code(y, p);
        return y;
    }
};
struct Dec {
    static constexpr bool decoding = true;
    Decoder d;
    int code(int, int p) { return d.code(p); }
};

// ----------------------------------------------------------- numbers ----
// Whole numbers: their length in bits (seven decisions, a tree), then their
// bits under the top one, the first three by those above them.
class Numbers {
public:
    explicit Numbers(int bits) : t_(bits) {}
    template <class C>
    int flag(C& c, int y, uint32_t h, int limit = 255) {
        uint32_t& s = t_.at(h);
        const int r = c.code(y, p16(s));
        learn(s, r, limit);
        return r;
    }
    template <class C>
    uint64_t code(C& c, uint64_t v, uint32_t ctx) {
        const int len = C::decoding ? 0 : bitLength(v);
        int node = 1;
        for (int i = 6; i >= 0; --i) node = node * 2 + flag(c, (len >> i) & 1, hh(ctx, uint32_t(node)));
        const int bits = node - 128;
        if (bits > 64) bad("a number past 64 bits");
        if (bits <= 1) return uint64_t(bits);
        uint64_t out = 1;
        for (int j = bits - 2; j >= 0; --j) {
            const int above = bits - 2 - j;
            const uint32_t h = above < 3 ? hh(hh(ctx, 0x1000u + uint32_t(bits)), uint32_t(out))
                                         : hh(hh(ctx, 0x2000u + uint32_t(bits)), uint32_t(j));
            out = out * 2 + uint64_t(flag(c, int((v >> j) & 1), h));
        }
        return out;
    }

private:
    Counters t_;
};

inline uint64_t zigzag(int64_t v) { return (uint64_t(v) << 1) ^ uint64_t(v >> 63); }
inline int64_t unzigzag(uint64_t v) { return int64_t(v >> 1) ^ -int64_t(v & 1); }

void putVar(std::string& s, uint64_t v) {
    while (v >= 0x80) {
        s += char(v | 0x80);
        v >>= 7;
    }
    s += char(v);
}
bool getVar(const unsigned char*& p, const unsigned char* e, uint64_t& v) {
    v = 0;
    for (int sh = 0; sh < 64; sh += 7) {
        if (p == e) return false;
        const unsigned b = *p++;
        if (sh == 63 && b > 1) return false;
        v |= uint64_t(b & 0x7F) << sh;
        if (!(b & 0x80)) return true;
    }
    return false;
}

// Whole numbers as Numbers codes them, each decision by several contexts
// mixed (and the mix made better by what it was before).
class MixNumbers {
public:
    MixNumbers(int bits, int contexts) : t_(bits), n_(contexts), mx_(contexts + 1, 512, 10, 22000), apm_(512) {}
    template <class C>
    int bit(C& c, int y, const uint32_t* cx, uint32_t node) {
        uint32_t* s[8];
        for (int i = 0; i < n_; ++i) {
            s[i] = &t_.at(hh(cx[i], node));
            mx_.add(stretch(p16(*s[i])));
        }
        mx_.add(256);
        const int set = int(node < 256 ? node : 256 + (mix32(node) & 255));
        const int pm = mx_.mix(set);
        const int pa = apm_.pp(pm, uint32_t(set));
        const int r = c.code(y, (pm + pa * 3) >> 2);
        for (int i = 0; i < n_; ++i) learn(*s[i], r, 255);
        mx_.update(r);
        apm_.update(r, 6);
        return r;
    }
    template <class C>
    uint64_t code(C& c, uint64_t v, const uint32_t* cx) {
        const int len = C::decoding ? 0 : bitLength(v);
        int node = 1;
        for (int i = 6; i >= 0; --i) node = node * 2 + bit(c, (len >> i) & 1, cx, uint32_t(node));
        const int bits = node - 128;
        if (bits > 64) bad("a number past 64 bits");
        if (bits <= 1) return uint64_t(bits);
        uint64_t out = 1;
        for (int j = bits - 2; j >= 0; --j) {
            const int above = bits - 2 - j;
            const uint32_t node2 = above < 3 ? 128u + uint32_t(bits) * 8u + uint32_t(out & 7)
                                             : hh(0x3000u + uint32_t(bits), uint32_t(j));
            out = out * 2 + uint64_t(bit(c, int((v >> j) & 1), cx, node2));
        }
        return out;
    }

private:
    Counters t_;
    int n_;
    Mixer mx_;
    Apm apm_;
};

// ----------------------------------------------------- JSON's columns ----
// Where a JSON file is, as its model sees it: each token (a key, a string, a
// number, true, false, null) has a column - a key's value in its object,
// the n-th element of its array, the key after the key before it - and the
// column's token the last time is what the next one likely is (or, for a
// number, one more, or as much more as it went the last time).
class Json {
public:
    uint32_t col = 0;  // the token's column (0: between tokens)
    uint32_t off = 0;  // its bytes so far
    uint32_t tok = 0;  // their hash
    int expect = -1, expectInc = -1, expectLine = -1;
    uint32_t depth = 0;
    int state = 0;  // 0 between tokens, 1 where a token starts, 2 in a string, 3 in a word or number

    Json() : last_(4096) { at(pos(0)); }
    void update(unsigned char c) {
        if (state == 2) {
            put(c);
            if (esc_) esc_ = false;
            else if (c == '\\') esc_ = true;
            else if (c == '"') return endToken();
            return expectNext();
        }
        if (state == 3) {
            if (litChar(c)) {
                put(c);
                return expectNext();
            }
            endToken();
        }
        if (state == 1) {
            if (c == '"' || litStart(c)) {
                state = c == '"' ? 2 : 3;
                esc_ = false;
                text_.clear();
                tok = 0;
                put(c);
                return expectNext();
            }
            if (c == '{' || c == '[') {
                remember(std::string_view(reinterpret_cast<const char*>(&c), 1), false, 0);
                Level l;
                l.object = c == '{';
                l.base = col;
                if (levels_.size() < 64) levels_.push_back(l);
                else ++deeper_;
                ++depth;
                return at(levels_.size() < 64 || !deeper_ ? first() : 0);
            }
        }
        state = 0;
        col = 0;
        off = tok = 0;
        expect = expectInc = expectLine = -1;
        Level* t = levels_.empty() ? nullptr : &levels_.back();
        switch (c) {
            case ':':
                if (t && t->object) at(hh(hh(t->base, 0x56), t->key));
                break;
            case ',':
                if (!t) break;
                if (t->object) at(hh(hh(t->base, 0x4B), t->key));
                else at(hh(hh(t->base, 0x41), std::min<uint32_t>(++t->index, 63)));
                break;
            case '}':
            case ']':
                if (depth) --depth;
                if (deeper_) --deeper_;
                else if (!levels_.empty()) levels_.pop_back();
                break;
            default:
                break;
        }
    }

private:
    struct Level {
        uint32_t base = 0, key = 0, index = 0;
        bool object = false;
    };
    struct Last {
        uint32_t col = 0;
        uint8_t len = 0;
        bool num = false, prev = false;
        char b[25] = {};
        int64_t n = 0, before = 0;
    };
    static bool litStart(unsigned char c) { return (c >= '0' && c <= '9') || c == '-' || (c >= 'a' && c <= 'z'); }
    static bool litChar(unsigned char c) {
        return (c >= '0' && c <= '9') || c == '-' || c == '+' || c == '.' || (c >= 'a' && c <= 'z') || c == 'E';
    }
    uint32_t pos(uint32_t base) const { return hh(base, 0x52); }
    uint32_t first() const {
        const Level& t = levels_.back();
        return t.object ? hh(hh(t.base, 0x4B), 0) : hh(hh(t.base, 0x41), 0);
    }
    // A token starts next, in this column.
    void at(uint32_t c) {
        state = 1;
        col = c;
        off = tok = 0;
        const Last& l = last_[c & 4095];
        exp_.clear();
        inc_.clear();
        line_.clear();
        if (l.col == c) {
            exp_.assign(l.b, l.len);
            if (l.num) {
                inc_ = std::to_string(l.n + 1);
                if (l.prev) line_ = std::to_string(l.n + (l.n - l.before));
            }
        }
        expectNext();
    }
    void put(unsigned char c) {
        if (text_.size() < 24) text_ += char(c);
        ++off;
        tok = hh(tok, c);
    }
    static int expectAt(const std::string& s, uint32_t off) { return s.empty() ? -1 : off < s.size() ? (unsigned char)s[off] : off == s.size() ? 256 : -1; }
    void expectNext() {
        expect = expectAt(exp_, off);
        expectInc = expectAt(inc_, off);
        expectLine = expectAt(line_, off);
    }
    void remember(std::string_view t, bool isKey, uint32_t keyHash) {
        Last& l = last_[col & 4095];
        const bool same = l.col == col;
        const int64_t had = l.n;
        const bool hadNum = same && l.num;
        l.col = col;
        l.len = uint8_t(std::min<size_t>(t.size(), sizeof l.b));
        std::memcpy(l.b, t.data(), l.len);
        int64_t n = 0;
        bool num = !t.empty() && t.size() <= 18;
        for (size_t i = 0; num && i < t.size(); ++i) {
            if (i == 0 && t[i] == '-' && t.size() > 1) continue;
            if (t[i] < '0' || t[i] > '9') num = false;
            else n = n * 10 + (t[i] - '0');
        }
        if (num && t[0] == '-') n = -n;
        l.num = num;
        l.prev = num && hadNum;
        l.before = had;
        l.n = n;
        if (isKey && !levels_.empty()) levels_.back().key = keyHash;
    }
    void endToken() {
        const bool key = state == 2 && !levels_.empty() && levels_.back().object && keyPos_();
        remember(text_, key, tok);
        state = 0;
        col = 0;
        off = tok = 0;
        expect = expectInc = expectLine = -1;
    }
    // Whether the token that ends was a key: its object's tokens alternate,
    // keys where a ',' or the '{' left it.
    bool keyPos_() const {
        const Level& t = levels_.back();
        return col == hh(hh(t.base, 0x4B), t.key) || col == hh(hh(t.base, 0x4B), 0);
    }

    std::vector<Last> last_;
    std::vector<Level> levels_;
    uint32_t deeper_ = 0;
    bool esc_ = false;
    std::string text_, exp_, inc_, line_;
};

// ------------------------------------------------------------- text ----
// How charts' JSON is written, read before each file: its model starts
// knowing the keys and their usual values (part of the format).
std::string_view primer(Part p) {
    switch (p) {
        case Part::song:
            return "{\"song\":\"Tutorial\",\"bpm\":100,\"speed\":1,\"needsVoices\":true,\"validScore\":true,\"arrowSkin\":\"\",\"splashSkin\":\"noteSplashes\",\"offset\":0,\"format\":\"psych_v1\",\"disableNoteRGB\":false}\n"
                   "{\"event7Value\":\"\",\"song\":\"Bopeebo\",\"songCreditIcon\":\"\",\"speed\":2.4,\"specialAudioName\":\"\",\"songCreditBarPath\":\"\",\"windowName\":\"\",\"specialEventsName\":\"\",\"needsVoices\":true,\"songCredit\":\"\",\"bpm\":150}\n"
                   "{\"song\":\"Fresh\",\"bpm\":120,\"speed\":1.6,\"needsVoices\":true}\n";
        case Part::stage:
            return "{\"player1\":\"bf\",\"player2\":\"dad\",\"gfVersion\":\"gf\",\"stage\":\"stage\"}\n"
                   "{\"player1\":\"bf-pixel\",\"player2\":\"senpai\",\"gfVersion\":\"gf-pixel\",\"stage\":\"school\"}\n";
        case Part::sections:
            return "[{\"sectionBeats\":4,\"sectionNotes\":[{\"__gh_stream\":0}],\"typeOfSection\":0,\"gfSection\":false,\"altAnim\":false,\"mustHitSection\":true,\"changeBPM\":false,\"bpm\":150},"
                   "{\"sectionNotes\":[{\"__gh_stream\":1}],\"lengthInSteps\":16,\"mustHitSection\":false},"
                   "{\"sectionNotes\":[{\"__gh_stream\":2}],\"mustHitSection\":true,\"gfSection\":false,\"altAnim\":false,\"changeBPM\":false,\"bpm\":150,\"sectionBeats\":4,\"lengthInSteps\":16,\"typeOfSection\":0}]\n";
        case Part::events:
            return "[[2000,[[\"Add Camera Zoom\",\"0.015\",\"0.03\"],[\"Change Character\",\"dad\",\"pico\"]]],[12500.5,[[\"Play Animation\",\"hey\",\"bf\"],[\"Hey!\",\"BF\",\"0.6\"]]]]\n";
        case Part::chart:
            return "{\"generatedBy\":\"\",\"format\":\"psych_v1_convert\",\"version\":\"2.0.0\"}\n";
        case Part::types:
            return "[\"Hurt Note\",\"Alt Animation\",\"No Animation\",\"GF Sing\"]\n";
        default:
            return {};
    }
}

class TextModel {
public:
    static constexpr int kCtx = 13;
    TextModel(Part part, uint64_t bytes)
        : bits_(tableBits((bytes + primer(part).size()) * 8, 12, 20)),
          mbits_(tableBits(bytes + primer(part).size(), 10, 22)),
          t_(size_t(kCtx) << bits_, kHalf),
          mtab_(size_t(1) << mbits_, 0),
          mx_(kCtx + 4, 8 * 4 * 4, 12, 14000),
          a1_(256),
          a2_(65536),
          a3_(65536) {
        for (auto& s : o0_) s = kHalf;
        for (auto& s : msm_) s = kHalf;
        hist_.reserve(size_t(std::min<uint64_t>(bytes + primer(part).size(), uint64_t(1) << 30)));
        hashes();
        for (const char ch : primer(part))
            for (int i = 7; i >= 0; --i) {
                p();
                update((static_cast<unsigned char>(ch) >> i) & 1);
            }
    }
    int p() {
        const uint32_t mask = (uint32_t(1) << bits_) - 1;
        for (int k = 0; k < kCtx; ++k) {
            uint32_t* s = &t_[(size_t(k) << bits_) + (mix32(h_[k] + uint32_t(c0_) * 0x2545F491u) & mask)];
            slot_[k] = s;
            mx_.add(stretch(p16(*s)));
        }
        mx_.add(stretch(p16(o0_[c0_])));
        mbit_ = -1;
        if (mlen_ > 0) {
            const int b = static_cast<unsigned char>(hist_[mptr_]);
            if (((b | 256) >> (8 - bitpos_)) == c0_) {
                mbit_ = (b >> (7 - bitpos_)) & 1;
                msmAt_ = std::min<uint32_t>(mlen_, 31) * 2 + uint32_t(mbit_);
                const int st = stretch(p16(msm_[msmAt_]));
                mx_.add(st);
                mx_.add(mbit_ ? int(std::min<uint32_t>(mlen_, 32)) * 16 : -int(std::min<uint32_t>(mlen_, 32)) * 16);
            }
        }
        if (mbit_ < 0) {
            mx_.add(0);
            mx_.add(0);
        }
        mx_.add(256);
        const int mstate = mbit_ < 0 ? 0 : mlen_ < 8 ? 1 : mlen_ < 24 ? 2 : 3;
        const int jstate = js_.state == 1 ? 1 : js_.state == 2 ? 2 : js_.state == 3 ? 3 : 0;
        pm_ = mx_.mix((bitpos_ * 4 + mstate) * 4 + jstate);
        const int p1 = a1_.pp(pm_, uint32_t(c0_));
        const int p2 = a2_.pp(pm_, uint32_t(c0_) | (c4_ & 0xFF) << 8);
        const int p3 = a3_.pp(pm_, mix32(h_[8] + uint32_t(c0_)) & 0xFFFF);
        return (pm_ * 2 + p1 + p2 * 2 + p3 * 3) >> 3;
    }
    void update(int y) {
        for (int k = 0; k < kCtx; ++k) learn(*slot_[k], y, k < 2 ? 1023 : 255);
        learn(o0_[c0_], y, 1023);
        if (mbit_ >= 0) learn(msm_[msmAt_], y, 1023);
        mx_.update(y);
        a1_.update(y, 7);
        a2_.update(y, 7);
        a3_.update(y, 6);
        c0_ = c0_ * 2 + y;
        if (++bitpos_ == 8) {
            byte(static_cast<unsigned char>(c0_ & 255));
            c0_ = 1;
            bitpos_ = 0;
        }
    }

private:
    void byte(unsigned char c) {
        hist_ += char(c);
        c8_ = (c8_ << 8) | (c4_ >> 24);
        c4_ = (c4_ << 8) | c;
        if (mlen_ > 0 && static_cast<unsigned char>(hist_[mptr_]) == c) {
            ++mlen_;
            ++mptr_;
        } else {
            mlen_ = 0;
        }
        const size_t n = hist_.size();
        if (n >= 6) {
            uint32_t h = 0;
            for (size_t i = n - 6; i < n; ++i) h = hh(h, static_cast<unsigned char>(hist_[i]));
            uint32_t& e = mtab_[h & ((uint32_t(1) << mbits_) - 1)];
            if (mlen_ == 0 && e > 0) {
                uint32_t len = 0;
                while (len < 64 && len < e && hist_[e - len - 1] == hist_[n - len - 1]) ++len;
                if (len >= 6) {
                    mlen_ = len;
                    mptr_ = e;
                }
            }
            e = uint32_t(n);
        }
        const bool wordChar = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c >= 128;
        if (wordChar) {
            word_ = hh(word_, c);
        } else if (word_) {
            word1_ = word_;
            word_ = 0;
        }
        js_.update(c);
        hashes();
    }
    void hashes() {
        h_[0] = hh(1, c4_ & 0xFF);
        h_[1] = hh(2, c4_ & 0xFFFF);
        h_[2] = hh(3, c4_ & 0xFFFFFF);
        h_[3] = hh(4, c4_);
        h_[4] = hh(hh(5, c4_), c8_ & 0xFF);
        h_[5] = hh(hh(6, c4_), c8_ & 0xFFFF);
        h_[6] = hh(hh(7, c4_), c8_);
        h_[7] = hh(hh(8, word_), word1_);
        h_[8] = hh(hh(hh(9, js_.col), std::min<uint32_t>(js_.off, 31)), uint32_t(js_.expect + 1));
        h_[9] = hh(hh(hh(10, js_.col), std::min<uint32_t>(js_.off, 31)), uint32_t(js_.expectInc + 1));
        h_[10] = hh(hh(hh(11, js_.col), std::min<uint32_t>(js_.off, 31)), uint32_t(js_.expectLine + 1));
        h_[11] = hh(hh(12, js_.col), js_.tok);
        h_[12] = hh(hh(hh(13, js_.depth), uint32_t(js_.state)), uint32_t(js_.expect + 1) << 8 | (c4_ & 0xFF));
    }

    int bits_, mbits_;
    std::vector<uint32_t> t_;
    std::array<uint32_t*, kCtx> slot_{};
    std::array<uint32_t, kCtx> h_{};
    std::array<uint32_t, 256> o0_{};
    std::array<uint32_t, 64> msm_{};
    std::vector<uint32_t> mtab_;
    uint32_t mptr_ = 0, mlen_ = 0, msmAt_ = 0;
    int mbit_ = -1;
    std::string hist_;
    int c0_ = 1, bitpos_ = 0;
    uint32_t c4_ = 0, c8_ = 0, word_ = 0, word1_ = 0;
    Json js_;
    Mixer mx_;
    Apm a1_, a2_, a3_;
    int pm_ = 32768;
};

#ifdef GH_CM_TRACE
}  // namespace
double gTrace[32];
bool gTraceOff = false;
namespace {
void traceBit(uint32_t what, int y, int p) {
    if (gTraceOff) return;
    const double q = std::clamp(p, 1, 65535) / 65536.0;
    gTrace[what & 31] += -std::log2(y ? q : 1 - q);
}
#endif
// ------------------------------------------------------ JSON's shape ----
// A JSON file as the game writes it (no spaces): coded as its shape - each
// value's kind, each object's keys, each array's length - and its words,
// each from what the same place had the last time (the same key of the
// object before it in its array, say): the same again, one more, as much
// more as the last time, or new (its letters then, by a model of their own).
// Charts' sections are much the same, one after another: they cost next to
// nothing. Anything else falls back to the bytes' model.

struct JNode {
    enum Kind : uint8_t { Object = 0, Array, String, Number, Bool, Null } kind = Null;
    bool yes = false;  // a Bool's
    std::string text;                                      // a string's inside, a number's digits
    std::vector<std::pair<std::string, JNode>> members;    // an object's (keys as written, inside the quotes)
    std::vector<JNode> items;                              // an array's
};

class JsonReader {
public:
    explicit JsonReader(std::string_view s) : p_(s.data()), e_(s.data() + s.size()) {}
    bool read(JNode& out) { return value(out, 0) && p_ == e_; }

private:
    bool str(std::string& out) {
        if (p_ == e_ || *p_ != '"') return false;
        const char* b = ++p_;
        while (p_ != e_ && *p_ != '"') {
            if (static_cast<unsigned char>(*p_) < 0x20) return false;
            if (*p_ == '\\') {
                if (++p_ == e_) return false;
            }
            ++p_;
        }
        if (p_ == e_) return false;
        out.assign(b, size_t(p_ - b));
        ++p_;
        return out.find('\0') == std::string::npos;
    }
    bool value(JNode& n, int depth) {
        if (p_ == e_ || depth > 200) return false;
        const char c = *p_;
        if (c == '{') {
            n.kind = JNode::Object;
            if (++p_ != e_ && *p_ == '}') return ++p_, true;
            for (;;) {
                n.members.emplace_back();
                if (!str(n.members.back().first) || p_ == e_ || *p_++ != ':' || !value(n.members.back().second, depth + 1)) return false;
                if (p_ == e_) return false;
                if (*p_ == '}') return ++p_, true;
                if (*p_++ != ',') return false;
            }
        }
        if (c == '[') {
            n.kind = JNode::Array;
            if (++p_ != e_ && *p_ == ']') return ++p_, true;
            for (;;) {
                n.items.emplace_back();
                if (!value(n.items.back(), depth + 1) || p_ == e_) return false;
                if (*p_ == ']') return ++p_, true;
                if (*p_++ != ',') return false;
            }
        }
        if (c == '"') {
            n.kind = JNode::String;
            return str(n.text);
        }
        const char* b = p_;
        while (p_ != e_ && ((*p_ >= '0' && *p_ <= '9') || (*p_ >= 'a' && *p_ <= 'z') || (*p_ >= 'A' && *p_ <= 'Z') || *p_ == '-' ||
                            *p_ == '+' || *p_ == '.'))
            ++p_;
        const std::string_view w(b, size_t(p_ - b));
        if (w.empty()) return false;
        if (w == "true" || w == "false") {
            n.kind = JNode::Bool;
            n.yes = w == "true";
        } else if (w == "null") n.kind = JNode::Null;
        else {
            n.kind = JNode::Number;
            n.text.assign(w);
        }
        return true;
    }
    const char* p_;
    const char* e_;
};

void writeJson(const JNode& n, std::string& out) {
    switch (n.kind) {
        case JNode::Object:
            out += '{';
            for (size_t i = 0; i < n.members.size(); ++i) {
                if (i) out += ',';
                out += '"';
                out += n.members[i].first;
                out += "\":";
                writeJson(n.members[i].second, out);
            }
            out += '}';
            break;
        case JNode::Array:
            out += '[';
            for (size_t i = 0; i < n.items.size(); ++i) {
                if (i) out += ',';
                writeJson(n.items[i], out);
            }
            out += ']';
            break;
        case JNode::String:
            out += '"';
            out += n.text;
            out += '"';
            break;
        case JNode::Number: out += n.text; break;
        case JNode::Bool: out += n.yes ? "true" : "false"; break;
        case JNode::Null: out += "null"; break;
    }
}

// A whole number as the game writes numbers (the fewest digits of %g that
// read back: 10 is "1e+01", 1200 "1.2e+03", 176 "176"), and back.
std::string gNumber(int64_t v) {
    if (v == 0) return "0";
    std::string sign = v < 0 ? "-" : "";
    uint64_t u = v < 0 ? uint64_t(0) - uint64_t(v) : uint64_t(v);
    std::string d = std::to_string(u);
    size_t keep = d.size();
    while (keep > 1 && d[keep - 1] == '0') --keep;
    if (keep == d.size()) return sign + d;  // no zeros at the end: as it is
    std::string out = sign + d[0];
    if (keep > 1) out += "." + d.substr(1, keep - 1);
    const size_t x = d.size() - 1;
    out += x < 10 ? "e+0" + std::to_string(x) : "e+" + std::to_string(x);
    return out;
}
bool wholeOf(const std::string& s, int64_t& v) {
    if (s.empty() || s.size() > 24) return false;
    size_t i = s[0] == '-' ? 1 : 0;
    uint64_t m = 0;
    int digits = 0, frac = 0;
    bool dot = false;
    for (; i < s.size() && s[i] != 'e'; ++i) {
        if (s[i] == '.') {
            if (dot) return false;
            dot = true;
            continue;
        }
        if (s[i] < '0' || s[i] > '9' || ++digits > 17) return false;
        m = m * 10 + uint64_t(s[i] - '0');
        if (dot) ++frac;
    }
    int x = 0;
    if (i < s.size()) {
        if (i + 2 >= s.size() || (s[i + 1] != '+' && s[i + 1] != '-')) return false;
        for (size_t j = i + 2; j < s.size(); ++j) {
            if (s[j] < '0' || s[j] > '9' || x > 100) return false;
            x = x * 10 + (s[j] - '0');
        }
        if (s[i + 1] == '-') x = -x;
    }
    x -= frac;
    if (x < 0 || x > 15) return false;
    for (int k = 0; k < x; ++k) m *= 10;
    if (m >> 53) return false;
    v = s[0] == '-' ? -int64_t(m) : int64_t(m);
    return gNumber(v) == s || std::to_string(v) == s;
}

class JsonModel {
public:
    JsonModel() : bits_(20), mx_(9, 1024, 12, 18000), apm_(1024) {}

    // Unpacking: no more than this many bytes may come out.
    void limit(uint64_t bytes) {
        limit_ = bytes;
        used_ = 0;
    }

    template <class C>
    void value(C& c, uint32_t slot, JNode& n, int depth) {
        if (depth > 200) bad("a JSON file nested too deep");
        spend(1);
        Slot& s = slots_[slot];
        // Its kind: as the last time here, or which.
        int kind = n.kind;
        const uint32_t kc = hh(slot, 0x10u + s.kind);
        if (flag(c, kind == s.kind, kc, 1)) kind = s.kind;
        else {
            int node = 1;
            for (int i = 2; i >= 0; --i) node = node * 2 + flag(c, (kind >> i) & 1, hh(kc, uint32_t(node)), 2);
            kind = node - 8;
            if (kind > JNode::Null || kind == s.kind) bad("a JSON file is damaged");
        }
        n.kind = JNode::Kind(kind);
        s.kind = uint8_t(kind);
        if (kind == JNode::Bool) {
            // As long a run as the one before it, then the other.
            const uint32_t bx = hh(hh(hh(slot, 0x50u + s.yes), std::min<uint32_t>(s.run, 63)), std::min<uint32_t>(s.prevRun, 63));
            n.yes = flag(c, n.yes == s.yes, bx, 12) ? s.yes : !s.yes;
            if (n.yes == s.yes) {
                ++s.run;
            } else {
                s.prevRun = s.run;
                s.run = 1;
            }
            s.yes = n.yes;
            return;
        }
        if (kind == JNode::Object) return object(c, slot, n, depth);
        if (kind == JNode::Array) return array(c, slot, n, depth);
        if (kind == JNode::String || kind == JNode::Number) return word(c, slot, n);
    }

private:
    struct Slot {
        uint8_t kind = JNode::Null;
        uint8_t how = 0;                   // how the word came the last time
        bool yes = false;                  // the last true or false here
        uint32_t run = 0, prevRun = 0;     // how many times running, and the run before
        std::string word, before;          // the last word here, and the one before
        std::vector<std::string> keys;     // the last object's keys
        uint64_t items = 0;                // the last array's length
    };

    template <class C>
    int flag(C& c, int y, uint32_t cx, uint32_t what) {
        const uint32_t h1 = hh(cx, what), h2 = hh(what, hist_ & 0xFF), h3 = hh(hh(cx, what), hist_ & 0xF);
        uint32_t& a = bits_.at(h1);
        uint32_t& b = bits_.at(h2);
        uint32_t& d = bits_.at(h3);
        mx_.add(stretch(p16(a)));
        mx_.add(stretch(p16(b)));
        mx_.add(stretch(p16(d)));
        mx_.add(256);
        const int pm = mx_.mix(int(what & 1023));
        const int pa = apm_.pp(pm, h1 & 1023);
        const int r = c.code(y, (pm + pa * 3) >> 2);
#ifdef GH_CM_TRACE
        if (!C::decoding) traceBit(what, r, (pm + pa * 3) >> 2);
#endif
        learn(a, r, 1023);
        learn(b, r, 255);
        learn(d, r, 1023);
        mx_.update(r);
        apm_.update(r, 6);
        hist_ = hist_ << 1 | uint32_t(r);
        return r;
    }

    template <class C>
    void object(C& c, uint32_t slot, JNode& n, int depth) {
        const std::vector<std::string> was = slots_[slot].keys;
        std::vector<std::string> keys;
        for (size_t i = 0;; ++i) {
            const uint32_t cx = hh(hh(slot, 0x20), uint32_t(std::min<size_t>(i, 63)) << 2 | (i < was.size() ? 1u : 0u) | (i == was.size() ? 2u : 0u));
            if (flag(c, C::decoding ? 0 : int(i == n.members.size()), cx, 3)) break;
            if (C::decoding) {
                if (n.members.size() >= (size_t(1) << 24)) bad("a JSON file is damaged");
                n.members.emplace_back();
            }
            std::string& key = n.members[i].first;
            if (i < was.size() && flag(c, C::decoding ? 0 : int(key == was[i]), hh(cx, 1), 4)) {
                key = was[i];
            } else {
                // One of the keys the object before had (which), or new.
                size_t at = was.size();
                if (!C::decoding)
                    for (size_t j = 0; j < was.size(); ++j)
                        if (was[j] == key) at = j;
                if (!was.empty() && flag(c, C::decoding ? 0 : int(at < was.size()), hh(cx, 2), 10)) {
                    uint64_t j = 0;
                    const int bits = bitLength(uint64_t(was.size() - 1));
                    for (int b = bits - 1; b >= 0; --b) j = j * 2 + uint64_t(flag(c, int((at >> b) & 1), hh(hh(slot, 0x4C), uint32_t(j)), 11));
                    if (j >= was.size()) bad("a JSON file is damaged");
                    key = was[size_t(j)];
                } else {
                    text(c, hh(slot, 0x4B), key, (i < was.size() ? was[i] : std::string()));
                }
            }
            keys.push_back(key);
            value(c, hh(slot, fold(fnv(key))), n.members[i].second, depth + 1);
        }
        slots_[slot].keys = std::move(keys);
    }

    template <class C>
    void array(C& c, uint32_t slot, JNode& n, int depth) {
        const uint64_t was = slots_[slot].items;
        const uint32_t item = hh(slot, 0xA77A);
        for (size_t i = 0;; ++i) {
            const uint32_t cx = hh(hh(slot, 0x30), uint32_t(std::min<size_t>(i, 15)) << 2 | (i < was ? 1u : 0u) | (i == was ? 2u : 0u));
            if (!flag(c, C::decoding ? 1 : int(i < n.items.size()), cx, 5)) break;
            if (C::decoding) {
                if (n.items.size() >= (size_t(1) << 26)) bad("a JSON file is damaged");
                n.items.emplace_back();
            }
            value(c, item, n.items[i], depth + 1);
        }
        slots_[slot].items = n.items.size();
    }

    // A string's or number's text: as before, one more, the same step on, or new.
    template <class C>
    void word(C& c, uint32_t slot, JNode& n) {
        Slot& s = slots_[slot];
        const std::string was = s.word;
        std::string inc, line;
        int64_t a = 0, b = 0;
        if (n.kind == JNode::Number && wholeOf(was, a)) {
            // In the way the last one was written.
            const bool g = gNumber(a) == was;
            inc = g ? gNumber(a + 1) : std::to_string(a + 1);
            if (wholeOf(s.before, b)) line = g ? gNumber(a + (a - b)) : std::to_string(a + (a - b));
        }
        const uint32_t cx = hh(hh(slot, 0x40u + n.kind), s.how);
        int how = 0;
        if (flag(c, C::decoding ? 0 : int(!was.empty() && n.text == was), cx, 6)) {
            n.text = was;
            how = 1;
        } else if (!inc.empty() && flag(c, C::decoding ? 0 : int(n.text == inc), hh(cx, 1), 7)) {
            n.text = inc;
            how = 2;
        } else if (!line.empty() && line != inc && flag(c, C::decoding ? 0 : int(n.text == line), hh(cx, 2), 8)) {
            n.text = line;
            how = 3;
        } else {
            text(c, hh(slot, 0x57), n.text, was);
            how = 4;
        }
        Slot& t = slots_[slot];
        t.how = uint8_t(how);
        t.before = was;
        t.word = n.text;
    }

    static uint64_t fnv(const std::string& s) {
        uint64_t h = 1469598103934665603ull;
        for (const char ch : s) h = (h ^ static_cast<unsigned char>(ch)) * 1099511628211ull;
        return h;
    }

    // Letters, ended by a 0, each by what came before it here and in the word before.
    template <class C>
    void text(C& c, uint32_t slot, std::string& s, const std::string& was) {
#ifdef GH_CM_TRACE
        if (!C::decoding && !gTraceOff && std::getenv("CMTXT")) std::fprintf(stderr, "[%s|%s] ", s.c_str(), was.c_str());
#endif
        if (C::decoding) s.clear();
        uint32_t c1 = 0, c2 = 0, c3 = 0;
        for (size_t i = 0;; ++i) {
            if (i > (size_t(1) << 24)) bad("a JSON file is damaged");
            const int ch = C::decoding ? 0 : (i < s.size() ? static_cast<unsigned char>(s[i]) : 0);
            const int exp = i < was.size() ? static_cast<unsigned char>(was[i]) : 0;
            const uint32_t cx[6] = {hh(slot, uint32_t(std::min<size_t>(i, 31))), hh(hh(slot, c1), uint32_t(exp)), hh(c1, c2 << 8 | c3),
                                    hh(0x77, c1 << 8 | c2), hh(hh(0x78, uint32_t(exp)), uint32_t(std::min<size_t>(i, 31))), hh(slot, c1 << 8 | c2)};
            int node = 1;
            for (int b = 7; b >= 0; --b) node = node * 2 + letter(c, (ch >> b) & 1, cx, uint32_t(node), exp);
            const int got = node - 256;
            if (got == 0) break;
            spend(1);
            if (C::decoding) s += char(got);
            c3 = c2;
            c2 = c1;
            c1 = uint32_t(got);
        }
    }
    template <class C>
    int letter(C& c, int y, const uint32_t* cx, uint32_t node, int exp) {
        uint32_t* s[6];
        for (int i = 0; i < 6; ++i) {
            s[i] = &bits_.at(hh(cx[i], node));
            lx_.add(stretch(p16(*s[i])));
        }
        // the letter the word before had here, bit by bit
        const int expBit = ((exp | 256) >> (8 - (bitLength(node) - 1))) == int(node) ? ((exp >> (8 - bitLength(node))) & 1) : -1;
        lx_.add(expBit < 0 ? 0 : expBit ? 400 : -400);
        lx_.add(256);
        const int pm = lx_.mix(int(node));
        const int r = c.code(y, pm);
#ifdef GH_CM_TRACE
        if (!C::decoding) traceBit(9, r, pm);
#endif
        for (int i = 0; i < 6; ++i) learn(*s[i], r, 255);
        lx_.update(r);
        return r;
    }

    void spend(uint64_t n) {
        if ((used_ += n) > limit_) bad("a JSON file is damaged");
    }

    uint64_t limit_ = UINT64_MAX, used_ = 0;
    Counters bits_;
    Mixer mx_;
    Mixer lx_{8, 256, 10, 16000};
    Apm apm_;
    std::unordered_map<uint32_t, Slot> slots_;
    uint32_t hist_ = 0;
};

uint32_t jsonRoot(Part p) { return hh(0x4A53, uint32_t(p)); }

// ---------------------------------------------------------- channels ----
// channels.bin: the kinds of note (lane, hold's length, type, alt), sorted.
// Each lane mostly has the kinds the lane before had: each kind is coded as
// the same as the lane before's at its place, or by what it is.
struct Channel {
    uint64_t lane = 0, type = 0;
    uint32_t length = 0;
    uint8_t alt = 0;
    bool operator==(const Channel&) const = default;
};

bool parseChannels(std::string_view raw, std::vector<Channel>& out) {
    const auto* p = reinterpret_cast<const unsigned char*>(raw.data());
    const auto* e = p + raw.size();
    uint64_t n = 0;
    if (!getVar(p, e, n) || n > raw.size()) return false;
    for (uint64_t i = 0; i < n; ++i) {
        Channel c;
        if (!getVar(p, e, c.lane) || e - p < 4) return false;
        c.length = uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24;
        p += 4;
        if (!getVar(p, e, c.type) || p == e) return false;
        c.alt = *p++;
        out.push_back(c);
    }
    return p == e;
}
void writeChannels(const std::vector<Channel>& ch, std::string& out) {
    putVar(out, ch.size());
    for (const Channel& c : ch) {
        putVar(out, c.lane);
        for (int i = 0; i < 4; ++i) out += char((c.length >> (8 * i)) & 0xFF);
        putVar(out, c.type);
        out += char(c.alt);
    }
}

template <class C>
void codeChannels(C& c, std::vector<Channel>& ch, uint64_t limit) {
    MixNumbers mix(16, 4);
    uint32_t cx[4];
    const auto ctx = [&](uint32_t a, uint32_t b, uint32_t d, uint32_t e) {
        cx[0] = a;
        cx[1] = b;
        cx[2] = d;
        cx[3] = e;
        return cx;
    };
    const uint64_t n = mix.code(c, ch.size(), ctx(0xD0, 0xD1, 0xD2, 0xD3));
    if (C::decoding) {
        if (n > limit) bad("channels.bin is damaged");
        ch.assign(size_t(n), Channel{});
    }
    std::vector<Channel> before, now;  // the lane before's kinds, this lane's
    std::vector<uint32_t> lengths;     // the lengths so far, first seen first
    uint32_t sameRun = 0;
    for (size_t i = 0; i < ch.size(); ++i) {
        Channel& k = ch[i];
        const size_t at = now.size();
        // A new lane? (the first is one)
        if (i == 0) {
            k.lane = mix.code(c, k.lane, ctx(0xD4, 0xD5, 0xD6, 0xD7));
        } else {
            const uint64_t step = C::decoding ? 0 : k.lane - ch[i - 1].lane;
            const uint32_t lx = hh(0xD8, uint32_t(std::min<size_t>(at, 63)) << 8 | uint32_t(std::min<size_t>(before.size(), 63)));
            const int moved = mix.bit(c, step != 0, ctx(lx, hh(0xD9, at == before.size()), hh(0xDA, at < before.size()), 0xDB), 0x200);
            if (moved) {
                k.lane = ch[i - 1].lane + 1 + mix.code(c, step - 1, ctx(0xDC, 0xDD, 0xDE, 0xDF));
                before.swap(now);
                now.clear();
            } else {
                k.lane = ch[i - 1].lane;
            }
        }
        const size_t pos = now.size();
        // As the lane before had it here?
        bool same = false;
        if (pos < before.size()) {
            Channel want = before[pos];
            want.lane = k.lane;
            same = mix.bit(c, C::decoding ? 0 : k == want, ctx(hh(0xE0, std::min<uint32_t>(sameRun, 15)), hh(0xE1, uint32_t(std::min<size_t>(pos, 63))), 0xE2, 0xE3), 0x201);
            if (same) k = want;
        }
        sameRun = same ? sameRun + 1 : 0;
        if (!same) {
            // Its length: one seen before (which), or new.
            size_t li = lengths.size();
            if (!C::decoding)
                for (size_t j = 0; j < lengths.size(); ++j)
                    if (lengths[j] == k.length) li = j;
            const uint32_t prevLen = pos ? now.back().length : 0xFFFFFFFFu;
            if (!lengths.empty() && mix.bit(c, li < lengths.size(), ctx(hh(0xE4, pos == 0), 0xE5, 0xE6, 0xE7), 0x202)) {
                li = size_t(mix.code(c, li, ctx(hh(0xE8, uint32_t(lengths.size())), hh(0xE9, pos == 0), 0xEA, 0xEB)));
                if (li >= lengths.size()) bad("channels.bin is damaged");
                k.length = lengths[li];
            } else {
                k.length = uint32_t(mix.code(c, k.length, ctx(hh(0xEC, prevLen >> 23), 0xED, 0xEE, 0xEF)));
                lengths.push_back(k.length);
            }
            const uint64_t prevType = i ? ch[i - 1].type : 0;
            k.type = mix.code(c, k.type, ctx(hh(0xF0, uint32_t(std::min<uint64_t>(prevType, 255))), 0xF1, 0xF2, 0xF3));
            k.alt = uint8_t(mix.code(c, k.alt, ctx(hh(0xF4, i ? ch[i - 1].alt : 0u), 0xF5, 0xF6, 0xF7)));
            if (C::decoding && k.alt > 255) bad("channels.bin is damaged");
        }
        now.push_back(k);
    }
}

// ------------------------------------------------- exact arithmetic ----
// The rows' times on a grid, as the charts' programs made them: a step
// times a whole number (a double's product, rounded as doubles round), and
// perhaps written with so many decimals. Done here in whole numbers alone,
// so every machine predicts each time to the bit.

struct U128 {
    uint64_t hi = 0, lo = 0;
};
U128 mul128(uint64_t a, uint64_t b) {
    const uint64_t a0 = uint32_t(a), a1 = a >> 32, b0 = uint32_t(b), b1 = b >> 32;
    const uint64_t p00 = a0 * b0, p01 = a0 * b1, p10 = a1 * b0, p11 = a1 * b1;
    const uint64_t mid = (p00 >> 32) + uint32_t(p01) + uint32_t(p10);
    return {p11 + (p01 >> 32) + (p10 >> 32) + (mid >> 32), (mid << 32) | uint32_t(p00)};
}
int bitsOf(U128 v) { return v.hi ? 128 - std::countl_zero(v.hi) : bitLength(v.lo); }
U128 shl128(U128 v, int s) {
    if (s <= 0) return v;
    if (s >= 128) return {};
    if (s >= 64) return {v.lo << (s - 64), 0};
    return {(v.hi << s) | (v.lo >> (64 - s)), v.lo << s};
}
U128 shr128(U128 v, int s) {
    if (s <= 0) return v;
    if (s >= 128) return {};
    if (s >= 64) return {0, v.hi >> (s - 64)};
    return {v.hi >> s, (v.lo >> s) | (v.hi << (64 - s))};
}
bool bit128(U128 v, int i) { return i >= 64 ? ((v.hi >> (i - 64)) & 1) : ((v.lo >> i) & 1); }
// Whether any of the s lowest bits is set.
bool lowAny(U128 v, int s) {
    if (s <= 0) return false;
    if (s >= 128) return v.hi || v.lo;
    if (s >= 64) return v.lo || (s > 64 && (v.hi & ((uint64_t(1) << (s - 64)) - 1)));
    return v.lo & ((uint64_t(1) << s) - 1);
}
// A double that is not negative (nor infinite, nor NaN) as m * 2^e.
struct Fp {
    uint64_t m = 0;
    int e = 0;
};
bool fpOf(uint64_t bits, Fp& f) {
    if (bits >> 63) return false;
    const int be = int(bits >> 52);
    const uint64_t frac = bits & ((uint64_t(1) << 52) - 1);
    if (be == 2047) return false;
    f.m = be ? frac | (uint64_t(1) << 52) : frac;
    f.e = be ? be - 1075 : -1074;
    return true;
}
// m * 2^e, and whether more was below (sticky), rounded to a double as
// doubles round (to the nearest, ties to even). False past the normal doubles.
bool roundToDouble(U128 m, int e, bool sticky, uint64_t& bits) {
    const int len = bitsOf(m);
    if (len == 0) {
        bits = 0;
        return !sticky;
    }
    uint64_t mm;
    if (len > 53) {
        const int sh = len - 53;
        const bool half = bit128(m, sh - 1), rest = sticky || lowAny(m, sh - 1);
        mm = shr128(m, sh).lo;
        if (half && (rest || (mm & 1))) ++mm;
        e += sh;
        if (mm >> 53) {
            mm >>= 1;
            ++e;
        }
    } else {
        if (sticky) return false;
        mm = m.lo << (53 - len);
        e -= 53 - len;
    }
    const int be = e + 1075;
    if (be <= 0 || be >= 2047) return false;
    bits = (uint64_t(be) << 52) | (mm & ((uint64_t(1) << 52) - 1));
    return true;
}
// k * s as a double product is (k < 2^53).
bool timesOf(uint64_t k, uint64_t s, uint64_t& out) {
    Fp f;
    if (!fpOf(s, f) || k >> 53) return false;
    if (k == 0 || f.m == 0) {
        out = 0;
        return true;
    }
    return roundToDouble(mul128(k, f.m), f.e, false, out);
}

int digitsOf(uint64_t v) {
    int d = 1;
    while (v >= 10) {
        v /= 10;
        ++d;
    }
    return d;
}
uint64_t pow10u(int n) {
    uint64_t p = 1;
    while (n-- > 0) p *= 10;
    return p;
}

// M * 10^E (E from -30 to 30) as the nearest double.
bool decimalToDouble(uint64_t M, int E, uint64_t& out) {
    if (M == 0) {
        out = 0;
        return true;
    }
    if (E < -30 || E > 30) return false;
    constexpr int kLimbs = 10;  // 320 bits
    uint32_t x[kLimbs] = {};
    int q = 0;
    bool sticky = false;
    if (E >= 0) {
        x[0] = uint32_t(M);
        x[1] = uint32_t(M >> 32);
        for (int i = 0; i < E; ++i) {
            uint64_t carry = 0;
            for (uint32_t& w : x) {
                const uint64_t v = uint64_t(w) * 10 + carry;
                w = uint32_t(v);
                carry = v >> 32;
            }
        }
    } else {
        const int n = -E;
        q = std::max(0, 58 + (n * 3322 + 999) / 1000 - bitLength(M));
        const int limb = q / 32, sh = q % 32;
        const U128 v = shl128({0, M}, sh);
        x[limb] = uint32_t(v.lo);
        x[limb + 1] = uint32_t(v.lo >> 32);
        x[limb + 2] = uint32_t(v.hi);
        for (int i = 0; i < n; ++i) {
            uint64_t rem = 0;
            for (int j = kLimbs - 1; j >= 0; --j) {
                const uint64_t v2 = (rem << 32) | x[j];
                x[j] = uint32_t(v2 / 10);
                rem = v2 % 10;
            }
            sticky = sticky || rem;
        }
    }
    int top = kLimbs - 1;
    while (top >= 0 && !x[top]) --top;
    if (top < 0) return false;
    // The top 64 bits (or all), the rest in sticky.
    const int len = top * 32 + 32 - std::countl_zero(x[top]);
    const int drop = std::max(0, len - 64);
    uint64_t v = 0;
    for (int b = len - 1; b >= drop; --b) v = (v << 1) | ((x[b / 32] >> (b % 32)) & 1);
    for (int w = 0; w < drop / 32 && !sticky; ++w) sticky = x[w] != 0;
    if (!sticky && drop % 32) sticky = (x[drop / 32] & ((uint32_t(1) << (drop % 32)) - 1)) != 0;
    return roundToDouble({0, v}, drop - q, sticky, out);
}

// A double (not negative) in tenths to the E-th (E <= 0) rounded to whole
// ones (D == 0) or to D significant digits: as printf's %.*f and %.*g write it.
bool decimalOf(uint64_t bits, int E, int D, uint64_t& M) {
    Fp f;
    if (!fpOf(bits, f) || E > 0 || E < -19) return false;
    if (f.m == 0) {
        M = 0;
        return true;
    }
    const U128 num = mul128(f.m, pow10u(-E));
    uint64_t whole;
    bool half = false, rest = false;
    if (f.e >= 0) {
        if (bitsOf(num) + f.e > 63) return false;
        whole = shl128(num, f.e).lo;
    } else {
        const int s = -f.e;
        if (s > 126) return false;
        const U128 w = shr128(num, s);
        if (w.hi || w.lo >> 63) return false;
        whole = w.lo;
        half = bit128(num, s - 1);
        rest = lowAny(num, s - 1);
    }
    const int j = D > 0 && whole ? std::max(0, digitsOf(whole) - D) : 0;
    if (j > 18) return false;
    const uint64_t u = pow10u(j), qn = whole / u, b = whole % u;
    bool up;
    if (u == 1) up = half && (rest || (qn & 1));
    else if (2 * b + 1 < u) up = false;
    else if (2 * b > u) up = true;
    else up = half || rest || (qn & 1);  // 2b == u: half way, unless more
    M = (qn + (up ? 1 : 0)) * u;
    return true;
}

// ------------------------------------------------------------- rows ----
// rows.bin: how many rows each array has, then each row's time as the
// second difference of the times' keys. Packed as the times are: on a grid
// (a step times a whole number, perhaps written with so many decimals) each
// time is how many steps from the one before, and how far from the grid
// (nearly always not at all); off it, the gap from the time before: one of
// the gaps used last, and how far from it, or a new one.

enum GridKind : int { kNoGrid = 0, kBinaryGrid = 1, kDecimalGrid = 2 };
struct Grid {
    int kind = kNoGrid;
    uint64_t step = 0;  // a double's bits
    int E = 0, D = 0;   // decimals: tenths to the E-th, D significant digits (0: E decides)
};

uint64_t keyOfBits(uint64_t b) { return (b >> 63) ? ~b : (b | (uint64_t(1) << 63)); }
uint64_t bitsOfKey(uint64_t k) { return (k >> 63) ? (k & ~(uint64_t(1) << 63)) : ~k; }
double asDouble(uint64_t b) {
    double d;
    std::memcpy(&d, &b, 8);
    return d;
}
uint64_t bitsOfDouble(double d) {
    uint64_t b;
    std::memcpy(&b, &d, 8);
    return b;
}

// Where k is on the grid: its time's key (false: no time there).
bool gridKey(const Grid& g, uint64_t k, int64_t r, uint64_t& key) {
    uint64_t t;
    if (!timesOf(k, g.step, t)) return false;
    if (g.kind == kBinaryGrid) {
        key = keyOfBits(t) + uint64_t(r);
        return true;
    }
    uint64_t M;
    if (!decimalOf(t, g.E, g.D, M)) return false;
    const uint64_t at = M + uint64_t(r);
    if ((r < 0 && at > M) || (r > 0 && at < M)) return false;
    if (!decimalToDouble(at, g.E, t)) return false;
    key = keyOfBits(t);
    return true;
}

class RowsModel {
public:
    explicit RowsModel(const Grid& g) : g_(g), num_(18), mix_(18, 6), ranks_(16 * 17 * 17, kHalf), flags_(64, kHalf) {}

    template <class C>
    uint64_t count(C& c, uint64_t v, uint32_t ctx) { return num_.code(c, v, ctx); }

    // The next row's key; its place on the grid in k (kOffGrid when off it).
    // When packing, on/kk/r say where the row is.
    template <class C>
    uint64_t key(C& c, uint64_t key, bool on, uint64_t kk, int64_t r, int64_t& kOut) {
        if (g_.kind != kNoGrid) {
            uint32_t& s = flags_[hist_ & 63];
            on = c.code(on, p16(s));
            learn(s, on, 255);
            hist_ = (hist_ << 1 | uint32_t(on)) & 63;
            if (on) {
                GH_CM_CAT(3);
                const int64_t dk1 = dk_[0], dk2 = dk_[1];
                const uint32_t phase = uint32_t(k_ % 48);
                const uint32_t cx[6] = {hh(0x61, uint32_t(dk1)), hh(hh(0x62, uint32_t(dk1)), uint32_t(dk2)),
                                        hh(hh(hh(hh(0x63, uint32_t(dk1)), uint32_t(dk2)), uint32_t(dk_[2])), uint32_t(dk_[3])),
                                        hh(0x64, phase), hh(hh(0x65, phase), uint32_t(dk1)), hh(0x66, uint32_t(k_ % 192))};
                const uint64_t z = mix_.code(c, C::decoding ? 0 : zigzag(int64_t(kk - k_)), cx);
                const int64_t d = unzigzag(z);
                kk = k_ + uint64_t(d);
                if (C::decoding && (kk >> 53)) bad("rows.bin is damaged");
                GH_CM_CAT(4);
                const uint32_t rx[6] = {hh(0x71, lastR_ == 0), hh(0x72, uint32_t(z)), hh(0x73, phase), hh(0x74, lastR_ == 0 ? 0u : 1u + uint32_t(rCount_ & 3)), 0x75, 0x76};
                const uint64_t rz = mix_.code(c, C::decoding ? 0 : zigzag(r), rx);
                r = unzigzag(rz);
                uint64_t got;
                if (!gridKey(g_, kk, r, got)) bad("rows.bin is damaged");
                lastR_ = r;
                rCount_ = r ? rCount_ + 1 : 0;
                dk_[3] = dk_[2];
                dk_[2] = dk_[1];
                dk_[1] = dk_[0];
                dk_[0] = d;
                k_ = kk;
                kOut = int64_t(kk);
                plainUse(got);
                return got;
            }
        }
        kOut = -1;
        GH_CM_CAT(5);
        return plain(c, key);
    }

private:
    struct Slot {
        uint64_t gap = 0;
        int e = 0;
    };
    // The power of two of a key's time.
    static int exponent(uint64_t key) { return int((bitsOfKey(key) >> 52) & 0x7FF); }
    uint64_t scaled(int j, int e) const {
        const Slot& s = slots_[size_t(j)];
        const int64_t g = int64_t(s.gap);
        if (s.e == e || s.e == 0 || e == 0 || std::abs(s.e - e) > 16) return s.gap;
        return s.e > e ? uint64_t(g * (int64_t(1) << (s.e - e))) : uint64_t(g >> (e - s.e));
    }
    // A row on the grid: its gap joins the gaps used.
    void plainUse(uint64_t key) {
        const uint64_t gap = key - prev_;
        const int e = exponent(prev_);
        int j = 0;
        while (j < n_ && !(slots_[size_t(j)].gap == gap && slots_[size_t(j)].e == e)) ++j;
        if (j == n_) {
            if (n_ < int(slots_.size())) ++n_;
            j = n_ - 1;
        }
        std::rotate(slots_.begin(), slots_.begin() + j, slots_.begin() + j + 1);
        slots_[0] = {gap, e};
        prev_ = key;
    }
    template <class C>
    uint64_t plain(C& c, uint64_t key) {
        const int e = exponent(prev_);
        const uint64_t gap = key - prev_;
        int best = -1;
        uint64_t bestFar = 0;
        if (!C::decoding) {
            for (int j = 0; j < n_; ++j) {
                const int64_t d = int64_t(gap - scaled(j, e));
                const uint64_t far = d < 0 ? uint64_t(0) - uint64_t(d) : uint64_t(d);
                if (best < 0 || far < bestFar) {
                    best = j;
                    bestFar = far;
                }
            }
            if (best >= 0 && bestFar >= (uint64_t(1) << 24)) best = -1;
        }
        int rank = -1;
        for (int k = 0; k < n_; ++k) {
            uint32_t& s = ranks_[size_t(k) * 289 + size_t(r1_) * 17 + size_t(r2_)];
            const int y = c.code(best == k, p16(s));
            learn(s, y, 255);
            if (y) {
                rank = k;
                break;
            }
        }
        uint64_t got;
        if (rank >= 0) {
            const uint64_t z = num_.code(c, zigzag(int64_t(gap - scaled(rank, e))), hh(0x52, uint32_t(rank) << 1 | uint32_t(lastExact_)));
            got = scaled(rank, e) + uint64_t(unzigzag(z));
            lastExact_ = z == 0;
        } else {
            got = uint64_t(unzigzag(num_.code(c, zigzag(int64_t(gap)), 0x45)));
            lastExact_ = false;
        }
        r2_ = r1_;
        r1_ = rank < 0 ? 16 : rank;
        plainUse(prev_ + got);
        return prev_;
    }

    Grid g_;
    Numbers num_;
    MixNumbers mix_;
    std::vector<uint32_t> ranks_, flags_;
    std::array<Slot, 16> slots_{};
    int n_ = 0, r1_ = 16, r2_ = 16;
    bool lastExact_ = false;
    uint64_t prev_ = 0, k_ = 0;
    uint32_t hist_ = 0, rCount_ = 0;
    int64_t dk_[4] = {0, 0, 0, 0}, lastR_ = 0;
};

template <class C>
void codeGrid(C& c, Numbers& n, Grid& g) {
    g.kind = int(n.code(c, uint64_t(g.kind), 0x30));
    if (g.kind > kDecimalGrid) bad("rows.bin is damaged");
    if (g.kind == kNoGrid) return;
    g.step = n.code(c, g.step, 0x31);
    if (g.kind == kDecimalGrid) {
        g.E = -int(n.code(c, uint64_t(-g.E), 0x32));
        g.D = int(n.code(c, uint64_t(g.D), 0x33));
        if (g.E < -19 || g.D > 19) bad("rows.bin is damaged");
    }
}

// Where each row is on the grid (or off it: on false).
struct Placed {
    bool on = false;
    uint64_t k = 0;
    int64_t r = 0;
};

// The row on the grid as near as it is (false: not on it).
bool placeOn(const Grid& g, uint64_t key, Placed& p) {
    if (g.kind == kNoGrid) return false;
    const uint64_t bits = bitsOfKey(key);
    if (bits >> 63) return false;  // before 0
    const double t = asDouble(bits), s = asDouble(g.step);
    if (!(t >= 0) || !(t < 9e15) || !(s > 0)) return false;
    const double kf = t / s;
    if (!(kf < 4e15)) return false;
    const int64_t k0 = int64_t(kf + 0.5);
    bool found = false;
    uint64_t bestFar = 0;
    for (int64_t dk : {0, -1, 1}) {
        const int64_t k = k0 + dk;
        if (k < 0) continue;
        uint64_t at;
        if (g.kind == kBinaryGrid) {
            if (!gridKey(g, uint64_t(k), 0, at)) continue;
            const int64_t r = int64_t(key - at);
            const uint64_t far = r < 0 ? uint64_t(-r) : uint64_t(r);
            if (far <= 64 && (!found || far < bestFar)) {
                found = true;
                bestFar = far;
                p = {true, uint64_t(k), r};
            }
            continue;
        }
        for (int64_t r : {0, 1, -1, 2, -2, 3, -3, 4, -4}) {
            const uint64_t far = uint64_t(r < 0 ? -r : r);
            if (found && far >= bestFar) break;
            if (gridKey(g, uint64_t(k), r, at) && at == key) {
                found = true;
                bestFar = far;
                p = {true, uint64_t(k), r};
                break;
            }
        }
        if (found && bestFar == 0) break;
    }
    return found;
}

// rows.bin's numbers, if it is rows.bin as the game writes it (each number
// as short as it goes).
bool parseRows(std::string_view raw, uint64_t& arrays, std::vector<uint64_t>& rows, std::vector<uint64_t>& keys) {
    const auto* p = reinterpret_cast<const unsigned char*>(raw.data());
    const auto* e = p + raw.size();
    uint64_t total = 0;
    bool ok = getVar(p, e, arrays) && arrays <= raw.size();
    for (uint64_t a = 0; ok && a < arrays; ++a) {
        uint64_t n = 0;
        ok = getVar(p, e, n) && n <= raw.size() && (total += n) <= raw.size();
        rows.push_back(n);
    }
    uint64_t key = 0, delta = 0;
    for (uint64_t i = 0; ok && i < total; ++i) {
        uint64_t z = 0;
        ok = getVar(p, e, z);
        delta += uint64_t(unzigzag(z));
        key += delta;
        keys.push_back(key);
    }
    if (!ok || p != e) return false;
    std::string again;
    putVar(again, arrays);
    for (const uint64_t n : rows) putVar(again, n);
    uint64_t pk = 0, pd = 0;
    for (const uint64_t k : keys) {
        const uint64_t d = k - pk;
        putVar(again, zigzag(int64_t(d - pd)));
        pk = k;
        pd = d;
    }
    return again == raw;
}

// Which array each row is in: after each row's time, whether it starts the
// next array (and how many empty ones come before it), by where the time is
// (a new bar of the grid, say). The last array's rows end the rows.
class Bounds {
public:
    Bounds() : mix_(16, 6) {}
    template <class C>
    uint64_t first(C& c, uint64_t a) {
        const uint32_t cx[6] = {0xB0, 0xB1, 0xB2, 0xB3, 0xB4, 0xB5};
        return mix_.code(c, a, cx);
    }
    // How many arrays on from the row before's (0: the same array).
    template <class C>
    uint64_t next(C& c, uint64_t step, int64_t k, int64_t kPrev, uint64_t key, uint64_t keyPrev) {
        uint32_t cross = 0;
        int64_t dk = -1;
        if (k >= 0 && kPrev >= 0) {
            dk = k - kPrev;
            int b = 0;
            for (const int64_t m : {2, 3, 4, 6, 8, 12, 16, 24, 32, 48, 64, 96, 128, 192})
                cross |= uint32_t(k / m != kPrev / m) << b++;
        } else {
            const uint64_t gap = key - keyPrev;
            cross = 0x8000u | uint32_t(bitLength(gap));
        }
        const uint32_t dkc = dk < 0 ? 0xFFFFu : uint32_t(std::min<int64_t>(dk, 1000));
        const uint32_t phase = k >= 0 ? uint32_t(k % 192) : 0xFFFFu;
        const uint32_t cx[6] = {hh(0xB6, cross << 1 | uint32_t(dk == 0)), hh(0xB7, std::min<uint32_t>(in_, 63)),
                                hh(hh(0xB8, std::min<uint32_t>(in_, 63)), std::min<uint32_t>(last_, 63)), hh(0xB9, phase),
                                hh(hh(0xBA, cross & 0x7F), dkc), hh(0xBB, hist_ & 0xFF)};
        const int moved = mix_.bit(c, step != 0, cx, 1);
        hist_ = hist_ << 1 | uint32_t(moved);
        if (!moved) {
            ++in_;
            return 0;
        }
        const auto bars = [&](int64_t m) { return k >= 0 && kPrev >= 0 ? uint32_t(std::min<int64_t>(k / m - kPrev / m, 255)) : 0xFFFFu; };
        const uint32_t sx[6] = {hh(0xC0, bars(16)), hh(0xC1, bars(4)), hh(0xC2, bars(48)), hh(0xC3, dkc), hh(0xC4, bars(64)), hh(0xC5, uint32_t(lastSkip_))};
        const uint64_t s = mix_.code(c, step - 1, sx) + 1;
        lastSkip_ = std::min<uint64_t>(s, 255);
        last_ = in_;
        in_ = 1;
        return s;
    }

private:
    MixNumbers mix_;
    uint32_t in_ = 1, last_ = 0, hist_ = 0;
    uint64_t lastSkip_ = 0;
};

// The rows (each array's count) and their times, packed or unpacked.
template <class C>
void codeRows(C& c, const Grid& g, uint64_t& arrays, std::vector<uint64_t>& rows, std::vector<uint64_t>& keys, size_t upTo,
              std::vector<int64_t>* ks, uint64_t limit) {
    Numbers head(10);
    arrays = head.code(c, arrays, 0x40);
    if (C::decoding && arrays > limit) bad("rows.bin is damaged");
    uint64_t total = head.code(c, keys.size(), 0x42);
    if (C::decoding && (total > limit || (total && !arrays))) bad("rows.bin is damaged");
    std::vector<uint64_t> arrOf;
    if (!C::decoding) {
        for (uint64_t a = 0; a < arrays; ++a) arrOf.insert(arrOf.end(), size_t(rows[size_t(a)]), a);
    } else {
        rows.assign(size_t(arrays), 0);
        keys.clear();
    }
    RowsModel m(g);
    Bounds b;
    if (ks) ks->clear();
    uint64_t arr = 0, keyPrev = 0;
    int64_t kPrev = -1;
    for (uint64_t i = 0; i < total && i < upTo; ++i) {
        Placed p;
        const bool on = !C::decoding && placeOn(g, keys[size_t(i)], p);
        int64_t k = -1;
        const uint64_t key = m.key(c, C::decoding ? 0 : keys[size_t(i)], on, p.k, p.r, k);
        if (i == 0) arr = b.first(c, C::decoding ? 0 : arrOf[0]);
        else arr += b.next(c, C::decoding ? 0 : arrOf[size_t(i)] - arr, k, kPrev, key, keyPrev);
        if (arr >= arrays) bad("rows.bin is damaged");
        if (C::decoding) {
            ++rows[size_t(arr)];
            keys.push_back(key);
        }
        if (ks) ks->push_back(k);
        kPrev = k;
        keyPrev = key;
    }
}

std::string codeRowsWith(const Grid& g, uint64_t arrays, std::vector<uint64_t> rows, std::vector<uint64_t> keys, size_t upTo,
                         std::vector<int64_t>* ks) {
    std::string out(1, char(0));
    Enc c{Encoder(out)};
    Numbers head(10);
    Grid gg = g;
    codeGrid(c, head, gg);
    codeRows(c, g, arrays, rows, keys, upTo, ks, UINT64_MAX);
    c.e.flush();
    return out;
}

// The grids the times may be on: from the steps the song's BPMs give
// (hints), and from the gaps between the times.
std::vector<Grid> gridsFor(const std::vector<uint64_t>& keys, const std::vector<double>& hints) {
    std::vector<double> t;
    for (const uint64_t k : keys) {
        const uint64_t b = bitsOfKey(k);
        const double v = asDouble(b);
        if (!(b >> 63) && v > 0 && v < 9e15) t.push_back(v);
    }
    std::vector<Grid> out;
    if (t.size() < 4) return out;
    std::sort(t.begin(), t.end());
    t.erase(std::unique(t.begin(), t.end()), t.end());
    const size_t sample = std::min<size_t>(t.size(), 4096);
    const auto at = [&](size_t i) { return t[i * t.size() / sample]; };
    // How many times sit within a part in `tol` of a multiple of s.
    const auto fit = [&](double s, double tol) {
        size_t n = 0;
        for (size_t i = 0; i < sample; ++i) {
            const double x = at(i) / s;
            if (std::fabs(x - std::floor(x + 0.5)) < tol) ++n;
        }
        return n;
    };
    static constexpr int kDivs[] = {1, 2, 3, 4, 6, 8, 12, 16, 24, 32, 48, 64, 96, 128, 192, 256, 384, 512, 768, 1024, 1536, 3072};
    // Each step to try, with how many times it puts on its grid.
    struct Cand {
        double step;
        size_t fit;
        bool exact;  // from a BPM: as it is, not from the times
    };
    std::vector<Cand> cands;
    for (const double h : hints) {
        if (!(h > 0) || !(h < 1e12)) continue;
        size_t bestFit = 0;
        double bestStep = 0;
        for (const int m : kDivs) {
            const double s = h / m;
            const size_t f = fit(s, 1e-3);
            if (f > bestFit + sample / 200) {
                bestFit = f;
                bestStep = s;
            }
        }
        if (bestStep > 0 && bestFit >= sample / 4) cands.push_back({bestStep, bestFit, true});
    }
    // From the gaps: the commonest (to a part in a million), and the steps
    // it may be made of, made exact by the latest times on them.
    std::vector<double> gaps;
    for (size_t i = 1; i < t.size(); ++i) {
        const double d = t[i] - t[i - 1];
        if (d > 1e-9 && d > t[i] * 1e-9) gaps.push_back(d);
    }
    if (!gaps.empty()) {
        std::sort(gaps.begin(), gaps.end());
        double common = gaps[0];
        size_t bestRun = 0;
        for (size_t i = 0; i < gaps.size();) {
            size_t j = i;
            while (j < gaps.size() && gaps[j] - gaps[i] <= gaps[i] * 1e-6) ++j;
            if (j - i > bestRun) {
                bestRun = j - i;
                common = gaps[i + (j - i) / 2];
            }
            i = j;
        }
        size_t bestFit = 0;
        double bestStep = 0;
        for (const int m : kDivs) {
            double s = common / m;
            // Made exact: each time near the grid, the latest first, tells
            // the step better (k = t / s).
            for (int pass = 0; pass < 3; ++pass)
                for (size_t i = sample; i-- > 0;) {
                    const double x = at(i) / s;
                    const double k = std::floor(x + 0.5);
                    if (k >= 1 && std::fabs(x - k) < 0.05) {
                        s = at(i) / k;
                        break;
                    }
                }
            const size_t f = fit(s, 1e-3);
            if (f > bestFit + sample / 200) {
                bestFit = f;
                bestStep = s;
            }
        }
        if (bestStep > 0 && bestFit >= sample / 4) cands.push_back({bestStep, bestFit, false});
    }
    std::sort(cands.begin(), cands.end(), [](const Cand& a, const Cand& b) { return a.fit > b.fit; });
    if (cands.size() > 2) cands.resize(2);
    std::vector<uint64_t> probe;
    for (size_t i = 0; i < sample; ++i) probe.push_back(keyOfBits(bitsOfDouble(at(i))));
    const auto exact = [&](const Grid& g) {
        size_t n = 0;
        for (const uint64_t k : probe) {
            Placed p;
            if (placeOn(g, k, p) && p.r == 0) ++n;
        }
        return n;
    };
    // Written with so many decimals: the fewest that read back as each time.
    std::vector<int> decimals, digits;
    for (size_t i = 0; i < sample; ++i) {
        const uint64_t b = bitsOfDouble(at(i));
        for (int prec = 1; prec <= 17; ++prec) {
            char buf[40];
            std::snprintf(buf, sizeof buf, "%.*e", prec - 1, asDouble(b));
            uint64_t M = 0;
            int nd = 0;
            const char* q = buf;
            for (; *q && *q != 'e'; ++q)
                if (*q >= '0' && *q <= '9') {
                    M = M * 10 + uint64_t(*q - '0');
                    ++nd;
                }
            const int x = *q == 'e' ? std::atoi(q + 1) : 0;
            int E10 = x - (nd - 1);
            uint64_t back;
            if (decimalToDouble(M, E10, back) && back == b) {
                while (M && M % 10 == 0) {
                    M /= 10;
                    ++E10;
                    --nd;
                }
                decimals.push_back(std::max(0, -E10));
                digits.push_back(nd);
                break;
            }
        }
    }
    std::sort(decimals.begin(), decimals.end());
    std::sort(digits.begin(), digits.end());
    const double tmax = t.back();
    for (const Cand& cand : cands) {
        uint64_t s0 = bitsOfDouble(cand.step);
        if (!cand.exact) {
            // From the latest time on the grid.
            for (size_t i = t.size(); i-- > 0;) {
                const double x = t[i] / cand.step;
                const double k = std::floor(x + 0.5);
                if (k >= 1 && std::fabs(x - k) < 1e-3) {
                    s0 = bitsOfDouble(t[i] / k);
                    break;
                }
            }
        }
        Grid bin;
        bin.kind = kBinaryGrid;
        bin.step = s0;
        size_t binHits = exact(bin);
        for (int d = -8; d <= 8; ++d) {
            if (!d) continue;
            Grid g = bin;
            g.step = s0 + uint64_t(int64_t(d));
            const size_t h = exact(g);
            if (h > binHits) {
                binHits = h;
                bin = g;
            }
        }
        out.push_back(bin);
        if (decimals.empty()) continue;
        for (const size_t q : {size_t(99), size_t(90), size_t(50)}) {
            const int F = decimals[decimals.size() * q / 100], D = digits[digits.size() * q / 100];
            for (const int sig : {0, D}) {
                Grid g;
                g.kind = kDecimalGrid;
                g.E = -F;
                g.D = sig;
                if (F > 19 || tmax * std::pow(10.0, F) > 9e18 || (sig && D >= 17)) continue;
                bool seen = false;
                for (const Grid& o : out)
                    seen |= o.kind == g.kind && o.E == g.E && o.D == g.D && (o.step >> 8) == (s0 >> 8);
                if (seen) continue;
                // The step: as it is, or the middle of those that round
                // each time to its decimals (whichever puts more on the grid).
                g.step = s0;
                double lo = 0, hi = 1e300;
                for (size_t i = 0; i < sample; ++i) {
                    const double v = at(i);
                    const double k = std::floor(v / asDouble(s0) + 0.5);
                    if (k < 1 || std::fabs(v / asDouble(s0) - k) > 1e-3) continue;
                    double unit = std::pow(10.0, -F);
                    if (sig) unit = std::max(unit, std::pow(10.0, std::floor(std::log10(v)) + 1 - sig));
                    lo = std::max(lo, (v - unit * 0.5) / k);
                    hi = std::min(hi, (v + unit * 0.5) / k);
                }
                size_t hits = exact(g);
                if (lo < hi) {
                    Grid m2 = g;
                    m2.step = bitsOfDouble((lo + hi) * 0.5);
                    const size_t h2 = exact(m2);
                    if (h2 > hits) {
                        hits = h2;
                        g = m2;
                    }
                }
                out.push_back(g);
            }
        }
    }
    return out;
}

}  // namespace

// ------------------------------------------------------------ notes ----
// Row by row: which lanes have notes (by what the lanes had the rows before,
// what the same rows were followed by before, the gap in time), then each
// lane's kinds of note and how many notes each place has.

Kinds Kinds::of(const std::vector<int>& noteData) {
    Kinds k;
    k.laneOf.resize(noteData.size());
    for (size_t i = 0; i < noteData.size(); ++i) {
        if (i == 0 || noteData[i] != noteData[i - 1]) k.laneStart.push_back(uint32_t(i));
        k.laneOf[i] = uint32_t(k.laneStart.size() - 1);
    }
    k.laneStart.push_back(uint32_t(noteData.size()));
    return k;
}

namespace {

// A Count from its 64-bit words (the lowest first).
Count countOf(std::vector<uint64_t>& w) {
    while (!w.empty() && w.back() == 0) w.pop_back();
    Count c;
    for (size_t i = 0; i < w.size(); ++i) {
        if (i < Count::kInline) c.w[i] = w[i];
        else c.hi.push_back(w[i]);
    }
    return c;
}

// Counts of any size: as Numbers codes a number (its length in bits, then
// the bits under the top one), past 64 bits too.
class BigNumbers {
public:
    explicit BigNumbers(int bits) : num_(bits), t_(bits) {}
    Numbers& small() { return num_; }
    template <class C>
    void code(C& c, Count& v, uint32_t ctx) {
        const bool big = !C::decoding && !v.fits64();
        if (!num_.flag(c, big, hh(ctx, 0xB16))) {
            v = Count(num_.code(c, C::decoding ? 0 : v.w[0], ctx));
            return;
        }
        const uint64_t bits = num_.code(c, C::decoding ? 0 : uint64_t(v.bits()) - 65, hh(ctx, 0xB17)) + 65;
        if (bits > (uint64_t(1) << 32)) bad("a count too long");
        std::vector<uint64_t> w(size_t((bits + 63) / 64), 0);
        w[size_t((bits - 1) / 64)] |= uint64_t(1) << ((bits - 1) % 64);
        int prev = 1;
        for (uint64_t j = bits - 1; j-- > 0;) {
            const uint64_t from = bits - 2 - j;
            const int y = C::decoding ? 0 : int((v.word(size_t(j / 64)) >> (j % 64)) & 1);
            uint32_t& s = t_.at(hh(hh(ctx, 0xB18), uint32_t(std::min<uint64_t>(from, 15)) << 1 | uint32_t(prev)));
            const int r = c.code(y, p16(s));
            learn(s, r, 60);
            if (r) w[size_t(j / 64)] |= uint64_t(1) << (j % 64);
            prev = r;
        }
        if (C::decoding) v = countOf(w);
    }

private:
    Numbers num_;
    Counters t_;
};

class NotesModel {
public:
    NotesModel(const Kinds& k, Form form)
        : blocks_(form == Form::blocks),
          k_(k),
          lanes_(uint32_t(k.laneStart.size() - 1)),
          dense_(lanes_ <= 64),
          num_(18),
          t_(20),
          mx_(11, 128, 10, 16000),
          apm_(512),
          match_(size_t(1) << 16, 0),
          lastRow_(lanes_, 0),
          lastCount_(lanes_, Count(0)),
          lastRank_(lanes_, 0),
          lastCells_(lanes_, 1),
          counts_(18, 6),
          deltas_(16, 4),
          last1_(65536, 0),
          last2_(65536, 0),
          lastDelta_(lanes_, 0),
          lastLess_(lanes_, 0),
          lastMore_(lanes_, 0),
          more_(14) {}

    void onBlocks(void (*tick)(void*, uint64_t), void* ctx) {
        tick_ = tick;
        tickCtx_ = ctx;
    }

    // What is left of the notes and places: version 3's last place's notes
    // are what is left (not coded); version 4 codes them as any place's.
    void left(const Count& notes, uint64_t cells) {
        notesLeft_ = notes;
        cellsLeft_ = cells;
    }

    // The row: its time's key, its place on the grid (-1: off it), and its
    // places in order of kind (each with a note at least).
    template <class C>
    void row(C& c, uint64_t key, int64_t g0, std::vector<Place>& pl) {
        if (row_ && g0 >= 0 && gPrev_ >= 0 && g0 >= gPrev_) {
            dt_ = 0x8000u | uint32_t(std::min<int64_t>(g0 - gPrev_, 4095));
        } else {
            const uint64_t gap = row_ ? key - keyPrev_ : 0;
            const int bl = bitLength(gap);
            dt_ = uint32_t(bl) << 2 | uint32_t(bl >= 3 ? (gap >> (bl - 3)) & 3 : 0);
        }
        phase_ = g0 >= 0 ? 0x100u | uint32_t(g0 % 48) : 0u;
        // The lanes with notes.
        present_.clear();
        if (!C::decoding) {
            for (size_t i = 0; i < pl.size(); ++i) {
                if (pl[i].n.isZero() || pl[i].ch >= k_.laneOf.size() || (i && pl[i].ch <= pl[i - 1].ch))
                    bad("a row the codec does not take");
                const uint32_t l = k_.laneOf[pl[i].ch];
                if (present_.empty() || present_.back() != l) present_.push_back(l);
            }
            if (present_.empty()) bad("a row without notes");
        }
        if (dense_) {
            uint64_t want = 0;
            for (const uint32_t l : present_) want |= uint64_t(1) << l;
            cur_ = 0;
            const uint64_t predicted = matchRow_ ? masks_[size_t(matchRow_ - 1)] : 0;
            for (uint32_t l = 0; l < lanes_; ++l) {
                int y = int((want >> l) & 1);
                if (!(l + 1 == lanes_ && cur_ == 0)) y = laneBit(c, y, l, predicted);
                else y = 1;
                if (y) cur_ |= uint64_t(1) << l;
            }
            if (C::decoding) {
                for (uint32_t l = 0; l < lanes_; ++l)
                    if ((cur_ >> l) & 1) present_.push_back(l);
            }
            // What follows these rows, for when they come again.
            if (masks_.size() < (size_t(1) << 24)) masks_.push_back(cur_);
            matchLen_ = matchRow_ && predicted == cur_ ? std::min<uint32_t>(matchLen_ + 1, 15) : 0;
            const uint32_t hist = hh(hh(fold(prev_), fold(prev2_)), fold(prev3_)) & 0xFFFF;
            if (masks_.size() < (size_t(1) << 24)) match_[hist] = uint32_t(masks_.size());
            prev3_ = prev2_;
            prev2_ = prev_;
            prev_ = cur_;
            const uint32_t next = hh(hh(fold(prev_), fold(prev2_)), fold(prev3_)) & 0xFFFF;
            matchRow_ = match_[next];
        } else {
            const uint64_t m = num_.small().code(c, present_.size() - 1, hh(0x90, std::min<uint32_t>(lastPresent_, 15)));
            if (m >= lanes_) bad("the notes are damaged");
            uint64_t at = 0;
            for (uint64_t i = 0; i <= m; ++i) {
                const uint64_t want = C::decoding ? 0 : (i ? present_[size_t(i)] - present_[size_t(i - 1)] - 1 : present_[0]);
                const uint64_t v = num_.small().code(c, want, hh(0x91, uint32_t(i ? 1 : 0)));
                at = i ? at + v + 1 : v;
                if (at >= lanes_ || (i && v >= lanes_)) bad("the notes are damaged");
                if (C::decoding) present_.push_back(uint32_t(at));
            }
            lastPresent_ = uint32_t(m);
        }
        // Each lane's places.
        GH_CM_CAT(8);
        size_t at = 0;
        std::vector<Place> out;
        if (C::decoding) out.reserve(present_.size());
        Count inRow;  // the last place's notes in this row
        for (const uint32_t l : present_) {
            const uint32_t lo = k_.laneStart[l], kinds = k_.laneStart[l + 1] - lo;
            size_t end = at;
            if (!C::decoding)
                while (end < pl.size() && k_.laneOf[pl[end].ch] == l) ++end;
            uint64_t cells = 1;
            if (kinds > 1) {
                const uint32_t cx = hh(0xA0 + std::min<uint32_t>(l, 63), std::min<uint32_t>(lastCells_[l], 3));
                if (!num_.small().flag(c, C::decoding ? 0 : int(end - at == 1), cx)) {
                    cells = num_.small().code(c, C::decoding ? 0 : uint64_t(end - at - 2), hh(cx, 1)) + 2;
                    if (cells > kinds) bad("the notes are damaged");
                }
                lastCells_[l] = uint32_t(cells);
            }
            int64_t rank = -1;
            for (uint64_t i = 0; i < cells; ++i) {
                uint64_t r = 0;
                if (kinds > 1) {
                    const uint64_t want = C::decoding ? 0 : pl[at + size_t(i)].ch - lo;
                    if (i == 0) {
                        const uint32_t cx = hh(0xB0 + std::min<uint32_t>(l, 63), lastRank_[l] < 15 ? lastRank_[l] : 15);
                        if (num_.small().flag(c, C::decoding ? 0 : int(want == lastRank_[l]), cx)) r = lastRank_[l];
                        else r = num_.small().code(c, want, hh(cx, 2));
                    } else {
                        r = uint64_t(rank) + 1 +
                            num_.small().code(c, C::decoding ? 0 : want - uint64_t(rank) - 1, hh(0xC0, std::min<uint32_t>(l, 63)));
                    }
                    if (r >= kinds || int64_t(r) <= rank) bad("the notes are damaged");
                    if (i == 0) lastRank_[l] = uint32_t(r);
                }
                rank = int64_t(r);
                // Its notes: as the lane's last (a count past 2^16), or how
                // many, by what this kind of note had the two times before,
                // the gap in time and the row (the last place: what is left).
                GH_CM_CAT(9);
                const uint32_t ch = lo + uint32_t(r);
                Count n = C::decoding ? Count(0) : pl[at + size_t(i)].n;
                if (cellsLeft_ == 0) bad("the notes are damaged");
                // Version 4: the first block's notes (1 to 2^20) as version 3
                // codes a place's, then each block after it (moreBlocks).
                uint64_t more = 0;
                if (blocks_ && !C::decoding) {
                    if (n.isZero()) bad("a place without notes");
                    Count m = n - Count(1);
                    const uint32_t first = m.divSmall(uint32_t(kBlockNotes));
                    if (!m.fits64()) bad("more notes in one place than are written one by one");
                    more = m.w[0];
                    n = Count(uint64_t(first) + 1);
                }
                if (!blocks_ && cellsLeft_ == 1) {
                    if (!C::decoding && !(n == notesLeft_)) bad("the notes do not add up to their count");
                    n = notesLeft_;
                } else {
                    if (!C::decoding && n.isZero()) bad("a place without notes");
                    const Count had = lastCount_[l];
                    bool known = false;
                    if (!(had.fits64() && had.w[0] < 65536)) {
                        // Past 2^16: as the lane's last, or as much more or
                        // less than it (a spam's places are all about as big).
                        const uint32_t fx = hh(0xD0 + std::min<uint32_t>(l, 63), uint32_t(std::min<size_t>(had.bits(), 255)));
                        known = num_.small().flag(c, C::decoding ? 0 : int(n == had), fx);
                        if (known) {
                            n = had;
                        } else {
                            bool less = false;
                            Count d;
                            if (!C::decoding) {
                                less = n < had;
                                d = less ? had - n : n - had;
                            }
                            const bool near = num_.small().flag(c, C::decoding ? 0 : int(d.fits64() && d.w[0] <= (uint64_t(1) << 40)), hh(fx, 0x4EA));
                            if (near) {
                                const uint32_t lx = hh(0xE8, std::min<uint32_t>(l, 63));
                                less = num_.small().flag(c, int(less), hh(lx, uint32_t(lastLess_[l]) + 2));
                                const uint64_t ld = lastDelta_[l];
                                const uint32_t lb = uint32_t(bitLength(ld));
                                const uint32_t dx[4] = {hh(lx, lb), hh(hh(lx, lb), uint32_t(less)), hh(0xE9, fold(ld)), hh(hh(0xEA, uint32_t(less)), fold(ld))};
                                const uint64_t v = deltas_.code(c, C::decoding ? 0 : d.w[0] - 1, dx) + 1;
                                if (less && !(Count(v) < had)) bad("the notes are damaged");
                                n = less ? had - Count(v) : had + Count(v);
                                lastDelta_[l] = v;
                                lastLess_[l] = uint8_t(less);
                                known = true;
                            }
                        }
                    }
                    if (!known) {
                        const size_t slot = ch & 0xFFFF;
                        const uint32_t h1 = fold(last1_[slot]), h2 = fold(last2_[slot]);
                        const uint32_t places = uint32_t(std::min<size_t>(present_.size(), 15)) << 4 | uint32_t(std::min<uint64_t>(cells, 15));
                        const uint32_t cx[6] = {hh(0xE0, h1), hh(hh(0xE1, h1), h2), hh(hh(0xE2, h1), dt_), hh(hh(hh(0xE3, h1), h2), dt_),
                                                hh(hh(0xE4, h1), places), hh(hh(hh(0xE5, l), fold(inRow.sat64())), phase_)};
                        const bool huge = num_.small().flag(c, C::decoding ? 0 : int(!(n - Count(1)).fits64()), 0xD7);
                        if (huge) {
                            Count m = C::decoding ? Count(0) : n - Count(1);
                            num_.code(c, m, 0xD8);
                            n = m + Count(1);
                        } else {
                            const uint64_t v = counts_.code(c, C::decoding ? 0 : (n - Count(1)).w[0], cx);
                            n = Count(v) + Count(1);
                        }
                    }
                    if (n > notesLeft_) bad("the notes are damaged");
                    const size_t slot = ch & 0xFFFF;
                    last2_[slot] = last1_[slot];
                    last1_[slot] = n.sat64();
                }
                const Count first = n;  // what the counts' model saw (version 4: the first block's)
                if (blocks_) {
                    GH_CM_CAT(10);
                    more = moreBlocks(c, more, l, first);
                    if (more) {
                        Count full(more);
                        full.shiftLeft(size_t(std::countr_zero(kBlockNotes)));
                        n += full;
                    }
                    if (n > notesLeft_ || (cellsLeft_ == 1 && n != notesLeft_))
                        bad(C::decoding ? "the notes are damaged" : "the notes do not add up to their count");
                }
                notesLeft_ -= n;
                --cellsLeft_;
                lastCount_[l] = first;
                inRow = first;
                if (C::decoding) out.push_back({lo + uint32_t(r), n});
            }
            lastRow_[l] = row_ + 1;
            at = end;
        }
        if (C::decoding) pl.swap(out);
        keyPrev_ = key;
        gPrev_ = g0;
        ++row_;
    }

    // Every note and place coded (as many as the counts said).
    bool done() const { return notesLeft_.isZero() && cellsLeft_ == 0; }

private:
    static int bitAt(uint64_t m, int64_t i) { return i >= 0 && i < 64 ? int((m >> i) & 1) : 0; }

    // Version 4: the blocks of 2^20 notes after a place's first, each a
    // decision of its own - one more block, or no more - by where it is
    // against the lane's last place: before its blocks end, at their end, or
    // past it by about how far. One counter for each, as fast as a decision
    // codes: a place of 10^15 notes is 953,674,316 of them, each coded and
    // read (none counted for another), so the stream grows with the notes.
    // first: the place's first block's notes (what is left bounds the rest).
    template <class C>
    uint64_t moreBlocks(C& c, uint64_t want, uint32_t l, const Count& first) {
        const uint64_t last = lastMore_[l];
        const uint32_t lx = hh(0xF00u, std::min<uint32_t>(l, 63));
        uint64_t k = 0, most = 0;
        bool bounded = false;
        for (;;) {
            uint32_t cx;
            uint64_t span;  // decisions this context holds for
            if (k < last) {
                cx = hh(lx, 0);
                span = last - k;
            } else if (k == last) {
                cx = hh(lx, 1);
                span = 1;
            } else {
                const int b = bitLength(k - last);
                cx = hh(lx, 2 + uint32_t(b));
                span = b >= 63 ? UINT64_MAX : (uint64_t(1) << b) - (k - last);
            }
            uint32_t& s = more_.at(cx);
            bool settled = false;  // another 1 leaves the counter as it is (then it is not learnt again)
            for (; span; --span) {
                if constexpr (C::decoding) {
                    if (settled && p16(s) == 65535 && k < most && ticks_ < 65535) {
                        const uint64_t room = std::min<uint64_t>(most - k, 65535 - ticks_);
                        const uint32_t skipped = c.d.settledOnes(uint32_t(std::min(span, room)));
                        ticks_ += skipped;
                        k += skipped;
                        span -= skipped;
                        if (!span) break;
                    }
                }
                const int y = c.code(C::decoding ? 0 : int(k < want), p16(s));
                if (!y) {
                    learn(s, y, 60);
                    lastMore_[l] = k;
                    return k;
                }
                if (!settled) {
                    const uint32_t was = s;
                    learn(s, 1, 60);
                    settled = s == was;
                }
                if (!bounded) {  // the most blocks what is left of the notes has room for
                    Count room = notesLeft_ - first;
                    room.divSmall(uint32_t(kBlockNotes));
                    most = room.sat64();
                    bounded = true;
                    if (!C::decoding && want > most) bad("the notes do not add up to their count");
                }
                if (k >= most) bad("the notes are damaged");
                ++k;
                if (++ticks_ == 65536) {
                    ticks_ = 0;
                    if (tick_) tick_(tickCtx_, kBlockNotes << 16);
                }
            }
        }
    }

    template <class C>
    int laneBit(C& c, int y, uint32_t l, uint64_t predicted) {
        const int64_t li = l;
        const uint64_t low = cur_ & ((uint64_t(1) << l) - 1);
        const uint32_t pc = std::min<uint32_t>(uint32_t(std::popcount(cur_)), 3);
        const uint32_t n3 = uint32_t(bitAt(prev_, li - 1) | bitAt(prev_, li) << 1 | bitAt(prev_, li + 1) << 2);
        const uint64_t since = lastRow_[l] ? row_ + 1 - lastRow_[l] : 0;
        uint32_t cx[10];
        cx[0] = hh(0x10 + l, n3 | uint32_t(bitAt(cur_, li - 1)) << 3 | uint32_t(bitAt(cur_, li - 2)) << 4 | pc << 5);
        cx[1] = hh(hh(0x20 + l, fold(prev_)), fold(low));
        cx[2] = hh(hh(hh(0x30 + l, fold(prev_)), fold(prev2_)), fold(low));
        cx[3] = hh(hh(0x40 + l, dt_), fold(low) ^ uint32_t(bitAt(prev_, li)) << 31);
        cx[4] = hh(0x50 + l, uint32_t(std::min<uint64_t>(since, 31)) | dt_ << 5);
        cx[5] = hh(hh(hh(hh(0x60 + l, fold(prev_)), fold(prev2_)), fold(prev3_)), fold(low));
        cx[6] = matchRow_ ? hh(0x70 + l, uint32_t(bitAt(predicted, li)) | matchLen_ << 1 | uint32_t((predicted & ((uint64_t(1) << l) - 1)) == low) << 5)
                          : hh(0x70 + l, 0xFFFF);
        cx[7] = hh(0x80 + l, std::min<uint32_t>(uint32_t(std::popcount(prev_)), 15) | pc << 4 | (dt_ >> 2) << 6);
        cx[8] = hh(hh(0x90 + l, phase_), fold(low));
        cx[9] = hh(hh(hh(0xA0 + l, phase_), n3), dt_);
        uint32_t* s[10];
        for (int i = 0; i < 10; ++i) {
            s[i] = &t_.at(cx[i]);
            mx_.add(stretch(p16(*s[i])));
        }
        mx_.add(256);
        const int pm = mx_.mix(int(std::min<uint32_t>(l, 63)) * 2 + (low != 0));
        const int pa = apm_.pp(pm, (std::min<uint32_t>(l, 63) * 2 + uint32_t(bitAt(prev_, li))) * 4 + pc);
        const int r = c.code(y, (pm + pa * 3) >> 2);
        for (int i = 0; i < 10; ++i) learn(*s[i], r, 255);
        mx_.update(r);
        apm_.update(r, 6);
        return r;
    }

    bool blocks_;  // version 4
    const Kinds& k_;
    uint64_t row_ = 0, keyPrev_ = 0;
    int64_t gPrev_ = -1;
    uint32_t lanes_;
    bool dense_;
    BigNumbers num_;
    Counters t_;
    Mixer mx_;
    Apm apm_;
    std::vector<uint32_t> match_;
    std::vector<uint64_t> masks_;
    std::vector<uint64_t> lastRow_;
    std::vector<Count> lastCount_;
    std::vector<uint32_t> lastRank_, lastCells_;
    MixNumbers counts_, deltas_;
    std::vector<uint64_t> last1_, last2_;  // each kind of note's last two counts (hashed in 2^16 slots)
    std::vector<uint64_t> lastDelta_;      // each lane's last step from one big count to the next
    std::vector<uint8_t> lastLess_;
    std::vector<uint64_t> lastMore_;  // version 4: each lane's last place's blocks after its first
    Counters more_;
    void (*tick_)(void*, uint64_t) = nullptr;
    void* tickCtx_ = nullptr;
    uint32_t ticks_ = 0;
    std::vector<uint32_t> present_;
    Count notesLeft_;
    uint64_t cellsLeft_ = 0;
    uint64_t prev_ = 0, prev2_ = 0, prev3_ = 0, cur_ = 0;
    uint32_t matchRow_ = 0, matchLen_ = 0, dt_ = 0, phase_ = 0, lastPresent_ = 0;
};

// ------------------------------------------------------------ charts ----
// A chart in one stream: its counts, its files, its kinds of note, then row
// by row the time, the array it is in and its notes. One coder and one set
// of models from the first byte to the last (what one file taught the
// models serves the next); the song's files come first, read alone.

// The JSON files (or, a file not as the game writes JSON, its bytes).
class Files {
public:
    Files() : num_(12) {
#ifdef GH_CM_TRACE
        gTraceOff = true;
#endif
        // How charts are written: the primers' values first.
        std::string scratch;
        Enc warm{Encoder(scratch)};
        for (const Part p : {Part::song, Part::stage, Part::sections, Part::events, Part::chart, Part::types}) {
            const std::string_view pr = primer(p);
            size_t at = 0;
            while (at < pr.size()) {
                size_t end = pr.find('\n', at);
                if (end == std::string_view::npos) end = pr.size();
                JNode n;
                JsonReader r(pr.substr(at, end - at));
                if (r.read(n)) json_.value(warm, jsonRoot(p), n, 0);
                at = end + 1;
            }
        }
#ifdef GH_CM_TRACE
        gTraceOff = false;
#endif
    }

    template <class C>
    void code(C& c, Part p, std::string& raw, uint64_t limit) {
        JNode root;
        bool shape = false;
        if (!C::decoding) {
            JsonReader r(raw);
            if (r.read(root)) {
                std::string again;
                writeJson(root, again);
                shape = again == raw;
            }
        }
        shape = num_.flag(c, shape, hh(0xF11E, uint32_t(p)));
        if (shape) {
            if (C::decoding) json_.limit(limit);
            json_.value(c, jsonRoot(p), root, 0);
            if (C::decoding) {
                raw.clear();
                writeJson(root, raw);
                if (raw.size() > limit) bad("a file is damaged");
            }
            return;
        }
        const uint64_t n = num_.code(c, raw.size(), hh(0xF11F, uint32_t(p)));
        if (C::decoding && n > limit) bad("a file is damaged");
        TextModel m(p, n);
        if (C::decoding) {
            raw.clear();
            raw.reserve(size_t(n));
        }
        for (uint64_t k = 0; k < n; ++k) {
            const int ch = C::decoding ? 0 : static_cast<unsigned char>(raw[size_t(k)]);
            int got = 0;
            for (int i = 7; i >= 0; --i) {
                const int y = c.code((ch >> i) & 1, m.p());
                m.update(y);
                got = got * 2 + y;
            }
            if (C::decoding) raw += char(got);
        }
    }

    template <class C>
    int flag(C& c, int y, uint32_t h) { return num_.flag(c, y, h); }

private:
    Numbers num_;
    JsonModel json_;
};

// The rows: the grid, then each row's time, its array and its notes.
class Track {
public:
    Track(const Kinds& kinds, const Grid& g, Form form) : g_(g), rows_(g), notes_(kinds, form) {}
    void onBlocks(void (*tick)(void*, uint64_t), void* ctx) { notes_.onBlocks(tick, ctx); }
    void left(const Count& notes, uint64_t cells) { notes_.left(notes, cells); }
    bool done() const { return notes_.done(); }

    // The row's time (on the grid or not), its array and its places.
    template <class C>
    uint64_t row(C& c, uint64_t key, uint64_t& array, uint64_t arrays, std::vector<Place>& pl) {
        Placed p;
        const bool on = !C::decoding && placeOn(g_, key, p);
        int64_t k = -1;
        GH_CM_CAT(2);
        key = rows_.key(c, key, on, p.k, p.r, k);
        GH_CM_CAT(6);
        if (first_) {
            array = bounds_.first(c, array);
        } else {
            array = arrayPrev_ + bounds_.next(c, C::decoding ? 0 : array - arrayPrev_, k, kPrev_, key, keyPrev_);
        }
        if (array >= arrays || array < arrayPrev_) bad("the rows are damaged");
        if (!first_ && array == arrayPrev_ && key <= keyPrev_) bad("the rows are out of order");
        GH_CM_CAT(7);
        notes_.row(c, key, k, pl);
        first_ = false;
        arrayPrev_ = array;
        keyPrev_ = key;
        kPrev_ = k;
        return key;
    }

private:
    Grid g_;
    RowsModel rows_;
    Bounds bounds_;
    NotesModel notes_;
    bool first_ = true;
    uint64_t arrayPrev_ = 0, keyPrev_ = 0;
    int64_t kPrev_ = -1;
};

// The grid that packs the first rows smallest (keys: the rows' times; hints:
// steps the song's BPMs give).
Grid bestGrid(const std::vector<uint64_t>& keys, const std::vector<uint64_t>& rows, uint64_t arrays,
              const std::vector<double>& hints) {
    std::vector<Grid> grids = gridsFor(keys, hints);
    grids.insert(grids.begin(), Grid{});
    const size_t probe = 16384;
    size_t best = 0, bestSize = SIZE_MAX;
#ifdef GH_CM_TRACE
    gCostOff = true;
#endif
    for (size_t i = 0; i < grids.size(); ++i) {
        const size_t n = codeRowsWith(grids[i], arrays, rows, keys, probe, nullptr).size();
#ifdef GH_CM_TRACE
        if (std::getenv("CMGRID"))
            std::fprintf(stderr, "grid kind %d step %.17g E %d D %d -> %zu\n", grids[i].kind, asDouble(grids[i].step), grids[i].E, grids[i].D, n);
#endif
        if (n < bestSize) {
            bestSize = n;
            best = i;
        }
    }
#ifdef GH_CM_TRACE
    gCostOff = false;
#endif
    return grids[best];
}

}  // namespace

struct ChartWriter::Impl {
    std::string out;
    Enc c{Encoder(out)};
    Numbers head{10};
    Files files;
    std::vector<Channel> channels;
    Kinds kinds;
    std::unique_ptr<Track> track;
    std::vector<uint64_t> keys, inArray;
    uint64_t arrays = 0, at = 0, array = 0, inThis = 0;
    Count notes;
    uint64_t cells = 0;
    std::vector<Place> scratch;
    void (*tick)(void*, uint64_t) = nullptr;
    void* tickCtx = nullptr;
};

ChartWriter::ChartWriter() : m_(new Impl) {}
ChartWriter::~ChartWriter() { delete m_; }

void ChartWriter::onBlocks(void (*tick)(void*, uint64_t), void* ctx) {
    m_->tick = tick;
    m_->tickCtx = ctx;
    if (m_->track) m_->track->onBlocks(tick, ctx);
}

// The most notes a version 4 stream holds (kMostNotesBits).
static const Count& mostNotes() {
    static const Count c = [] {
        Count v(1);
        v.shiftLeft(kMostNotesBits);
        return v;
    }();
    return c;
}

void ChartWriter::counts(const Count& notes, uint64_t cells) {
    if (notes > mostNotes()) bad("more notes than a version 4 file holds (2^70, 1.18 x 10^21: every block of 2^20 notes is coded)");
    Count n = notes;
    BigNumbers big(10);
    // In the stream's own model: as the rest of the head.
    m_->notes = notes;
    m_->cells = cells;
    big.code(m_->c, n, 0xC0);
    m_->head.code(m_->c, cells, 0xC2);
}

void ChartWriter::part(Part p, std::string_view raw, bool present) {
    GH_CM_CAT(0);
    if (p == Part::events || p == Part::chart) {
        if (!m_->files.flag(m_->c, present, hh(0xF1A6, uint32_t(p)))) return;
    }
    std::string s(raw);
    m_->files.code(m_->c, p, s, UINT64_MAX);
}

void ChartWriter::kinds(std::string_view raw) {
    GH_CM_CAT(1);
    std::vector<Channel> ch;
    std::string again;
    if (!parseChannels(raw, ch)) bad("channels.bin as the codec does not take it");
    writeChannels(ch, again);
    if (again != raw) bad("channels.bin as the codec does not take it");
    codeChannels(m_->c, ch, UINT64_MAX);
    std::vector<int> data;
    for (const Channel& k : ch) data.push_back(int(k.lane));
    m_->kinds = Kinds::of(data);
    m_->channels = std::move(ch);
}

void ChartWriter::rows(std::string_view raw, uint64_t arraysMeant, const std::vector<double>& steps) {
    uint64_t arrays = 0;
    std::vector<uint64_t> rows, keys;
    if (!parseRows(raw, arrays, rows, keys) || arrays != arraysMeant) bad("rows.bin as the codec does not take it");
    std::string again;
    putVar(again, arrays);
    for (const uint64_t n : rows) putVar(again, n);
    {
        uint64_t pk = 0, pd = 0;
        for (const uint64_t key : keys) {
            const uint64_t d = key - pk;
            putVar(again, zigzag(int64_t(d - pd)));
            pk = key;
            pd = d;
        }
    }
    if (again != raw) bad("rows.bin as the codec does not take it");
    Grid g = bestGrid(keys, rows, arrays, steps);
    codeGrid(m_->c, m_->head, g);
    m_->head.code(m_->c, keys.size(), 0x42);
    m_->track = std::make_unique<Track>(m_->kinds, g, Form::blocks);
    m_->track->onBlocks(m_->tick, m_->tickCtx);
    m_->track->left(m_->notes, m_->cells);
    m_->keys = std::move(keys);
    m_->inArray = std::move(rows);
    m_->arrays = arrays;
}

void ChartWriter::row(const Place* places, size_t n) {
    Impl& m = *m_;
    if (!m.track || m.at >= m.keys.size()) bad("more rows than rows.bin has");
    while (m.array < m.arrays && m.inThis == m.inArray[size_t(m.array)]) {
        ++m.array;
        m.inThis = 0;
    }
    m.scratch.assign(places, places + n);
    uint64_t array = m.array;
    m.track->row(m.c, m.keys[size_t(m.at)], array, m.arrays, m.scratch);
    ++m.inThis;
    ++m.at;
}

std::string ChartWriter::finish() {
    if (!m_->track || m_->at != m_->keys.size()) bad("fewer rows than rows.bin has");
    if (!m_->track->done()) bad("the notes do not add up to their count");
    m_->c.e.flush();
    return std::move(m_->out);
}

struct ChartReader::Impl {
    Dec c;
    Numbers head{10};
    Files files;
    Kinds kinds;
    std::unique_ptr<Track> track;
    uint64_t rows = 0, at = 0, arrays = 0, array = 0, lastArray = 0;
    Count notes;
    uint64_t cells = 0;
    Form form;
    void (*tick)(void*, uint64_t) = nullptr;
    void* tickCtx = nullptr;
    Impl(std::string_view payload, Form f) : c{Decoder(payload)}, form(f) {}
};

ChartReader::ChartReader(std::string_view payload, Form form) : m_(new Impl(payload, form)) {}
ChartReader::~ChartReader() { delete m_; }

void ChartReader::onBlocks(void (*tick)(void*, uint64_t), void* ctx) {
    m_->tick = tick;
    m_->tickCtx = ctx;
    if (m_->track) m_->track->onBlocks(tick, ctx);
}

void ChartReader::counts(Count& notes, uint64_t& cells) {
    BigNumbers big(10);
    big.code(m_->c, notes, 0xC0);
    if (m_->form == Form::blocks && notes > mostNotes()) bad("more notes than a version 4 stream holds");
    cells = m_->head.code(m_->c, 0, 0xC2);
    m_->notes = notes;
    m_->cells = cells;
}

bool ChartReader::part(Part p, std::string& out, uint64_t limit) {
    out.clear();
    if (p == Part::events || p == Part::chart) {
        if (!m_->files.flag(m_->c, 0, hh(0xF1A6, uint32_t(p)))) return false;
    }
    m_->files.code(m_->c, p, out, limit);
    return true;
}

std::string ChartReader::kinds(uint64_t limit) {
    std::vector<Channel> ch;
    codeChannels(m_->c, ch, limit);
    std::vector<int> data;
    for (const Channel& k : ch) data.push_back(int(k.lane > uint64_t(INT32_MAX) ? INT32_MAX : k.lane));
    m_->kinds = Kinds::of(data);
    std::string out;
    writeChannels(ch, out);
    return out;
}

uint64_t ChartReader::rows(uint64_t arrays, uint64_t limit) {
    Grid g;
    codeGrid(m_->c, m_->head, g);
    m_->rows = m_->head.code(m_->c, 0, 0x42);
    if (m_->rows > limit || (m_->rows && !arrays)) bad("the rows are damaged");
    m_->arrays = arrays;
    m_->track = std::make_unique<Track>(m_->kinds, g, m_->form);
    m_->track->onBlocks(m_->tick, m_->tickCtx);
    m_->track->left(m_->notes, m_->cells);
    return m_->rows;
}

void ChartReader::row(uint64_t& key, uint64_t& array, std::vector<Place>& out) {
    Impl& m = *m_;
    if (!m.track || m.at >= m.rows) bad("the rows are damaged");
    array = m.array;
    key = m.track->row(m.c, 0, array, m.arrays, out);
    m.array = array;
    ++m.at;
}

void ChartReader::finish() const {
    const Impl& m = *m_;
    if (!m.track || m.at != m.rows || !m.track->done()) bad("the notes are cut short");
    if (!m.c.d.spent()) bad("bytes past the chart");
}

}  // namespace gh::cm
