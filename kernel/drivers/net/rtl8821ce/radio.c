/* RTL8821C, single-stream 20 MHz. Register programming adapted from
 * Realtek rtw88 (BSD-3-Clause, Copyright 2018-2019 Realtek Corporation). */
#include <arch/io.h>
#include <ciel/lib/string.h>
#include "rtl.h"

struct reg_pair { uint32_t reg, value; };
#include <rtl8821ce/tables.h>

enum table_type { MAC, BB, RF };
static uint8_t rfe, pkg, cut, cck[4], ofdm[2];
static bool btg;

static void delay(unsigned us)
{
    while (us--)
        io_wait();
}

static uint32_t radio_read(unsigned reg)
{
    return r32(0x2800 + 4 * reg) & 0xfffff;
}

static void radio_write(unsigned reg, uint32_t v)
{
    w32(0xc90, ((reg & 255) << 20) | (v & 0xfffff));
    delay(14);
}

static void load(const struct reg_pair *table, unsigned count, enum table_type type)
{
    bool match = true, taken = false;
    for (unsigned i = 0; i < count; i++) {
        uint32_t r = table[i].reg, v = table[i].value;
        /* Tables use IF / ELSEIF pairs, a negative marker, ELSE and ENDIF. */
        if (r & 0x80000000) {
            unsigned branch = (r >> 28) & 3;
            if (branch == 3) {
                taken = false;
                match = true;
            } else if (branch == 2) {
                match = !taken;
            } else {
                unsigned c = (r >> 24) & 15, p = (r >> 12) & 15;
                match = !taken && (!c || c == cut) && (!p || p == pkg) &&
                        ((r >> 8) & 15) <= 1 && (r & 255) == rfe;
                taken |= match;
            }
        } else if (match && !(r & 0x40000000)) {
            if (type == MAC)
                w8(r, v);
            else if (type == RF && (r == 0xffe || r == 0xfe))
                delay(r == 0xffe ? 50000 : 100);
            else if (type == RF)
                radio_write(r, v);
            else
                w32(r, v);
        }
    }
}

static bool init_fifo(void)
{
    /* 512 TX pages, 52 reserved for firmware, commands and driver data. */
    w16(0x10c, 0xc5a0);
    w8(0x100, 0);
    w8(0x100, 0xff);
    w32(0x1330, 1u << 31);
    w16(0x230, 16);
    w16(0x234, 16);
    w16(0x238, 16);
    w16(0x23c, 14);
    w16(0x240, 460 - 63);
    w32(0x22c, r32(0x22c) | (1u << 31));
    w16(0x204, 460);
    w8(0x422, r8(0x422) | 16);
    w16(0x424, 460);
    w16(0x206, 460);
    w16(0x456, 460);
    w32(0x11c, 16384 - 257);
    w8(0x208, r8(0x208) | 1);
    if (!rtl_wait(0x208, 1, 0))
        return false;
    w8(0x103, 0);
    update(0x244, 0x3ffff, 500 * 128);
    update(0x24c, 0x3ffff, 500 * 128);
    update(0x248, 0x3ffff, 508 * 128);
    w8(0x254, (r8(0x254) & ~7) | 5);
    w8(0x20d, r8(0x20d) | 128);
    return true;
}

void rtl_peer(const uint8_t *bssid, unsigned aid)
{
    w8(0x102, (r8(0x102) & ~3) | (bssid ? 2 : 0));
    for (unsigned i = 0; i < 6; i++)
        w8(0x618 + i, bssid ? bssid[i] : 0);
    w16(0x6a8, 0xf800 | (aid & 0x7ff));
    update(0x608, 0xc0, bssid ? 0xc0 : 0);
    w8(0x550, (r8(0x550) & ~0x18) | (aid ? 8 : 0x10));
}

