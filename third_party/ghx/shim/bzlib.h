// Pulseforge Rewrite's stand-in for libbzip2 in the GHX decoder: a whole-buffer
// decoder of one bzip2 stream (bzip2.cpp), behind the three calls the decoder
// makes. Renamed so it can never meet a real libbzip2.
#pragma once

#define BZ_OK 0
#define BZ_PARAM_ERROR (-2)
#define BZ_STREAM_END 4
#define BZ_DATA_ERROR (-4)
#define BZ_OUTBUFF_FULL (-8)

#define bz_stream ghx_bz_stream
#define BZ2_bzDecompressInit ghx_bz2_decompress_init
#define BZ2_bzDecompress ghx_bz2_decompress
#define BZ2_bzDecompressEnd ghx_bz2_decompress_end

struct ghx_bz_stream {
    char* next_in = nullptr;
    unsigned int avail_in = 0;
    unsigned int total_in_lo32 = 0, total_in_hi32 = 0;
    char* next_out = nullptr;
    unsigned int avail_out = 0;
    unsigned int total_out_lo32 = 0, total_out_hi32 = 0;
};

int ghx_bz2_decompress_init(ghx_bz_stream* s, int verbosity, int small);
// Decodes the whole stream at once: BZ_STREAM_END with avail_in left at what
// follows the stream, or an error.
int ghx_bz2_decompress(ghx_bz_stream* s);
int ghx_bz2_decompress_end(ghx_bz_stream* s);
