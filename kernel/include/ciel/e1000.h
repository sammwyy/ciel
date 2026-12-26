/* Intel PRO/1000 (QEMU e1000) network adapter. */
#ifndef CIEL_E1000_H
#define CIEL_E1000_H

#include <ciel/types.h>

typedef struct {
    bool (*available)(void);
    const uint8_t *(*mac)(void);
    bool (*send)(const void *, size_t);
    size_t (*receive)(void *, size_t);
} ethernet_backend_t;

void ethernet_attach(const ethernet_backend_t *backend);

bool e1000_driver_register(void);
bool e1000_available(void);
const uint8_t *e1000_mac(void);
bool e1000_send(const void *data, size_t length);
size_t e1000_receive(void *data, size_t capacity);
void e1000_poll(void);

#endif /* CIEL_E1000_H */
