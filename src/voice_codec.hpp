// Pulseforge Rewrite. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

// Voice chat's sound (issue #206): 16 kHz mono, 20 ms frames, IMA ADPCM (4
// bits a sample: 8 KB a second). Each frame carries its first sample and
// the coder's step, so a frame lost on the way costs only its 20 ms.
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace gh::voice {

inline constexpr int kRate = 16000;
inline constexpr int kFrame = 320;  // samples: 20 ms

class Encoder {
public:
    // Samples into a frame: u16 sequence, i16 first sample, u8 step (its top bit: the last half
    // byte is empty), then 4 bits a sample.
    std::string encode(const int16_t* pcm, int n);

private:
    int index_ = 0;
    uint16_t seq_ = 0;
};

// A frame back into samples (false when it is not one).
bool decode(std::string_view frame, std::vector<int16_t>& out, uint16_t* seq = nullptr);

// How loud a frame is (its RMS, 0-1): open mic's gate.
float level(const int16_t* pcm, int n);

}  // namespace gh::voice
