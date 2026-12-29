/* Shared FAT16/FAT32 geometry and chain traversal. */
#include <ciel/fs/fat.h>
#include <ciel/mm/heap.h>
#include <ciel/lib/string.h>
#include <ciel/fs/vfat.h>

static fs_result_t mount_fat(mount_t *m)
{
    uint8_t boot[120], sig[2];
    block_device_t *d = m->device;
    if (!block_bytes(d, 0, boot, sizeof(boot)) || !block_bytes(d, 510, sig, 2))
        return FS_ERR_IO;
    unsigned sector = get16(boot + 11), per = boot[13], reserved = get16(boot + 14);
    unsigned copies = boot[16], entries = get16(boot + 17);
    if (get16(sig) != 0xaa55 || !sector || !per || !copies || !reserved)
        return FS_ERR_FORMAT;
    if (sector != d->sector_size || (per & (per - 1)) || per > 128 || copies > 2)
        return FS_ERR_UNSUPPORTED;
    uint32_t size = get16(boot + 19) ?: get32(boot + 32);
    uint32_t sectors = get16(boot + 22) ?: get32(boot + 36);
    uint64_t table = (uint64_t)reserved * sector, bytes = (uint64_t)sectors * sector;
    uint64_t root = table + copies * bytes;
    uint64_t data = root + (entries * 32 + sector - 1) / sector * sector;
    if (size > d->sector_count || data / sector >= size || !sectors)
        return FS_ERR_CORRUPT;
    uint32_t clusters = (size - data / sector) / per;
    unsigned width = entries ? 2 : 4;
    if (clusters < 4085 || (clusters < 65525) != (width == 2) ||
        clusters >= 0xffffff0 || (clusters + 2ULL) * width > bytes)
        return FS_ERR_UNSUPPORTED;
    uint32_t first = entries ? 0 : get32(boot + 44);
    if (!entries && (first < 2 || first > clusters + 1 || get16(boot + 42) ||
                     (get16(boot + 40) & 128)))
        return FS_ERR_UNSUPPORTED;
    fat_t *f = kcalloc(1, sizeof(*f));
    if (!f)
        return FS_ERR_NOMEM;
    m->data = f;
    *f = (fat_t){ .table = table, .root = root, .data = data, .table_bytes = bytes,
                  .cluster_size = per * sector, .last = clusters + 1, .width = width,
                  .copies = copies, .root_entries = entries, .hint = 2 };
    m->root->vnode.id = first;
    if (!memcmp(boot + 96, "CIELFAT1", 8))
        memcpy(m->uuid, boot + 104, sizeof(m->uuid));
    if (!entries && get16(boot + 48) && get16(boot + 48) < reserved)
        f->info = get16(boot + 48) * sector;
    unsigned ext = entries ? 38 : 66;
    if (boot[ext] == 0x29) {
        m->serial = get32(boot + ext + 1);
        memcpy(m->label, boot + ext + 5, 11);
    }
    /* The directory label takes precedence. Never walk the tree to mount. */
    uint64_t start = entries ? root : data + (uint64_t)(first - 2) * f->cluster_size;
    for (unsigned i = 0; i < sector; i += 32) {
        uint8_t record[32];
        if (!block_bytes(d, start + i, record, 32))
            return FS_ERR_IO;
        if (!record[0])
            break;
        if (record[0] != 0xe5 && record[11] == 8) {
            memcpy(m->label, record, 11);
            break;
        }
    }
    return FS_OK;
}

static void unmount_fat(mount_t *m)
{
    kfree(m->data);
}

fs_result_t fat_store(mount_t *m, uint64_t pos, const void *data, size_t size)
{
    if (!m->writable || m->failed)
        return FS_ERR_ROFS;
    if (block_store(m->device, pos, data, size))
        return FS_OK;
    m->failed = true;
    return FS_ERR_IO;
}

static fs_result_t fat_link(mount_t *m, uint32_t index, uint32_t *value)
{
    fat_t *f = m->data;
    uint8_t raw[4];
    if (index > f->last)
        return FS_ERR_CORRUPT;
    if (!block_bytes(m->device, f->table + index * f->width, raw, f->width))
        return FS_ERR_IO;
    *value = f->width == 2 ? get16(raw) : get32(raw) & 0xfffffff;
    return FS_OK;
}

