#ifndef CIEL_MODULE_H
#define CIEL_MODULE_H

#include <ciel/kernel.h>

#define MODULE_ABI 1
#define MODULE_BUILD "ciel-" CIEL_VERSION "-i386-pio1"
typedef struct {
    uint32_t abi;
    char build[32];
    bool (*init)(void);
    void (*cleanup)(void);
} module_entry_t;

void module_discover(const uint8_t expected[32]);
bool module_digest_matches(const void *data, size_t length, const uint8_t expected[32]);
uint32_t module_memory_kib(void);

#endif
