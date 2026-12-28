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
