#pragma once
#include <codec.h>

/* Each entry precedes exactly size bytes on success. Names and blocks are
 * borrowed for the duration of the callback. Return nonzero to stop.
 * Stage output until the reader returns zero: checksums can fail late.
 * Readers use pread from offset zero and never write to the filesystem. */
typedef struct {
    void *ctx;
    int (*entry)(void *ctx, const char *path, uint32_t size, int directory);
    int (*data)(void *ctx, const void *block, unsigned bytes);
} archive_sink_t;

/* Source for archive creation. next writes a NUL-terminated relative path and
 * returns 1 for an entry, 0 at end of archive or negative on error. read
 * returns bytes written, 0 at entry end or negative on error, and must supply
 * exactly *size bytes for each file entry. Writers use pwrite from offset zero
 * on a regular file descriptor. */
typedef struct {
    void *ctx;
    int (*next)(void *ctx, char *path, unsigned path_cap, uint32_t *size, int *directory);
    int (*read)(void *ctx, void *dst, unsigned bytes);
} archive_source_t;

enum {
    ARCHIVE_NONE, ARCHIVE_GZIP, ARCHIVE_BZIP2, ARCHIVE_XZ, ARCHIVE_ZSTD, ARCHIVE_LZMA
};

#ifdef __cplusplus
extern "C" {
#endif
/* Single-stream helpers shared by ZIP and TAR. LZMA-Alone has no magic;
 * specify it explicitly. Unknown headers return ARCHIVE_NONE. */
int archive_detect(int fd);
int archive_compress(codec_stream_t io, int compression);
int archive_decompress(codec_stream_t io, int compression, uint32_t output_limit);
#ifdef __cplusplus
}
#endif
