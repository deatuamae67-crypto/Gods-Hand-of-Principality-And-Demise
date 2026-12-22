// Pulseforge Rewrite's stand-in for liblzma in the GHX decoder: one .xz stream
// and raw LZMA2 decoded from memory by the engine's own decoder (lzma.cpp on
// src/lzma_dec.cpp), behind the calls the decoder makes. Renamed so it can
// never meet a real liblzma.
#pragma once
#include <cstddef>
#include <cstdint>

#define lzma_ret ghx_lzma_ret
#define lzma_options_lzma ghx_lzma_options_lzma
#define lzma_filter ghx_lzma_filter
#define lzma_allocator ghx_lzma_allocator
#define lzma_lzma_preset ghx_lzma_lzma_preset
#define lzma_raw_buffer_decode ghx_lzma_raw_buffer_decode
#define lzma_stream_buffer_decode ghx_lzma_stream_buffer_decode

enum ghx_lzma_ret {
    LZMA_OK = 0,
    LZMA_STREAM_END = 1,
    LZMA_MEMLIMIT_ERROR = 6,
    LZMA_FORMAT_ERROR = 7,
    LZMA_OPTIONS_ERROR = 8,
    LZMA_DATA_ERROR = 9,
    LZMA_BUF_ERROR = 10,
    LZMA_PROG_ERROR = 11
};
typedef int lzma_bool;

constexpr std::uint64_t LZMA_VLI_UNKNOWN = ~std::uint64_t(0);
#define LZMA_PRESET_EXTREME (UINT32_C(1) << 31)  // a preset's flag (the encoder names it; nothing encodes here)
constexpr std::uint64_t LZMA_FILTER_LZMA2 = 0x21;

struct ghx_lzma_options_lzma {
    std::uint32_t dict_size = 0;
    unsigned lc = 0, lp = 0, pb = 0;
};
struct ghx_lzma_filter {
    std::uint64_t id;
    void* options;
};
struct ghx_lzma_allocator;

// Fills the options of an xz preset (0-9); false (0) when it is a valid one.
lzma_bool ghx_lzma_lzma_preset(ghx_lzma_options_lzma* options, std::uint32_t preset);
ghx_lzma_ret ghx_lzma_raw_buffer_decode(const ghx_lzma_filter* filters, const ghx_lzma_allocator* allocator,
                                        const std::uint8_t* in, std::size_t* in_pos, std::size_t in_size,
                                        std::uint8_t* out, std::size_t* out_pos, std::size_t out_size);
ghx_lzma_ret ghx_lzma_stream_buffer_decode(std::uint64_t* memlimit, std::uint32_t flags, const ghx_lzma_allocator* allocator,
                                           const std::uint8_t* in, std::size_t* in_pos, std::size_t in_size,
                                           std::uint8_t* out, std::size_t* out_pos, std::size_t out_size);
