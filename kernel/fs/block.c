#include <ciel/fs/block.h>
#include <ciel/mm/heap.h>
#include <ciel/kernel.h>
#include <ciel/lib/string.h>

static block_device_t *disks;

bool block_device_register(block_device_t *device)
{
    if (!device || device->parent || device->removed || !device->read ||
        !device->sector_count || !device->sector_size)
        return false;
    block_device_t **tail = &disks;
    while (*tail) {
        if (*tail == device)
            return false;
        tail = &(*tail)->next_disk;
    }
    device->next_disk = NULL;
    *tail = device;
    return true;
}

block_device_t *block_device_first(void)
{
    return disks;
}

/* The BSP serializes cache mutations. Only clean sectors are cached, keyed
 * by physical device and absolute LBA (including access via partitions). */
typedef struct {
    block_device_t *disk;
    uint64_t lba;
    uint8_t *bytes;
    unsigned size;
} cache_entry_t;

static cache_entry_t boot_cache[8];
static cache_entry_t *cache = boot_cache;
static unsigned capacity = ARRAY_SIZE(boot_cache);
static unsigned hand;

unsigned block_cache_expand(unsigned sectors)
{
    /* Preserve sectors fetched during discovery. Payloads are still lazy. */
    if (sectors > capacity && cache == boot_cache) {
        cache_entry_t *larger = kcalloc(sectors, sizeof(*larger));
        if (larger) {
            memcpy(larger, boot_cache, sizeof(boot_cache));
            cache = larger;
            hand = capacity;
            capacity = sectors;
        }
    }
    return capacity;
}

static block_device_t *translate(block_device_t *d, uint64_t *lba, uint32_t n, bool write)
{
    while (d && !d->removed && (!write || !d->read_only) &&
           (d->sector_size == 512 || d->sector_size == 2048 || d->sector_size == 4096) &&
           n && n <= SIZE_MAX / d->sector_size && *lba < d->sector_count &&
           n <= d->sector_count - *lba) {
        if (!d->parent)
            return d;
        if (d->sector_size != d->parent->sector_size ||
            d->start_lba > d->parent->sector_count ||
            d->sector_count > d->parent->sector_count - d->start_lba)
            return NULL;
        *lba += d->start_lba;
        d = d->parent;
    }
    return NULL;
}

void block_invalidate(block_device_t *d)
{
    while (d && d->parent)
        d = d->parent;
    for (unsigned i = 0; i < capacity; i++)
        if (!d || cache[i].disk == d) {
            kfree(cache[i].bytes);
            memset(&cache[i], 0, sizeof(cache[i]));
        }
}

void block_remove(block_device_t *d)
{
    block_device_t **link = &disks;
    while (*link && *link != d)
        link = &(*link)->next_disk;
    if (*link)
        *link = d->next_disk;
    d->removed = true;
    if (!d->busy)
        block_invalidate(d);
}

bool block_reclaim(void)
{
    bool released = false;
    for (unsigned i = 0; i < capacity; i++) {
        if (!cache[i].bytes || (cache[i].disk && cache[i].disk->busy))
            continue;
        kfree(cache[i].bytes);
        memset(&cache[i], 0, sizeof(cache[i]));
        released = true;
    }
    return released;
}

