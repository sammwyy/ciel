/* NTFS 3.x reader. Only live directory index entries are visible.
 * A mount keeps one MFT mapping and two scratch records, never the MFT. */
#include "ntfs.h"
#include <ciel/lib/string.h>
#include <ciel/mm/heap.h>

enum {
    FILE_BYTES = 1024, INDEX_BYTES = 4096, VOLUME_NAME = 0x60, VOLUME_INFO = 0x70,
    DATA = 0x80, INDEX_ROOT = 0x90, INDEX_ALLOCATION = 0xa0, BITMAP = 0xb0
};

typedef struct {
    const uint8_t *p;
    unsigned length;
    uint64_t size, initialized;
    bool resident;
} stream_t;

static uint16_t u16(const uint8_t *p) { return p[0] | p[1] << 8; }
static uint32_t u32(const uint8_t *p) { return u16(p) | (uint32_t)u16(p + 2) << 16; }
static uint64_t u64(const uint8_t *p) { return u32(p) | (uint64_t)u32(p + 4) << 32; }

/* A multi-sector record is valid only if every sector ends in the
 * update sequence number. Restore those words before parsing attributes. */
bool ntfs_fixup(uint8_t *r, unsigned bytes, const char *signature)
{
    unsigned at = u16(r + 4), count = u16(r + 6);
    if (memcmp(r, signature, 4) || at < 8 || count != bytes / 512 + 1 || at + count * 2 > 510)
        return false;
    for (unsigned i = 1; i < count; i++) {
        uint8_t *tail = r + i * 512 - 2;
        if (u16(tail) != u16(r + at))
            return false;
        memcpy(tail, r + at + i * 2, 2);
    }
    return true;
}

static bool attribute(const uint8_t *record, unsigned kind, stream_t *s)
{
    unsigned at = u16(record + 20), end = u32(record + 24);
    if (end > FILE_BYTES || at < 42 || at > end)
        return false;
    while (end - at >= 24) {
        const uint8_t *a = record + at;
        unsigned length = u32(a + 4), name = u16(a + 10);
        if (u32(a) == UINT32_MAX || length < 24 || length > end - at ||
            (length & 7) || u32(a) == 0x20)
            return false; /* ATTRIBUTE_LIST requires additional MFT records. */
        at += length;
        if (u32(a) != kind)
            continue;
        if (kind >= INDEX_ROOT) {
            if (a[9] != 4 || name + 8 > length || memcmp(a + name, "$\0I\0" "3\0" "0\0", 8))
                continue;
        } else if (a[9])
            continue;
        if (u16(a + 12) || a[8] > 1)
            return false;
        if (!a[8]) {
            unsigned offset = u16(a + 20), n = u32(a + 16);
            if (offset < 24 || offset > length || n > length - offset)
                return false;
            *s = (stream_t){a + offset, n, n, n, true};
            return true;
        }
        if (length < 64 || u64(a + 16) || u64(a + 56) > u64(a + 48))
            return false;
        unsigned offset = u16(a + 32);
        if (offset < 64 || offset >= length)
            return false;
        *s = (stream_t){a + offset, length - offset, u64(a + 48), u64(a + 56), false};
        return true;
    }
    return false;
}

static uint64_t number(const uint8_t *p, unsigned n)
{
    uint64_t value = 0;
    while (n)
        value = (value << 8) | p[--n];
    return value;
}

static bool read_stream(mount_t *m, const stream_t *s, uint64_t pos, void *out, size_t bytes)
{
    ntfs_t *v = m->data;
    if (pos > s->size || bytes > s->size - pos)
        return false;
    if (s->resident) {
        memcpy(out, s->p + pos, bytes);
        return true;
    }
    uint8_t *dst = out;
    if (pos + bytes > s->initialized) {
        unsigned valid = pos < s->initialized ? s->initialized - pos : 0;
        memset(dst + valid, 0, bytes - valid);
        bytes = valid;
    }
    uint64_t lcn = 0;
    for (unsigned i = 0; bytes && i < s->length && s->p[i];) {
        unsigned n = s->p[i] & 15, d = s->p[i++] >> 4;
        if (!n || !d || n > 8 || d > 8 || n + d > s->length - i)
            return false;
        uint64_t count = number(s->p + i, n);
        i += n;
        uint64_t delta = number(s->p + i, d);
        i += d;
        if (d < 8 && s->p[i - 1] & 128)
            delta |= ~(uint64_t)0 << (8 * d);
        lcn += delta;
        if (!count || lcn >= v->clusters || count > v->clusters - lcn)
            return false;
        uint64_t span = count * v->cluster;
        if (pos >= span) {
            pos -= span;
            continue;
        }
        unsigned part = span - pos < bytes ? span - pos : bytes;
        if (!ntfs_bytes(m, lcn * v->cluster + pos, dst, part))
            return false;
        pos = 0;
        dst += part;
        bytes -= part;
    }
    return !bytes;
}

