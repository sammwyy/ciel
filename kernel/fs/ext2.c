/* Classic ext2 and ext4. Never change checksummed metadata. */
#include "internal.h"
#include "jbd.h"
#include <ciel/mm/heap.h>
#include <ciel/fs/storage.h>
#include <ciel/lib/string.h>

typedef struct __attribute__((packed)) {
    uint32_t inodes, blocks, reserved, free_blocks, free_inodes, first, log_block;
    uint32_t log_frag, bpg, fpg, ipg, mtime, wtime;
    uint16_t mounts, max_mounts, magic, state, errors, minor;
    uint32_t lastcheck, interval, os, rev;
    uint16_t uid, gid;
    uint32_t first_inode;
    uint16_t inode_size, group;
    uint32_t compat, incompat, ro;
    uint8_t uuid[16];
    char label[16];
} super_t;

typedef struct {
    uint32_t blocks, inodes, table;
    uint16_t free_blocks, free_inodes, dirs, padding;
    uint32_t reserved[3];
} group_t;

enum {
    EXTENTS = 0x80000, FEATURE_EXTENTS = 0x40, DESC64 = 0x80, FLEX_BG = 0x200,
    CSUM_SEED = 0x2000, METADATA_CSUM = 0x400, HAS_JOURNAL = 4, RECOVER = 4
};

typedef struct {
    uint32_t logical;
    uint16_t length, high;
    uint32_t physical;
} extent_t;

typedef struct {
    uint16_t magic, count, max, depth;
    uint32_t generation;
    extent_t runs[4];
} inline_tree_t;

typedef struct {
    uint16_t magic, count, max, depth;
    uint32_t generation;
    extent_t runs[];
} extent_block_t;

typedef struct {
    uint32_t logical, block;
    uint16_t high, unused;
} extent_index_t;

typedef struct {
    uint16_t mode, uid;
    uint32_t low, atime, ctime, mtime, deleted;
    uint16_t gid, links;
    uint32_t sectors, flags, os;
    union {
        uint32_t ptr[15];
        inline_tree_t tree;
    };
    uint32_t generation, acl, high, fragment, extra[3];
} inode_t;

typedef struct {
    uint32_t ino;
    uint16_t len;
    uint8_t chars, type;
} header_t;

typedef struct {
    super_t sb;
    uint32_t size, groups, next_block;
    uint32_t seed;
    uint64_t descriptors;
    bool dirty;
    journal_t *journal;
} ext_t;

_Static_assert(sizeof(inode_t) == 128 && sizeof(group_t) == 32, "ext2 layout");

#define TRY(call) do { fs_result_t err_ = (call); if (err_) return err_; } while (0)

static fs_result_t get(mount_t *m, uint64_t pos, void *buf, size_t n)
{
    ext_t *e = m->data;
    if (e && e->journal ? jbd_read(e->journal, pos, buf, n) : block_bytes(m->device, pos, buf, n))
        return FS_OK;
    if (e && e->dirty)
        m->failed = true;
    return FS_ERR_IO;
}

static fs_result_t put(mount_t *m, uint64_t pos, const void *buf, size_t n)
{
    ext_t *e = m->data;
    if (!m->writable || m->failed)
        return FS_ERR_ROFS;
    if (e->journal)
        return jbd_stage(e->journal, pos, buf, n);
    /* A subsequent boot must not mount an interrupted update writable. */
    if (!e->dirty) {
        uint16_t unclean = 0;
        if (!block_store(m->device, 1024 + 58, &unclean, 2) || !block_flush(m->device))
            goto fail;
        e->dirty = true;
    }
    if (block_store(m->device, pos, buf, n))
        return FS_OK;
fail:
    m->failed = true;
    return FS_ERR_IO;
}

static fs_result_t sync_ext(mount_t *m)
{
    ext_t *e = m->data;
    if (m->failed)
        return FS_ERR_IO;
    if (e->journal)
        return jbd_checkpoint(e->journal);
    if (!e->dirty)
        return FS_OK;
    if (!block_flush(m->device) || !block_store(m->device, 1024 + 58, &e->sb.state, 2) ||
        !block_flush(m->device)) {
        m->failed = true;
        return FS_ERR_IO;
    }
    e->dirty = false;
    return FS_OK;
}

static uint64_t block(ext_t *e, uint32_t number)
{
    return (uint64_t)number * e->size;
}

static uint32_t crc32c(uint32_t crc, const void *buf, unsigned len)
{
    const uint8_t *p = buf;
    while (len--) {
        crc ^= *p++;
        for (unsigned i = 0; i < 8; i++)
            crc = (crc >> 1) ^ (0x82f63b78u & -(crc & 1));
    }
    return crc;
}

static fs_result_t group(mount_t *m, unsigned index, group_t *g)
{
    ext_t *e = m->data;
    if (index >= e->groups)
        return FS_ERR_CORRUPT;
    unsigned stride = e->sb.incompat & DESC64 ? 64 : 32;
    uint8_t raw[64];
    TRY(get(m, e->descriptors + (uint64_t)index * stride, raw, stride));
    if (stride == 64 && memcmp(raw + 32, (uint8_t[12]){0}, 12))
        return FS_ERR_UNSUPPORTED;
    memcpy(g, raw, sizeof(*g));
    if (e->sb.ro & METADATA_CSUM) {
        uint16_t sum;
        memcpy(&sum, raw + 30, 2);
        memset(raw + 30, 0, 2);
        if ((uint16_t)crc32c(crc32c(e->seed, &index, 4), raw, stride) != sum)
            return FS_ERR_CORRUPT;
    }
    uint64_t first = e->sb.first + (uint64_t)index * e->sb.bpg;
    uint64_t end = first + e->sb.bpg;
    if (e->sb.incompat & FLEX_BG) {
        first = e->sb.first;
        end = e->sb.blocks;
    } else if (end > e->sb.blocks)
        end = e->sb.blocks;
    if (g->blocks < first || g->inodes <= g->blocks || g->table <= g->inodes ||
        g->table + (uint64_t)e->sb.ipg * e->sb.inode_size / e->size > end)
        return FS_ERR_CORRUPT;
    return FS_OK;
}

