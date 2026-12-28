#pragma once
#include <ciel/net/ethernet.h>
#include <uapi/ciel/wifi.h>

typedef struct {
    ethernet_backend_t link;
    void (*request)(const ciel_wifi_join_t *);
    void (*poll)(void);
    const ciel_wifi_status_t *status;
} wifi_driver_t;

bool wifi_attach(const wifi_driver_t *driver);
bool wifi_present(void);
bool wifi_status(ciel_wifi_status_t *out);
bool wifi_request(const ciel_wifi_join_t *join);
unsigned wifi_service(void);
