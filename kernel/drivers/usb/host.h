#ifndef CIEL_USB_HOST_H
#define CIEL_USB_HOST_H

#include "usb_msc.h"
#include <ciel/device/driver.h>
#include <ciel/device/usb.h>

typedef struct {
    uint8_t type, request;
    uint16_t value, index, length;
} usb_setup_t;

typedef struct {
    uint8_t number, toggle, interval;
    uint16_t packet;
} usb_endpoint_t;

/* One full-speed OUT packet per millisecond. Only open/close can sleep. */
typedef struct {
    bool (*open)(usb_device_t *);
    void (*close)(usb_device_t *);
    void (*cancel)(usb_device_t *);
    int (*submit)(usb_device_t *, const void *); /* accepted, full, or error */
    int (*reap)(usb_device_t *); /* packets completed, negative on loss */
} usb_iso_t;

typedef struct {
    const char *name;
    bool (*connected)(usb_device_t *);
    bool (*control)(usb_device_t *, usb_setup_t, void *);
    bool (*configure)(usb_device_t *);
    bool (*bulk)(usb_device_t *, void *, size_t, bool);
    /* Arm or collect one interrupt IN; never wait for the user. */
    int (*poll)(usb_device_t *, uint8_t *);
    /* Nonblocking framed bulk I/O, with short packets separating frames. */
    int (*frame)(usb_device_t *, void *, size_t, bool);
    const usb_iso_t *iso;
} usb_ops_t;

struct usb_device {
    const usb_ops_t *ops;
    void *host;
    block_device_t *disk;
    usb_device_t *next;
    unsigned port, address, ep0, speed;
    uint8_t interface, hid, keys[8];
    usb_endpoint_t in, out;
    bool offline, irq_input, lost, audio;
    uint8_t network;
};

void usb_watch_framed(void);
void usb_watch_iso(void);

/* USB 1.x hosts route by address. Reserve additional periodic slots for
 * a single full-speed external hub, without a transaction translator. */
enum { USB_HUB_PORTS = 8 };
typedef struct usb_hub usb_hub_t;
bool usb_enumerate_root(usb_device_t *d, usb_hub_t **hub);
void usb_hub_scan(usb_hub_t **hub, unsigned roots, void (*retire)(usb_device_t *));
bool usb_enumerate(usb_device_t *d, unsigned address);
void usb_watch(void *host, void (*scan)(void *));

/* EHCI must route low/full-speed ports before the companion is probed. */
#define USB_HOST(controller, interface_id, stage)                              \
    static bool controller##_match(const kernel_device_t *dev)                \
    {                                                                         \
        const pci_device_t *p = dev->bus_data;                                \
        return p->class_code == 12 && p->subclass == 3 &&                     \
               p->prog_if == (interface_id);                                  \
    }                                                                         \
    static bool controller##_probe(kernel_device_t *dev)                      \
    {                                                                         \
        return controller##_start(dev->bus_data);                             \
    }                                                                         \
    static kernel_driver_t controller##_driver = {                            \
        .name = #controller, .bus = DEVICE_BUS_PCI,                           \
        .match = controller##_match, .probe = controller##_probe              \
    };                                                                        \
    REGISTER_DRIVER_AT(stage, controller##_driver)

#endif