static fs_result_t update(mount_t *m, uint32_t index, uint32_t value)
{
    fat_t *f = m->data;
    if (index < 2 || index > f->last)
        return FS_ERR_CORRUPT;
    for (unsigned i = 0; i < f->copies; i++) {
        uint64_t pos = f->table + i * f->table_bytes + index * f->width;
        uint8_t data[4];
        if (!block_bytes(m->device, pos, data, f->width))
            return FS_ERR_IO;
        put32(data, (value & 0xfffffff) | (f->width == 4 ? get32(data) & 0xf0000000 : 0));
        fs_result_t r = fat_store(m, pos, data, f->width);
        if (r)
            return r;
    }
    return FS_OK;
}

static fs_result_t adjust_free(mount_t *m, int delta)
{
    fat_t *f = m->data;
    if (!f->info)
        return FS_OK;
    uint8_t info[12];
    if (!block_bytes(m->device, f->info + 484, info, sizeof(info)))
        return FS_ERR_IO;
    if (get32(info) != 0x61417272)
        return FS_OK;
    uint32_t count = get32(info + 4);
    if (count != UINT32_MAX)
        put32(info + 4, count + delta);
    put32(info + 8, f->hint);
    return fat_store(m, f->info + 488, info + 4, 8);
}

fs_result_t fat_allocate(mount_t *m, uint32_t previous, uint32_t *cluster)
{
    fat_t *f = m->data;
    uint32_t start = f->hint;
    static const uint8_t zero[512];
    do {
        uint32_t i = f->hint, link;
        f->hint = i == f->last ? 2 : i + 1;
        fs_result_t r = fat_link(m, i, &link);
        if (r)
            return r;
        if (link)
            continue;
        uint64_t at = f->data + (uint64_t)(i - 2) * f->cluster_size;
        for (unsigned j = 0; j < f->cluster_size; j += sizeof(zero))
            if ((r = fat_store(m, at + j, zero, sizeof(zero))))
                return r;
        if ((r = update(m, i, UINT32_MAX)) || (r = adjust_free(m, -1)) ||
            (previous && (r = update(m, previous, i))))
            return r;
        *cluster = i;
        return FS_OK;
    } while (f->hint != start);
    return FS_ERR_NOSPACE;
}

fs_result_t fat_free(mount_t *m, uint32_t first)
{
    fat_t *f = m->data;
    while (first) {
        uint32_t next;
        fs_result_t r = fat_link(m, first, &next);
        if (r)
            return r;
        bool end = next >= (f->width == 2 ? 0xfff8u : 0xffffff8u);
        if (!end && (next < 2 || next > f->last))
            return FS_ERR_CORRUPT;
        f->hint = first;
        if ((r = update(m, first, 0)) || (r = adjust_free(m, 1)))
            return r;
        first = end ? 0 : next;
    }
    return FS_OK;
}

fs_result_t fat_position(const fs_node_t *node, fs_cursor_t *c, uint64_t pos,
                         uint64_t *offset, bool grow)
{
    mount_t *m = node->vnode.mount;
    fat_t *f = m->data;
    if (node == m->root && f->root_entries) {
        if (pos >= f->root_entries * 32)
            return FS_ERR_NOENT;
        *offset = f->root + pos;
        return FS_OK;
    }
    uint64_t target = pos / f->cluster_size;
    if (target >= f->last)
        return FS_ERR_CORRUPT;
    if (!c->cluster || target < c->index)
        *c = (fs_cursor_t){ .cluster = node->vnode.id, .checkpoint = node->vnode.id, .span = 1 };
    if (c->cluster < 2 || c->cluster > f->last)
        return FS_ERR_CORRUPT;
    while (c->index < target) {
        uint32_t next;
        fs_result_t r = fat_link(m, c->cluster, &next);
        if (r)
            return r;
        if (next >= (f->width == 2 ? 0xfff8u : 0xffffff8u)) {
            if (!grow)
                return FS_ERR_NOENT;
            if ((r = fat_allocate(m, c->cluster, &next)))
                return r;
        }
        if (next < 2 || next > f->last || next == c->checkpoint || next == c->cluster)
            return FS_ERR_CORRUPT;
        c->cluster = next;
        /* Brent's cycle detector retains only one checkpoint per cursor. */
        if (++c->index == c->span) {
            c->checkpoint = next;
            c->span = c->span * 2 + 1;
        }
    }
    *offset = f->data + (uint64_t)(c->cluster - 2) * f->cluster_size + pos % f->cluster_size;
    return FS_OK;
}

