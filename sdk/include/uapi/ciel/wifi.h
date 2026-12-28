#pragma once
#include <stdint.h>

#define CIEL_IOCTL_WIFI_STATUS 0x4E09u
#define CIEL_IOCTL_WIFI_JOIN   0x4E0Au
#define CIEL_IOCTL_WIFI_LEAVE  0x4E0Bu

enum { WIFI_OPEN, WIFI_WPA2_PSK, WIFI_WEP, WIFI_WPA, WIFI_OTHER };
enum {
    WIFI_IDLE, WIFI_FINDING, WIFI_AUTH, WIFI_ASSOC, WIFI_KEYS, WIFI_UP,
    WIFI_NOT_FOUND, WIFI_MISMATCH, WIFI_REFUSED, WIFI_TIMEOUT, WIFI_NO_ENTROPY,
    WIFI_LOST
};

typedef struct {
    uint8_t ssid[32], length, security;
    uint8_t pmk[32]; /* WPA PSK or WEP key, never returned by STATUS */
    uint8_t wep_bytes; /* 5 or 13 for WEP key 0, otherwise zero */
} ciel_wifi_join_t;

typedef struct {
    uint8_t mac[6], bssid[6], ssid[32], length, security, channel, state;
} ciel_wifi_status_t;
