#ifndef CIEL_AUDIO_OUTPUT_H
#define CIEL_AUDIO_OUTPUT_H

#include <ciel/device/pci.h>
#include <ciel/device/driver.h>
#include <ciel/mm/dma.h>

enum { PERIOD = PAGE_SIZE / 4, PERIODS = 8 };
enum { QUEUE_FRAMES = 65536 };

typedef struct {
    int16_t *pcm;
    unsigned rate;
    bool (*prepare)(void);
    void (*run)(bool enable);
    unsigned (*position)(void); /* current DMA period */
    void (*commit)(unsigned period); /* optional conversion from S16 */
} cyclic_output_t;

typedef struct {
    void (*start)(unsigned rate);
    void (*stop)(void);
    void (*pause)(bool paused);
    void (*volume)(unsigned volume, bool muted);
    unsigned (*poll)(uint64_t played, unsigned pending, bool draining);
} queued_output_t;

typedef bool (*cyclic_init_t)(kernel_device_t *, cyclic_output_t *);
bool audio_attach_cyclic(kernel_device_t *device, cyclic_init_t init);
bool audio_attach_queue(const queued_output_t *ops, const dma_buffer_t *buffer);
void audio_detach_queue(const queued_output_t *ops);

#endif
