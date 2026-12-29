/* Managed NTFS: one contiguous run per stream. Large directories use an
 * internal INDX block followed by sorted leaves in the same allocation. */
#include "ntfs.h"
#include <ciel/fs/fat.h>
#include <ciel/lib/string.h>
#include <ciel/mm/heap.h>

enum { PAGE = 4096, RECORD = 1024, FIRST = 64, MAX_INDEX = 12,
       FN = 176, ROOT = 5, ROOT_INDEX = 2053, DIR = 0x10000000 };
#define TRY(call) do { fs_result_t err_ = (call); if (err_) return err_; } while (0)

typedef struct {
    uint64_t ref, parent, size;
    uint32_t start, count;
    bool dir;
    uint8_t key[66 + FS_NAME_MAX*2];
} item_t;

static void set64(uint8_t *p, uint64_t n) { memcpy(p, &n, 8); }
static uint64_t get64(const uint8_t *p) { return get32(p) | (uint64_t)get32(p + 4) << 32; }
static unsigned align8(unsigned n) { return (n + 7) & ~7u; }
static uint64_t parent_id(uint64_t ref) { return ref == ROOT ? ROOT | (5ULL << 48) : ref; }
static bool bit(const uint8_t *p, unsigned n) { return p[n / 8] & (1 << (n % 8)); }
static void toggle(uint8_t *p, unsigned n) { p[n / 8] ^= 1 << (n % 8); }

static void protect(uint8_t *p, unsigned size, unsigned offset, uint16_t seq)
{
    put16(p + 4, offset);
    put16(p + 6, size / 512 + 1);
    put16(p + offset, seq + 1u >= 65535 ? 1 : seq + 1);
    for (unsigned i = 1; i <= size / 512; i++) {
        uint8_t *tail = p + i*512 - 2;
        put16(p + offset + 2*i, get16(tail));
        put16(tail, get16(p + offset));
    }
}

static void attr(uint8_t *a, unsigned type, unsigned len, unsigned instance)
{
    put32(a, type);
    put32(a + 4, len);
    put16(a + 14, instance);
    if (type >= 0x90) {
        a[9] = 4;
        unsigned offset = type == 0xa0 ? 64 : 24;
        put16(a + 10, offset);
        memcpy(a + offset, "$\0I\0" "3\0" "0\0", 8);
    }
}

static void resident(uint8_t *a, unsigned type, unsigned bytes, unsigned instance)
{
    unsigned off = type >= 0x90 ? 32 : 24;
    attr(a, type, align8(off + bytes), instance);
    put32(a + 16, bytes);
    put16(a + 20, off);
}

static void run(uint8_t *a, const item_t *item, unsigned instance)
{
    unsigned off = item->dir ? 72 : 64;
    attr(a, item->dir ? 0xa0 : 0x80, off + 16, instance);
    a[8] = 1;
    set64(a + 24, item->count - 1);
    put16(a + 32, off);
    set64(a + 40, (uint64_t)item->count * PAGE);
    set64(a + 48, item->size);
    set64(a + 56, item->size);
    a[off] = 0x44;
    put32(a + off + 1, item->count);
    put32(a + off + 5, item->start);
}

static void pack(uint8_t *r, item_t *item, uint16_t seq)
{
    uint8_t *key = item->key;
    set64(key, item->parent);
    set64(key + 40, item->dir ? 0 : (uint64_t)item->count * PAGE);
    set64(key + 48, item->dir ? 0 : item->size);
    put32(key + 56, item->dir ? DIR : 32);
    memset(r, 0, RECORD);
    memcpy(r, "FILE", 4);
    put16(r + 16, item->ref >> 48);
    put16(r + 18, 1);
    put16(r + 20, 56);
    put16(r + 22, item->dir ? 3 : 1);
    put32(r + 28, RECORD);
    put16(r + 40, item->dir ? 5 : 3);
    put32(r + 44, item->ref);
    resident(r + 56, 0x10, 72, 0);
    memcpy(r + 80, key + 8, 32);
    put32(r + 112, item->dir ? 0 : 32);
    put32(r + 132, 0x100); /* $Secure's standard data-volume descriptor */
    unsigned len = 66 + key[64]*2;
    resident(r + 152, 0x30, len, 1);
    r[174] = 1;
    memcpy(r + FN, key, len);
    uint8_t *a = r + FN + align8(len);
    if (item->dir) {
        resident(a, 0x90, 56, 2);
        put32(a + 32, 0x30);
        put32(a + 36, 1);
        put32(a + 40, PAGE);
        a[44] = 1;
        put32(a + 48, 16);
        put32(a + 52, 40);
        put32(a + 56, 40);
        a[60] = 1;
        put16(a + 72, 24);
        put16(a + 76, 3);
        run(a + 88, item, 3);
        resident(a + 176, 0xb0, 8, 4);
        set64(a + 208, (1ULL << item->count) - 1);
        a += 216;
    } else if (item->count) {
        run(a, item, 2);
        a += 80;
    } else {
        resident(a, 0x80, 0, 2);
        a += 24;
    }
    put32(a, UINT32_MAX);
    put32(r + 24, a + 8 - r);
    protect(r, RECORD, 48, seq);
}

