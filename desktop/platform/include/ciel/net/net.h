#ifndef CIEL_R3_NET_H
#define CIEL_R3_NET_H

#include <ciel/types.h>
#include <uapi/ciel/settings.h>

typedef struct {
    bool configured, dhcp;
    uint32_t address, mask, gateway, dns;
    uint8_t mac[6];
} net_config_t;

bool                net_available(void);
const net_config_t *net_config(void);
void                net_format_address(uint32_t addr, char *buf, size_t cap);

#endif
