/* Boot contract shared by the kernel and platform-specific loaders. */
#ifndef CIEL_BOOT_INFO_H
#define CIEL_BOOT_INFO_H

#include <ciel/kernel.h>
#include <ciel/types.h>

#define CIEL_BOOT_MAGIC 0x4349454cu
#define CIEL_BOOT_VERSION 2u
#define BOOT_MEMORY_USABLE 1u
#define BOOT_MEMORY_ENTRIES 128u

typedef struct PACKED {
    uint64_t base;
    uint64_t length;
    uint32_t type;
    uint32_t reserved;
} boot_memory_entry_t;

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
} boot_info_t;

_Static_assert(sizeof(boot_memory_entry_t) == 24, "boot memory entry size");
_Static_assert(__builtin_offsetof(boot_info_t, memory) == 152,
               "boot memory map offset");
_Static_assert(__builtin_offsetof(boot_info_t, bios_drive) == 3224, "drive offset");
_Static_assert(__builtin_offsetof(boot_info_t, driver_index_hash) == 3228, "index digest offset");
_Static_assert(sizeof(boot_info_t) == 3260,
               "boot information size");

#endif /* CIEL_BOOT_INFO_H */
