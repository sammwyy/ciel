/* Transitional PCI VirtIO block device. */
#ifndef CIEL_VIRTIO_BLK_H
#define CIEL_VIRTIO_BLK_H

#include <ciel/block.h>

bool virtio_blk_driver_register(void);
size_t virtio_blk_count(void);
block_device_t *virtio_blk_device(size_t index);

#endif /* CIEL_VIRTIO_BLK_H */