static fs_result_t read_item(mount_t *m, uint64_t ref, item_t *item)
{
    ntfs_t *v = m->data;
    uint64_t id = ref & 0xffffffffffffULL;
    uint8_t *r = v->record;
    if (id < FIRST || id >= v->records)
        return FS_ERR_UNSUPPORTED;
    if (!ntfs_bytes(m, 4*PAGE + id*RECORD, r, RECORD))
        return FS_ERR_IO;
    uint16_t seq = get16(r + 48);
    if (!ntfs_fixup(r, RECORD, "FILE") || !get16(r + 16) ||
        ((ref >> 48) && (ref >> 48) != get16(r + 16)) ||
        !r[FN + 64] || r[FN + 64] >= FS_NAME_MAX)
        return FS_ERR_CORRUPT;
    item->ref = id | (uint64_t)get16(r + 16) << 48;
    item->dir = !!(r[22] & 2);
    item->parent = get64(r + FN);
    unsigned len = 66 + 2*r[FN + 64];
    memcpy(item->key, r + FN, len);
    const uint8_t *a = r + FN + align8(len) + (item->dir ? 88 : 0);
    unsigned pos = item->dir ? 72 : 64;
    item->size = a[8] ? get64(a + 48) : 0;
    item->count = a[8] ? get32(a + pos + 1) : 0;
    item->start = a[8] ? get32(a + pos + 5) : 0;
    if ((item->dir && (!item->size || item->size % PAGE || item->count > MAX_INDEX)) ||
        item->size > v->clusters * PAGE || item->count != (item->size + PAGE - 1) / PAGE ||
        (item->count && (item->start < v->first_data || (uint64_t)item->start + item->count > v->clusters)))
        return FS_ERR_CORRUPT;
    /* Fail closed if a foreign writer added attributes or changed the
     * mapping, security ID, record shape, or the number of links. */
    uint8_t check[RECORD];
    pack(check, item, seq - 1);
    if (!ntfs_fixup(check, RECORD, "FILE") || memcmp(check, r, RECORD))
        return FS_ERR_UNSUPPORTED;
    return FS_OK;
}

static fs_result_t store_item(mount_t *m, item_t *item, bool erase)
{
    uint8_t *page;
    unsigned id = item->ref;
    TRY(ntfs_page(m, 4 + id / 4, &page));
    uint8_t *r = page + (id % 4) * RECORD;
    uint16_t seq = get16(r + 48);
    if (erase) {
        memset(r, 0, RECORD);
        memcpy(r, "FILE", 4);
        uint16_t generation = (item->ref >> 48) + 1;
        put16(r + 16, generation ?: 1);
        put16(r + 20, 56);
        put32(r + 24, 64);
        put32(r + 28, RECORD);
        put32(r + 44, id);
        put32(r + 56, UINT32_MAX);
        protect(r, RECORD, 48, seq);
    } else
        pack(r, item, seq);
    return FS_OK;
}

