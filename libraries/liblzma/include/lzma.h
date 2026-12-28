#pragma once
#include <codec.h>
#ifdef __cplusplus
extern "C" {
#endif
/* LZMA-Alone or XZ with LZMA2. History limit zero selects CODEC_WINDOW. */
int lzma_compress(codec_stream_t io);
int lzma_decompress(codec_stream_t io, uint32_t output_limit, unsigned history_limit);
int xz_compress(codec_stream_t io);
int xz_decompress(codec_stream_t io, uint32_t output_limit, unsigned history_limit);
#ifdef __cplusplus
}
#endif