static fs_result_t inode_pos(mount_t *m, uint32_t ino, uint64_t *pos)
{
    ext_t *e = m->data;
    if (!ino || ino > e->sb.inodes)
        return FS_ERR_CORRUPT;
    group_t g;
    TRY(group(m, (ino - 1) / e->sb.ipg, &g));
    *pos = block(e, g.table) + (ino - 1) % e->sb.ipg * e->sb.inode_size;
    return FS_OK;
}

static fs_result_t read_inode(mount_t *m, uint32_t ino, inode_t *i)
{
    ext_t *e = m->data;
    uint64_t pos;
    TRY(inode_pos(m, ino, &pos));
    if (e->sb.ro & METADATA_CSUM) {
        uint8_t raw[256];
        TRY(get(m, pos, raw, e->sb.inode_size));
        memcpy(i, raw, sizeof(*i));
        uint16_t low, high = 0;
        memcpy(&low, raw + 124, 2);
        memset(raw + 124, 0, 2);
        bool full = e->sb.inode_size == 256 && raw[128] >= 4;
        if (full) {
            memcpy(&high, raw + 130, 2);
            memset(raw + 130, 0, 2);
        }
        uint32_t seed = crc32c(crc32c(e->seed, &ino, 4), &i->generation, 4);
        uint32_t sum = crc32c(seed, raw, e->sb.inode_size);
        if ((uint16_t)sum != low || (full && sum >> 16 != high))
            return FS_ERR_CORRUPT;
    } else
        TRY(get(m, pos, i, sizeof(*i)));
    if (!i->links || i->deleted)
        return FS_ERR_CORRUPT;
    if (i->acl || i->flags & 0x100c || i->fragment)
        return FS_ERR_UNSUPPORTED;
    if (i->flags & EXTENTS) {
        inline_tree_t *tree = &i->tree;
        if (!(e->sb.incompat & FEATURE_EXTENTS) || tree->depth > 5)
            return FS_ERR_UNSUPPORTED;
        if (tree->magic != 0xf30a || tree->max != 4 || tree->count > 4)
            return FS_ERR_CORRUPT;
        if (tree->depth) {
            if (!tree->count)
                return FS_ERR_CORRUPT;
            if (m->writable && (tree->depth != 1 || tree->count != 1 || !e->journal))
                return FS_ERR_UNSUPPORTED;
            return FS_OK;
        }
        uint64_t end = 0;
        unsigned blocks = 0;
        for (unsigned j = 0; j < tree->count; j++) {
            extent_t *run = tree->runs + j;
            if (run->high || run->length > 32768)
                return FS_ERR_UNSUPPORTED;
            if (!run->length || run->logical < end || !run->physical ||
                run->physical >= e->sb.blocks || run->length > e->sb.blocks - run->physical)
                return FS_ERR_CORRUPT;
            end = (uint64_t)run->logical + run->length;
            blocks += run->length;
            for (unsigned k = 0; k < j; k++) {
                extent_t *prev = tree->runs + k;
                if (prev->physical < run->physical + run->length &&
                    run->physical < prev->physical + prev->length)
                    return FS_ERR_CORRUPT;
            }
        }
        if (blocks * (e->size / 512) != i->sectors)
            return FS_ERR_CORRUPT;
    }
    return FS_OK;
}

static fs_result_t save(mount_t *m, uint32_t ino, inode_t *i)
{
    uint64_t pos;
    TRY(inode_pos(m, ino, &pos));
    return put(m, pos, i, sizeof(*i));
}

