#ifndef CIEL_R3_PARALLEL_H
#define CIEL_R3_PARALLEL_H

#include <ciel/types.h>

typedef void (*parallel_fn_t)(const void *ctx, unsigned index);

static inline void parallel_for(unsigned count, unsigned helpers, parallel_fn_t fn, const void *ctx)
{
    (void)helpers;
    for (unsigned i = 0; i < count; i++)
        fn(ctx, i);
}

#endif
