#ifndef CIEL_PARTITION_H
#define CIEL_PARTITION_H
#include <ciel/fs/block.h>
#include <ciel/fs/vfs.h>

typedef bool (*partition_fn)(block_device_t *, void *);
uint32_t partition_crc(uint32_t v, const uint8_t *p, unsigned n);
/* Validate the complete table before exposing any borrowed views. */
fs_result_t partition_scan(block_device_t *disk, partition_fn visit, void *ctx);
#endif
