#ifndef CIEL_DISPI_H
#define CIEL_DISPI_H

#include <ciel/device/pci.h>
#include <ciel/gfx/graphics.h>

typedef struct {
    bool (*start)(uintptr_t base, unsigned bytes, unsigned width, unsigned height,
                  unsigned pitch, unsigned bpp);
    void (*stop)(void);
    bool (*update)(const rect_t *areas, size_t count);
} display_updates_t;

bool dispi_attach(const pci_device_t *pci, const display_scanout_t *(*probe)(const pci_device_t *),
                  const display_updates_t *updates);

#endif
