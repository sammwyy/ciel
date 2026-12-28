#pragma once
#include <ciel/kernel.h>
#include <ciel/net/wifi.h>

extern volatile uint8_t *mmio;
extern const wifi_driver_t station;

static inline uint8_t r8(unsigned reg) { return mmio[reg]; }
static inline uint16_t r16(unsigned reg) { return *(volatile uint16_t *)(mmio + reg); }
static inline uint32_t r32(unsigned reg) { return *(volatile uint32_t *)(mmio + reg); }
static inline void w8(unsigned reg, uint8_t v) { mmio[reg] = v; }
static inline void w16(unsigned reg, uint16_t v) { *(volatile uint16_t *)(mmio + reg) = v; }
static inline void w32(unsigned reg, uint32_t v) { *(volatile uint32_t *)(mmio + reg) = v; }
static inline void update(unsigned reg, uint32_t mask, uint32_t value)
{
    w32(reg, (r32(reg) & ~mask) | (value & mask));
}

bool rtl_wait(unsigned reg, uint32_t mask, uint32_t value);
bool rtl_efuse(const uint8_t *raw, unsigned bytes, uint8_t map[512]);
bool rtl_firmware_valid(const uint8_t *fw, size_t size);
bool rtl_radio_init(const uint8_t *map);
bool rtl_channel(unsigned channel);
void rtl_peer(const uint8_t *bssid, unsigned aid);
bool rtl_tx(const uint8_t *data, unsigned n);
unsigned rtl_rx(uint8_t *frame, unsigned capacity);
void station_init(const uint8_t *mac);
