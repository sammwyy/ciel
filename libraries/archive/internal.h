#pragma once
#include <ciel/apps.h>
#include <archive.h>
#include <deflate.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

typedef struct {
    ciel_archive_sink_t sink;
    int fd;
    unsigned entries, budget;
    uint32_t offset, remaining;
    char name[CIEL_PATH_MAX];
    union {
        struct {
            uint8_t header[512];
            unsigned used, left, padding, zeros;
        } tar;
        struct {
            uint32_t size, crc;
            /* Directory search and local-name comparison never overlap. */
            uint8_t scratch[CIEL_PATH_MAX];
        } zip;
    };
} reader_t;

int archive_start(reader_t *r);
int archive_exact(int fd, uint32_t at, void *dst, unsigned n);
int archive_write_exact(int fd, uint32_t at, const void *src, unsigned n);
int archive_valid_path(char *name, unsigned n, int dir);
int archive_transfer(reader_t *r, int (*push)(void *, const void *, unsigned),
                     int compression, unsigned limit);
int archive_entry(reader_t *r, unsigned n, unsigned size, int dir);
