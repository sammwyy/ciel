/* Infrastructure station. Listen for the requested SSID before transmitting.
 * All timers and queues belong to the pinned network worker. */
#include <arch/platform.h>
#include <ciel/core/digest.h>
#include <ciel/device/entropy.h>
#include <ciel/lib/string.h>
#include "rtl.h"
#include "security.h"

static const uint8_t channels[] = {1,6,11,2,3,4,5,7,8,9,10,36,40,44,48};
static const uint8_t snap[] = {0xaa,0xaa,3,0,0,0};
static ciel_wifi_status_t status;
static wifi_keys_t keys;
static uint8_t inbound[3072], outbound[1600];
static unsigned seq, cursor, attempts, deadline, last_beacon, mismatch;
static uint16_t capabilities;
static wifi_ap_t networks[16];
static unsigned count;

static unsigned now(void) { return (unsigned)timer_ticks(); }
static unsigned le16(const uint8_t *p) { return p[0] | (p[1] << 8); }
static bool connected(void) { return status.state == WIFI_UP; }
static const uint8_t *address(void) { return status.mac; }

void station_init(const uint8_t *mac)
{
    memcpy(status.mac, mac, 6);
}

static void reset(unsigned reason)
{
    secret_clear(&keys, sizeof(keys));
    secret_clear(inbound, sizeof(inbound));
    secret_clear(outbound, sizeof(outbound));
    rtl_peer(NULL, 0);
    memset(status.bssid, 0, 6);
    memset(status.ssid, 0, 32);
    status.length = status.channel = status.security = 0;
    status.state = reason;
}

static const wifi_ap_t *result(unsigned index)
{
    return index < count ? networks + index : NULL;
}

static uint8_t *header(unsigned type, const uint8_t *dst)
{
    memset(outbound, 0, 24);
    outbound[0] = type;
    outbound[1] = type == 8;
    memcpy(outbound+4, status.bssid, 6);
    memcpy(outbound+10, status.mac, 6);
    memcpy(outbound+16, dst, 6);
    unsigned sn = seq++ << 4;
    outbound[22] = sn;
    outbound[23] = sn >> 8;
    return outbound+24;
}

static bool send_data(const uint8_t *dst, unsigned type, const void *payload,
                      unsigned n, bool protect)
{
    if (n > 1500)
        return false;
    bool legacy = keys.tkip || keys.wep_bytes;
    uint8_t *body = header(8, dst) + (protect ? keys.wep_bytes ? 4 : 8 : 0);
    memcpy(body, snap, sizeof(snap));
    body[6] = type >> 8;
    body[7] = type;
    memcpy(body+8, payload, n);
    if (protect && !(legacy ? legacy_encrypt(&keys, outbound, n+8) :
                              ccmp_encrypt(&keys, outbound, n+8)))
        return false;
    unsigned overhead = keys.wep_bytes ? 8 : keys.tkip ? 20 : 16;
    return rtl_tx(outbound, n + 32 + (protect ? overhead : 0));
}

static bool send(const void *data, size_t n)
{
    const uint8_t *eth = data;
    return connected() && n >= 14 && n <= 1514 && !memcmp(eth+6, status.mac, 6) &&
           send_data(eth, eth[12] << 8 | eth[13], eth+14, n-14, keys.installed);
}

static void request(const ciel_wifi_join_t *join)
{
    if (connected()) {
        uint8_t *body = header(0xa0, status.bssid);
        body[0] = 8;
        body[1] = 0;
        rtl_tx(outbound, 26);
    }
    reset(WIFI_IDLE);
    if (!join) {
        count = 0;
        return;
    }
    /* Discard frames left in the DMA ring while the worker was asleep. */
    for (unsigned i = 0; i < 16 && rtl_rx(inbound, sizeof(inbound)); i++)
        ;
    memcpy(status.ssid, join->ssid, join->length);
    status.length = join->length;
    status.security = join->security;
    status.state = WIFI_FINDING;
    keys.tkip = join->security == WIFI_WPA;
    keys.wep_bytes = join->wep_bytes;
    if (join->security != WIFI_OPEN)
        memcpy(keys.pmk, join->pmk, 32);
    cursor = attempts = mismatch = 0;
    deadline = now();
}

static void scan(void)
{
    /* Zero length internally means discovery only; joins require an SSID. */
    count = 0;
    request(&(ciel_wifi_join_t){0});
}