static bool load(mount_t *m, uint64_t ref)
{
    ntfs_t *v = m->data;
    stream_t data;
    uint64_t index = ref & 0xffffffffffffULL;
    uint8_t *r = v->record;
    return attribute(v->mft, DATA, &data) &&
           read_stream(m, &data, index * FILE_BYTES, r, FILE_BYTES) &&
           ntfs_fixup(r, FILE_BYTES, "FILE") && (u16(r + 22) & 1) && !u64(r + 32) &&
           (!(ref >> 48) || (ref >> 48) == u16(r + 16));
}

static bool name(const uint8_t *p, unsigned count, char *out)
{
    uint16_t units[FS_NAME_MAX] = {0};
    if (!count || count >= FS_NAME_MAX)
        return false;
    for (unsigned i = 0; i < count; i++)
        if (!(units[i] = u16(p + i * 2)))
            return false;
    return fs_utf16_name(units, out) && strcmp(out, ".") && strcmp(out, "..");
}

static fs_result_t mount_ntfs(mount_t *m)
{
    block_device_t *d = m->device;
    uint8_t b[112];
    if (!block_bytes(d, 0, b, sizeof(b)))
        return FS_ERR_IO;
    if (memcmp(b + 3, "NTFS    ", 8))
        return FS_ERR_FORMAT;
    unsigned per = b[13];
    if (d->sector_size != 512 || u16(b + 11) != 512 || !per || (per & (per - 1)) ||
        (b[64] != 246 && b[64] * per != 2) || (b[68] != 244 && b[68] * per != 8))
        return FS_ERR_UNSUPPORTED;
    uint64_t total = u64(b + 40), mft = u64(b + 48);
    if (total > d->sector_count || total > ~(uint64_t)0 / 512 || mft >= total / per)
        return FS_ERR_CORRUPT;
    ntfs_t *v = kcalloc(1, sizeof(*v));
    if (!v)
        return FS_ERR_NOMEM;
    m->data = v;
    v->cluster = per * 512;
    v->clusters = total / per;
    stream_t info, label;
    if (!block_bytes(d, mft * v->cluster, v->mft, FILE_BYTES) ||
        !ntfs_fixup(v->mft, FILE_BYTES, "FILE") || !load(m, 3) ||
        !attribute(v->record, VOLUME_INFO, &info) || !info.resident || info.length < 12)
        return FS_ERR_CORRUPT;
    if (info.p[8] != 3)
        return FS_ERR_UNSUPPORTED;
    unsigned flags = u16(info.p + 10);
    if (attribute(v->record, VOLUME_NAME, &label) && label.resident)
        name(label.p, label.length / 2, m->label);
    if (!load(m, 5) || !(u16(v->record + 22) & 2))
        return FS_ERR_CORRUPT;
    m->serial = u32(b + 72);
    memcpy(m->uuid, b + 72, 8);
    m->root->vnode.id = 5;
    m->root->readonly = true;
    if (info.length == 12 && !(flags & ~1u) && !memcmp(b + 96, "CIEL-NTFS-", 10) &&
        (b[106] == '1' || b[106] == '2'))
        return ntfs_managed(m, b, flags & 1);
    if (flags & 1)
        return FS_ERR_UNSUPPORTED;
    return m->writable ? FS_ERR_ROFS : FS_OK;
}

/* Visit resident keys and populated INDX blocks once each. VFS iteration
 * does not require NTFS collation order. Never scan deleted MFT entries. */
