#ifndef CIEL_AUDIO_CYCLIC_H
#define CIEL_AUDIO_CYCLIC_H

#include <ciel/device/pci.h>
#include <ciel/mm/dma.h>

enum { PERIOD = PAGE_SIZE / 4, PERIODS = 8 };

typedef struct {
    int16_t *pcm;
    unsigned rate;
    bool (*prepare)(void);
    void (*run)(bool enable);
    unsigned (*position)(void); /* current DMA period */
} cyclic_output_t;

bool hda_init(const pci_device_t *pci, cyclic_output_t *output);
bool es137x_init(const pci_device_t *pci, cyclic_output_t *output);

#endif
