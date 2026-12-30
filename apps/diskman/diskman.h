#ifndef DISKMAN_H
#define DISKMAN_H

#include <ciel/api.h>
#include <ciel/disk.h>
#include <ciel/string.h>
#include <stdbool.h>

enum { CREATE = CIEL_DISK_REMOVE_INSTALL + 1, DELETE_VOLUME, DISK_CANCELLED = -1000, MOUNT_FAILED = -1001 };
/* Keep FAT16 below 65525 clusters with at most 32 KiB per cluster. */
enum { MAX_FAT16_MIB = 2047, MIN_FAT32_MIB = 33, MAX_EXT2_MIB = UINT32_MAX / 256 };
/* The managed NTFS writer encodes positive LCN deltas in four bytes. */
enum { MAX_NTFS_MIB = 1u << 23 };
enum { FORMAT_FAT16, FORMAT_FAT32, FORMAT_EXT2, FORMAT_EXT4, FORMAT_EXFAT, FORMAT_NTFS, FORMAT_COUNT };
static inline bool is_ext(unsigned type) { return type == FORMAT_EXT2 || type == FORMAT_EXT4; }
typedef struct {
    unsigned mib, type;
    bool quick, skip_mount, gpt;
} format_t;

typedef struct {
    ciel_disk_info_t info;
    unsigned free_mib, signature, gap_start;
    bool managed, blank, gpt;
} disk_t;

int disk_list(unsigned index, disk_t *disk, bool authorized);
static inline void put16(uint8_t *p, unsigned v) { p[0] = v; p[1] = v >> 8; }
static inline void put32(uint8_t *p, uint32_t v) { put16(p, v); put16(p + 2, v >> 16); }

static inline bool transfer(const ciel_disk_info_t *d, uint64_t lba, void *buf, unsigned n, bool write)
{
    ciel_disk_io_t io = {.device = d->device, .lba = lba, .sectors = n, .buffer = buf};
    return !ciel_ioctl(0, write ? CIEL_IOCTL_DISK_WRITE : CIEL_IOCTL_DISK_READ, (uintptr_t)&io);
}

void volume_uuid(uint8_t *id, const ciel_disk_info_t *disk, uint64_t at, unsigned blocks);
bool format_fat(const ciel_disk_info_t *disk, uint32_t at, unsigned sectors,
                uint32_t serial, const char *name, bool fat32, uint8_t buf[4096], const uint8_t *uuid);
bool format_exfat(const ciel_disk_info_t *disk, uint64_t at, uint64_t count, uint32_t serial,
                  const char *label, uint8_t block[4096], const uint8_t *uuid);
bool format_ntfs(const ciel_disk_info_t *disk, uint64_t at, uint64_t count, uint32_t serial,
                 const char *label, uint8_t block[4096]);
typedef bool (*disk_progress_t)(unsigned done, unsigned total, bool formatting);
bool format_ext(const ciel_disk_info_t *disk, uint64_t at, unsigned mib,
                const char *label, uint8_t block[4096], bool extents, disk_progress_t progress);
int disk_operate(const disk_t *disk, unsigned action, const char *name, format_t format,
                 disk_progress_t progress);
const char *disk_state(const disk_t *disk);
int disk_cli(int argc, char **argv);
int disk_authorize(void);

#endif
