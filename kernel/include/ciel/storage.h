/* Filesystem mounting over discovered block devices. */
#ifndef CIEL_STORAGE_H
#define CIEL_STORAGE_H

#include <ciel/block.h>

/* Mount a raw volume or its primary MBR partitions. */
size_t storage_mount_device(block_device_t *device);

typedef struct {
    block_device_t partition;
    block_device_t *device;
    uint32_t serial;
    char label[12];
} storage_volume_t;

#endif /* CIEL_STORAGE_H */
