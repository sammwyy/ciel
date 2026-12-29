#ifndef CIEL_ISA_H
#define CIEL_ISA_H

#include <ciel/types.h>

typedef struct {
    uint16_t port, count;
    uint8_t irq, dma8, dma16;
    bool use16;
} isa_resources_t;

/* DEVICE_BUS_PNP publishes the original, validated BIOS node in low RAM. */
typedef struct __attribute__((packed)) {
    uint16_t size;
    uint8_t handle, id[4], type[3];
    uint16_t attributes;
    uint8_t resources[];
} isa_pnp_node_t;

void isa_publish(const char *cmdline, const void *nodes, size_t bytes);

#endif
