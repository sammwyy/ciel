/* Exercise the station through actual TX/RX buffer descriptors in RAM.
 * The fake AP uses deterministic vectors from Python hmac, cryptography
 * aes_key_wrap and AESCCM, never the driver's own encryption routines. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "pci.c"
#include "security.h"

static const uint8_t ap[] = {2,0,0,0,0,1}, sta[] = {2,0,0,0,0,2};
static unsigned ticks, tune;
static uint8_t delivered[1600];
static bool entropy;

uint64_t timer_ticks(void) { return ticks; }
int kernel_random(void *p, size_t n)
{
    for (unsigned i = 0; i < n; i++)
        ((uint8_t *)p)[i] = 64+i;
    return entropy ? (int)n : -1;
}
bool rtl_channel(unsigned channel) { tune = channel; return true; }
void rtl_peer(const uint8_t *bssid, unsigned aid) { }

/* No actual hardware probe or port access in this executable. */
static char diagnostic[128];
static fs_node_t *firmware;
void klog(const char *fmt, ...)
{
    va_list args;
    va_start(args, fmt);
    vsnprintf(diagnostic, sizeof(diagnostic), fmt, args);
    va_end(args);
}
bool driver_register(kernel_driver_t *d) { abort(); }
bool driver_unregister(kernel_driver_t *d) { abort(); }
bool ethernet_available(void) { return false; }
bool wifi_attach(const wifi_driver_t *d) { abort(); }
bool rtl_radio_init(const uint8_t *map) { abort(); }
void *kmalloc(size_t n) { abort(); }
void kfree(void *p) { abort(); }
fs_node_t *fs_root(void) { return NULL; }
fs_result_t fs_resolve(fs_node_t *dir, const char *path, fs_node_t **out)
{
    assert(!strcmp(path, "/system/firmware/rtw8821c_fw.bin"));
    *out = firmware;
    return firmware ? FS_OK : FS_ERR_NOENT;
}
bool fs_read_at(const fs_node_t *file, uint64_t off, void *dst, size_t n) { abort(); }
bool dma_alloc(dma_buffer_t *d, size_t n) { abort(); }
void dma_free(dma_buffer_t *d) { abort(); }
volatile void *pci_mmio(const pci_device_t *d, unsigned bar, size_t n) { abort(); }
bool pci_enable_bus_master(const pci_device_t *d) { abort(); }
uint16_t pci_config_read16(uint8_t b, uint8_t s, uint8_t f, uint8_t off) { abort(); }
void pci_config_write16(uint8_t b, uint8_t s, uint8_t f, uint8_t off, uint16_t v) { abort(); }

static void board(void)
{
    kernel_device_t device = {0};
    assert(!probe(&device) && strstr(diagnostic, "firmware unavailable"));
    firmware = &(fs_node_t){.type = FS_FILE, .size = FW_BYTES - 1};
    assert(!probe(&device) && strstr(diagnostic, "139472-byte firmware"));
    firmware = NULL;
    uint8_t map[512], raw[] = {0x0e,0x29,0x81,0x4f,0x38,2,0,0,0,0,2,255};
    assert(rtl_efuse(raw, sizeof(raw), map) && !memcmp(map+0xd0, sta, 6));
    for (unsigned n = 0; n < sizeof(raw)-1; n++)
        assert(!rtl_efuse(raw, n, map));
    raw[4] = 0xf8;
    assert(!rtl_efuse(raw, sizeof(raw), map));
    uint8_t *fw = malloc(FW_BYTES);
    FILE *fp = fopen("third_party/rtl8821ce/rtw8821c_fw.bin", "rb");
    assert(fp && fread(fw, 1, FW_BYTES, fp) == FW_BYTES && fgetc(fp) == EOF);
    fclose(fp);
    assert(rtl_firmware_valid(fw, FW_BYTES));
    assert(!rtl_firmware_valid(fw, FW_BYTES-1));
    fw[100] ^= 1;
    assert(!rtl_firmware_valid(fw, FW_BYTES));
    free(fw);
}

static void hex(uint8_t *dst, const char *s)
{
    while (*s) {
        unsigned v;
        assert(sscanf(s, "%2x", &v) == 1);
        *dst++ = v;
        s += 2;
    }
}

static uint8_t *sent(unsigned q)
{
    unsigned slot = (tail[q]+TX-1) % TX;
    tx_t *bd = &rings->tx[q][slot];
    assert(bd->header.length == DESC && bd->payload.length >= 24);
    w16((q ? MGMT_IDX : TX_IDX) + 2, tail[q]);
    return (uint8_t *)tx[q].virt + TX_SIZE*slot + DESC;
}

