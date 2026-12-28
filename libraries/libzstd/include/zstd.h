#pragma once
#include <codec.h>
#ifdef __cplusplus
extern "C" {
#endif
/* checksum enables the frame content checksum. Window zero selects CODEC_WINDOW. */
int zstd_compress(codec_stream_t io, int checksum);
int zstd_decompress(codec_stream_t io, uint32_t output_limit, unsigned window_limit);
#ifdef __cplusplus
}
#endif