static bool valid_index(uint8_t *p, unsigned vcn, unsigned children)
{
    unsigned tail = children ? 24 : 16, child = 1;
    if (!ntfs_fixup(p, PAGE, "INDX") || get16(p + 4) != 40 || get64(p + 16) != vcn ||
        get32(p + 24) != 40 || get32(p + 32) != PAGE - 24 || p[36] != !!children ||
        get32(p + 28) < 40 + tail || get32(p + 28) > PAGE - 24)
        return false;
    unsigned end = get32(p + 28) + 24, pos = 64;
    while (end - pos > tail) {
        const uint8_t *e = p + pos;
        unsigned len = get16(e + 8);
        if (len < 88 || len > end - pos - tail || get16(e + 12) != !!children ||
            !e[80] || (vcn && e[80] >= FS_NAME_MAX) || get16(e + 10) != 66 + e[80]*2 ||
            len != align8(82 + e[80]*2) + tail - 16 ||
            (children && get64(e + len - 8) != child++))
            return false;
        pos += len;
    }
    return end - pos == tail && get16(p + pos + 8) == tail &&
           get16(p + pos + 12) == 2 + !!children &&
           (!children || (child == children && get64(p + pos + 16) == child));
}

static fs_result_t compare(mount_t *m, const uint8_t *a, const uint8_t *b, int *order)
{
    /* NTFS collates names with the volume's $UpCase file, not ASCII. */
    for (unsigned i = 0; i < a[64] && i < b[64]; i++) {
        unsigned x = get16(a + 66 + i*2), y = get16(b + 66 + i*2);
        if (x == y)
            continue;
        uint16_t u, v;
        if (!ntfs_bytes(m, 2121*PAGE + x*2, &u, 2) || !ntfs_bytes(m, 2121*PAGE + y*2, &v, 2))
            return FS_ERR_IO;
        if (u != v) {
            *order = (int)u - v;
            return FS_OK;
        }
    }
    *order = a[64] - b[64];
    return FS_OK;
}

enum { INSERT, UPDATE, ERASE };

static fs_result_t edit_keys(mount_t *m, item_t *item, unsigned op, uint8_t *p,
                             unsigned *bytes, unsigned capacity)
{
    unsigned end = *bytes, pos = 0;
    unsigned keylen = 66 + 2*item->key[64], len = align8(keylen + 16);
    while (pos < end) {
        if (op != INSERT) {
            if (get64(p + pos) == item->ref)
                break;
        } else {
            int order;
            TRY(compare(m, item->key, p + pos + 16, &order));
            if (!order)
                return FS_ERR_EXIST;
            if (order < 0)
                break;
        }
        pos += get16(p + pos + 8);
    }
    uint8_t *e = p + pos;
    if (op == INSERT) {
        if (len > capacity - end)
            return FS_ERR_NOSPACE;
        memmove(e + len, e, end - pos);
        memset(e, 0, len);
        set64(e, item->ref);
        put16(e + 8, len);
        put16(e + 10, keylen);
        end += len;
    } else if (pos == end || get16(e + 10) != keylen ||
               memcmp(e + 16 + 64, item->key + 64, keylen - 64))
        return FS_ERR_CORRUPT;
    if (op == ERASE) {
        memmove(e, e + len, end - pos - len);
        end -= len;
        memset(p + end, 0, len);
    } else
        memcpy(e + 16, item->key, keylen);
    *bytes = end;
    return FS_OK;
}

static fs_result_t claim(mount_t *m, unsigned start, unsigned count, bool allocate)
{
    ntfs_t *v = m->data;
    while (count) {
        uint8_t *p;
        TRY(ntfs_page(m, v->bitmap + start / 32768, &p));
        unsigned off = start % 32768, n = count > 32768 - off ? 32768 - off : count;
        for (unsigned i = off; i < off + n; i++) {
            if (bit(p, i) == allocate)
                return FS_ERR_CORRUPT;
            toggle(p, i);
        }
        start += n;
        count -= n;
    }
    return FS_OK;
}

static fs_result_t available(mount_t *m, unsigned start, unsigned need, unsigned *found)
{
    ntfs_t *v = m->data;
    unsigned free = 0;
    for (unsigned i = start; i < v->clusters; i++) {
        if (i == start || !(i % 32768))
            if (!ntfs_bytes(m, (v->bitmap + i / 32768)*PAGE, v->index, PAGE))
                return FS_ERR_IO;
        if (bit(v->index, i % 32768)) {
            if (start != v->first_data)
                return FS_ERR_NOSPACE;
            free = 0;
        } else if (++free == need) {
            *found = i + 1 - need;
            return FS_OK;
        }
    }
    return FS_ERR_NOSPACE;
}

static void start_index(uint8_t *p, unsigned vcn)
{
    memset(p, 0, PAGE);
    memcpy(p, "INDX", 4);
    set64(p + 16, vcn);
    put32(p + 24, 40);
    put32(p + 32, PAGE - 24);
}