static unsigned inject(uint8_t type, uint8_t flags, const void *body, unsigned n, bool group)
{
    unsigned i = head;
    uint32_t *d = rx[i].virt;
    memset(d, 0, 4096);
    d[0] = (24+n) | (2 << 16) | (1 << 24);
    uint8_t *p = (uint8_t *)d + 41;
    p[0] = type;
    p[1] = flags;
    if (group)
        memset(p+4, 255, 6);
    else
        memcpy(p+4, sta, 6);
    memcpy(p+10, ap, 6);
    memcpy(p+16, ap, 6);
    memcpy(p+24, body, n);
    rings->rx[i].flags = rx_tag;
    w16(RX_IDX + 2, (i+1)%RX);
    if (station.link.available())
        return station.link.receive(delivered, sizeof(delivered));
    station.poll();
    return 0;
}

static void join(unsigned security, bool protected)
{
    ciel_wifi_join_t j = {.ssid = "Lab", .length = 3, .security = security};
    j.wep_bytes = security == WIFI_WEP ? 5 : 0;
    for (unsigned i = 0; i < 32; i++)
        j.pmk[i] = i;
    station.request(&j);
    station.poll();
    assert(tune == 1);
    uint8_t b[44] = {[10]=1, [13]=3,'L','a','b',3,1,1};
    unsigned length = 20;
    if (protected) {
        b[10] |= 16;
        if (security == WIFI_WPA) {
            memcpy(b+20, station_wpa, 24);
            length += 24;
        } else if (security != WIFI_WEP) {
            memcpy(b+20, station_rsn, 22);
            length += 22;
        }
    }
    inject(0x80, 0, b, length, true);
}

static void associate(unsigned state)
{
    assert(station.status->state == WIFI_AUTH && sent(1)[0] == 0xb0);
    inject(0xb0, 0, "\0\0\2\0\0\0", 6, false);
    assert(station.status->state == WIFI_ASSOC && sent(1)[0] == 0);
    inject(0x10, 0, "\1\0\0\0\1\xc0", 6, false);
    assert(station.status->state == state);
}

static void exchange(void)
{
    uint8_t msg[8+155] = {170,170,3,0,0,0,0x88,0x8e};
    uint8_t *m = msg+8, mic[16];
    hex(m, "0203005f02008a0010");
    m[16] = 1;
    for (unsigned i = 0; i < 32; i++)
        m[17+i] = 32+i;
    inject(8, 2, msg, 107, false);
    hex(mic, "216cb94562c193fc94041500a8efb1f2");
    assert(!memcmp(sent(0)+32+81, mic, 16));
    hex(m, "020300970213ca0010");
    m[16] = 2;
    m[98] = 56;
    hex(m+99, "cba561298be425d75fe05f892faa973cb196c88d64deaa1f5dd1585a40137505"
              "ff907fb35decdc6bd53caeda88f1f6fc29213c850eda38ed");
    inject(8, 2, msg, sizeof(msg), false);
    assert(!station.link.available());
    hex(m+81, "c338e6e46d14d0c13c20277a6c575ec7");
    inject(8, 2, msg, sizeof(msg), false);
    hex(mic, "add21559b80b4a94dfe0feeb3fac436b");
    assert(station.link.available() && !memcmp(sent(0)+32+81, mic, 16));
    uint8_t frame[17], expected[19];
    hex(frame, "0200000000010200000000020800112233");
    assert(station.link.send(frame, sizeof(frame)));
    hex(expected, "b7eae3ecbd22da9584b113328d160d928d891f");
    assert(!memcmp(sent(0)+32, expected, 19));
    uint8_t data[27] = {1,0,0,32};
    hex(data+8, "9bf982066ff89d2a33b3fa048a0dd616015579");
    data[26] ^= 1;
    assert(!inject(8, 0x42, data, 27, false));
    data[26] ^= 1;
    assert(inject(8, 0x42, data, 27, false) == 17);
    assert(!memcmp(delivered, sta, 6) && !memcmp(delivered+6, ap, 6));
    assert(!memcmp(delivered+12, frame+12, 5));
    inject(8, 2, msg, sizeof(msg), false);
    assert(!inject(8, 0x42, data, 27, false));
    assert(station.link.send(frame, sizeof(frame)) && sent(0)[24] == 2);
    data[3] = 96;
    hex(data+8, "7e8f16eab55685d97b57d1ed1ab5746521520e");
    assert(inject(8, 0x42, data, 27, true) == 17);
    assert(!inject(8, 2, "\xaa\xaa\3\0\0\0\10\0", 8, false));
}

