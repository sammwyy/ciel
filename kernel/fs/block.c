#include <ciel/fs/block.h>
#include <ciel/fs/vfs.h>
#include <ciel/mm/heap.h>
#include <ciel/mm/memory.h>
#include <ciel/kernel.h>
#include <ciel/lib/string.h>

static block_device_t *disks;
static uint32_t next_registration;
static unsigned generation;

unsigned block_generation(void) { return generation; }
void block_changed(void) { generation++; }

static block_monitor_t *monitors;

void block_monitor(block_monitor_t *monitor, void (*poll)(void *), void *context)
{
    *monitor = (block_monitor_t){poll, context, monitors};
    monitors = monitor;
}

void block_poll(uint64_t now)
{
    static uint64_t due;
    if (now < due)
        return;
    due = now + 500;
    for (block_monitor_t *m = monitors; m; m = m->next)
        m->poll(m->context);
}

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
    device->registration = ++next_registration;
    *tail = device;
    block_changed();
    return true;
}

block_device_t *block_device_first(void)
{
    return disks;
}

/* One physical key for all partition aliases. Writable media use pages
 * with per-sector validity; optical and read-only streams stay compact. */
typedef struct {
    block_device_t *disk;
    uint64_t lba;
    uint8_t *bytes;
    unsigned size;
    uint32_t since;
    uint8_t valid, dirty;
} cache_entry_t;

static cache_entry_t boot_cache[8];
static cache_entry_t *cache = boot_cache;
static unsigned capacity = ARRAY_SIZE(boot_cache);
static unsigned hand;
static unsigned dirty_pages;
static uint64_t total_read_bytes, total_write_bytes;
static uint32_t total_read_ops, total_write_ops;
static uint32_t cache_hits, cache_misses;

static void note_read(block_device_t *d, uint32_t sectors)
{
    uint64_t bytes = (uint64_t)sectors * d->sector_size;
    d->read_bytes += bytes;
    d->read_ops++;
    total_read_bytes += bytes;
    total_read_ops++;
}

static void note_write(block_device_t *d, uint32_t sectors)
{
    uint64_t bytes = (uint64_t)sectors * d->sector_size;
    d->write_bytes += bytes;
    d->write_ops++;
    total_write_bytes += bytes;
    total_write_ops++;
}

void block_io_stats(ciel_io_stats_t *out)
{
    out->disk_read_bytes = total_read_bytes;
    out->disk_write_bytes = total_write_bytes;
    out->disk_read_ops = total_read_ops;
    out->disk_write_ops = total_write_ops;
    out->disk_cache_hits = cache_hits;
    out->disk_cache_misses = cache_misses;
    out->disk_cache_slots = capacity;
    out->disk_dirty_pages = dirty_pages;
    out->disk_count = 0;
    for (block_device_t *d = disks; d; d = d->next_disk) {
        if (d->removed)
            continue;
        if (out->disk_count < CIEL_MAX_STATS_DISKS) {
            ciel_disk_stat_t *s = &out->disks[out->disk_count];
            strlcpy(s->name, d->name, sizeof(s->name));
            s->sector_size = d->sector_size;
            s->size_mib = (uint32_t)((d->sector_count * d->sector_size) / (1024u * 1024u));
            s->read_ops = d->read_ops;
            s->write_ops = d->write_ops;
            s->flags = (d->read_only ? 1u : 0u) | (d->ciel_iso ? 2u : 0u);
            s->read_bytes = d->read_bytes;
            s->write_bytes = d->write_bytes;
        }
        out->disk_count++;
    }
}

uint32_t block_cache_pages_kib(void)
{
    uint32_t pages = 0;
    for (unsigned i = 0; i < capacity; i++)
        if (cache[i].bytes && cache[i].size == PAGE_SIZE)
            pages++;
    return pages * (PAGE_SIZE / 1024);
}

static void release(cache_entry_t *p)
{
    if (p->dirty)
        dirty_pages--;
    if (p->size == PAGE_SIZE)
        pmm_free_frame(p->bytes);
    else
        kfree(p->bytes);
    *p = (cache_entry_t){0};
}

/* Called with the physical device busy. A delayed failure must reach the
 * next barrier, not be hidden by a successful device flush. */
static bool drain(cache_entry_t *p)
{
    block_device_t *d = p->disk;
    if (!p->dirty)
        return true;
    if (d->removed || d->write_error)
        return false;
    while (p->dirty) {
        unsigned first = __builtin_ctz((unsigned)p->dirty);
        unsigned end = first + 1;
        while (p->dirty & (1u << end))
            end++;
        if (!d->write(d, p->lba + first, p->bytes + first * d->sector_size, end - first) ||
            d->removed) {
            d->write_error = true;
            return false;
        }
        note_write(d, end - first);
        p->dirty &= ~((1u << end) - 1);
    }
    dirty_pages--;
    return true;
}

static bool drain_device(block_device_t *d)
{
    if (d->write_error)
        return false;
    for (unsigned i = 0; dirty_pages && i < capacity; i++)
        if (cache[i].disk == d && !drain(&cache[i]))
            return false;
    return true;
}

void block_writeback(uint32_t now, bool pressure)
{
    /* Limit background work to one page per BSP turn. Hot metadata
     * cannot postpone its deadline by being rewritten repeatedly. */
    static unsigned cursor;
    for (unsigned i = 0; dirty_pages && i < capacity; i++) {
        cache_entry_t *p = &cache[cursor++ % capacity];
        if (!p->dirty || p->disk->busy || p->disk->removed || p->disk->write_error ||
            (!pressure && dirty_pages < capacity * 3 / 4 && now - p->since < 1000))
            continue;
        p->disk->busy = true;
        drain(p);
        p->disk->busy = false;
        break;
    }
}

