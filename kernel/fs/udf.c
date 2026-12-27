/* ECMA-167: one physical partition, 2 KiB logical blocks, short/long
 * allocation descriptors and data embedded in the file entry. */
#include <ciel/fs/fat.h>
#include <ciel/lib/string.h>
#include <ciel/mm/heap.h>

enum { SECTOR = 2048, ANCHOR = 2, PD = 5, LVD = 6, END = 8, FSD = 256,
       FID = 257, FE = 261, EFE = 266 };
typedef struct {
    uint32_t start, blocks;
    uint8_t entry[SECTOR];
} udf_t;

static bool valid(const uint8_t *p, unsigned available, uint32_t where, unsigned required)
{
    unsigned len = get16(p + 10), version = get16(p + 2);
    if (len + 16 > available || len + 16 < required || get32(p + 12) != where ||
        (version != 2 && version != 3))
        return false;
    uint8_t sum = 0;
    for (unsigned i = 0; i < 16; i++)
        if (i != 4)
            sum += p[i];
    if (sum != p[4])
        return false;
    uint16_t crc = 0;
    for (unsigned i = 16; i < 16 + len; i++) {
        crc ^= p[i] << 8;
        for (unsigned j = 0; j < 8; j++)
            crc = (crc << 1) ^ ((crc & 0x8000) ? 0x1021 : 0);
    }
    return crc == get16(p + 8);
}

static bool decode(const uint8_t *p, unsigned len, char *name)
{
    if (len < 2 || (*p != 8 && *p != 16))
        return false;
    unsigned stride = *p / 8;
    uint16_t units[FS_NAME_MAX] = {0};
    if ((len - 1) % stride || (len - 1) / stride >= FS_NAME_MAX)
        return false;
    for (unsigned i = 1; i < len; i += stride) {
        unsigned u = stride == 1 ? p[i] : (p[i] << 8) | p[i + 1];
        if (!u)
            return false;
        units[(i - 1) / stride] = u;
    }
    return fs_utf16_name(units, name) && strcmp(name, ".") && strcmp(name, "..");
}

static fs_result_t file_entry(mount_t *m, uint32_t id, fs_node_t *n)
{
    udf_t *v = m->data;
    uint8_t *p = v->entry;
    if (id >= v->blocks || !block_read(m->device, (uint64_t)v->start + id, p, 1))
        return FS_ERR_IO;
    unsigned tag = get16(p), head = tag == FE ? 176 : 216;
    if ((tag != FE && tag != EFE) || !valid(p, SECTOR, id, head))
        return FS_ERR_CORRUPT;
    unsigned ea = get32(p + head - 8), len = get32(p + head - 4), mode = p[34] & 7;
    if (ea > SECTOR - head || len > SECTOR - head - ea ||
        head + ea + len > 16u + get16(p + 10))
        return FS_ERR_CORRUPT;
    if ((p[27] != 4 && p[27] != 5) || mode == 2 || mode > 3)
        return FS_ERR_UNSUPPORTED;
    n->type = p[27] == 4 ? FS_DIR : FS_FILE;
    n->size = get32(p + 56) | (uint64_t)get32(p + 60) << 32;
    n->vnode.id = id;
    n->readonly = true;
    if (mode == 3)
        return len == n->size ? FS_OK : FS_ERR_CORRUPT;
    unsigned stride = mode ? 16 : 8;
    if (len % stride)
        return FS_ERR_CORRUPT;
    uint64_t total = 0;
    for (unsigned i = 0; i < len; i += stride) {
        const uint8_t *a = p + head + ea + i;
        unsigned bytes = get32(a), at = get32(a + 4);
        if (bytes >> 30 || (mode && get16(a + 8)))
            return FS_ERR_UNSUPPORTED;
        if (!bytes || at >= v->blocks || (bytes - 1) / SECTOR >= v->blocks - at)
            return FS_ERR_CORRUPT;
        total += bytes;
    }
    return total >= n->size ? FS_OK : FS_ERR_CORRUPT;
}

static fs_result_t read_data(const fs_node_t *n, uint64_t off, void *out, size_t len, uint32_t *where)
{
    mount_t *m = n->vnode.mount;
    udf_t *v = m->data;
    fs_node_t check = {0};
    fs_result_t r = file_entry(m, n->vnode.id, &check);
    if (r || check.size != n->size || check.type != n->type ||
        off > n->size || len > n->size - off)
        return r ?: FS_ERR_CORRUPT;
    uint8_t *p = v->entry;
    unsigned h = get16(p) == FE ? 176 : 216, mode = p[34] & 7;
    uint8_t *a = p + h + get32(p + h - 8);
    if (mode == 3) {
        if (where)
            *where = n->vnode.id;
        memcpy(out, a + off, len);
        return FS_OK;
    }
    for (; len; a += mode ? 16 : 8) {
        unsigned bytes = get32(a), at = get32(a + 4);
        if (off >= bytes) {
            off -= bytes;
            continue;
        }
        if (where) {
            *where = at + off / SECTOR;
            where = NULL;
        }
        unsigned count = bytes - off < len ? bytes - off : len;
        if (!block_bytes(m->device, ((uint64_t)v->start + at) * SECTOR + off, out, count))
            return FS_ERR_IO;
        off = 0;
        len -= count;
        out = (uint8_t *)out + count;
    }
    return FS_OK;
}

