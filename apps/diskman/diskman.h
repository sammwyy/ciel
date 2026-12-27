#ifndef DISKMAN_H
#define DISKMAN_H

#include <ciel/api.h>
#include <ciel/disk.h>
#include <ciel/string.h>
#include <stdbool.h>

enum { CREATE = CIEL_DISK_FORGET + 1, DELETE_VOLUME };

typedef struct {
    ciel_disk_info_t info;
    unsigned free_mib, signature, gap_start;
    bool managed, blank;
} disk_t;

int disk_list(unsigned index, disk_t *disk, bool authorized);
int disk_operate(const disk_t *disk, unsigned action, const char *name, unsigned mib);
const char *disk_state(const disk_t *disk);
int disk_cli(int argc, char **argv);
int disk_authorize(void);

#endif
