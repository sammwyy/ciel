#include <ciel/fat.h>
#include <ciel/string.h>
#include <ciel/vfat.h>

static const uint8_t slots[] = {1,3,5,7,9,14,16,18,20,22,24,28,30};

static uint8_t checksum(const uint8_t *name)
{
    uint8_t sum = 0;
    for (unsigned i = 0; i < 11; i++)
        sum = ((sum & 1) << 7) + (sum >> 1) + name[i];
    return sum;
}

static void short_name(char *out, const uint8_t *raw)
{
    for (unsigned i = 0; i < 11; i++) {
        if (raw[i] == ' ')
            continue;
        if (i == 8)
            *out++ = '.';
        uint8_t ch = raw[i];
        if (ch >= 'A' && ch <= 'Z' && (raw[12] & (i < 8 ? 8 : 16)))
            ch += 32;
        *out++ = ch;
    }
    *out = 0;
}

fs_result_t vfat_next(const fs_node_t *dir, fs_iter_t *it)
{
    mount_t *m = dir->vnode.mount;
    fs_node_t *n = &it->entry;
    unsigned expected = 0, sum = 0;
    bool valid = false;
    for (;;) {
        uint8_t rec[32];
        uint64_t offset;
        fs_result_t r = fat_position(dir, &it->cursor, it->pos, &offset, false);
        if (r)
            return r;
        if (!block_bytes(m->device, offset, rec, 32))
            return FS_ERR_IO;
        it->pos += 32;
        if (!rec[0])
            return FS_ERR_NOENT;
        if (rec[0] == 0xe5 || rec[0] == '.') {
            valid = false;
            continue;
        }
        if (rec[11] == 15) {
            unsigned order = rec[0] & 63;
            if (rec[0] & 64) {
                valid = true;
                expected = order;
                sum = rec[13];
                memset(n->name, 0, sizeof(n->name));
            }
            if (!order || expected != order || rec[13] != sum)
                valid = false;
            if (!valid)
                continue;
            expected--;
            for (unsigned i = 0; i < 13; i++) {
                unsigned ch = get16(rec + slots[i]), at = expected * 13 + i;
                if (!ch || ch == 0xffff)
                    break;
                if (at >= FS_NAME_MAX - 1 || ch < 32 || ch > 126 || ch == '/') {
                    valid = false;
                    break;
                }
                n->name[at] = ch;
            }
            continue;
        }
        if (rec[11] & 8) {
            valid = false;
            continue;
        }
        short_name(n->alias, rec);
        if (!valid || expected || checksum(rec) != sum || !*n->name)
            strlcpy(n->name, n->alias, sizeof(n->name));
        if (strchr(n->name, '/') || !*n->name || !strcmp(n->name, ".") || !strcmp(n->name, ".."))
            return FS_ERR_CORRUPT;
        n->location = offset;
        n->vnode.id = get16(rec + 26);
        if (((fat_t *)m->data)->width == 4)
            n->vnode.id |= (uint32_t)get16(rec + 20) << 16;
        n->type = rec[11] & 16 ? FS_DIR : FS_FILE;
        n->readonly = rec[11] & 1;
        n->size = get32(rec + 28);
        return FS_OK;
    }
}
