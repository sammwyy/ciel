#ifndef CIEL_R3_WIFI_H
#define CIEL_R3_WIFI_H

#include <ciel/types.h>
#include <uapi/ciel/wifi.h>

typedef struct {
    uint8_t ssid[32];
    uint8_t length;
    uint8_t security;
    uint8_t channel;
    int8_t  rssi;
} wifi_ap_t;

bool wifi_present(void);
bool wifi_status(ciel_wifi_status_t *out);
bool wifi_result(unsigned index, wifi_ap_t *out);
void wifi_scan(void);
void wifi_request(const ciel_wifi_join_t *join);

#endif
