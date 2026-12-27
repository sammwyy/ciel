#ifndef CIEL_VIRTIO_GPU_H
#define CIEL_VIRTIO_GPU_H

#include <ciel/device/pci.h>
#include <ciel/gfx/graphics.h>

const display_scanout_t *virtio_gpu_probe(const pci_device_t *pci);

#endif
