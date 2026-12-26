#ifndef CIEL_USB_HOST_H
#define CIEL_USB_HOST_H

#include <ciel/pci.h>
#include <ciel/usb_msc.h>

typedef struct {
    uint8_t type, request;
    uint16_t value, index, length;
} usb_setup_t;

typedef struct {
    uint8_t number, toggle, interval;
    uint16_t packet;
} usb_endpoint_t;

typedef struct usb_device usb_device_t;
typedef struct {
    const char *name;
    bool (*connected)(usb_device_t *);
    bool (*control)(usb_device_t *, usb_setup_t, void *);
    bool (*configure)(usb_device_t *);
    bool (*bulk)(usb_device_t *, void *, size_t, bool);
    /* Arm or collect one interrupt IN; never wait for the user. */
    int (*poll)(usb_device_t *, uint8_t *);
} usb_ops_t;

struct usb_device {
    const usb_ops_t *ops;
    void *host;
    usb_device_t *next;
    unsigned port, address, ep0, speed;
    uint8_t interface, hid, keys[8];
    usb_endpoint_t in, out;
    bool offline;
};

bool usb_enumerate(usb_device_t *d, unsigned address);
bool uhci_start(const pci_device_t *pci);
bool ehci_start(const pci_device_t *pci);
bool xhci_start(const pci_device_t *pci);

#endif