static void end_index(uint8_t *p, unsigned pos, unsigned child, unsigned seq)
{
    unsigned len = child ? 24 : 16;
    p[36] = !!child;
    put32(p + 28, pos + len - 24);
    memset(p + pos, 0, PAGE - pos);
    put16(p + pos + 8, len);
    put16(p + pos + 12, child ? 3 : 2);
    if (child)
        set64(p + pos + 16, child);
    protect(p, PAGE, 40, seq);
}

/* Structural edits only. Keep the original allocation until all keys
 * have been read. The redo transaction publishes the new tree, bitmap
 * and directory record together. Parent separators are real file keys. */
static fs_result_t rebuild(mount_t *m, item_t *dir, item_t *item, unsigned op,
                           uint8_t *top, uint8_t *keys)
{
    ntfs_t *v = m->data;
    unsigned used = 0, sep = 64;
    if (dir->count == 1) {
        used = get32(top + 28) - 56;
        memcpy(keys, top + 64, used);
    }
    for (unsigned i = 1; i < dir->count; i++) {
        if (!ntfs_bytes(m, (uint64_t)(dir->start + i) * PAGE, v->index, PAGE) ||
            !valid_index(v->index, i, 0))
            return FS_ERR_CORRUPT;
        unsigned n = get32(v->index + 28) - 56;
        memcpy(keys + used, v->index + 64, n);
        used += n;
        if (i + 1 < dir->count) {
            unsigned len = get16(top + sep + 8) - 8;
            memcpy(keys + used, top + sep, len);
            put16(keys + used + 8, len);
            put16(keys + used + 12, 0);
            used += len;
            sep += len + 8;
        }
    }
    TRY(edit_keys(m, item, op, keys, &used, dir->count * PAGE + 256));
    unsigned pivot[MAX_INDEX], leaves = 1, start = 0;
    for (unsigned pos = 0; pos < used; ) {
        unsigned n = get16(keys + pos + 8);
        if (pos + n - start > PAGE - 80) {
            if (++leaves >= MAX_INDEX)
                return FS_ERR_NOSPACE;
            /* Leave room on both sides, including the last leaf. */
            unsigned cut = start;
            while (cut - start < (PAGE - 80) * 3 / 4)
                cut += get16(keys + cut + 8);
            pivot[leaves - 2] = cut;
            start = cut + get16(keys + cut + 8);
        }
        pos += n;
    }
    unsigned count = leaves == 1 ? 1 : leaves + 1;
    if (count != dir->count) {
        TRY(claim(m, dir->start, dir->count, false));
        TRY(available(m, v->first_data, count, &dir->start));
        TRY(claim(m, dir->start, count, true));
        dir->count = count;
        dir->size = count * PAGE;
        TRY(store_item(m, dir, false));
    }
    uint8_t *branch;
    TRY(ntfs_page(m, dir->start, &branch));
    start_index(branch, 0);
    if (count == 1) {
        memcpy(branch + 64, keys, used);
        end_index(branch, 64 + used, 0, 0);
        return FS_OK;
    }
    sep = 64;
    start = 0;
    for (unsigned i = 0; i < leaves; i++) {
        uint8_t *leaf;
        TRY(ntfs_page(m, dir->start + i + 1, &leaf));
        start_index(leaf, i + 1);
        unsigned cut = i + 1 < leaves ? pivot[i] : used;
        memcpy(leaf + 64, keys + start, cut - start);
        end_index(leaf, 64 + cut - start, 0, 0);
        if (cut == used)
            break;
        unsigned n = get16(keys + cut + 8);
        if (sep + n + 8 + 24 > PAGE)
            return FS_ERR_NOSPACE;
        memcpy(branch + sep, keys + cut, n);
        put16(branch + sep + 8, n + 8);
        put16(branch + sep + 12, 1);
        set64(branch + sep + n, i + 1);
        sep += n + 8;
        start = cut + n;
    }
    end_index(branch, sep, leaves, 0);
    return FS_OK;
}

