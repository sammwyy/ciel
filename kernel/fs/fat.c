/* Shared FAT16/FAT32 geometry and chain traversal. */
#include <ciel/fat.h>
#include <ciel/heap.h>
#include <ciel/string.h>
#include <ciel/vfat.h>

static fs_result_t mount_fat(mount_t *m)
{
    uint8_t boot[90], sig[2];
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
        if (next >= (f->width == 2 ? 0xfff8u : 0xffffff8u))
            return FS_ERR_NOENT;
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

static int transfer(fs_node_t *node, fs_cursor_t *c, uint64_t off,
                    void *buf, size_t len, bool write)
{
    mount_t *m = node->vnode.mount;
    fat_t *f = m->data;
    if (write)
        return -FS_ERR_ROFS;
    int done = 0;
    while (len) {
        uint64_t disk;
        fs_result_t r = fat_position(node, c, off, &disk, false);
        if (r)
            return done ?: -(int)(r == FS_ERR_NOENT ? FS_ERR_CORRUPT : r);
        unsigned n = f->cluster_size - off % f->cluster_size;
        if (n > len)
            n = len;
        if (!block_bytes(m->device, disk, (uint8_t *)buf + done, n))
            return done ?: -FS_ERR_IO;
        done += n;
        off += n;
        len -= n;
    }
    return done;
}

const filesystem_t fat_fs = {
    .name = "fat", .mount = mount_fat, .unmount = unmount_fat,
    .next = vfat_next, .transfer = transfer, .fold_case = true,
};