static fs_result_t next_ntfs(const fs_node_t *dir, fs_iter_t *it)
{
    mount_t *m = dir->vnode.mount;
    ntfs_t *v = m->data;
    stream_t root, allocation, bitmap;
    if (!load(m, dir->vnode.id) || !attribute(v->record, INDEX_ROOT, &root) ||
        !root.resident || root.length < 32 || u32(root.p) != 0x30 || u32(root.p + 8) != INDEX_BYTES)
        return FS_ERR_UNSUPPORTED;
    bool large = root.p[28] & 1;
    if (large && (!attribute(v->record, INDEX_ALLOCATION, &allocation) ||
                  !attribute(v->record, BITMAP, &bitmap) || allocation.size % INDEX_BYTES ||
                  allocation.size > 16 * 1024 * 1024))
        return FS_ERR_UNSUPPORTED;
    unsigned page = it->pos >> 32, pos = it->pos;
    for (;; page++, pos = 0) {
        const uint8_t *h = root.p + 16;
        unsigned capacity = root.length - 16;
        if (page) {
            if (!large || page > allocation.size / INDEX_BYTES)
                return FS_ERR_NOENT;
            unsigned index = page - 1;
            uint8_t used;
            if (!read_stream(m, &bitmap, index / 8, &used, 1))
                return FS_ERR_CORRUPT;
            if (!(used & (1u << (index % 8))))
                continue;
            if (!read_stream(m, &allocation, index * INDEX_BYTES, v->index, INDEX_BYTES) ||
                !ntfs_fixup(v->index, INDEX_BYTES, "INDX"))
                return FS_ERR_CORRUPT;
            h = v->index + 24;
            capacity = INDEX_BYTES - 24;
        }
        unsigned first = u32(h), end = u32(h + 4);
        if (first < 16 || first > end || end > capacity)
            return FS_ERR_CORRUPT;
        if (!pos)
            pos = first;
        while (pos < end) {
            if (end - pos < 16)
                return FS_ERR_CORRUPT;
            const uint8_t *entry = h + pos, *key = entry + 16;
            unsigned len = u16(entry + 8), bytes = u16(entry + 10);
            if (u16(entry + 12) & 2)
                break;
            if (len > end - pos || len < 16 + bytes || bytes < 66 || bytes < 66 + key[64] * 2u)
                return FS_ERR_CORRUPT;
            uint64_t ref = u64(entry);
            pos += len;
            if ((ref & 0xffffffffffffULL) < 16 || key[65] == 2 ||
                (u32(key + 56) & 0x4e00) || !name(key + 66, key[64], it->entry.name))
                continue;
            it->pos = ((uint64_t)page << 32) | pos;
            bool readonly = !v->log || !!(u32(key + 56) & 1);
            if (!load(m, ref))
                return FS_ERR_CORRUPT;
            fs_node_t *n = &it->entry;
            n->vnode.id = ref;
            n->readonly = readonly;
            n->revision = u16(v->record + 16);
            n->type = u16(v->record + 22) & 2 ? FS_DIR : FS_FILE;
            if (n->type == FS_FILE) {
                stream_t data;
                if (!attribute(v->record, DATA, &data))
                    return FS_ERR_UNSUPPORTED;
                n->size = data.size;
            }
            return FS_OK;
        }
    }
}

static int transfer_ntfs(fs_node_t *node, fs_cursor_t *cursor, uint64_t off,
                         void *buf, size_t len, bool write)
{
    (void)cursor;
    mount_t *m = node->vnode.mount;
    ntfs_t *v = m->data;
    stream_t data;
    if (write)
        return ntfs_write(node, off, buf, len);
    if (!load(m, node->vnode.id) || !attribute(v->record, DATA, &data) ||
        !read_stream(m, &data, off, buf, len))
        return -FS_ERR_IO;
    return len;
}

static void unmount_ntfs(mount_t *m)
{
    if (m->data)
        ntfs_end(m);
    kfree(m->data);
}

const filesystem_t ntfs_fs = {
    .name = "ntfs", .mount = mount_ntfs, .unmount = unmount_ntfs,
    .next = next_ntfs, .transfer = transfer_ntfs, .fold_case = true,
    .enable_writes = ntfs_enable, .create = ntfs_create, .remove = ntfs_remove,
    .rename = ntfs_rename, .truncate = ntfs_resize, .swap_contents = ntfs_swap
};
