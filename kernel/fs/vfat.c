#include <ciel/fs/fat.h>
#include <ciel/lib/printf.h>
#include <ciel/lib/string.h>
#include <ciel/fs/vfat.h>

static const uint8_t slots[] = {1,3,5,7,9,14,16,18,20,22,24,28,30};

/* UTF-8 cannot use fewer bytes than UTF-16 code units. A longer disk name
 * can still be addressed by its complete short alias, never a prefix. */
static bool decode_name(const uint16_t *units, char *out)
{
    unsigned used = 0;
    for (unsigned i = 0; i < FS_NAME_MAX && units[i]; i++) {
        uint32_t ch = units[i];
        if (ch >= 0xd800 && ch < 0xdc00) {
            if (++i == FS_NAME_MAX || units[i] < 0xdc00 || units[i] >= 0xe000)
                return false;
            ch = 0x10000 + ((ch - 0xd800) << 10) + units[i] - 0xdc00;
        } else if (ch < 32 || ch == '/' || ch == '\\' || ch == 0xffff ||
                   (ch >= 0xdc00 && ch < 0xe000)) {
            return false;
        }
        unsigned n = ch < 128 ? 1 : ch < 2048 ? 2 : ch < 65536 ? 3 : 4;
        if (used + n >= FS_NAME_MAX)
            return false;
        for (unsigned j = n - 1; j; j--) {
            out[used + j] = 128 | (ch & 63);
            ch >>= 6;
        }
        out[used] = ch | (n == 1 ? 0 : n == 2 ? 192 : n == 3 ? 224 : 240);
        used += n;
    }
    out[used] = 0;
    return used != 0;
}

static unsigned encode_name(const char *name, uint16_t *units)
{
    const uint8_t *p = (const uint8_t *)name;
    unsigned used = 0;
    while (*p) {
        uint32_t ch = *p++;
        if (ch < 32 || (ch < 128 && strchr(":*?\"<>|\\/", ch)) ||
            (!*p && (ch == ' ' || ch == '.')))
            return 0;
        if (ch >= 128) {
            if (ch < 194 || ch > 244)
                return 0;
            unsigned n = ch < 224 ? 1 : ch < 240 ? 2 : 3;
            ch &= 63u >> n;
            for (unsigned i = 0; i < n; i++) {
                if ((*p & 192) != 128)
                    return 0;
                ch = (ch << 6) | (*p++ & 63);
            }
            if ((n == 2 && ch < 2048) || (n == 3 && ch < 65536) ||
                (ch >= 0xd800 && ch < 0xe000) || ch == 0xffff || ch > 0x10ffff)
                return 0;
        }
        if (ch >= 65536) {
            ch -= 65536;
            units[used++] = 0xd800 + (ch >> 10);
            ch = 0xdc00 + (ch & 1023);
        }
        units[used++] = ch;
    }
    units[used] = 0;
    return used;
}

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
    unsigned expected = 0, sum = 0, count = 0;
    uint16_t units[FS_NAME_MAX];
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
                valid = order && order <= 20;
                count = expected = order;
                sum = rec[13];
                memset(units, 0, sizeof(units));
            }
            if (!order || expected != order || rec[13] != sum || rec[12] || get16(rec + 26))
                valid = false;
            if (!valid)
                continue;
            expected--;
            for (unsigned i = 0; i < 13; i++) {
                unsigned ch = get16(rec + slots[i]), at = expected * 13 + i;
                if (at < FS_NAME_MAX)
                    units[at] = ch;
            }
            continue;
        }
        if (rec[11] & 8) {
            valid = false;
            continue;
        }
        short_name(n->alias, rec);
        if (valid && !expected && checksum(rec) == sum)
            n->long_slots = count;
        if (!n->long_slots || !decode_name(units, n->name))
            strlcpy(n->name, n->alias, sizeof(n->name));
        if (strchr(n->name, '/') || !*n->name || !strcmp(n->name, ".") || !strcmp(n->name, ".."))
            return FS_ERR_CORRUPT;
        n->location = offset;
        n->dir_offset = it->pos - 32;
        n->vnode.id = get16(rec + 26);
        if (((fat_t *)m->data)->width == 4)
            n->vnode.id |= (uint32_t)get16(rec + 20) << 16;
        n->type = rec[11] & 16 ? FS_DIR : FS_FILE;
        n->readonly = rec[11] & 1;
        n->size = get32(rec + 28);
        unsigned date = get16(rec + 24);
        it->recorded_date = fs_calendar_date(1980 + (date >> 9), (date >> 5) & 15, date & 31);
        return FS_OK;
    }
}

static void record(uint8_t *raw, const uint8_t *alias, bool dir, uint32_t first, uint32_t size)
{
    memset(raw, 0, 32);
    memcpy(raw, alias, 11);
    raw[11] = dir ? 16 : 32;
    put16(raw + 20, first >> 16);
    put16(raw + 26, first);
    put32(raw + 28, size);
}