static fs_result_t mount_ext(mount_t *m)
{
    super_t s;
    if (m->device->sector_count < 2)
        return FS_ERR_FORMAT;
    TRY(get(m, 1024, &s, sizeof(s)));
    if (s.magic != 0xef53)
        return FS_ERR_FORMAT;
    if (s.rev != 1 || s.log_block > 2 || s.log_frag != s.log_block || s.fpg != s.bpg ||
        (s.compat & ~0x103cu) ||
        (s.incompat & ~(FEATURE_EXTENTS | DESC64 | FLEX_BG | CSUM_SEED | RECOVER)) != 2 ||
        (s.ro & ~0x46bu) ||
        (s.inode_size != 128 && s.inode_size != 256))
        return FS_ERR_UNSUPPORTED;
    bool journal = s.compat & HAS_JOURNAL;
    bool modern = (s.compat & ~0x3cu) || (s.incompat & ~(FEATURE_EXTENTS | RECOVER | 2)) ||
                  (s.ro & ~3u) || (journal && s.log_block != 2);
    if (((s.incompat & RECOVER) && (modern || !journal)) ||
        (journal && (!(s.incompat & FEATURE_EXTENTS) || s.state != 1)))
        return FS_ERR_UNSUPPORTED;
    if (modern && (!(s.incompat & FEATURE_EXTENTS) || s.state != 1))
        return FS_ERR_UNSUPPORTED;
    if (modern && m->writable)
        return FS_ERR_ROFS;
    m->needs_recovery = s.state != 1;
    if (m->needs_recovery && m->writable)
        return FS_ERR_CORRUPT;
    unsigned size = 1024u << s.log_block;
    if (s.first != (size == 1024) || !s.ipg || !s.bpg || s.ipg > size * 8 ||
        s.bpg > size * 8 || s.ipg * s.inode_size % size || s.first_inode < 11 ||
        s.blocks <= s.first || s.inodes < s.first_inode || s.free_blocks > s.blocks ||
        s.free_inodes > s.inodes ||
        (uint64_t)s.blocks * size > m->device->sector_count * m->device->sector_size)
        return FS_ERR_CORRUPT;
    ext_t *e = kcalloc(1, sizeof(*e));
    if (!e)
        return FS_ERR_NOMEM;
    m->data = e;
    e->sb = s;
    if (modern) {
        uint8_t raw[1024];
        TRY(get(m, 1024, raw, sizeof(raw)));
        if ((s.incompat & DESC64) && (raw[254] != 64 || raw[255] ||
            memcmp(raw + 336, (uint8_t[12]){0}, 12)))
            return FS_ERR_UNSUPPORTED;
        if (s.ro & METADATA_CSUM) {
            uint32_t sum;
            memcpy(&sum, raw + 1020, 4);
            if (raw[373] != 1 || crc32c(~0u, raw, 1020) != sum)
                return FS_ERR_CORRUPT;
            if (s.incompat & CSUM_SEED)
                memcpy(&e->seed, raw + 624, 4);
            else
                e->seed = crc32c(~0u, s.uuid, sizeof(s.uuid));
        }
        m->root->readonly = true;
    }
    if (s.incompat & FEATURE_EXTENTS)
        m->fs = &ext4_fs;
    e->size = size;
    e->groups = (s.blocks - s.first - 1) / s.bpg + 1;
    e->descriptors = block(e, s.first + 1);
    if ((s.inodes - 1) / s.ipg + 1 != e->groups)
        return FS_ERR_CORRUPT;
    memcpy(m->label, s.label, sizeof(s.label));
    memcpy(m->uuid, s.uuid, sizeof(s.uuid));
    memcpy(&m->serial, s.uuid, sizeof(m->serial));
    if (journal && !modern) {
        uint32_t info[3];
        inode_t log;
        TRY(get(m, 1024 + 224, info, sizeof(info)));
        if (info[0] != 8 || info[1] || info[2])
            return FS_ERR_UNSUPPORTED;
        TRY(read_inode(m, 8, &log));
        extent_t *run = log.tree.runs;
        if (!(log.flags & EXTENTS) || log.tree.depth || log.tree.count != 1 ||
            run->logical || log.high || log.low != (uint32_t)run->length * size)
            return FS_ERR_UNSUPPORTED;
        TRY(jbd_open(m, &e->journal, s.blocks, run->physical, run->length, s.incompat & RECOVER));
        m->journaled = true;
        TRY(get(m, 1024 + 12, &e->sb.free_blocks, 8));
        if (m->writable)
            TRY(jbd_checkpoint(e->journal));
    }
    inode_t root;
    TRY(read_inode(m, 2, &root));
    if ((root.mode & 0xf000) != 0x4000 || !root.low || root.low % size || root.high)
        return FS_ERR_CORRUPT;
    m->root->vnode.id = 2;
    m->root->size = root.low;
    return FS_OK;
}

static void unmount_ext(mount_t *m)
{
    ext_t *e = m->data;
    if (e)
        jbd_close(e->journal);
    kfree(m->data);
}

/* Change one allocation bit, then the matching group and global counts.
 * The bitmap is visited a byte at a time through the shared sector cache. */
static fs_result_t bitmap(mount_t *m, bool inode, bool dir, bool allocate, uint32_t *number)
{
    ext_t *e = m->data;
    unsigned step = inode ? e->sb.ipg : e->sb.bpg;
    unsigned base = inode ? 1 : e->sb.first;
    uint64_t limit = inode ? (uint64_t)e->sb.inodes + 1 : e->sb.blocks;
    if (!allocate && (*number < base || *number >= limit))
        return FS_ERR_CORRUPT;
    /* Earlier groups are full until a free resets next_block. Starting
     * at group zero for each allocation is prohibitive on multi-TiB disks. */
    unsigned start = allocate ? 0 : (*number - base) / step;
    if (allocate && !inode && e->next_block >= base && e->next_block < limit)
        start = (e->next_block - base) / step;
    for (unsigned j = start; j < e->groups; j++) {
        group_t g;
        TRY(group(m, j, &g));
        uint16_t *count = inode ? &g.free_inodes : &g.free_blocks;
        if (allocate && !*count)
            continue;
        uint64_t bits = block(e, inode ? g.inodes : g.blocks);
        uint64_t first = base + (uint64_t)j * step;
        unsigned k = allocate ? 0 : *number - first;
        /* Sequential growth shouldn't rescan the occupied bitmap prefix
         * for every block. Freeing an earlier block rewinds the hint. */
        if (allocate && !inode && e->next_block >= first && e->next_block < first + step)
            k = e->next_block - first;
        for (; k < step && first + k < limit; k++) {
            uint8_t byte;
            TRY(get(m, bits + k / 8, &byte, 1));
            if (allocate && byte == 255) {
                k |= 7;
                continue;
            }
            uint8_t mask = 1u << (k % 8);
            if (allocate && (byte & mask))
                continue;
            if ((!allocate && !(byte & mask)) ||
                (inode && first + k < e->sb.first_inode) ||
                (!inode && first + k < g.table + e->sb.ipg * e->sb.inode_size / e->size))
                return FS_ERR_CORRUPT;
            byte ^= mask;
            TRY(put(m, bits + k / 8, &byte, 1));
            int delta = allocate ? -1 : 1;
            *count += delta;
            if (inode) {
                e->sb.free_inodes += delta;
                if (dir)
                    g.dirs -= delta;
            } else {
                e->sb.free_blocks += delta;
            }
            TRY(put(m, e->descriptors + j * 32ULL, &g, sizeof(g)));
            TRY(put(m, 1024 + 12, &e->sb.free_blocks, 8));
            *number = first + k;
            if (!inode)
                e->next_block = allocate ? *number + 1 : 0;
            return FS_OK;
        }
        return FS_ERR_CORRUPT;
    }
    return FS_ERR_NOSPACE;
}

