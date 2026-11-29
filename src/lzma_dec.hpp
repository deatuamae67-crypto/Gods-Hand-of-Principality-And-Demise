// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

// LZMA, decoded (issue #36: the threadripper engine packs its .thr charts with
// LZMA when asked - ZIP method 14). The decoder follows the format as its
// author describes it (Igor Pavlov's LZMA specification): a range coder over
// adaptive bit models, literals coded against the byte a match would give,
// matches and four repeated distances, states that remember what came last.
// Here the whole output is one buffer of a known size (a zip entry's), so
// the "dictionary" is the output itself.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace gh::lzma {

// A raw LZMA stream: `props` is the properties byte ((pb * 5 + lp) * 9 + lc),
// dictSize the dictionary size; fills out[0..outSize). An end marker after
// the last byte is allowed, not needed. False with err on damaged data.
bool decodeRaw(const uint8_t* in, size_t inSize, uint8_t props, uint32_t dictSize, uint8_t* out, size_t outSize,
               std::string& err);

// A zip entry packed with LZMA (method 14): a 2-byte version, a 2-byte size of
// the properties (5), the properties (the byte above and the dictionary size,
// u32 little-endian), then the stream.
bool decodeZipEntry(const uint8_t* in, size_t inSize, uint8_t* out, size_t outSize, std::string& err);

// The .lzma ("LZMA alone") file layout: the properties byte, the dictionary
// size (u32), the unpacked size (u64, all ones: not given), then the stream.
// Used by the tests (Python's lzma module writes it).
bool decodeAlone(const uint8_t* in, size_t inSize, uint8_t* out, size_t outSize, std::string& err);

}  // namespace gh::lzma