bool rtl_radio_init(const uint8_t *map)
{
    rfe = map[0xca] & 31;
    if (rfe != 0 && rfe != 2 && rfe != 4 && rfe != 6)
        return false;
    btg = rfe == 2 || rfe == 4;
    cut = (r32(0xf0) >> 12) & 15;
    if (!cut)
        cut = 15;
    pkg = map[0xca] & 32 ? 1 : 15;
    memcpy(cck, map + 0x10 + (btg ? 42 : 0), sizeof(cck));
    memcpy(ofdm, map + 0x10 + 18, sizeof(ofdm));
    if (!init_fifo())
        return false;
    w8(2, r8(2) | 0x43);
    w8(2, r8(2) & ~3);
    w8(2, r8(2) | 3);
    w8(0x1f, 7);
    delay(12);
    w8(0xef, 7);
    delay(12);
    update(0x808, 0x30000000, 0);
    load(mac_table, ARRAY_SIZE(mac_table), MAC);
    load(bb_table, ARRAY_SIZE(bb_table), BB);
    load(agc_table, ARRAY_SIZE(agc_table), BB);
    if (btg)
        load(agc_btg_type2_table, ARRAY_SIZE(agc_btg_type2_table), BB);
    load(rf_a_table, ARRAY_SIZE(rf_a_table), RF);
    unsigned xtal = map[0xb9] == 255 ? 32 : map[0xb9] & 63;
    update(0x24, 0x7e000000, xtal << 25);
    update(0x28, 0x7e, xtal << 1);
    update(0xa2c, 0x440000, 0);
    update(0x808, 0x30000000, 0x30000000);
    w8(0x51b, 9);
    w8(0x512, 0x19);
    w32(0x514, 0x10100e0a);
    w32(0x6a0, 0x0fffffff);
    w16(0x6a4, 0xffff);
    /* Software crypto: keep protected payloads intact, strip FCS. */
    w32(0x608, 0x0400240e);
    w8(0x60f, 0);
    w8(0x60c, 6);
    w16(0x680, 0);
    w8(0x101, r8(0x101) & ~2);
    w8(0x606, 0x30);
    w8(0x605, 0x30);
    w8(0x639, 0x40);
    w8(0x66c, r8(0x66c) | 2);
    w32(0x7d8, 0xb0810041);
    w8(0x7d4, 0x98);
    w32(0x620, UINT32_MAX);
    w32(0x624, UINT32_MAX);
    for (unsigned i = 0; i < 6; i++)
        w8(0x610 + i, map[0xd0 + i]);
    rtl_peer(NULL, 0);
    w16(0x522, 0);
    return rtl_channel(1);
}

bool rtl_channel(unsigned ch)
{
    bool high = ch >= 36;
    if (!ch || (ch > 11 && (!high || ch > 48 || (ch & 3))))
        return false;
    uint32_t rf = radio_read(0x18);
    if (rf == 0xfffff)
        return false;
    update(0x808, 1 << 28, high ? 0 : 1 << 28);
    w8(0x454, (r8(0x454) & 127) | (high ? 128 : 0));
    update(0xa80, 1 << 18, high ? 1 << 18 : 0);
    update(0x814, 0xfc00, 15 << 10);
    update(0xc1c, 0xf00, high ? 0x100 : 0);
    update(0x860, 0x1ffe0000, (high ? 0x494 : 0x96a) << 17);
    w32(0x8ac, (r32(0x8ac) & 0xffcffc00) | 0x10010000);
    update(0x8c4, 1 << 30, 1 << 30);
    w8(0x483, 0);
    update(0x668, 0x180, 0);
    update(0x24, 0x300000, 0);
    w8(0x55c, 80);
    w8(0x638, 80);
    update(0x1080, 1 << 16, 1 << 16);
    update(0, 1 << 26, 1 << 26);
    update(0xcb8, 0xf50000, high ? 0xd00000 : btg ? 0x010000 : 0x700000);
    if (!high) {
        update(0xa84, 0xff0000, btg ? 0xe0000 : 0x120000);
        w16(0xa80, btg ? 0xfc84 : 0x7532);
        radio_write(0x64, radio_read(0x64) | 15);
    }
    radio_write(0xdf, (radio_read(0xdf) & ~64) | (high ? 0 : 64));
    radio_write(0x18, (rf & ~0x70fff) | (high ? 0x10100 : 0) | 0xc00 | ch);
    uint32_t xtal = radio_read(0xb8);
    radio_write(0xb8, xtal & ~0x80000);
    radio_write(0xb8, xtal | 0x80000);
    update(0x948, 0x30000000, 0x20000000);
    update(0x94c, 0x30000000, 0x20000000);
    update(0xc20, 0x80000000, 0x80000000);
    update(0x8f0, 0x80000000, 0);
    /* Use a conservative index below the board's factory base. */
    unsigned base = high ? ofdm[ch >= 44] : cck[ch / 3];
    unsigned power = base > 12 && base <= 63 ? MIN(20u, base - 12) : 0;
    for (unsigned i = 0; i < 12; i += 4)
        w32(0x1d00 + i, 0x01010101 * power);
    w16(0x440, high ? 0x150 : 0x15f);
    return (radio_read(0x18) & 255) == ch;
}
