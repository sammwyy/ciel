/* USB root ports and supported external hubs are rescanned on the BSP. */
#ifndef CIEL_USB_H
#define CIEL_USB_H

#include <ciel/types.h>

void usb_poll(void);
bool usb_needs_poll(void);
bool usb_host_present(void);

#endif
