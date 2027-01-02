/* Sector-addressable block devices. */
#ifndef CIEL_BLOCK_H
#define CIEL_BLOCK_H

#include <ciel/types.h>
#include <uapi/ciel/desktop.h>

#define BLOCK_SECTOR_SIZE 512u
#define BLOCK_DEVICE_NAME 32

typedef struct block_device block_device_t;

typedef bool (*block_read_fn)(block_device_t *device, uint64_t lba,
                             void *buffer, uint32_t sectors);
typedef bool (*block_write_fn)(block_device_t *device, uint64_t lba,
                               const void *buffer, uint32_t sectors);

struct block_device {
    char           name[BLOCK_DEVICE_NAME];
    uint64_t       sector_count;
    uint32_t       sector_size;
    bool           read_only;
    void          *private_data;
    block_read_fn  read;
    block_write_fn write;
    block_device_t *parent;
    uint64_t        start_lba;
    uint32_t        disk_signature;
    unsigned refs;
    bool removed, busy, write_error;
    bool protected_disk, partitioned;
    bool ciel_iso, ciel_installed;
    bool media_pending;
    uint32_t registration;
    struct disk_operation *operation;
    bool (*flush)(block_device_t *);
    uint8_t guid[16];
    char partition_name[64];
    uint64_t read_bytes, write_bytes;
    uint32_t read_ops, write_ops;
    block_device_t *next_disk;
};

/* Physical devices stay owned by their driver for the lifetime of the boot. */
bool block_device_register(block_device_t *device);
block_device_t *block_device_first(void);
unsigned block_generation(void);
void block_changed(void);
uint32_t block_cache_pages_kib(void);
void block_io_stats(ciel_io_stats_t *out);
typedef struct block_monitor {
    void (*poll)(void *);
    void *context;
    struct block_monitor *next;
} block_monitor_t;
void block_monitor(block_monitor_t *monitor, void (*poll)(void *), void *context);
void block_poll(uint64_t now);
bool block_read(block_device_t *device, uint64_t lba, void *buffer,
                uint32_t sectors);
bool block_write(block_device_t *device, uint64_t lba, const void *buffer,
                 uint32_t sectors);
bool block_bytes(block_device_t *device, uint64_t offset, void *buffer, size_t size);
/* Sequential reads may recycle the previous cache slot. Start with hint = 0. */
bool block_stream_bytes(block_device_t *device, uint64_t offset, void *buffer, size_t size,
                        uint32_t *hint);
bool block_store(block_device_t *device, uint64_t offset, const void *buffer, size_t size);
bool block_flush(block_device_t *device);
void block_invalidate(block_device_t *device);
void block_remove(block_device_t *device);
unsigned block_cache_expand(unsigned slots);
bool block_reclaim(void);
void block_writeback(uint32_t now, bool pressure);

#endif /* CIEL_BLOCK_H */
