#ifndef CIEL_VBVA_H
#define CIEL_VBVA_H

#include <ciel/gfx/graphics.h>

bool vbva_start(uintptr_t base, unsigned bytes, unsigned width, unsigned height,
                unsigned pitch, unsigned bpp);
void vbva_stop(void);
bool vbva_update(const rect_t *areas, size_t count);

#endif
