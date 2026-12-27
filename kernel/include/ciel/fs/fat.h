#ifndef CIEL_FAT_H
#define CIEL_FAT_H

#include <ciel/fs/storage.h>

typedef struct {
    uint64_t table, root, data, table_bytes;
    uint32_t cluster_size, last, root_entries, hint;
    unsigned width, copies, info;
} fat_t;

static inline uint16_t get16(const uint8_t *p)
{
    return p[0] | p[1] << 8;
}

static inline uint32_t get32(const uint8_t *p)
{
    return get16(p) | (uint32_t)get16(p + 2) << 16;
}

static inline void put16(uint8_t *p, unsigned v)
{
    p[0] = v;
    p[1] = v >> 8;
}

static inline void put32(uint8_t *p, uint32_t v)
{
    put16(p, v);
    put16(p + 2, v >> 16);
}

fs_result_t fat_position(const fs_node_t *node, fs_cursor_t *c, uint64_t pos,
                         uint64_t *offset, bool grow);
fs_result_t fat_allocate(mount_t *m, uint32_t previous, uint32_t *cluster);
fs_result_t fat_free(mount_t *m, uint32_t first);
fs_result_t fat_store(mount_t *m, uint64_t pos, const void *data, size_t size);
#endif
