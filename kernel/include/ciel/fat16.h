/* Read-only FAT16 importer for block devices. */
#ifndef CIEL_FAT16_H
#define CIEL_FAT16_H

#include <ciel/block.h>
#include <ciel/fs.h>

/* Import the FAT16 volume into `mountpoint`. Existing children are kept. */
bool fat16_import(block_device_t *device, fs_node_t *mountpoint);

#endif /* CIEL_FAT16_H */