static fs_result_t publish(fs_node_t *n, uint32_t first, uint32_t size)
{
    mount_t *m = n->vnode.mount;
    uint8_t raw[32];
    if (!block_bytes(m->device, n->location, raw, 32))
        return FS_ERR_IO;
    put16(raw + 26, first);
    if (((fat_t *)m->data)->width == 4)
        put16(raw + 20, first >> 16);
    put32(raw + 28, size);
    fs_result_t r = fat_store(m, n->location, raw, 32);
    if (!r) {
        n->vnode.id = first;
        n->size = size;
    }
    return r;
}

static fs_result_t truncate_fat(fs_node_t *node, uint64_t size);

static int transfer(fs_node_t *node, fs_cursor_t *c, uint64_t off,
                    void *buf, size_t len, bool write)
{
    mount_t *m = node->vnode.mount;
    fat_t *f = m->data;
    if (off > UINT32_MAX || len > UINT32_MAX - off)
        return -FS_ERR_NOSPACE;
    if (write && off > node->size) {
        fs_result_t r = truncate_fat(node, off);
        if (r)
            return -(int)r;
    }
    if (write && !node->vnode.id) {
        uint32_t first;
        fs_result_t r = fat_allocate(m, 0, &first);
        if (r)
            return -(int)r;
        node->vnode.id = first;
    }
    int done = 0;
    while (len) {
        uint64_t disk;
        fs_result_t r = fat_position(node, c, off, &disk, write);
        if (r)
            return done ?: -(int)(r == FS_ERR_NOENT ? FS_ERR_CORRUPT : r);
        unsigned n = f->cluster_size - off % f->cluster_size;
        if (n > len)
            n = len;
        if (write) {
            if ((r = fat_store(m, disk, (uint8_t *)buf + done, n)) ||
                (off + n > node->size && (r = publish(node, node->vnode.id, off + n))))
                return done ?: -(int)r;
        } else if (!block_bytes(m->device, disk, (uint8_t *)buf + done, n))
            return done ?: -FS_ERR_IO;
        done += n;
        off += n;
        len -= n;
    }
    return done;
}

static fs_result_t truncate_fat(fs_node_t *node, uint64_t size)
{
    mount_t *m = node->vnode.mount;
    fs_cursor_t cursor = {0};
    if (size > UINT32_MAX)
        return FS_ERR_NOSPACE;
    if (size >= node->size) {
        static uint8_t zero[512];
        while (node->size < size) {
            unsigned len = size - node->size > 512 ? 512 : size - node->size;
            int n = transfer(node, &cursor, node->size, zero, len, true);
            if (n < 0)
                return (fs_result_t)-n;
        }
        return FS_OK;
    }
    uint32_t first = node->vnode.id, tail = first;
    fs_result_t r;
    if (size) {
        uint64_t at;
        if ((r = fat_position(node, &cursor, size - 1, &at, false)) ||
            (r = fat_link(m, cursor.cluster, &tail)))
            return r;
        if (tail >= (((fat_t *)m->data)->width == 2 ? 0xfff8u : 0xffffff8u))
            tail = 0;
    }
    if ((r = publish(node, size ? first : 0, size)) ||
        (size && (r = update(m, cursor.cluster, UINT32_MAX))))
        return r;
    return fat_free(m, tail);
}

/* Installed profiles use staged saves for preferences and documents.
 * FAT has no journal: detach the new chain before publishing it, so a
 * power loss can orphan a chain but cannot leave two names owning it. */
static fs_result_t swap_fat(fs_node_t *dest, fs_node_t *stage)
{
    mount_t *m = dest->vnode.mount;
    if (!m->device->parent || !m->device->parent->ciel_installed)
        return FS_ERR_UNSUPPORTED;
    uint32_t old = dest->vnode.id, size = dest->size;
    uint32_t next = stage->vnode.id, length = stage->size;
    if (publish(stage, 0, 0) || !block_flush(m->device) ||
        publish(dest, next, length) || !block_flush(m->device) ||
        publish(stage, old, size) || !block_flush(m->device)) {
        m->failed = true;
        return FS_ERR_IO;
    }
    return FS_OK;
}

const filesystem_t fat_fs = {
    .name = "fat", .mount = mount_fat, .unmount = unmount_fat,
    .next = vfat_next, .transfer = transfer, .fold_case = true,
    .create = vfat_create, .remove = vfat_remove, .rename = vfat_rename,
    .truncate = truncate_fat, .swap_contents = swap_fat,
};