static fs_result_t new_block(mount_t *m, inode_t *i, uint32_t *b)
{
    ext_t *e = m->data;
    static const uint8_t zero[512];
    if (i->sectors > UINT32_MAX - e->size / 512)
        return FS_ERR_NOSPACE;
    TRY(bitmap(m, false, false, true, b));
    for (unsigned j = 0; j < e->size; j += sizeof(zero))
        TRY(put(m, block(e, *b) + j, zero, sizeof(zero)));
    i->sectors += e->size / 512;
    return FS_OK;
}

static fs_result_t load_leaf(mount_t *m, inode_t *i, uint32_t index, extent_block_t *leaf,
                             uint32_t *where)
{
    ext_t *e = m->data;
    unsigned count = i->tree.count, max = (e->size - 12) / 12;
    const void *entries = i->tree.runs;
    for (unsigned depth = i->tree.depth; depth; depth--) {
        extent_index_t item, chosen = {0};
        uint32_t last = 0;
        for (unsigned k = 0; k < count; k++) {
            memcpy(&item, (const uint8_t *)entries + k * 12, 12);
            if (item.high || !item.block || item.block >= e->sb.blocks || (k && item.logical <= last))
                return FS_ERR_CORRUPT;
            if (!k || item.logical <= index)
                chosen = item;
            last = item.logical;
        }
        *where = chosen.block;
        TRY(get(m, block(e, *where), leaf, e->size));
        if (leaf->magic != 0xf30a || leaf->depth != depth - 1 ||
            leaf->max != max || !leaf->count || leaf->count > max ||
            leaf->runs[0].logical != chosen.logical)
            return FS_ERR_CORRUPT;
        count = leaf->count;
        entries = leaf->runs;
    }
    uint64_t end = 0, allocated = 1;
    for (unsigned k = 0; k < count; k++) {
        extent_t *r = leaf->runs + k;
        if (!r->length || r->logical < end || !r->physical || r->physical >= e->sb.blocks ||
            r->length > e->sb.blocks - r->physical || r->length > 32768 || r->high)
            return FS_ERR_UNSUPPORTED;
        end = (uint64_t)r->logical + r->length;
        allocated += r->length;
        if (m->writable) {
            if (*where >= r->physical && *where - r->physical < r->length)
                return FS_ERR_CORRUPT;
            for (unsigned j = 0; j < k; j++)
                if (leaf->runs[j].physical < r->physical + r->length &&
                    r->physical < leaf->runs[j].physical + leaf->runs[j].length)
                    return FS_ERR_CORRUPT;
        }
    }
    if (m->writable && allocated * (e->size / 512) != i->sectors)
        return FS_ERR_CORRUPT;
    return FS_OK;
}

static fs_result_t external_extent(mount_t *m, inode_t *i, uint32_t index, bool alloc,
                                   uint32_t *out, extent_block_t *leaf)
{
    ext_t *e = m->data;
    uint32_t where = 0;
    if (i->tree.depth)
        TRY(load_leaf(m, i, index, leaf, &where));
    else {
        memcpy(leaf, &i->tree, sizeof(i->tree));
        leaf->max = (e->size - 12) / 12;
    }
    unsigned slot = 0;
    while (slot < leaf->count && index >= leaf->runs[slot].logical) {
        extent_t *r = leaf->runs + slot++;
        if (index - r->logical < r->length) {
            *out = r->physical + index - r->logical;
            return FS_OK;
        }
    }
    *out = 0;
    if (!alloc)
        return FS_OK;
    if (!e->journal || leaf->count == leaf->max)
        return FS_ERR_NOSPACE;
    uint32_t b;
    TRY(new_block(m, i, &b));
    extent_t *prev = slot ? leaf->runs + slot - 1 : NULL;
    if (prev && index - prev->logical == prev->length && prev->length < 32768 &&
        prev->physical + prev->length == b)
        prev->length++;
    else {
        memmove(leaf->runs + slot + 1, leaf->runs + slot, (leaf->count - slot) * 12);
        leaf->runs[slot] = (extent_t){index, 1, 0, b};
        leaf->count++;
    }
    if (!where && leaf->count <= 4) {
        memcpy(i->tree.runs, leaf->runs, sizeof(i->tree.runs));
    } else {
        if (!where) {
            fs_result_t r = new_block(m, i, &where);
            if (r) {
                TRY(bitmap(m, false, false, false, &b));
                i->sectors -= e->size / 512;
                return r;
            }
        }
        TRY(put(m, block(e, where), leaf, e->size));
        i->tree = (inline_tree_t){.magic = 0xf30a, .count = 1, .max = 4, .depth = 1};
        extent_index_t idx = {leaf->runs[0].logical, where, 0, 0};
        memcpy(i->tree.runs, &idx, sizeof(idx));
    }
    *out = b;
    return FS_OK;
}

static fs_result_t map_extent(mount_t *m, inode_t *i, uint64_t index, bool alloc, uint32_t *out)
{
    if (index > UINT32_MAX)
        return FS_ERR_UNSUPPORTED;
    inline_tree_t *t = &i->tree;
    ext_t *e = m->data;
    if (t->depth || (alloc && t->count == 4 && e->journal)) {
        extent_block_t *leaf = kcalloc(1, e->size);
        if (!leaf)
            return FS_ERR_NOMEM;
        fs_result_t r = external_extent(m, i, index, alloc, out, leaf);
        kfree(leaf);
        return r;
    }
    unsigned slot = 0;
    while (slot < t->count && index >= t->runs[slot].logical) {
        extent_t *r = t->runs + slot++;
        if (index - r->logical < r->length) {
            *out = r->physical + (index - r->logical);
            return FS_OK;
        }
    }
    *out = 0;
    if (!alloc)
        return FS_OK;
    uint32_t b;
    TRY(new_block(m, i, &b));
    extent_t *prev = slot ? &t->runs[slot - 1] : NULL;
    if (prev && index - prev->logical == prev->length && prev->length < 32768 &&
        prev->physical + prev->length == b)
        prev->length++;
    else if (t->count < 4) {
        memmove(t->runs + slot + 1, t->runs + slot, (t->count - slot) * sizeof(extent_t));
        t->runs[slot] = (extent_t){index, 1, 0, b};
        t->count++;
    } else {
        /* Do not publish a partial tree or leak the unrepresentable block. */
        ext_t *e = m->data;
        TRY(bitmap(m, false, false, false, &b));
        i->sectors -= e->size / 512;
        return FS_ERR_NOSPACE;
    }
    *out = b;
    return FS_OK;
}