static fs_result_t next_udf(const fs_node_t *dir, fs_iter_t *it)
{
    uint8_t rec[512];
    while (it->pos < dir->size) {
        uint32_t where;
        fs_result_t r = read_data(dir, it->pos, rec, 38, &where);
        if (r)
            return r;
        unsigned skip = get16(rec + 36), len = (38 + skip + rec[19] + 3) & ~3u;
        if (len > sizeof(rec))
            return FS_ERR_UNSUPPORTED;
        r = read_data(dir, it->pos + 38, rec + 38, len - 38, NULL);
        if (r || get16(rec) != FID || !valid(rec, len, where, len))
            return r ?: FS_ERR_CORRUPT;
        it->pos += len;
        if (rec[18] & 12) /* Deleted or parent. */
            continue;
        if (get16(rec + 28) || get32(rec + 20) != SECTOR)
            return FS_ERR_UNSUPPORTED;
        if (!decode(rec + 38 + skip, rec[19], it->entry.name))
            return FS_ERR_NAMETOOLONG;
        return file_entry(dir->vnode.mount, get32(rec + 24), &it->entry);
    }
    return FS_ERR_NOENT;
}

static fs_result_t mount_udf(mount_t *m)
{
    block_device_t *d = m->device;
    if (d->sector_size != SECTOR || d->sector_count <= 256)
        return FS_ERR_FORMAT;
    uint8_t sig[7];
    bool begin = false, found = false;
    for (unsigned i = 16; i < 80; i++) {
        if (!block_bytes(d, i * SECTOR, sig, sizeof(sig)))
            return FS_ERR_IO;
        if (!memcmp(sig + 1, "BEA01", 5))
            begin = true;
        else if (begin && (!memcmp(sig + 1, "NSR02", 5) || !memcmp(sig + 1, "NSR03", 5))) {
            found = true;
            break;
        } else if (!sig[1])
            break;
    }
    if (!found)
        return FS_ERR_FORMAT;
    if (m->writable)
        return FS_ERR_ROFS;
    udf_t *v = kcalloc(1, sizeof(*v));
    if (!v)
        return FS_ERR_NOMEM;
    m->data = v;
    uint8_t *p = v->entry;
    if (!block_read(d, 256, p, 1) || get16(p) != ANCHOR || !valid(p, SECTOR, 256, 32))
        return FS_ERR_CORRUPT;
    unsigned base = get32(p + 20), len = get32(p + 16);
    unsigned partition = UINT32_MAX, map = UINT32_MAX, fsd = UINT32_MAX;
    if (!len || len % SECTOR || len > 256 * SECTOR || base >= d->sector_count ||
        len / SECTOR > d->sector_count - base)
        return FS_ERR_CORRUPT;
    for (unsigned i = 0; i < len / SECTOR; i++) {
        if (!block_read(d, base + i, p, 1))
            return FS_ERR_IO;
        unsigned tag = get16(p);
        if (!valid(p, SECTOR, base + i, tag == LVD ? 446 : tag == PD ? 196 : 16))
            return FS_ERR_CORRUPT;
        if (tag == END)
            break;
        if (tag == PD) {
            if (partition != UINT32_MAX)
                return FS_ERR_UNSUPPORTED;
            partition = get16(p + 22);
            v->start = get32(p + 188);
            v->blocks = get32(p + 192);
        } else if (tag == LVD) {
            if (get32(p + 212) != SECTOR || get32(p + 264) != 6 || get32(p + 268) != 1 ||
                p[440] != 1 || p[441] != 6 || get16(p + 256))
                return FS_ERR_UNSUPPORTED;
            map = get16(p + 444);
            fsd = get32(p + 252);
            if (p[211] < 128)
                decode(p + 84, p[211], m->label);
        }
    }
    if (map != partition || fsd >= v->blocks || (uint64_t)v->start + v->blocks > d->sector_count ||
        !block_read(d, (uint64_t)v->start + fsd, p, 1) || get16(p) != FSD ||
        !valid(p, SECTOR, fsd, 416) || get16(p + 408) || get32(p + 400) != SECTOR)
        return FS_ERR_CORRUPT;
    fs_result_t r = file_entry(m, get32(p + 404), m->root);
    return r ?: (m->root->type == FS_DIR ? FS_OK : FS_ERR_CORRUPT);
}

static int transfer_udf(fs_node_t *n, fs_cursor_t *c, uint64_t off, void *buf, size_t len, bool write)
{
    (void)c;
    if (write)
        return -FS_ERR_ROFS;
    fs_result_t r = read_data(n, off, buf, len, NULL);
    return r ? -(int)r : (int)len;
}

static void unmount_udf(mount_t *m) { kfree(m->data); }

const filesystem_t udf_fs = {
    .name = "udf", .mount = mount_udf, .unmount = unmount_udf,
    .next = next_udf, .transfer = transfer_udf
};
