/* Filesystem mounting over discovered block devices. */
#ifndef CIEL_STORAGE_H
#define CIEL_STORAGE_H

#include <ciel/block.h>

/* Mount a raw volume or its primary MBR partitions. */
size_t storage_mount_device(block_device_t *device, size_t *mount_index);

#endif /* CIEL_STORAGE_H */
