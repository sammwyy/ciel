#pragma once
#include <stdint.h>

/* Each entry precedes exactly size bytes on success. Names and blocks are
 * borrowed for the duration of the callback. Return nonzero to stop.
 * Stage output until the reader returns zero: checksums can fail late.
 * Readers use pread from offset zero and never write to the filesystem. */
typedef struct {
    void *ctx;
    int (*entry)(void *ctx, const char *path, uint32_t size, int directory);
    int (*data)(void *ctx, const void *block, unsigned bytes);
} ciel_archive_sink_t;

/* Source for archive creation. next writes a NUL-terminated relative path and
 * returns 1 for an entry, 0 at end of archive or negative on error. read
 * returns bytes written, 0 at entry end or negative on error, and must supply
 * exactly *size bytes for each file entry. Writers use pwrite from offset zero
 * on a regular file descriptor. */
typedef struct {
    void *ctx;
    int (*next)(void *ctx, char *path, unsigned path_cap, uint32_t *size, int *directory);
    int (*read)(void *ctx, void *dst, unsigned bytes);
} ciel_archive_source_t;