static fs_result_t alias_for(fs_node_t *dir, const char *name, uint8_t *alias, char *text)
{
    const char *dot = strrchr(name, '.');
    for (unsigned seq = 1; seq < 1000000; seq++) {
        memset(alias, ' ', 11);
        char suffix[9];
        unsigned length = ksnprintf(suffix, sizeof(suffix), "~%u", seq);
        for (unsigned part = 0; part < 2; part++) {
            const char *p = part ? (dot ? dot + 1 : "") : name;
            unsigned start = part ? 8 : 0, end = part ? 11 : 8 - length;
            while (*p && p != dot && start < end) {
                char ch = *p++;
                if (ch >= 'a' && ch <= 'z')
                    ch -= 32;
                alias[start++] = (ch >= 'A' && ch <= 'Z') ||
                                 (ch >= '0' && ch <= '9') ? ch : '_';
            }
            if (!part)
                memcpy(alias + start, suffix, length);
        }
        short_name(text, alias);
        fs_node_t *other;
        fs_result_t r = fs_lookup(dir, text, &other);
        if (r == FS_ERR_NOENT)
            return FS_OK;
        if (r)
            return r;
    }
    return FS_ERR_NOSPACE;
}

static fs_result_t insert(fs_node_t *dir, fs_node_t *node, const char *name)
{
    uint8_t raw[32], alias[32] = {0};
    mount_t *m = dir->vnode.mount;
    uint16_t units[FS_NAME_MAX];
    unsigned len = encode_name(name, units), parts = (len + 12) / 13;
    if (!len)
        return FS_ERR_INVAL;
    fs_result_t r = alias_for(dir, name, alias, node->alias);
    if (r)
        return r;
    fs_cursor_t cursor = {0};
    unsigned free_count = 0;
    uint64_t pos = 0, disk;
    for (;; pos += 32) {
        r = fat_position(dir, &cursor, pos, &disk, true);
        if (r)
            return r == FS_ERR_NOENT ? FS_ERR_NOSPACE : r;
        if (!block_bytes(m->device, disk, raw, 1))
            return FS_ERR_IO;
        free_count = !raw[0] || raw[0] == 0xe5 ? free_count + 1 : 0;
        if (free_count > parts)
            break;
    }
    node->dir_offset = pos;
    node->long_slots = parts;
    node->location = disk;
    for (unsigned i = parts; i; i--) {
        memset(raw, 0xff, sizeof(raw));
        raw[0] = i | (i == parts ? 64 : 0);
        raw[11] = 15;
        raw[12] = raw[26] = raw[27] = 0;
        raw[13] = checksum(alias);
        for (unsigned j = 0; j < 13; j++) {
            unsigned at = (i - 1) * 13 + j;
            put16(raw + slots[j], at > len ? 0xffff : units[at]);
        }
        if ((r = fat_position(dir, &cursor, pos - i * 32, &disk, false)) ||
            (r = fat_store(m, disk, raw, sizeof(raw))))
            return r;
    }
    record(raw, alias, node->type == FS_DIR, node->vnode.id, node->size);
    return fat_store(m, node->location, raw, sizeof(raw));
}

fs_result_t vfat_create(fs_node_t *dir, fs_node_t *node)
{
    mount_t *m = dir->vnode.mount;
    fs_result_t r;
    if (node->type == FS_DIR) {
        uint32_t cluster;
        if ((r = fat_allocate(m, 0, &cluster)))
            return r;
        node->vnode.id = cluster;
        uint8_t dots[64];
        record(dots, (const uint8_t *)".          ", true, cluster, 0);
        record(dots + 32, (const uint8_t *)"..         ", true,
               dir == m->root ? 0 : dir->vnode.id, 0);
        fs_cursor_t c = {0};
        uint64_t disk;
        if ((r = fat_position(node, &c, 0, &disk, false)) ||
            (r = fat_store(m, disk, dots, sizeof(dots))))
            return r;
    }
    r = insert(dir, node, node->name);
    if (r && node->vnode.id)
        fat_free(m, node->vnode.id);
    return r;
}

static fs_result_t erase(fs_node_t *node)
{
    fs_cursor_t c = {0};
    for (unsigned i = 0; i <= node->long_slots; i++) {
        uint64_t disk;
        fs_result_t r = fat_position(node->parent, &c, node->dir_offset - i * 32, &disk, false);
        if (r || (r = fat_store(node->vnode.mount, disk, "\xe5", 1)))
            return r;
    }
    return FS_OK;
}

fs_result_t vfat_remove(fs_node_t *node)
{
    if (node->type == FS_DIR) {
        fs_iter_t it = {0};
        if (fs_next(node, &it))
            return FS_ERR_NOTEMPTY;
        if (it.error != FS_ERR_NOENT)
            return it.error;
    }
    fs_result_t r = erase(node);
    return r ?: fat_free(node->vnode.mount, node->vnode.id);
}

fs_result_t vfat_rename(fs_node_t *node, fs_node_t *dir, const char *name)
{
    fs_node_t target = *node;
    fs_result_t r = insert(dir, &target, name);
    if (r)
        return r;
    if (node->type == FS_DIR && dir != node->parent) {
        mount_t *m = node->vnode.mount;
        fs_cursor_t c = {0};
        uint64_t disk;
        uint8_t dot[32];
        record(dot, (const uint8_t *)"..         ", true,
               dir == m->root ? 0 : dir->vnode.id, 0);
        if ((r = fat_position(node, &c, 32, &disk, false)) ||
            (r = fat_store(m, disk, dot, sizeof(dot))))
            return r;
    }
    if ((r = erase(node)))
        return r;
    *node = target;
    return FS_OK;
}
