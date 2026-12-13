// Pulseforge Rewrite's liblzma stand-in for the GHX decoder: the calls it makes,
// on the engine's own LZMA2 and .xz decoder (src/lzma_dec.cpp).

#include "lzma.h"

#include "lzma_dec.hpp"

namespace {

ghx_lzma_ret code(gh::lzma::Result r) {
    switch (r) {
        case gh::lzma::Result::Ok: return LZMA_OK;
        case gh::lzma::Result::BufError: return LZMA_BUF_ERROR;
        case gh::lzma::Result::OptionsError: return LZMA_OPTIONS_ERROR;
        case gh::lzma::Result::FormatError: return LZMA_FORMAT_ERROR;
        case gh::lzma::Result::MemLimitError: return LZMA_MEMLIMIT_ERROR;
        case gh::lzma::Result::DataError: break;
    }
    return LZMA_DATA_ERROR;
}

bool badBuffers(const std::uint8_t* in, const std::size_t* inPos, std::size_t inSize, const std::uint8_t* out,
                const std::size_t* outPos, std::size_t outSize) {
    return !inPos || !outPos || *inPos > inSize || *outPos > outSize || (!in && *inPos != inSize) || (!out && *outPos != outSize);
}

}  // namespace

lzma_bool ghx_lzma_lzma_preset(ghx_lzma_options_lzma* options, std::uint32_t preset) {
    const std::uint32_t level = preset & 0x1F, flags = preset & ~std::uint32_t(0x1F);
    if (!options || level > 9 || (flags & ~0x80000000u)) return 1;  // only LZMA_PRESET_EXTREME
    static const unsigned char dictPow2[10] = {18, 20, 21, 22, 22, 23, 23, 24, 25, 26};
    options->dict_size = std::uint32_t(1) << dictPow2[level];
    options->lc = 3;
    options->lp = 0;
    options->pb = 2;
    return 0;
}

ghx_lzma_ret ghx_lzma_raw_buffer_decode(const ghx_lzma_filter* filters, const ghx_lzma_allocator*, const std::uint8_t* in,
                                        std::size_t* in_pos, std::size_t in_size, std::uint8_t* out, std::size_t* out_pos,
                                        std::size_t out_size) {
    if (!filters || badBuffers(in, in_pos, in_size, out, out_pos, out_size)) return LZMA_PROG_ERROR;
    if (filters[0].id != LZMA_FILTER_LZMA2 || !filters[0].options || filters[1].id != LZMA_VLI_UNKNOWN) return LZMA_OPTIONS_ERROR;
    const auto* options = static_cast<const ghx_lzma_options_lzma*>(filters[0].options);
    return code(gh::lzma::decodeLzma2(in, *in_pos, in_size, out, *out_pos, out_size, options->dict_size));
}

ghx_lzma_ret ghx_lzma_stream_buffer_decode(std::uint64_t* memlimit, std::uint32_t flags, const ghx_lzma_allocator*,
                                           const std::uint8_t* in, std::size_t* in_pos, std::size_t in_size, std::uint8_t* out,
                                           std::size_t* out_pos, std::size_t out_size) {
    if (!memlimit || badBuffers(in, in_pos, in_size, out, out_pos, out_size)) return LZMA_PROG_ERROR;
    if (flags) return LZMA_OPTIONS_ERROR;  // concatenated streams and check reporting: not wanted here
    return code(gh::lzma::decodeXz(in, *in_pos, in_size, out, *out_pos, out_size, *memlimit));
}