static fs_result_t map(mount_t *m, inode_t *i, uint64_t index, bool alloc, uint32_t *out)
{
    if (i->flags & EXTENTS)
        return map_extent(m, i, index, alloc, out);
    ext_t *e = m->data;
    uint64_t span = 1, per = e->size / 4;
    unsigned slot;
    if (index < 12) {
        slot = index;
    } else {
        index -= 12;
        for (slot = 12; slot < 15; slot++) {
            span *= per;
            if (index < span)
                break;
            index -= span;
        }
        if (slot == 15)
            return FS_ERR_UNSUPPORTED;
    }
    uint32_t b = i->ptr[slot];
    if (!b && alloc) {
        /* Do not strand an empty indirect tree when the disk fills. */
        unsigned needed = slot < 12 ? 1 : slot - 10;
        if (e->sb.free_blocks < needed || (UINT32_MAX - i->sectors) / (e->size / 512) < needed)
            return FS_ERR_NOSPACE;
        TRY(new_block(m, i, &b));
        i->ptr[slot] = b;
    }
    while (b && span > 1) {
        if (b >= e->sb.blocks)
            return FS_ERR_CORRUPT;
        span /= per;
        uint64_t pos = block(e, b) + 4 * (index / span);
        index %= span;
        TRY(get(m, pos, &b, 4));
        if (!b && alloc) {
            unsigned needed = span == 1 ? 1 : span == per ? 2 : 3;
            if (e->sb.free_blocks < needed || (UINT32_MAX - i->sectors) / (e->size / 512) < needed)
                return FS_ERR_NOSPACE;
            TRY(new_block(m, i, &b));
            TRY(put(m, pos, &b, 4));
        }
    }
    if (b >= e->sb.blocks)
        return FS_ERR_CORRUPT;
    *out = b;
    return FS_OK;
}

static void set_size(inode_t *i, uint64_t size)
{
    i->low = size;
    i->high = size >> 32;
}

static int ext_transfer(fs_node_t *n, fs_cursor_t *c, uint64_t off, void *buf,
                        size_t len, bool write)
{
    mount_t *m = n->vnode.mount;
    ext_t *e = m->data;
    inode_t i;
    fs_result_t r = read_inode(m, n->vnode.id, &i);
    if (r)
        return -(int)r;
    if (n->type == FS_SYMLINK) {
        if (write || (i.mode & 0xf000) != 0xa000 || i.low != n->size)
            return -FS_ERR_INVAL;
        if (!i.sectors) {
            if (i.low >= sizeof(i.ptr) || off + len > i.low)
                return -FS_ERR_CORRUPT;
            memcpy(buf, (uint8_t *)i.ptr + off, len);
            return len;
        }
    }
    if (write && off + len > 0x7fffffff && !(e->sb.ro & 2))
        return -FS_ERR_UNSUPPORTED;
    int done = 0;
    while (len) {
        unsigned start = off % e->size, count = e->size - start;
        if (count > len)
            count = len;
        uint32_t b;
        r = map(m, &i, off / e->size, write, &b);
        if (r)
            break;
        uint64_t pos = block(e, b) + start;
        uint8_t *bytes = (uint8_t *)buf + done;
        if (write)
            r = put(m, pos, bytes, count);
        else if (!b)
            memset(bytes, 0, count);
        else
            r = get(m, pos, bytes, count);
        if (r)
            break;
        off += count;
        done += count;
        len -= count;
    }
    if (write) {
        if (done && off > n->size)
            set_size(&i, off);
        i.generation = fs_generation() + 1;
        if (save(m, n->vnode.id, &i))
            return -FS_ERR_IO;
        n->size = i.low | (uint64_t)i.high << 32;
    }
    return done ?: -(int)r;
}

/* Descend only allocated subtrees intersecting the truncated suffix. */
static fs_result_t prune(mount_t *m, inode_t *i, uint32_t *pointer, uint64_t span, uint64_t keep)
{
    ext_t *e = m->data;
    uint32_t b = *pointer;
    if (!b || keep >= span)
        return FS_OK;
    if (b >= e->sb.blocks)
        return FS_ERR_CORRUPT;
    if (span > 1) {
        uint64_t part = span / (e->size / 4);
        bool any = false;
        for (unsigned j = 0; j < e->size / 4; j++) {
            uint64_t pos = block(e, b) + j * 4;
            uint32_t child;
            TRY(get(m, pos, &child, 4));
            if (!child)
                continue;
            TRY(prune(m, i, &child, part, keep > j * part ? keep - j * part : 0));
            if (child)
                any = true;
            else
                TRY(put(m, pos, &child, 4));
        }
        if (any)
            return FS_OK;
    }
    if (i->sectors < e->size / 512)
        return FS_ERR_CORRUPT;
    TRY(bitmap(m, false, false, false, &b));
    i->sectors -= e->size / 512;
    *pointer = 0;
    return FS_OK;
}

