#pragma once
#include <codec.h>
#ifdef __cplusplus
extern "C" {
#endif
/* Level zero selects 1. A zero workspace limit selects 2560 KiB (BZh9). */
int bzip2_compress(codec_stream_t io, unsigned level);
int bzip2_decompress(codec_stream_t io, uint32_t output_limit, unsigned workspace_limit);
#ifdef __cplusplus
}
#endif
