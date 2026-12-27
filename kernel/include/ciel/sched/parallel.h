#ifndef CIEL_PARALLEL_H
#define CIEL_PARALLEL_H

/* BSP fork/join. Callbacks use only shared kernel mappings, immutable
 * inputs and disjoint outputs. No blocking, scheduling or nested jobs.
 * The context may live on the caller's stack until the join. */
typedef void (*parallel_fn)(const void *context, unsigned index);

#ifdef CIEL_HOST
static inline void parallel_for(unsigned count, unsigned helpers, parallel_fn fn,
                                const void *context)
{
    (void)helpers;
    for (unsigned i = 0; i < count; i++)
        fn(context, i);
}
#else
void parallel_for(unsigned count, unsigned helpers, parallel_fn fn, const void *context);
#endif

#endif