static fs_result_t edit_index(mount_t *m, item_t *item, unsigned op)
{
    ntfs_t *v = m->data;
    item_t dir = {.start = ROOT_INDEX, .count = 1};
    if (item->parent != parent_id(ROOT)) {
        TRY(read_item(m, item->parent, &dir));
        if (!dir.dir)
            return FS_ERR_NOTDIR;
    }
    uint8_t *top;
    TRY(ntfs_page(m, dir.start, &top));
    if (!valid_index(top, 0, dir.count - 1))
        return FS_ERR_CORRUPT;
    if (dir.count == 1) {
        unsigned bytes = get32(top + 28) - 56;
        fs_result_t r = edit_keys(m, item, op, top + 64, &bytes, PAGE - 80);
        if (!r)
            end_index(top, bytes + 64, 0, get16(top + 40));
        if (r != FS_ERR_NOSPACE || !dir.dir || v->records == 256)
            return r;
    } else if (op == UPDATE) {
        /* File growth changes the key's size, never its sort position. */
        for (unsigned i = 0; i < dir.count; i++) {
            uint8_t *p = top;
            if (i) {
                p = v->index;
                if (!ntfs_bytes(m, (uint64_t)(dir.start + i) * PAGE, p, PAGE) || !valid_index(p, i, 0))
                    return FS_ERR_CORRUPT;
            }
            unsigned end = 24 + get32(p + 28) - (i ? 16 : 24);
            for (unsigned pos = 64; pos < end; pos += get16(p + pos + 8)) {
                if (get64(p + pos) != item->ref)
                    continue;
                unsigned len = 66 + item->key[64] * 2;
                if (get16(p + pos + 10) != len || memcmp(p + pos + 80, item->key + 64, len - 64))
                    return FS_ERR_CORRUPT;
                memcpy(p + pos + 16, item->key, len);
                protect(p, PAGE, 40, get16(p + 40));
                if (i) {
                    uint8_t *page;
                    TRY(ntfs_page(m, dir.start + i, &page));
                    memcpy(page, p, PAGE);
                    protect(top, PAGE, 40, get16(top + 40));
                }
                return FS_OK;
            }
        }
        return FS_ERR_CORRUPT;
    }
    uint8_t *keys = kmalloc(dir.count * PAGE + 256);
    if (!keys)
        return FS_ERR_NOMEM;
    fs_result_t r = rebuild(m, &dir, item, op, top, keys);
    kfree(keys);
    return r;
}

static fs_result_t set_name(item_t *item, fs_node_t *dir, const char *name)
{
    uint16_t units[FS_NAME_MAX];
    unsigned chars = fs_encode_utf16(name, units);
    if (!chars || name[0] == '$')
        return FS_ERR_INVAL;
    item->key[64] = chars;
    item->key[65] = 1;
    memcpy(item->key + 66, units, chars * 2);
    item->parent = parent_id(dir->vnode.id);
    return FS_OK;
}

static fs_result_t create(fs_node_t *dir, fs_node_t *n)
{
    mount_t *m = dir->vnode.mount;
    ntfs_t *v = m->data;
    item_t item = {.dir = n->type == FS_DIR};
    TRY(set_name(&item, dir, n->name));
    uint8_t *bits;
    TRY(ntfs_page(m, 2, &bits));
    unsigned id = FIRST;
    while (id < v->records && bit(bits, id))
        id++;
    if (id == v->records)
        return FS_ERR_NOSPACE;
    uint8_t *page;
    TRY(ntfs_page(m, 4 + id / 4, &page));
    uint8_t *r = page + id % 4 * RECORD;
    if (memcmp(r, "FILE", 4) || get16(r + 22) || !get16(r + 16))
        return FS_ERR_CORRUPT;
    item.ref = id | (uint64_t)get16(r + 16) << 48;
    toggle(bits, id);
    for (unsigned i = 8; i < 40; i += 8)
        set64(item.key + i, 116444736000000000ULL + (uint64_t)fs_clock_ms() * 10000);
    if (item.dir) {
        item.size = PAGE;
        item.count = 1;
        TRY(available(m, v->first_data, 1, &item.start));
        TRY(claim(m, item.start, 1, true));
        TRY(ntfs_page(m, item.start, &page));
        start_index(page, 0);
        end_index(page, 64, 0, 0);
    }
    TRY(store_item(m, &item, false));
    TRY(edit_index(m, &item, INSERT));
    n->vnode.id = item.ref;
    return FS_OK;
}

fs_result_t ntfs_create(fs_node_t *dir, fs_node_t *n)
{
    return ntfs_commit(dir->vnode.mount, create(dir, n));
}

