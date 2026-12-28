// Pulseforge Rewrite. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

// SHA-256 (FIPS 180-4): what GitHub gives as each release file's "digest",
// checked before an update or a mod pack is installed.
#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace gh {

class Sha256 {
public:
    Sha256();
    void update(const void* data, size_t bytes);
    std::array<uint8_t, 32> finish();  // once; the object is spent after it
    std::string finishHex();           // lowercase hex, 64 characters

private:
    void block(const uint8_t* p);
    std::array<uint32_t, 8> h_;
    uint8_t buf_[64];
    size_t used_ = 0;
    uint64_t total_ = 0;
};

// True when the processor's own SHA-256 instructions are used (x86's SHA
// extensions or ARMv8's SHA2, found when the program starts).
bool sha256Accelerated();
// The digest computed without them, for the tests to compare with.
void sha256Portable(const void* data, size_t bytes, uint8_t out[32]);

// Lowercase hex of a file's SHA-256; false (and why) if it cannot be read.
bool sha256File(const std::string& path, std::string& hex, std::string* err = nullptr);

// Blocks of 64 bytes into a state (FIPS 180-4's H0..H7): the processor's
// instructions where it has them, else portable (sha256_many.cpp's).
void sha256Blocks(uint32_t st[8], const uint8_t* p, size_t blocks);
void sha256BlocksPortable(uint32_t st[8], const uint8_t* p, size_t blocks);

// ---- Many messages at once (sha256_many.cpp) -------------------------------
// A chart's blocks the first time it is loaded (a chart of every note's
// terabytes of records): each message made of parts - a pattern of bytes
// repeated, a record's copies - and its SHA-256 compared after given
// lengths. Several messages a step where the processor has the means
// (AVX-512's sixteen, AVX2's eight, SSE2's and NEON's four, SHA-NI's or
// ARMv8 SHA2's interleaved), the fastest of them measured the first time
// much is to be done. Every byte of every message is hashed.
struct Sha256Part {
    uint32_t at = 0, len = 0;  // the pattern: the message's bytes [at, at + len)
    uint64_t copies = 0;       // repeated this many times
};
struct Sha256Check {
    uint64_t length = 0;      // the digest of the message's first `length` bytes
    uint8_t digest[32] = {};  // must be this
    uint32_t tag = 0;         // the caller's (which block it is)
    bool ok = false;          // set: whether it was
};
struct Sha256Message {
    std::string bytes;
    std::vector<Sha256Part> parts;
    std::vector<Sha256Check> checks;  // by length, none past the message's end
    uint64_t length() const {
        uint64_t n = 0;
        for (const Sha256Part& p : parts) n += uint64_t(p.len) * p.copies;
        return n;
    }
};
// The messages [0, count) taken in turn from `next` (shared by the threads
// that call it at once) and their checks done.
void sha256CheckMany(Sha256Message* const* msgs, size_t count, std::atomic<size_t>& next);
// The way used with every lane busy (for logs and tests).
std::string sha256ManyWay();
// Tests: each way this processor has, by number.
int sha256ManyWays();
std::string sha256ManyWayName(int way);
void sha256CheckManyWith(int way, Sha256Message* const* msgs, size_t count, std::atomic<size_t>& next);

}  // namespace gh
