/* Direct-attached USB devices, discovered at boot and polled on the BSP. */
#ifndef CIEL_USB_H
#define CIEL_USB_H

#include <ciel/types.h>

void usb_poll(void);
bool usb_has_input(void);

#endif
