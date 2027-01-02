/* DMA buffers backed by physically contiguous page frames. */
#ifndef CIEL_DMA_H
#define CIEL_DMA_H

#include <ciel/mm/memory.h>
#include <ciel/types.h>

typedef struct {
    void *virt;
    uintptr_t phys;
    size_t size;
    size_t frames;
} dma_buffer_t;

bool dma_alloc(dma_buffer_t *buffer, size_t size);
void dma_free(dma_buffer_t *buffer);
void dma_zero(dma_buffer_t *buffer);
uint32_t dma_memory_kib(void);

#endif /* CIEL_DMA_H */
