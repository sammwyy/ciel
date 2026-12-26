#ifndef CIEL_UAPI_SETTINGS_H
#define CIEL_UAPI_SETTINGS_H

#include <stdint.h>

/* IPv4 addresses use network-order bit significance, as in net_config_t. */
typedef struct {
    uint32_t address, netmask, gateway, dns;
    uint32_t configured, available;
} ciel_net_settings_t;

typedef struct {
    uint32_t volume, muted;
} ciel_audio_settings_t;

typedef struct {
    char host[64];
    uint32_t address;
} ciel_dns_probe_t;

#define CIEL_WALLPAPER_DEFAULT  0u
#define CIEL_WALLPAPER_SOLID    1u
#define CIEL_WALLPAPER_GRADIENT 2u

#endif
