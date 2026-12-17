// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

// LZMA, decoded (issue #36: the threadripper engine packs its .thr charts with
// LZMA when asked - ZIP method 14; issue #114: .ghx charts use LZMA2, raw and
// in .xz files). The decoder follows the format as its author describes it
// (Igor Pavlov's LZMA specification): a range coder over adaptive bit models,
// literals coded against the byte a match would give, matches and four
// repeated distances, states that remember what came last. Here the whole
// output is one buffer of a known size, so the "dictionary" is the output
// itself.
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

// What the LZMA2 and .xz decoders give back (liblzma's codes, by name).
enum class Result { Ok, DataError, BufError, OptionsError, FormatError, MemLimitError };

// Raw LZMA2 (chunks, each LZMA or stored, then a 0 byte) from in[inPos..inSize)
// to out[outPos..outSize), dictSize being the dictionary size the stream was
// made with. On Ok, inPos is just past the end marker and outPos past the
// data; otherwise neither moves.
Result decodeLzma2(const uint8_t* in, size_t& inPos, size_t inSize, uint8_t* out, size_t& outPos, size_t outSize,
                   uint32_t dictSize);

// One .xz stream (the .xz file format 1.2) with the LZMA2 filter alone: its
// blocks, their checks (CRC32, CRC64, SHA-256; others are not verified), its
// index and footer. memLimit caps the dictionary a block may ask for and, on
// MemLimitError, becomes what it would need. Positions as in decodeLzma2.
Result decodeXz(const uint8_t* in, size_t& inPos, size_t inSize, uint8_t* out, size_t& outPos, size_t outSize,
                uint64_t& memLimit);

}  // namespace gh::lzma
