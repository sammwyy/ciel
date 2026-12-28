#pragma once
#include <ciel/media.h>

static inline void image_bounds(unsigned w, unsigned h, unsigned max_w, unsigned max_h,
                                unsigned capacity, unsigned *width, unsigned *height)
{
    unsigned x = w, y = h;
    if (x > max_w || y > max_h) {
        if (w * max_h > h * max_w) {
            x = max_w;
            y = h * max_w / w;
        } else {
            x = w * max_h / h;
            y = max_h;
        }
    }
    if (!x) x = 1;
    if (!y) y = 1;
    while (x * y > capacity) {
        x = (x + 1) / 2;
        y = (y + 1) / 2;
    }
    *width = x;
    *height = y;
}

int image_png_fit(ciel_input_t *source, unsigned budget, uint32_t *pixels, unsigned capacity,
                  unsigned max_w, unsigned max_h, unsigned *width, unsigned *height);