static fs_result_t prune_leaf(mount_t *m, inode_t *i, uint64_t keep, extent_block_t *leaf)
{
    ext_t *e = m->data;
    uint32_t where = 0;
    TRY(load_leaf(m, i, 0, leaf, &where));
    while (leaf->count) {
        extent_t *run = leaf->runs + leaf->count - 1;
        while (run->length && (uint64_t)run->logical + run->length > keep) {
            uint32_t last = run->physical + run->length - 1;
            TRY(prune(m, i, &last, 1, 0));
            run->length--;
        }
        if (run->length)
            break;
        memset(run, 0, sizeof(*run));
        leaf->count--;
    }
    if (leaf->count > 4)
        return put(m, block(e, where), leaf, e->size);
    TRY(prune(m, i, &where, 1, 0));
    leaf->max = 4;
    memcpy(&i->tree, leaf, sizeof(i->tree));
    return FS_OK;
}

static fs_result_t resize(fs_node_t *node, uint64_t size)
{
    mount_t *m = node->vnode.mount;
    ext_t *e = m->data;
    inode_t i;
    TRY(read_inode(m, node->vnode.id, &i));
    if (size > 0x7fffffff && !(e->sb.ro & 2))
        return FS_ERR_UNSUPPORTED;
    uint32_t b = 0;
    if (size)
        TRY(map(m, &i, (size - 1) / e->size, false, &b));
    if (size < node->size) {
        if (size % e->size && b) {
            static const uint8_t zero[512];
            for (unsigned j = size % e->size; j < e->size; j += 512)
                TRY(put(m, block(e, b) + j, zero, e->size - j > 512 ? 512 : e->size - j));
        }
        uint64_t keep = (size + e->size - 1) / e->size, span = 1;
        if ((i.flags & EXTENTS) && i.tree.depth) {
            extent_block_t *leaf = kmalloc(e->size);
            if (!leaf)
                return FS_ERR_NOMEM;
            fs_result_t r = prune_leaf(m, &i, keep, leaf);
            kfree(leaf);
            TRY(r);
        } else if (i.flags & EXTENTS) {
            while (i.tree.count) {
                extent_t *run = &i.tree.runs[i.tree.count - 1];
                while (run->length && (uint64_t)run->logical + run->length > keep) {
                    uint32_t last = run->physical + run->length - 1;
                    TRY(prune(m, &i, &last, 1, 0));
                    run->length--;
                }
                if (run->length)
                    break;
                memset(run, 0, sizeof(*run));
                i.tree.count--;
            }
        } else for (unsigned j = 0; j < 15; j++) {
            if (j >= 12)
                span *= e->size / 4;
            TRY(prune(m, &i, &i.ptr[j], span, keep));
            keep = keep > span ? keep - span : 0;
        }
    }
    set_size(&i, size);
    i.generation = fs_generation() + 1;
    TRY(save(m, node->vnode.id, &i));
    node->size = size;
    return FS_OK;
}

static fs_result_t entry(mount_t *m, inode_t *dir, uint64_t pos, header_t *h, uint64_t *where)
{
    ext_t *e = m->data;
    uint32_t b;
    TRY(map(m, dir, pos / e->size, false, &b));
    if (!b)
        return FS_ERR_CORRUPT;
    *where = block(e, b) + pos % e->size;
    TRY(get(m, *where, h, sizeof(*h)));
    if (h->len < 8 + h->chars || h->len % 4 || h->len > e->size - pos % e->size ||
        h->ino > e->sb.inodes ||
        pos + h->len > dir->low)
        return FS_ERR_CORRUPT;
    return FS_OK;
}

static fs_result_t next_ext(const fs_node_t *dir, fs_iter_t *it)
{
    mount_t *m = dir->vnode.mount;
    inode_t i;
    TRY(read_inode(m, dir->vnode.id, &i));
    while (it->pos < i.low) {
        fs_node_t *n = &it->entry;
        header_t h;
        TRY(entry(m, &i, it->pos, &h, &n->location));
        it->pos += h.len;
        if (!h.ino)
            continue;
        if (h.chars >= FS_NAME_MAX)
            return FS_ERR_NAMETOOLONG;
        TRY(get(m, n->location + 8, n->name, h.chars));
        n->name[h.chars] = 0;
        if (!strcmp(n->name, ".") || !strcmp(n->name, ".."))
            continue;
        if (!h.chars || strlen(n->name) != h.chars || strchr(n->name, '/'))
            return FS_ERR_CORRUPT;
        inode_t child;
        TRY(read_inode(m, h.ino, &child));
        unsigned type = child.mode & 0xf000;
        if (type != 0x4000 && type != 0x8000 && type != 0xa000)
            return FS_ERR_UNSUPPORTED;
        if (type == 0x4000 && (!child.low || child.high || child.low % ((ext_t *)m->data)->size))
            return FS_ERR_CORRUPT;
        n->vnode.id = h.ino;
        n->type = type == 0x4000 ? FS_DIR : type == 0xa000 ? FS_SYMLINK : FS_FILE;
        n->vnode.multiple_links = n->type != FS_DIR && child.links > 1;
        n->size = child.low | ((uint64_t)child.high << 32);
        n->revision = child.generation;
        it->recorded_date = child.mtime ? fs_date_from_days(child.mtime / 86400) : 0;
        n->readonly = child.flags & 0x30;
        return FS_OK;
    }
    return FS_ERR_NOENT;
}

static fs_result_t put_entry(mount_t *m, uint64_t at, unsigned len, uint32_t ino,
                             const char *name, fs_type_t type)
{
    header_t h = { ino, len, strlen(name), type == FS_DIR ? 2 : type == FS_SYMLINK ? 7 : 1 };
    TRY(put(m, at + 8, name, h.chars));
    return put(m, at, &h, sizeof(h));
}

