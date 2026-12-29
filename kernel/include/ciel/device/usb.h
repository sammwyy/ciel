/* USB root ports and supported external hubs are rescanned on the BSP. */
#ifndef CIEL_USB_H
#define CIEL_USB_H

#include <ciel/types.h>

typedef struct usb_device usb_device_t;
typedef struct {
    bool (*probe)(usb_device_t *);
    void (*remove)(void);
    /* BSP only: negative on failure, positive when the carrier changes. */
    int (*service)(void);
    uint8_t device_class;
} usb_network_t;

bool usb_network_bind(const usb_network_t *driver);
bool usb_network_candidate(void);
typedef struct {
    bool (*probe)(usb_device_t *);
    bool (*healthy)(void);
    void (*remove)(void);
} usb_audio_t;
bool usb_audio_bind(const usb_audio_t *driver);
bool usb_audio_candidate(void);
void usb_poll(void);
bool usb_needs_poll(void);
bool usb_host_present(void);

#endif
