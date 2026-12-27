#ifndef CIEL_HDA_H
#define CIEL_HDA_H

#include <ciel/device/pci.h>

bool hda_init(const pci_device_t *pci);
bool hda_start(unsigned rate);
void hda_pause(bool paused);
void hda_stop(void);
unsigned hda_poll(const int16_t *samples, unsigned capacity, unsigned first,
                  unsigned queued, unsigned volume, bool drain);

#endif
