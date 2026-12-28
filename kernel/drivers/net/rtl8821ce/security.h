#pragma once
#include <ciel/types.h>

typedef struct {
    uint8_t pmk[32], snonce[32], anonce[32], ptk[64], gtk[32], replay[8];
    uint8_t gtk_id, rsn[257], wep_bytes;
    unsigned rsn_size;
    uint64_t tx, unicast[17], group[17];
    bool started, installed, tkip, pairwise;
} wifi_keys_t;

extern const uint8_t station_rsn[22];
extern const uint8_t station_wpa[24];
bool rsn_supported(const uint8_t *ie, unsigned n);
unsigned key_message(wifi_keys_t *keys, const uint8_t *mac, const uint8_t *ap,
                     uint8_t *msg, unsigned n, uint8_t reply[123]);
bool ccmp_encrypt(wifi_keys_t *keys, uint8_t *frame, unsigned payload);
bool ccmp_decrypt(wifi_keys_t *keys, uint8_t *frame, unsigned n, unsigned header);
bool legacy_encrypt(wifi_keys_t *keys, uint8_t *frame, unsigned payload);
bool legacy_decrypt(wifi_keys_t *keys, uint8_t *frame, unsigned n, unsigned header);
void wpa_group_key(wifi_keys_t *keys, const uint8_t *iv, uint8_t *data, unsigned id,
                   const uint8_t *rsc);
