#ifndef CIEL_ISA_H
#define CIEL_ISA_H

#include <ciel/types.h>

typedef struct {
    uint16_t port, count;
    uint8_t irq, dma8, dma16;
    bool use16;
} isa_resources_t;

void isa_publish(const char *cmdline);

#endif
