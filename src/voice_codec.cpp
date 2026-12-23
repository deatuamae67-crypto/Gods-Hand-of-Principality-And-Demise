// Pulseforge Rewrite. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

#include "voice_codec.hpp"

#include <algorithm>
#include <cmath>

namespace gh::voice {

namespace {
// IMA ADPCM's tables.
constexpr int kSteps[89] = {7,     8,     9,     10,    11,    12,    13,    14,    16,    17,    19,    21,    23,    25,    28,
                            31,    34,    37,    41,    45,    50,    55,    60,    66,    73,    80,    88,    97,    107,   118,
                            130,   143,   157,   173,   190,   209,   230,   253,   279,   307,   337,   371,   408,   449,   494,
                            544,   598,   658,   724,   796,   876,   963,   1060,  1166,  1282,  1411,  1552,  1707,  1878,  2066,
                            2272,  2499,  2749,  3024,  3327,  3660,  4026,  4428,  4871,  5358,  5894,  6484,  7132,  7845,  8630,
                            9493,  10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767};
constexpr int kIndex[16] = {-1, -1, -1, -1, 2, 4, 6, 8, -1, -1, -1, -1, 2, 4, 6, 8};

int step(int predictor, int index, int code) {
    const int s = kSteps[index];
    int diff = s >> 3;
    if (code & 4) diff += s;
    if (code & 2) diff += s >> 1;
    if (code & 1) diff += s >> 2;
    return std::clamp(code & 8 ? predictor - diff : predictor + diff, -32768, 32767);
}
}  // namespace

std::string Encoder::encode(const int16_t* pcm, int n) {
    std::string f;
    if (n <= 0) return f;
    f.reserve(size_t(5 + n / 2));
    const uint16_t seq = seq_++;
    f.push_back(char(seq & 0xFF));
    f.push_back(char(seq >> 8));
    int predictor = pcm[0];
    f.push_back(char(uint16_t(int16_t(predictor)) & 0xFF));
    f.push_back(char(uint16_t(int16_t(predictor)) >> 8));
    f.push_back(char(index_));
    int index = index_;
    uint8_t pending = 0;
    bool half = false;
    for (int i = 1; i < n; ++i) {
        int diff = pcm[i] - predictor;
        int code = 0;
        if (diff < 0) {
            code = 8;
            diff = -diff;
        }
        const int s = kSteps[index];
        if (diff >= s) {
            code |= 4;
            diff -= s;
        }
        if (diff >= s >> 1) {
            code |= 2;
            diff -= s >> 1;
        }
        if (diff >= s >> 2) code |= 1;
        predictor = step(predictor, index, code);
        index = std::clamp(index + kIndex[code], 0, 88);
        if (!half) {
            pending = uint8_t(code);
            half = true;
        } else {
            f.push_back(char(pending | (code << 4)));
            half = false;
        }
    }
    if (half) {
        f.push_back(char(pending));
        f[4] = char(uint8_t(f[4]) | 0x80);  // the last half byte is not a sample
    }
    index_ = index;
    return f;
}

bool decode(std::string_view f, std::vector<int16_t>& out, uint16_t* seq) {
    out.clear();
    if (f.size() < 5) return false;
    const auto byte = [&](size_t i) { return static_cast<uint8_t>(f[i]); };
    if (seq) *seq = uint16_t(byte(0) | (byte(1) << 8));
    int predictor = int16_t(uint16_t(byte(2) | (byte(3) << 8)));
    int index = byte(4) & 0x7F;
    if (index > 88) return false;
    const size_t codes = (f.size() - 5) * 2 - ((byte(4) & 0x80) && f.size() > 5 ? 1 : 0);
    if (codes > 4096) return false;
    out.reserve(codes + 1);
    out.push_back(int16_t(predictor));
    for (size_t i = 0; i < codes; ++i) {
        const int code = (byte(5 + i / 2) >> ((i & 1) * 4)) & 15;
        predictor = step(predictor, index, code);
        index = std::clamp(index + kIndex[code], 0, 88);
        out.push_back(int16_t(predictor));
    }
    return true;
}

float level(const int16_t* pcm, int n) {
    if (n <= 0) return 0;
    double sum = 0;
    for (int i = 0; i < n; ++i) sum += double(pcm[i]) * pcm[i];
    return float(std::sqrt(sum / n) / 32768.0);
}

}  // namespace gh::voice