static void management(void)
{
    static const uint8_t rates[] = {
        1,8,0x82,0x84,0x8b,0x96,12,18,24,36,50,4,48,72,96,108
    };
    static const uint8_t rates5[] = {1,8,0x8c,18,0x98,36,0xb0,72,96,108};
    if (status.state == WIFI_AUTH) {
        memcpy(header(0xb0, status.bssid), "\0\0\1\0\0\0", 6);
        rtl_tx(outbound, 30);
    } else {
        uint8_t *p = header(0, status.bssid);
        *p++ = capabilities;
        *p++ = capabilities >> 8;
        *p++ = 10;
        *p++ = 0;
        *p++ = 0;
        *p++ = status.length;
        memcpy(p, status.ssid, status.length);
        p += status.length;
        bool high = status.channel > 14;
        unsigned size = high ? sizeof(rates5) : sizeof(rates);
        memcpy(p, high ? rates5 : rates, size);
        p += size;
        if (status.security == WIFI_WPA2_PSK) {
            memcpy(p, station_rsn, sizeof(station_rsn));
            p += sizeof(station_rsn);
        } else if (keys.tkip) {
            memcpy(p, station_wpa, sizeof(station_wpa));
            p += sizeof(station_wpa);
        }
        rtl_tx(outbound, p - outbound);
    }
    attempts++;
    deadline = now() + 450;
}

static void beacon(const uint8_t *f, unsigned n)
{
    if (n < 36 || (f[10] & 1) || memcmp(f+10, f+16, 6) || (f[34] & 3) != 1)
        return;
    if (status.state != WIFI_FINDING) {
        if (!memcmp(f+10, status.bssid, 6))
            last_beacon = now();
        return;
    }
    const uint8_t *rsn = NULL, *legacy = NULL;
    const uint8_t *name = NULL;
    for (unsigned i = 36; i < n;) {
        if (i+2 > n || f[i+1]+2u > n-i)
            return;
        unsigned len = f[i+1];
        if (!f[i] && len && len <= 32)
            name = f+i;
        if (f[i] == 3 && len == 1 && f[i+2] != status.channel)
            return;
        if (f[i] == 48) {
            if (rsn)
                return;
            rsn = f+i;
        }
        if (f[i] == 221 && len >= 4 && !memcmp(f+i+2, "\0\x50\xf2\x01", 4))
            legacy = f+i;
        i += len+2;
    }
    if (!name || (status.length && (name[1] != status.length ||
                                    memcmp(name+2, status.ssid, name[1]))))
        return;
    if (keys.tkip && legacy)
        rsn = NULL;
    unsigned security = rsn ? ((f[34] & 16) && rsn_supported(rsn, rsn[1]+2) ?
                                WIFI_WPA2_PSK : WIFI_OTHER) :
                        legacy ? ((f[34] & 16) && legacy[1] >= 22 &&
                                  !memcmp(legacy+2, station_wpa+2, 22) ? WIFI_WPA : WIFI_OTHER) :
                        (f[34] & 16) ? WIFI_WEP : WIFI_OPEN;
    if (!status.length) {
        for (unsigned i = 0; i < count; i++)
            if (networks[i].length == name[1] && networks[i].security == security &&
                !memcmp(networks[i].ssid, name+2, name[1]))
                return;
        if (count < ARRAY_SIZE(networks)) {
            wifi_ap_t *ap = &networks[count];
            *ap = (wifi_ap_t){.length=name[1], .security=security, .channel=status.channel};
            memcpy(ap->ssid, name+2, name[1]);
            count++;
        }
        return;
    }
    if (security != status.security) {
        mismatch = security + 1;
        return;
    }
    if (keys.tkip)
        rsn = legacy;
    if (rsn) {
        keys.rsn_size = rsn[1]+2;
        memcpy(keys.rsn, rsn, keys.rsn_size);
        if (kernel_random(keys.snonce, 32) != 32) {
            reset(WIFI_NO_ENTROPY);
            return;
        }
    } else if (keys.wep_bytes) {
        uint8_t iv[3];
        if (kernel_random(iv, 3) != 3) {
            reset(WIFI_NO_ENTROPY);
            return;
        }
        keys.tx = (iv[0] | iv[1] << 8 | iv[2] << 16) & 0x7fffff;
        keys.installed = keys.pairwise = true;
    }
    capabilities = le16(f+34) & 0x431;
    memcpy(status.bssid, f+16, 6);
    last_beacon = now();
    rtl_peer(status.bssid, 0);
    status.state = WIFI_AUTH;
    management();
}

