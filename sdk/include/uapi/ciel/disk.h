#ifndef CIEL_DISK_H
#define CIEL_DISK_H

#include <stdint.h>

enum {
    CIEL_DISK_MOUNT = 1, CIEL_DISK_UNMOUNT, CIEL_DISK_WRITE, CIEL_DISK_READONLY,
    CIEL_DISK_REMEMBER, CIEL_DISK_FORGET,
    CIEL_DISK_REMOVE_INSTALL /* offline Ciel only; name must match the whole disk */
};

enum {
    CIEL_DISK_PROTECTED = 1, CIEL_DISK_PARTITIONED = 2, CIEL_DISK_WRITABLE = 4,
    CIEL_DISK_CAN_WRITE = 8, CIEL_DISK_IDLE = 16, CIEL_DISK_SAVED = 32,
    CIEL_DISK_INSTALLED = 64, CIEL_DISK_RECOVERY = 128, CIEL_DISK_LOCKED = 256,
    CIEL_DISK_INSTALLABLE = 512 /* whole disk; mounted volumes are checked after confirmation */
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

/* Boot geometry uses 512-byte sectors. Progress uses 2048-byte ISO blocks. */
enum { CIEL_IMAGE_PLAN, CIEL_IMAGE_BEGIN, CIEL_IMAGE_VERIFY, CIEL_IMAGE_COPY, CIEL_IMAGE_COMMIT };
enum { CIEL_ROOT_EXT2, CIEL_ROOT_EXT4, CIEL_ROOT_FAT16, CIEL_ROOT_FAT32, CIEL_ROOT_EXFAT,
       CIEL_ROOT_NTFS, CIEL_ROOT_COUNT };
typedef struct {
    uint32_t action, device, boot_start, root_start, root_mib, done, blocks, gpt, filesystem, uefi;
    char source[33], current[33];
} ciel_image_t;

#endif
