/* ISO 9660 with an optional Joliet supplementary descriptor. One extent per file.
 * Only a directory record and the shared sector cache are needed to walk it. */
#include <ciel/fs/storage.h>
#include <ciel/lib/string.h>

static bool both32(const uint8_t *p, uint32_t *out)
{
    memcpy(out, p, 4);
    return p[0] == p[7] && p[1] == p[6] && p[2] == p[5] && p[3] == p[4];
}

static fs_result_t record(mount_t *m, const uint8_t *r, fs_node_t *node)
{
    uint32_t lba, size;
    if (r[0] < 34 || r[1] || !both32(r + 2, &lba) || !both32(r + 10, &size) ||
        lba >= m->serial || size > (uint64_t)(m->serial - lba) * 2048)
        return FS_ERR_CORRUPT;
    if ((r[25] & 0x80) || r[26] || r[27])
        return FS_ERR_UNSUPPORTED;
    node->type = r[25] & 2 ? FS_DIR : FS_FILE;
    node->size = size;
    node->vnode.id = lba;
    node->readonly = true;
    return FS_OK;
}

static fs_result_t mount_iso(mount_t *m)
{
    if (m->device->sector_size != 2048 && !m->device->ciel_iso)
        return FS_ERR_FORMAT;
    uint64_t blocks = m->device->sector_count / (2048 / m->device->sector_size);
    if (m->writable)
        return FS_ERR_ROFS;
    uint8_t primary[190] = {0};
    for (unsigned i = 16; i < 80 && i < blocks; i++) {
        uint8_t d[190];
        if (!block_bytes(m->device, i * 2048, d, sizeof(d)))
            return FS_ERR_IO;
        if (memcmp(d + 1, "CD001\1", 6))
            return i == 16 ? FS_ERR_FORMAT : FS_ERR_CORRUPT;
        if (d[0] == 1) {
            memcpy(primary, d, sizeof(primary));
            continue;
        }
        if (d[0] == 255) {
            if (!primary[0])
                break;
            memcpy(d, primary, sizeof(primary));
        } else if (d[0] != 2 || memcmp(d + 88, "%/", 2) ||
                   (d[90] != '@' && d[90] != 'C' && d[90] != 'E'))
            continue;
        if (memcmp(d + 128, "\0\x08\x08\0", 4) ||
            !both32(d + 80, &m->serial) || m->serial > blocks ||
            !(d[181] & 2))
            return FS_ERR_CORRUPT;
        if (d[0] == 1)
            memcpy(m->label, d + 40, 32);
        else {
            m->joliet = true;
            for (unsigned j = 0; j < 16 && !d[40 + 2*j]; j++)
                m->label[j] = d[41 + 2*j];
        }
        return record(m, d + 156, m->root);
    }
    return FS_ERR_UNSUPPORTED;
}

static fs_result_t next_iso(const fs_node_t *dir, fs_iter_t *it)
{
    mount_t *m = dir->vnode.mount;
    while (it->pos < dir->size) {
        uint64_t pos = (uint64_t)dir->vnode.id * 2048 + it->pos;
        uint8_t r[255];
        if (!block_bytes(m->device, pos, r, 1))
            return FS_ERR_IO;
        if (!r[0]) {
            it->pos += 2048 - it->pos % 2048;
            continue;
        }
        if (r[0] < 34 || r[0] > 2048 - pos % 2048 || r[0] > dir->size - it->pos)
            return FS_ERR_CORRUPT;
        if (!block_bytes(m->device, pos + 1, r + 1, r[0] - 1))
            return FS_ERR_IO;
        it->pos += r[0];
        unsigned bytes = r[32];
        if (bytes == 1 && r[33] <= 1)
            continue;
        if (!bytes || (m->joliet && bytes % 2) || bytes + 33 > r[0])
            return FS_ERR_CORRUPT;
        char *name = it->entry.name;
        unsigned n = 0;
        if (!m->joliet && bytes >= 2 && r[33 + bytes - 2] == ';' && r[33 + bytes - 1] == '1') {
            bytes -= 2;
            if (bytes && r[33 + bytes - 1] == '.')
                bytes--;
            if (!bytes)
                return FS_ERR_CORRUPT;
        }
        for (unsigned j = 0; j < bytes; j += m->joliet ? 2 : 1) {
            unsigned ch = m->joliet ? r[33+j] << 8 | r[34+j] : r[33+j];
            if (ch < 32 || ch == '/' || (ch >= 0xd800 && ch < 0xe000))
                return FS_ERR_CORRUPT;
            if (n + 1 + (ch >= 128) + (ch >= 2048) >= FS_NAME_MAX)
                return FS_ERR_NAMETOOLONG;
            if (ch >= 2048)
                name[n++] = 0xe0 | (ch >> 12);
            if (ch >= 128)
                name[n++] = ch >= 2048 ? 0x80 | ((ch >> 6) & 63) : 0xc0 | (ch >> 6);
            name[n++] = ch < 128 ? ch : 0x80 | (ch & 63);
        }
        name[n] = 0;
        if (!strcmp(name, ".") || !strcmp(name, ".."))
            return FS_ERR_CORRUPT;
        it->entry.location = pos;
        it->recorded_date = fs_calendar_date(1900 + r[18], r[19], r[20]);
        it->entry.revision = (uint32_t)pos;
        return record(m, r, &it->entry);
    }
    return FS_ERR_NOENT;
}

static int transfer_iso(fs_node_t *node, fs_cursor_t *cursor, uint64_t off,
                        void *buf, size_t len, bool write)
{
    if (write)
        return -FS_ERR_ROFS;
    /* Keep small files hot, but do not evict the catalog and directories
     * while streaming a long track. ISO extents need no FAT chain cursor. */
    uint32_t *hint = cursor && node->size >= 32 * 1024 ? &cursor->index : NULL;
    block_device_t *dev = node->vnode.mount->device;
    uint64_t pos = (uint64_t)node->vnode.id * 2048 + off;
    /* A page-in already provides a contiguous destination. Avoid bouncing
     * complete sectors through a single streaming cache slot. */
    size_t whole = hint && !(pos % 2048) && len >= 4096 ? len / 2048 : 0;
    unsigned ratio = 2048 / dev->sector_size;
    for (size_t i = 0; i < whole; ) {
        size_t n = whole - i > 16 ? 16 : whole - i;
        if (!block_read(dev, (pos / 2048 + i) * ratio, (uint8_t *)buf + i * 2048, n * ratio))
            return -FS_ERR_IO;
        i += n;
    }
    size_t done = whole * 2048;
    if (done < len && !block_stream_bytes(dev, pos + done, (uint8_t *)buf + done,
                                          len - done, hint))
        return -FS_ERR_IO;
    return (int)len;
}

const filesystem_t iso9660_fs = {
    .name = "iso9660", .mount = mount_iso, .next = next_iso, .transfer = transfer_iso
};
