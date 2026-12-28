#pragma once
#include <ciel/media.h>

/* A null destination requests native allocation up to capacity pixels; a nonzero budget permits
 * fitting via a bounded temporary image for providers without row access. */
__attribute__((visibility("hidden")))
int image_provider_decode(media_read_fn read, void *ctx, uint32_t **pixels, unsigned capacity,
                          unsigned *width, unsigned *height, unsigned max_w, unsigned max_h,
                          unsigned budget);
