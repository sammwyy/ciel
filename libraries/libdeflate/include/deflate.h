#pragma once
#include <codec.h>

#ifdef __cplusplus
extern "C" {
#endif
enum { DEFLATE_RAW, DEFLATE_ZLIB, DEFLATE_GZIP };
int deflate_decode(codec_stream_t filter, int format, uint32_t output_limit);
int deflate_encode(codec_stream_t filter, int format);
uint32_t deflate_crc32(uint32_t previous, const void *data, unsigned size);
#ifdef __cplusplus
}
#endif
