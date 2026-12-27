#ifndef DISKMAN_H
#define DISKMAN_H

#include <ciel/api.h>
#include <ciel/disk.h>
#include <ciel/string.h>
#include <stdbool.h>

enum { CREATE = CIEL_DISK_FORGET + 1, DELETE_VOLUME, DISK_CANCELLED = -1000, MOUNT_FAILED = -1001 };
/* Keep FAT16 below 65525 clusters with at most 32 KiB per cluster. */
enum { MAX_FAT16_MIB = 2047, MIN_FAT32_MIB = 33, MAX_EXT2_MIB = 16384 };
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
bool format_exfat(const ciel_disk_info_t *disk, unsigned at, unsigned count, uint32_t serial,
                  const char *label, uint8_t block[4096]);
bool format_ntfs(const ciel_disk_info_t *disk, unsigned at, unsigned count, uint32_t serial,
                 const char *label, uint8_t block[4096]);
bool format_ext(const ciel_disk_info_t *disk, unsigned at, unsigned mib,
                const char *label, uint8_t block[4096], bool extents);
typedef bool (*disk_progress_t)(unsigned checked_mib, unsigned total_mib);
int disk_operate(const disk_t *disk, unsigned action, const char *name, format_t format,
                 disk_progress_t progress);
const char *disk_state(const disk_t *disk);
int disk_cli(int argc, char **argv);
int disk_authorize(void);

#endif
