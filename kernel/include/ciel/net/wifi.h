#pragma once
#include <ciel/net/ethernet.h>
#include <uapi/ciel/wifi.h>

typedef struct {
    uint8_t ssid[32], length, security, channel;
} wifi_ap_t;

typedef struct {
    ethernet_backend_t link;
    void (*request)(const ciel_wifi_join_t *);
    void (*poll)(void);
    const ciel_wifi_status_t *status;
    void (*scan)(void);
    const wifi_ap_t *(*result)(unsigned index);
} wifi_driver_t;

bool wifi_attach(const wifi_driver_t *driver);
bool wifi_present(void);
bool wifi_status(ciel_wifi_status_t *out);
bool wifi_request(const ciel_wifi_join_t *join);
bool wifi_scan(void);
bool wifi_result(unsigned index, wifi_ap_t *ap);
unsigned wifi_service(void);