static void legacy(void)
{
    uint8_t data[136], expected[16];
    wifi_keys_t k = {.pairwise=true, .wep_bytes=5};
    hex(k.pmk, "0102030405");
    memset(data, 0, sizeof(data));
    hex(data+28, "aaaa030000000800112233");
    assert(legacy_encrypt(&k, data, 11));
    hex(expected, "ab3d03b11b4cf2d248e95524245703");
    assert(!memcmp(data+28, expected, 15));
    assert(legacy_decrypt(&k, data, 43, 24));
    memcpy(data+28, expected, 15);
    data[41] ^= 1;
    assert(!legacy_decrypt(&k, data, 43, 24));

    /* IEEE 802.11i TKIP test MPDU 1. */
    k = (wifi_keys_t){.tkip=true, .pairwise=true};
    hex(k.ptk+32, "123456789012345678901234567890123456789012345678");
    hex(data, "08422c00020304050608020304050607020304050607d0020020012000000000"
              "c00e14fce7cfabc77547e666e57c0dac704a1e358a88c11c8e2e282e3801027a"
              "4656055ee93e9c254702e9735805ddb5769ba73f1ebb56e844ef912285d3dd6e"
              "541e823873558adba079068abd7f7f50959675acc4b4de9aa99c05f289a7c52f"
              "ee5bfc14f6f8e5f8");
    assert(legacy_decrypt(&k, data, sizeof(data), 24));
    assert(!memcmp(data+32, "\xaa\xaa\3\0\0\0\10\0\x45", 9));
    assert(!legacy_decrypt(&k, data, sizeof(data), 24));

    join(WIFI_WEP, true);
    associate(WIFI_UP);
    station.request(NULL);
    join(WIFI_WPA, true);
    associate(WIFI_KEYS);
    uint8_t msg[8+131] = {170,170,3,0,0,0,0x88,0x8e}, *m = msg+8;
    hex(m, "0103005ffe00890020");
    m[16] = 1;
    for (unsigned i = 0; i < 32; i++)
        m[17+i] = 32+i;
    inject(8, 2, msg, 107, false);
    hex(expected, "f758c9ca5b12ad48ff35331fb5ddacb9");
    assert(!memcmp(sent(0)+32+81, expected, 16));
    hex(m, "01030077fe01c90020");
    m[16] = 2;
    m[98] = 24;
    memcpy(m+99, station_wpa, 24);
    hex(m+81, "5347bbf2475624335285d5f122311251");
    inject(8, 2, msg, 131, false);
    hex(expected, "b6a10f18f9ebee4a6e09069da86ef317");
    assert(!memcmp(sent(0)+32+81, expected, 16) && !station.link.available());
    hex(m, "0103007ffe03910020");
    m[16] = 3;
    memset(m+17, 0, 32);
    for (unsigned i = 0; i < 16; i++)
        m[49+i] = i;
    m[98] = 32;
    hex(m+99, "0c89d3355303b3d892851abeef2370acd9ee8c3829edccc79e46244c8921d82f");
    hex(m+81, "c1760e72f44d39818762a4567de031e6");
    inject(8, 2, msg, sizeof(msg), false);
    hex(expected, "826920f35f5b43dea5317286483ec26b");
    assert(!memcmp(sent(0)+32+81, expected, 16) && station.link.available());
}

int main(void)
{
    static uint32_t regs[16384], buffers[RX][1024], txbuf[2][TX*TX_SIZE/4];
    static descriptors_t bd;
    board();
    mmio = (uint8_t *)regs;
    rings = &bd;
    for (unsigned i = 0; i < RX; i++)
        rx[i].virt = buffers[i];
    for (unsigned i = 0; i < 2; i++)
        tx[i].virt = txbuf[i];
    setup_dma();
    station_init(sta);
    station.scan();
    station.poll();
    uint8_t b[42] = {[10]=1, [13]=3,'L','a','b',3,1,1};
    inject(0x80, 0, b, 20, true);
    inject(0x80, 0, b, 20, true);
    b[10] |= 16;
    memcpy(b+20, station_rsn, 22);
    inject(0x80, 0, b, sizeof(b), true);
    assert(station.result(0) && station.result(0)->security == WIFI_OPEN);
    assert(station.result(1) && station.result(1)->security == WIFI_WPA2_PSK);
    assert(!station.result(2) && station.result(1)->channel == 1);
    assert(!memcmp(station.result(1)->ssid, "Lab", 3));
    for (int i = 0; i < 15; i++) {
        ticks += 151;
        station.poll();
    }
    assert(station.status->state == WIFI_IDLE && !tail[1]);
    station.scan();
    assert(!station.result(0));
    join(WIFI_WPA2_PSK, false);
    for (int i = 0; i < 30; i++) {
        ticks += 151;
        station.poll();
    }
    assert(station.status->state == WIFI_MISMATCH && !tail[1]);
    join(WIFI_OPEN, false);
    associate(WIFI_UP);
    assert(inject(8, 2, "\xaa\xaa\3\0\0\0\10\0", 8, false) == 14);
    station.request(NULL);
    assert(!station.link.available());
    join(WIFI_WPA2_PSK, true);
    assert(station.status->state == WIFI_NO_ENTROPY);
    entropy = true;
    join(WIFI_WPA2_PSK, true);
    associate(WIFI_KEYS);
    exchange();
    ticks += 16000;
    station.poll();
    assert(station.status->state == WIFI_LOST);
    legacy();
    puts("RTL8821CE firmware, eFuse, simulated DMA, association, WPA2/CCMP, WPA/TKIP and WEP: OK");
}