static unsigned handle(uint8_t *f, unsigned n, uint8_t *eth, unsigned capacity)
{
    if (n < 24 || (f[1] & 0x84) || (f[22] & 15))
        return 0;
    if (f[0] == 0x80 && !(f[1] & 0x43)) {
        beacon(f, n);
        return 0;
    }
    if (status.state < WIFI_AUTH || status.state > WIFI_UP ||
        memcmp(f+10, status.bssid, 6))
        return 0;
    bool local = !memcmp(f+4, status.mac, 6);
    if (!(f[0] & 12)) {
        if (!local || (f[1] & 0x43) || memcmp(f+16, status.bssid, 6))
            return 0;
        if (f[0] == 0xc0 || f[0] == 0xa0) {
            reset(connected() ? WIFI_LOST : WIFI_REFUSED);
        } else if (status.state == WIFI_AUTH && f[0] == 0xb0 && n >= 30 &&
                   !le16(f+24) && le16(f+26) == 2) {
            if (le16(f+28)) {
                reset(WIFI_REFUSED);
                return 0;
            }
            attempts = 0;
            status.state = WIFI_ASSOC;
            management();
        } else if (status.state == WIFI_ASSOC && f[0] == 0x10 && n >= 30) {
            unsigned aid = le16(f+28) & 0x3fff;
            if (le16(f+26) || !aid || aid > 2007) {
                reset(WIFI_REFUSED);
                return 0;
            }
            rtl_peer(status.bssid, aid);
            status.state = status.security == WIFI_OPEN || keys.wep_bytes ? WIFI_UP : WIFI_KEYS;
            deadline = now() + 6000;
        }
        return 0;
    }
    if ((f[0] != 8 && f[0] != 0x88) || (f[1] & 3) != 2 ||
        (!local && !(f[4] & 1)) || status.state < WIFI_KEYS)
        return 0;
    unsigned h = f[0] == 8 ? 24 : 26;
    if (n < h+8 || (h == 26 && (f[24] & 128)))
        return 0;
    bool encrypted = f[1] & 64;
    if (encrypted) {
        unsigned pre = keys.wep_bytes ? 4 : 8;
        unsigned post = keys.wep_bytes ? 4 : keys.tkip ? 12 : 8;
        if (n < h+pre+post+8)
            return 0;
        if (keys.wep_bytes || keys.tkip) {
            if (!legacy_decrypt(&keys, f, n, h))
                return 0;
        } else if (!ccmp_decrypt(&keys, f, n, h))
            return 0;
        h += pre;
        n -= post;
    }
    if (memcmp(f+h, snap, 6))
        return 0;
    unsigned length = n-h-8;
    if (f[h+6] == 0x88 && f[h+7] == 0x8e) {
        if ((status.security != WIFI_WPA2_PSK && !keys.tkip) ||
            !local || memcmp(f+16, status.bssid, 6))
            return 0;
        uint8_t reply[123];
        unsigned bytes = key_message(&keys, status.mac, status.bssid, f+h+8, length, reply);
        if (bytes && send_data(status.bssid, 0x888e, reply, bytes, encrypted) && keys.installed)
            status.state = WIFI_UP;
        secret_clear(reply, sizeof(reply));
        secret_clear(f+h+8, length);
        return 0;
    }
    if (!connected() || !eth || (status.security != WIFI_OPEN && !encrypted) ||
        length > 1500 || length+14 > capacity)
        return 0;
    memcpy(eth, f+4, 6);
    memcpy(eth+6, f+16, 6);
    memcpy(eth+12, f+h+6, length+2);
    return length+14;
}

static size_t receive(void *eth, size_t capacity)
{
    for (unsigned i = 0; i < 16 && status.state >= WIFI_FINDING && status.state <= WIFI_UP; i++) {
        unsigned n = rtl_rx(inbound, sizeof(inbound));
        if (!n)
            break;
        unsigned length = handle(inbound, n, eth, capacity);
        if (length || (!eth && connected()))
            return length;
    }
    return 0;
}

static void poll(void)
{
    if (connected()) {
        if (now() - last_beacon > 15000)
            reset(WIFI_LOST);
        return;
    }
    if (status.state == WIFI_IDLE || status.state > WIFI_UP)
        return;
    if (status.channel)
        receive(NULL, 0);
    if ((int32_t)(now() - deadline) < 0)
        return;
    if (status.state == WIFI_FINDING) {
        while (cursor < (status.length ? 2 : 1) * ARRAY_SIZE(channels)) {
            status.channel = channels[cursor++ % ARRAY_SIZE(channels)];
            if (rtl_channel(status.channel)) {
                deadline = now() + 150;
                return;
            }
        }
        reset(!status.length ? WIFI_IDLE : mismatch ? WIFI_MISMATCH : WIFI_NOT_FOUND);
        if (mismatch)
            status.security = mismatch - 1;
    } else if (status.state == WIFI_ASSOC || status.state == WIFI_AUTH) {
        if (attempts < 3)
            management();
        else
            reset(WIFI_TIMEOUT);
    } else if (status.state == WIFI_KEYS) {
        reset(WIFI_TIMEOUT);
    }
}

const wifi_driver_t station = {
    .link = {connected, address, send, receive},
    .request = request, .poll = poll, .status = &status, .scan = scan, .result = result
};
