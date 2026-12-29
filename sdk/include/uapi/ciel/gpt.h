#ifndef CIEL_GPT_H
#define CIEL_GPT_H

#include <stdint.h>

/* Little-endian GPT with 128 standard entries and 512-byte sectors. */
typedef struct {
    uint8_t type[16], guid[16];
    uint64_t first, last, flags;
    uint16_t label[36];
} gpt_entry_t;

typedef struct {
    char magic[8];
    uint32_t version, size, crc, reserved;
    uint64_t self, backup, first, last;
    uint8_t guid[16];
    uint64_t table;
    uint32_t count, stride, table_crc;
    uint8_t padding[420];
} gpt_header_t;

_Static_assert(sizeof(gpt_header_t) == 512 && sizeof(gpt_entry_t) == 128, "GPT on-disk layout");

static const uint8_t basic_data[16] = {
    0xa2, 0xa0, 0xd0, 0xeb, 0xe5, 0xb9, 0x33, 0x44, 0x87, 0xc0, 0x68, 0xb6, 0xb7, 0x26, 0x99, 0xc7
};

static const uint8_t linux_data[16] = {
    0xaf, 0x3d, 0xc6, 0x0f, 0x83, 0x84, 0x72, 0x47, 0x8e, 0x79, 0x3d, 0x69, 0xd8, 0x47, 0x7d, 0xe4
};

#endif
