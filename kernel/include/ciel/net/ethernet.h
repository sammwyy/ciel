#ifndef CIEL_ETHERNET_H
#define CIEL_ETHERNET_H

#include <ciel/types.h>
#include <uapi/ciel/desktop.h>

typedef struct {
    bool (*available)(void);
    const uint8_t *(*mac)(void);
    bool (*send)(const void *, size_t);
    size_t (*receive)(void *, size_t);
} ethernet_backend_t;

void ethernet_attach(const ethernet_backend_t *backend);
bool ethernet_available(void);
const uint8_t *ethernet_mac(void);
bool ethernet_send(const void *data, size_t length);
size_t ethernet_receive(void *data, size_t capacity);
void ethernet_io_stats(ciel_io_stats_t *out);

#endif