static fs_result_t insert(fs_node_t *dir, fs_node_t *node, const char *name)
{
    mount_t *m = dir->vnode.mount;
    ext_t *e = m->data;
    inode_t i;
    TRY(read_inode(m, dir->vnode.id, &i));
    if (i.flags & 0x1000)
        return FS_ERR_UNSUPPORTED;
    unsigned required = (strlen(name) + 11) & ~3u;
    bool folder = node->type == FS_DIR;
    if (folder && i.links >= 32000)
        return FS_ERR_NOSPACE;
    uint64_t pos = 0, at;
    for (; pos < i.low;) {
        header_t h;
        TRY(entry(m, &i, pos, &h, &at));
        unsigned used = h.ino ? (h.chars + 11) & ~3u : 0;
        if (h.len - used >= required) {
            node->location = at + used;
            TRY(put_entry(m, at + used, h.len - used, node->vnode.id, name, node->type));
            if (used) {
                h.len = used;
                TRY(put(m, at, &h, sizeof(h)));
            }
            break;
        }
        pos += h.len;
    }
    if (pos == i.low) {
        uint32_t b;
        if (i.low > UINT32_MAX - e->size)
            return FS_ERR_NOSPACE;
        TRY(map(m, &i, pos / e->size, true, &b));
        node->location = block(e, b);
        TRY(put_entry(m, node->location, e->size, node->vnode.id, name, node->type));
        dir->size = i.low += e->size;
    }
    if (folder)
        i.links++;
    return save(m, dir->vnode.id, &i);
}

static fs_result_t create_inode(fs_node_t *dir, fs_node_t *node, const char *target)
{
    mount_t *m = dir->vnode.mount;
    ext_t *e = m->data;
    bool folder = node->type == FS_DIR;
    uint32_t ino = 0;
    TRY(bitmap(m, true, folder, true, &ino));
    uint64_t at;
    TRY(inode_pos(m, ino, &at));
    uint8_t zero[256] = {0};
    TRY(put(m, at, zero, e->sb.inode_size));
    inode_t i = { .mode = folder ? 0040755 : 0100644, .links = folder ? 2 : 1,
                  .generation = fs_generation() + 1 };
    node->vnode.id = ino;
    if (target) {
        i.mode = 0120777;
        node->size = i.low = strlen(target);
    }
    bool allocate = folder || (target && i.low >= sizeof(i.ptr));
    uint32_t node_block = 0;
    if ((e->sb.incompat & FEATURE_EXTENTS) && (!target || allocate)) {
        i.flags = EXTENTS;
        i.tree.magic = 0xf30a;
        i.tree.max = 4;
    }
    if (allocate) {
        fs_result_t r = map(m, &i, 0, true, &node_block);
        if (r) {
            bitmap(m, true, folder, false, &ino);
            return r;
        }
    }
    if (folder) {
        node->size = i.low = e->size;
        uint64_t pos = block(e, node_block);
        TRY(put_entry(m, pos, 12, ino, ".", FS_DIR));
        TRY(put_entry(m, pos + 12, e->size - 12, dir->vnode.id, "..", FS_DIR));
    } else if (target) {
        if (allocate)
            TRY(put(m, block(e, node_block), target, i.low));
        else
            memcpy(i.ptr, target, i.low);
    }
    TRY(save(m, ino, &i));
    fs_result_t r = insert(dir, node, node->name);
    if (r && !m->failed) {
        i = (inode_t){0};
        TRY(save(m, ino, &i));
        if (allocate)
            TRY(bitmap(m, false, false, false, &node_block));
        TRY(bitmap(m, true, folder, false, &ino));
    }
    return r;
}

static fs_result_t create_ext(fs_node_t *dir, fs_node_t *node)
{
    return create_inode(dir, node, NULL);
}

static fs_result_t erase(fs_node_t *node)
{
    mount_t *m = node->vnode.mount;
    uint32_t zero = 0;
    TRY(put(m, node->location, &zero, 4));
    if (node->type == FS_DIR) {
        inode_t parent;
        TRY(read_inode(m, node->parent->vnode.id, &parent));
        parent.links--;
        TRY(save(m, node->parent->vnode.id, &parent));
    }
    return FS_OK;
}

static fs_result_t remove_ext(fs_node_t *n)
{
    mount_t *m = n->vnode.mount;
    bool folder = n->type == FS_DIR;
    if (folder) {
        fs_iter_t it = {0};
        if (fs_next(n, &it))
            return FS_ERR_NOTEMPTY;
        if (it.error != FS_ERR_NOENT)
            return it.error;
    }
    uint32_t ino = n->vnode.id;
    inode_t i;
    TRY(read_inode(m, ino, &i));
    TRY(erase(n));
    if (!folder && i.links > 1) {
        i.links--;
        return save(m, ino, &i);
    }
    /* Fast symlink bytes occupy the inode's block pointer array. */
    if (n->type != FS_SYMLINK || i.sectors)
        TRY(resize(n, 0));
    i = (inode_t){0};
    TRY(save(m, ino, &i));
    return bitmap(m, true, folder, false, &ino);
}

static fs_result_t link_ext(fs_node_t *dir, fs_node_t *node, fs_node_t *source)
{
    mount_t *m = dir->vnode.mount;
    inode_t i;
    TRY(read_inode(m, source->vnode.id, &i));
    if (i.links >= 32000)
        return FS_ERR_NOSPACE;
    source->vnode.multiple_links = true;
    node->vnode = source->vnode;
    node->size = source->size;
    i.links++;
    TRY(save(m, source->vnode.id, &i));
    fs_result_t r = insert(dir, node, node->name);
    if (r) {
        i.links--;
        TRY(save(m, source->vnode.id, &i));
    }
    return r;
}

