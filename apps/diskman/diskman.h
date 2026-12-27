#ifndef DISKMAN_H
#define DISKMAN_H

#include <ciel/api.h>
#include <ciel/disk.h>
#include <ciel/string.h>
#include <stdbool.h>

enum { CREATE = CIEL_DISK_FORGET + 1, DELETE_VOLUME, DISK_CANCELLED = -1000 };
/* Keep FAT16 below 65525 clusters with at most 32 KiB per cluster. */
enum { MAX_FAT16_MIB = 2047 };

typedef struct {
    ciel_disk_info_t info;
    unsigned free_mib, signature, gap_start;
    bool managed, blank;
} disk_t;

int disk_list(unsigned index, disk_t *disk, bool authorized);
typedef bool (*disk_progress_t)(unsigned checked_mib, unsigned total_mib);
int disk_operate(const disk_t *disk, unsigned action, const char *name, unsigned mib,
                 disk_progress_t progress);
const char *disk_state(const disk_t *disk);
int disk_cli(int argc, char **argv);
int disk_authorize(void);

#endif
