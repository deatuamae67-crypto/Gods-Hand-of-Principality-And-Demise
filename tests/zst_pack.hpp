// Test helper: bytes as zstd's seekable format (contrib/seekable_format) made
// of raw blocks - no compressor needed, every build has the decoder - in
// frames of `frame` bytes, each saying its size. Without `table`, no seek
// table: a plain .zst of such frames.
#pragma once

#include <algorithm>
#include <cstdint>
#include <string>

// sized: each frame's header says its size (false: it does not, as zstd's
// own tool writes a frame from a pipe; no seek table then either).
inline std::string zstSeekableRaw(const std::string& data, size_t frame, bool table = true, bool sized = true) {
    auto le32 = [](std::string& s, uint32_t v) {
        for (int i = 0; i < 4; ++i) s += char((v >> (8 * i)) & 0xFF);
    };
    std::string out, entries;
    uint32_t frames = 0;
    for (size_t at = 0; at < data.size(); at += frame) {
        const size_t n = std::min(frame, data.size() - at);
        std::string f;
        le32(f, 0xFD2FB528u);  // a zstd frame
        if (sized) {
            f += char(0xE0);  // its size in 8 bytes, one segment, no checksum, no dictionary
            for (int i = 0; i < 8; ++i) f += char((uint64_t(n) >> (8 * i)) & 0xFF);
        } else {
            f += char(0x00);  // no size, a window instead (of 1 MiB), no checksum, no dictionary
            f += char(0x50);
        }
        for (size_t b = 0; b < n;) {  // raw blocks, 128 KiB at most
            const size_t k = std::min<size_t>(128u << 10, n - b);
            const uint32_t head = (b + k >= n ? 1u : 0u) | uint32_t(k) << 3;
            f += char(head & 0xFF);
            f += char((head >> 8) & 0xFF);
            f += char((head >> 16) & 0xFF);
            f.append(data, at + b, k);
            b += k;
        }
        out += f;
        le32(entries, uint32_t(f.size()));
        le32(entries, uint32_t(n));
        ++frames;
    }
    if (!table || !sized) return out;
    std::string foot;
    le32(foot, frames);
    foot += char(0);  // no checksums in the table
    le32(foot, 0x8F92EAB1u);
    std::string skip;
    le32(skip, 0x184D2A5Eu);
    le32(skip, uint32_t(entries.size() + foot.size()));
    return out + skip + entries + foot;
}