static fs_result_t unlink_item(fs_node_t *n)
{
    mount_t *m = n->vnode.mount;
    item_t item;
    TRY(read_item(m, n->vnode.id, &item));
    if (item.dir) {
        ntfs_t *v = m->data;
        if (!ntfs_bytes(m, (uint64_t)item.start * PAGE, v->index, PAGE) ||
            !valid_index(v->index, 0, item.count - 1))
            return FS_ERR_CORRUPT;
        if (get32(v->index + 28) != 56)
            return FS_ERR_NOTEMPTY;
    }
    TRY(edit_index(m, &item, ERASE));
    TRY(claim(m, item.start, item.count, false));
    uint8_t *bits;
    TRY(ntfs_page(m, 2, &bits));
    if (!bit(bits, (unsigned)item.ref))
        return FS_ERR_CORRUPT;
    toggle(bits, (unsigned)item.ref);
    return store_item(m, &item, true);
}

fs_result_t ntfs_remove(fs_node_t *n) { return ntfs_commit(n->vnode.mount, unlink_item(n)); }

static fs_result_t move(fs_node_t *n, fs_node_t *dir, const char *name)
{
    mount_t *m = n->vnode.mount;
    item_t item;
    TRY(read_item(m, n->vnode.id, &item));
    TRY(edit_index(m, &item, ERASE));
    TRY(set_name(&item, dir, name));
    TRY(store_item(m, &item, false));
    return edit_index(m, &item, INSERT);
}

fs_result_t ntfs_rename(fs_node_t *n, fs_node_t *dir, const char *name)
{
    return ntfs_commit(n->vnode.mount, move(n, dir, name));
}

static fs_result_t change(fs_node_t *n, uint64_t size, uint64_t off, const uint8_t *buf, unsigned len)
{
    mount_t *m = n->vnode.mount;
    ntfs_t *v = m->data;
    item_t item;
    TRY(read_item(m, n->vnode.id, &item));
    if (item.dir || item.size != n->size)
        return FS_ERR_CORRUPT;
    if (size > (v->clusters - v->first_data) * PAGE)
        return FS_ERR_NOSPACE;
    unsigned count = (size + PAGE - 1) / PAGE;
    if (count > item.count) {
        unsigned start;
        fs_result_t r = available(m, item.count ? item.start + item.count : v->first_data,
                                  count - item.count, &start);
        if (r == FS_ERR_NOSPACE && item.count) {
            /* Copy only to free clusters. The old extent remains live
             * until both bitmaps and the new runlist commit together. */
            TRY(available(m, v->first_data, count, &start));
            TRY(claim(m, start, count, true));
            TRY(claim(m, item.start, item.count, false));
            for (unsigned i = 0; i < item.count; i++)
                if (!block_bytes(m->device, (uint64_t)(item.start + i)*PAGE, v->index, PAGE) ||
                    !block_store(m->device, (uint64_t)(start + i)*PAGE, v->index, PAGE))
                    return FS_ERR_IO;
            item.start = start;
        } else {
            TRY(r);
            TRY(claim(m, start, count - item.count, true));
            if (!item.count)
                item.start = start;
        }
    } else if (count < item.count) {
        TRY(claim(m, item.start + count, item.count - count, false));
        if (!count)
            item.start = 0;
    }
    /* Never expose bytes from before the allocation or a prior truncate. */
    for (uint64_t pos = item.size; pos < off; ) {
        unsigned at = pos % PAGE, bytes = off - pos < PAGE - at ? off - pos : PAGE - at;
        uint8_t *page;
        TRY(ntfs_page(m, item.start + pos / PAGE, &page));
        memset(page + at, 0, bytes);
        pos += bytes;
    }
    while (len) {
        unsigned at = off % PAGE, bytes = len < PAGE - at ? len : PAGE - at;
        uint8_t *page;
        TRY(ntfs_page(m, item.start + off / PAGE, &page));
        if (!at && off >= item.size && bytes < PAGE)
            memset(page, 0, PAGE);
        memcpy(page + at, buf, bytes);
        off += bytes;
        buf += bytes;
        len -= bytes;
    }
    if (item.size == size)
        return FS_OK;
    item.size = size;
    item.count = count;
    TRY(store_item(m, &item, false));
    return edit_index(m, &item, UPDATE);
}

fs_result_t ntfs_resize(fs_node_t *n, uint64_t size)
{
    TRY(ntfs_commit(n->vnode.mount, change(n, size, size, NULL, 0)));
    n->size = size;
    return FS_OK;
}

