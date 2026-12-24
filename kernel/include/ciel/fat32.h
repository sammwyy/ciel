/* Read-only FAT32 importer for block devices. */
#ifndef CIEL_FAT32_H
#define CIEL_FAT32_H

#include <ciel/block.h>
#include <ciel/fs.h>

bool fat32_import(block_device_t *device, fs_node_t *mountpoint);

#endif /* CIEL_FAT32_H */