unsigned block_cache_expand(unsigned slots)
{
    /* Preserve sectors fetched during discovery. Payloads are still lazy. */
    if (slots > capacity && cache == boot_cache) {
        cache_entry_t *larger = kcalloc(slots, sizeof(*larger));
        if (larger) {
            memcpy(larger, boot_cache, sizeof(boot_cache));
            cache = larger;
            hand = capacity;
            capacity = slots;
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
        if ((!d || cache[i].disk == d) && (!cache[i].dirty || cache[i].disk->removed))
            release(&cache[i]);
}

void block_remove(block_device_t *d)
{
    block_device_t **link = &disks;
    while (*link && *link != d)
        link = &(*link)->next_disk;
    if (*link)
        *link = d->next_disk;
    d->removed = true;
    d->operation = NULL;
    block_changed();
    if (!d->busy)
        block_invalidate(d);
}

bool block_reclaim(void)
{
    bool released = false;
    for (unsigned i = 0; i < capacity; i++) {
        if (!cache[i].bytes || cache[i].dirty || (cache[i].disk && cache[i].disk->busy))
            continue;
        release(&cache[i]);
        released = true;
    }
    return released;
}

static uint8_t *sector(block_device_t *disk, uint64_t lba, uint32_t *hint,
                       bool write, bool full)
{
    bool buffered = !disk->read_only && disk->write && disk->flush;
    unsigned size = buffered ? PAGE_SIZE : disk->sector_size;
    unsigned index = (unsigned)lba & (size / disk->sector_size - 1);
    uint64_t base = lba - index;
    unsigned bit = 1u << index;
    /* A cursor stores a one-based slot, never a borrowed cache pointer.
     * Recheck its identity after eviction, media changes or cache growth. */
    cache_entry_t *prior = hint && *hint && *hint <= capacity ? &cache[*hint - 1] : NULL;
    cache_entry_t *p = prior && prior->disk == disk && prior->lba == base ? prior : NULL;
    for (unsigned i = 0; !p && i < capacity; i++)
        if (cache[i].disk == disk && cache[i].lba == base)
            p = &cache[i];
    if (!p) {
        if (prior && prior->disk == disk && lba && prior->lba == lba - 1 && !prior->dirty)
            p = prior;
        for (unsigned i = 0; !p && i < capacity; i++) {
            cache_entry_t *candidate = &cache[hand++ % capacity];
            block_device_t *other = candidate->disk;
            if (other && other != disk) {
                if (other->busy)
                    continue;
                if (candidate->dirty) {
                    other->busy = true;
                    bool ok = drain(candidate);
                    other->busy = false;
                    if (!ok)
                        continue;
                }
            }
            p = candidate;
        }
        if (!p || !drain(p))
            return NULL;
        if (p->size != size) {
            release(p);
            p->bytes = size == PAGE_SIZE ? pmm_alloc_frame() : kmalloc(size);
            if (!p->bytes)
                return NULL;
            p->size = size;
        }
        p->disk = disk;
        p->lba = base;
        p->valid = 0;
    }
    uint8_t *bytes = p->bytes + index * disk->sector_size;
    if (!(p->valid & bit) && !full) {
        if (!disk->read || !disk->read(disk, lba, bytes, 1) || disk->removed)
            return NULL;
        cache_misses++;
        note_read(disk, 1);
    } else if (!full) {
        cache_hits++;
    }
    p->valid |= bit;
    if (write && buffered) {
        if (!p->dirty) {
            p->since = fs_clock_ms();
            dirty_pages++;
        }
        p->dirty |= bit;
    }
    if (hint)
        *hint = p - cache + 1;
    return bytes;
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
        uint8_t *p = sector(d, lba, NULL, false, false);
        ok = p != NULL;
        if (ok)
            memcpy(buffer, p, d->sector_size);
    } else {
        ok = d->read(d, lba, buffer, sectors);
        if (ok)
            note_read(d, sectors);
        /* Direct multi-sector reads must see unflushed writes too. */
        for (unsigned i = 0; ok && dirty_pages && i < capacity; i++) {
            cache_entry_t *p = &cache[i];
            if (p->disk != d || !p->dirty)
                continue;
            for (unsigned j = 0; j < PAGE_SIZE / d->sector_size; j++) {
                uint64_t at = p->lba + j - lba;
                if ((p->dirty & (1u << j)) && at < sectors)
                    memcpy((uint8_t *)buffer + at * d->sector_size,
                           p->bytes + j * d->sector_size, d->sector_size);
            }
        }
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
    bool ok = drain_device(d) && d->write(d, lba, buffer, sectors);
    if (ok)
        note_write(d, sectors);
    for (unsigned i = 0; i < capacity; i++)
        if (cache[i].disk == d && !cache[i].dirty && cache[i].lba < lba + sectors &&
            cache[i].lba + cache[i].size / d->sector_size > lba)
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
        if (!d || d->busy || (write && (!d->write || d->write_error)))
            return false;
        d->busy = true;
        uint8_t *p = sector(d, lba, hint, write, write && n == width);
        bool ok = p != NULL;
        if (p && write) {
            memcpy(p + start, buf, n);
            if (!d->flush) {
                ok = d->write(d, lba, p, 1);
                if (ok)
                    note_write(d, 1);
            }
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
    bool ok = drain_device(d) && d->flush(d);
    d->busy = false;
    return ok && !d->removed;
}
