#ifndef CIEL_MEMORY_POLICY_H
#define CIEL_MEMORY_POLICY_H

#include <ciel/types.h>

typedef struct {
    const char *name;
    unsigned cache_sectors;
    size_t stream_limit;
    bool cache_windows;
} memory_policy_t;

/* Select once, after boot allocations. Limits are ceilings, not reservations. */
const memory_policy_t *memory_policy(void);
void memory_policy_init(uint64_t available);

#endif
