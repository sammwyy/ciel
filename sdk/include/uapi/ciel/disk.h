#ifndef CIEL_DISK_H
#define CIEL_DISK_H

#include <stdint.h>

enum {
    CIEL_DISK_MOUNT = 1, CIEL_DISK_UNMOUNT, CIEL_DISK_WRITE, CIEL_DISK_READONLY,
    CIEL_DISK_REMEMBER, CIEL_DISK_FORGET
};

enum {
    CIEL_DISK_PROTECTED = 1, CIEL_DISK_PARTITIONED = 2, CIEL_DISK_WRITABLE = 4,
    CIEL_DISK_CAN_WRITE = 8, CIEL_DISK_IDLE = 16, CIEL_DISK_SAVED = 32,
    CIEL_DISK_RECOVERY = 128
};

/* LIST: set index, returns 1 for a row, 0 at end. Do not use device names
 * as handles. Pass the unchanged row back for mount operations. */
typedef struct {
    uint64_t start, sectors, disk_sectors;
    uint32_t index, device, sector_size, flags;
    char name[32], filesystem[12], mount[64], identity[40];
} ciel_disk_info_t;

typedef struct {
    ciel_disk_info_t target;
    uint32_t action;
    char name[32];
} ciel_disk_request_t;

/* Device numbers belong to one registration, not to a reusable drive
 * slot. Transfers cover at most 4096 bytes. Writing LBA 0 is a barrier. */
typedef struct {
    uint64_t lba;
    uint32_t device, sectors;
    void *buffer;
} ciel_disk_io_t;

#endif