static uint8_t *sector(block_device_t *disk, uint64_t lba, uint32_t *hint)
{
    /* A cursor stores a one-based slot, never a borrowed cache pointer.
     * Recheck its identity after eviction, media changes or cache growth. */
    cache_entry_t *prior = hint && *hint && *hint <= capacity ? &cache[*hint - 1] : NULL;
    if (prior && prior->disk == disk && prior->lba == lba)
        return prior->bytes;
    for (unsigned i = 0; i < capacity; i++)
        if (cache[i].disk == disk && cache[i].lba == lba)
            return cache[i].bytes;
    unsigned i, scanned = 0;
    if (prior && prior->disk == disk && lba && prior->lba == lba - 1)
        i = *hint - 1;
    else {
        /* A different disk may be waiting for its transfer to complete. */
        do {
            if (scanned++ == capacity)
                return NULL;
            i = hand++ % capacity;
        } while (cache[i].disk && cache[i].disk != disk && cache[i].disk->busy);
    }
    cache[i].disk = NULL;
    if (cache[i].size < disk->sector_size) {
        void *p = krealloc(cache[i].bytes, disk->sector_size);
        if (!p)
            return NULL;
        cache[i].bytes = p;
        cache[i].size = disk->sector_size;
    }
    cache[i].disk = disk;
    if (!disk->read || !disk->read(disk, lba, cache[i].bytes, 1) || disk->removed) {
        cache[i].disk = NULL;
        return NULL;
    }
    cache[i].lba = lba;
    if (hint)
        *hint = i + 1;
    return cache[i].bytes;
}

bool block_read(block_device_t *device, uint64_t lba, void *buffer,
                uint32_t sectors)
{
    block_device_t *d = translate(device, &lba, sectors, false);
    if (!d || !buffer || !d->read || d->busy)
        return false;
    d->busy = true;
    bool ok;
    if (sectors == 1) {
        uint8_t *p = sector(d, lba, NULL);
        ok = p != NULL;
        if (ok)
            memcpy(buffer, p, d->sector_size);
    } else {
        ok = d->read(d, lba, buffer, sectors);
    }
    d->busy = false;
    return ok && !d->removed;
}

bool block_write(block_device_t *device, uint64_t lba, const void *buffer,
                 uint32_t sectors)
{
    block_device_t *d = translate(device, &lba, sectors, true);
    if (!d || !buffer || !d->write || d->busy)
        return false;
    d->busy = true;
    bool ok = d->write(d, lba, buffer, sectors);
    for (unsigned i = 0; i < capacity; i++)
        if (cache[i].disk == d && cache[i].lba >= lba && cache[i].lba - lba < sectors)
            cache[i].disk = NULL;
    d->busy = false;
    return ok && !d->removed;
}

static bool bytes_io(block_device_t *dev, uint64_t off, void *buf, size_t len, bool write,
                     uint32_t *hint)
{
    if (!dev || !dev->sector_size || !buf || off + len < off)
        return false;
    unsigned width = dev->sector_size;
    if (len && (off + len - 1) / width >= dev->sector_count)
        return false;
    while (len) {
        uint64_t lba = off / width;
        unsigned start = off % width, n = width - start;
        if (n > len)
            n = len;
        block_device_t *d = translate(dev, &lba, 1, write);
        if (!d || d->busy || (write && !d->write))
            return false;
        d->busy = true;
        uint8_t *p = sector(d, lba, hint);
        bool ok = p != NULL;
        if (p && write) {
            memcpy(p + start, buf, n);
            ok = d->write(d, lba, p, 1);
        } else if (p) {
            memcpy(buf, p + start, n);
        }
        d->busy = false;
        if (!ok || d->removed) {
            block_invalidate(d);
            return false;
        }
        off += n;
        buf = (uint8_t *)buf + n;
        len -= n;
    }
    return true;
}

bool block_bytes(block_device_t *d, uint64_t off, void *buf, size_t len)
{
    return bytes_io(d, off, buf, len, false, NULL);
}

bool block_stream_bytes(block_device_t *d, uint64_t off, void *buf, size_t len, uint32_t *hint)
{
    return bytes_io(d, off, buf, len, false, hint);
}

bool block_store(block_device_t *d, uint64_t off, const void *buf, size_t len)
{
    return bytes_io(d, off, (void *)buf, len, true, NULL);
}

bool block_flush(block_device_t *device)
{
    uint64_t lba = 0;
    block_device_t *d = translate(device, &lba, 1, false);
    if (!d || d->busy || !d->flush)
        return false;
    d->busy = true;
    bool ok = d->flush(d);
    d->busy = false;
    return ok && !d->removed;
}
