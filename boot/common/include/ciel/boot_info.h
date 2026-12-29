/* Boot contract shared by the kernel and platform-specific loaders. */
#ifndef CIEL_BOOT_INFO_H
#define CIEL_BOOT_INFO_H

#define CIEL_BOOT_VERSION 7

#ifndef __ASSEMBLER__
#include <ciel/kernel.h>
#include <ciel/types.h>

#define CIEL_BOOT_MAGIC 0x4349454cu
#define BOOT_DISPLAY_MODES 128u
#define BOOT_MEMORY_USABLE 1u
#define BOOT_MEMORY_ENTRIES 128u
#define BOOT_PNP_BASE 0x20000u
#define BOOT_PNP_LIMIT 0x8000u

typedef struct PACKED {
    uint64_t base;
    uint64_t length;
    uint32_t type;
    uint32_t reserved;
} boot_memory_entry_t;

typedef struct PACKED {
    uint64_t address; /* zero if the loader left the display in text mode */
    uint32_t width, height, pitch;
    uint8_t bpp, red_shift, green_shift, blue_shift;
} boot_framebuffer_t;

typedef struct PACKED {
    uint16_t version, code32, code16, data;
    uint32_t offset;
    uint16_t length32, length16, data_length;
} boot_apm_t;

typedef struct PACKED {
    uint32_t size;
    uint32_t version;
    uint32_t memory_count;
    uint32_t initrd_start;
    uint32_t initrd_end;
    uint32_t rsdp_address;
    char command_line[128];
    boot_memory_entry_t memory[BOOT_MEMORY_ENTRIES];
    uint32_t bios_drive;
    uint8_t driver_index_hash[32];
    boot_framebuffer_t framebuffer;
    uint16_t preferred_width, preferred_height; /* monitor, zero if unknown */
    uint16_t suggested_width, suggested_height; /* ranked mode for native drivers */
    uint32_t mode_count;
    struct { uint16_t width, height, bpp; } modes[BOOT_DISPLAY_MODES];
    boot_apm_t apm;
    uint16_t pnp_bytes; /* current system nodes at BOOT_PNP_BASE, ffff if incomplete */
} boot_info_t;

_Static_assert(sizeof(boot_memory_entry_t) == 24, "boot memory entry size");
_Static_assert(__builtin_offsetof(boot_info_t, memory) == 152,
               "boot memory map offset");
_Static_assert(__builtin_offsetof(boot_info_t, bios_drive) == 3224, "drive offset");
_Static_assert(__builtin_offsetof(boot_info_t, driver_index_hash) == 3228, "index digest offset");
_Static_assert(__builtin_offsetof(boot_info_t, framebuffer) == 3260, "framebuffer offset");
_Static_assert(__builtin_offsetof(boot_info_t, preferred_width) == 3284, "monitor offset");
_Static_assert(__builtin_offsetof(boot_info_t, modes) == 3296, "display modes offset");
_Static_assert(__builtin_offsetof(boot_info_t, apm) == 4064, "APM offset");
_Static_assert(__builtin_offsetof(boot_info_t, pnp_bytes) == 4082, "PnP offset");
_Static_assert(sizeof(boot_info_t) == 4084,
               "boot information size");
#endif

#endif /* CIEL_BOOT_INFO_H */
