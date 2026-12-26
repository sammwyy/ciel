/* Direct-attached USB devices, discovered at boot and polled on the BSP. */
#ifndef CIEL_USB_H
#define CIEL_USB_H

#include <ciel/types.h>

void usb_init(void);
void usb_poll(void);

#endif