static fs_result_t rename_ext(fs_node_t *node, fs_node_t *dir, const char *name)
{
    mount_t *m = node->vnode.mount;
    fs_node_t copy = *node;
    TRY(insert(dir, &copy, name));
    if (node->type == FS_DIR && node->parent != dir) {
        inode_t i;
        header_t h;
        uint64_t at;
        TRY(read_inode(m, node->vnode.id, &i));
        TRY(entry(m, &i, 0, &h, &at));
        TRY(entry(m, &i, h.len, &h, &at));
        uint32_t parent = dir->vnode.id;
        TRY(put(m, at, &parent, 4));
    }
    TRY(erase(node));
    node->location = copy.location;
    return FS_OK;
}

/* The new data is already durable. Publish its block map without changing
 * the destination's identity or permissions. Keep the dirty flag until
 * both inodes and the temporary file removal have been flushed. */
static fs_result_t swap_contents(fs_node_t *dest, fs_node_t *staged)
{
    mount_t *m = dest->vnode.mount;
    inode_t a, b;
    TRY(read_inode(m, dest->vnode.id, &a));
    TRY(read_inode(m, staged->vnode.id, &b));
    if (a.links != 1 || b.links != 1 || a.acl || b.acl)
        return FS_ERR_UNSUPPORTED;
    inode_t old = a;
    a.flags = (a.flags & ~EXTENTS) | (b.flags & EXTENTS);
    b.flags = (b.flags & ~EXTENTS) | (old.flags & EXTENTS);
    memcpy(a.ptr, b.ptr, sizeof(a.ptr));
    a.sectors = b.sectors;
    set_size(&a, staged->size);
    a.generation = fs_generation() + 1;
    memcpy(b.ptr, old.ptr, sizeof(b.ptr));
    b.sectors = old.sectors;
    set_size(&b, dest->size);
    TRY(save(m, dest->vnode.id, &a));
    TRY(save(m, staged->vnode.id, &b));
    if (!block_flush(m->device)) {
        m->failed = true;
        return FS_ERR_IO;
    }
    uint64_t size = dest->size;
    dest->size = staged->size;
    staged->size = size;
    return FS_OK;
}

const filesystem_t ext2_fs = {
    .name = "ext2", .mount = mount_ext, .unmount = unmount_ext, .sync = sync_ext,
    .next = next_ext, .transfer = ext_transfer, .truncate = resize,
    .create = create_ext, .symlink = create_inode, .remove = remove_ext, .rename = rename_ext,
    .link = link_ext, .swap_contents = swap_contents,
};

/* Commit only at the outer VFS operation. For example, unlink also
 * truncates the inode and both changes must be in the same transaction. */
static fs_result_t finish(mount_t *m, fs_result_t r)
{
    ext_t *e = m->data;
    if (!e->journal)
        return r;
    r = jbd_finish(e->journal, r);
    if (r) {
        e->next_block = 0;
        if (get(m, 1024 + 12, &e->sb.free_blocks, 8))
            m->failed = true;
    }
    return r;
}

/* Keep first-boot credentials and homes private on Unix hosts too. */
fs_result_t ext2_make_private(fs_node_t *node)
{
    mount_t *m = node->vnode.mount;
    if (!m || (m->fs != &ext2_fs && m->fs != &ext4_fs) || node->vnode.multiple_links)
        return FS_ERR_INVAL;
    inode_t i;
    TRY(read_inode(m, node->vnode.id, &i));
    i.mode &= ~077;
    return finish(m, save(m, node->vnode.id, &i));
}

static int journal_transfer(fs_node_t *n, fs_cursor_t *c, uint64_t off, void *buf,
                            size_t len, bool write)
{
    mount_t *m = n->vnode.mount;
    ext_t *e = m->data;
    if (!write || !e->journal)
        return ext_transfer(n, c, off, buf, len, write);
    int done = 0;
    while (len) {
        uint64_t size = n->size;
        unsigned part = len > 32768 ? 32768 : len;
        int ret = ext_transfer(n, c, off, (uint8_t *)buf + done, part, true);
        fs_result_t r = finish(m, ret < 0 ? -ret : FS_OK);
        if (r || !ret) {
            n->size = size;
            return done ?: -(int)(r ?: FS_ERR_IO);
        }
        done += ret;
        off += ret;
        len -= ret;
    }
    return done;
}

static fs_result_t journal_create(fs_node_t *dir, fs_node_t *n)
{
    return finish(dir->vnode.mount, create_ext(dir, n));
}

static fs_result_t journal_symlink(fs_node_t *dir, fs_node_t *n, const char *target)
{
    return finish(dir->vnode.mount, create_inode(dir, n, target));
}

static fs_result_t journal_link(fs_node_t *dir, fs_node_t *n, fs_node_t *source)
{
    return finish(dir->vnode.mount, link_ext(dir, n, source));
}

static fs_result_t journal_resize(fs_node_t *n, uint64_t size)
{
    uint64_t old = n->size;
    fs_result_t r = finish(n->vnode.mount, resize(n, size));
    if (r)
        n->size = old;
    return r;
}

static fs_result_t journal_remove(fs_node_t *n)
{
    uint64_t old = n->size;
    fs_result_t r = finish(n->vnode.mount, remove_ext(n));
    if (r)
        n->size = old;
    return r;
}

static fs_result_t journal_rename(fs_node_t *n, fs_node_t *dir, const char *name)
{
    return finish(n->vnode.mount, rename_ext(n, dir, name));
}

static fs_result_t journal_swap(fs_node_t *a, fs_node_t *b)
{
    return finish(a->vnode.mount, swap_contents(a, b));
}

const filesystem_t ext4_fs = {
    .name = "ext4", .mount = mount_ext, .unmount = unmount_ext, .sync = sync_ext,
    .next = next_ext, .transfer = journal_transfer, .truncate = journal_resize,
    .create = journal_create, .symlink = journal_symlink, .remove = journal_remove, .rename = journal_rename,
    .link = journal_link, .swap_contents = journal_swap, .enable_writes = sync_ext
};
