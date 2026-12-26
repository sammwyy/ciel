/* Minimal UHCI USB 1.1 host controller and mass-storage enumerator. */
#ifndef CIEL_UHCI_H
#define CIEL_UHCI_H

#include <ciel/block.h>

size_t uhci_usb_init(void);
size_t uhci_usb_count(void);
void uhci_poll_disconnect(void);
block_device_t *uhci_usb_device(size_t index);

#endif /* CIEL_UHCI_H */
