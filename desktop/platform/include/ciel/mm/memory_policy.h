#ifndef CIEL_R3_MEMORY_POLICY_H
#define CIEL_R3_MEMORY_POLICY_H

#include <ciel/types.h>

typedef struct {
    const char *name;
    bool cache_windows;
    unsigned cache_slots;
} memory_policy_t;

const memory_policy_t *memory_policy(void);

#endif