/* The editor publishes a fully synced staging file. Exchange runlists
 * without changing either file reference, name, or directory position. */
static fs_result_t exchange(fs_node_t *dest, fs_node_t *stage)
{
    mount_t *m = dest->vnode.mount;
    item_t a, b;
    TRY(read_item(m, dest->vnode.id, &a));
    TRY(read_item(m, stage->vnode.id, &b));
    if (a.dir || b.dir || a.ref == b.ref || a.size != dest->size || b.size != stage->size)
        return FS_ERR_INVAL;
    unsigned start = a.start, count = a.count;
    a.start = b.start;
    a.count = b.count;
    a.size = stage->size;
    b.start = start;
    b.count = count;
    b.size = dest->size;
    TRY(store_item(m, &a, false));
    TRY(store_item(m, &b, false));
    TRY(edit_index(m, &a, UPDATE));
    return edit_index(m, &b, UPDATE);
}

fs_result_t ntfs_swap(fs_node_t *dest, fs_node_t *stage)
{
    TRY(ntfs_commit(dest->vnode.mount, exchange(dest, stage)));
    uint64_t size = dest->size;
    dest->size = stage->size;
    stage->size = size;
    return FS_OK;
}

int ntfs_write(fs_node_t *n, uint64_t off, const void *buf, unsigned len)
{
    unsigned done = 0;
    while (len) {
        unsigned part = len > 32768 ? 32768 : len;
        uint64_t size = off + part > n->size ? off + part : n->size;
        fs_result_t r = change(n, size, off, (const uint8_t *)buf + done, part);
        r = ntfs_commit(n->vnode.mount, r);
        if (r)
            return done ? (int)done : -(int)r;
        n->size = size;
        done += part;
        len -= part;
        off += part;
    }
    return done;
}

typedef struct { uint32_t first, end; } range_t;

static fs_result_t validate(mount_t *m, range_t *ranges)
{
    ntfs_t *v = m->data;
    uint8_t bits[512];
    unsigned count = 0;
    if (!ntfs_bytes(m, 2 * PAGE, bits, v->records / 8) || get64(bits) != 0x0700ffff)
        return FS_ERR_CORRUPT;
    for (unsigned i = FIRST; i < v->records; i++) {
        if (!bit(bits, i))
            continue;
        item_t item;
        TRY(read_item(m, i, &item));
        if (!item.count)
            continue;
        unsigned j = count++;
        while (j && ranges[j - 1].first > item.start) {
            ranges[j] = ranges[j - 1];
            j--;
        }
        ranges[j] = (range_t){item.start, item.start + item.count};
    }
    for (unsigned i = 1; i < count; i++)
        if (ranges[i - 1].end > ranges[i].first)
            return FS_ERR_CORRUPT;
    unsigned current = 0;
    unsigned pages = (v->clusters + 32767) / 32768;
    for (unsigned i = 0; i < v->clusters; i++) {
        if (!(i % 32768))
            if (!ntfs_bytes(m, (v->bitmap + i / 32768)*PAGE, v->index, PAGE))
                return FS_ERR_IO;
        if (i < v->first_data) {
            bool reserved = i < 3 || (i >= 4 && i < 4 + v->records / 4) || (i >= 2000 && i < 2017) ||
                            (i >= 2051 && i < 2153 && i != 2055) || i >= 8191 ||
                            (i >= v->bitmap && i < v->bitmap + pages);
            if (bit(v->index, i % 32768) != reserved)
                return FS_ERR_CORRUPT;
            continue;
        }
        if (current < count && i == ranges[current].end)
            current++;
        if (current == count && !(i % 8) && i + 8 <= v->clusters) {
            if (v->index[(i % 32768) / 8])
                return FS_ERR_CORRUPT;
            i += 7;
            continue;
        }
        if (bit(v->index, i % 32768) != (current < count && i >= ranges[current].first))
            return FS_ERR_CORRUPT;
    }
    return FS_OK;
}

fs_result_t ntfs_validate(mount_t *m)
{
    ntfs_t *v = m->data;
    range_t *ranges = kmalloc((v->records - FIRST) * sizeof(*ranges));
    if (!ranges)
        return FS_ERR_NOMEM;
    fs_result_t r = validate(m, ranges);
    kfree(ranges);
    return r;
}
