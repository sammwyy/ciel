#include <ciel/fat.h>
#include <ciel/printf.h>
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
    unsigned expected = 0, sum = 0, count = 0;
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
                count = expected = order;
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
        else
            n->long_slots = count;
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
    for (unsigned i = 0; name[i]; i++)
        if (name[i] < 32 || name[i] > 126 || strchr(":*?\"<>|\\/", name[i]) ||
            (!name[i + 1] && (name[i] == ' ' || name[i] == '.')))
            return FS_ERR_INVAL;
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
    unsigned len = strlen(name), parts = (len + 12) / 13;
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
            put16(raw + slots[j], at > len ? 0xffff : name[at]);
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
