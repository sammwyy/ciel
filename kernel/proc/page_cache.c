#include "internal.h"
#include <ciel/fs/storage.h>
#include <ciel/mm/heap.h>
#include <ciel/mm/memory.h>

/* One physical copy per (mount, inode, offset). Track only resident aliases:
 * a sparse 64 MiB reservation does not allocate a 16K-entry frame array. */
typedef struct alias {
    struct alias *next;
    user_space_t *space;
    uintptr_t page;
} alias_t;

typedef struct cached {
    struct cached *next;
    fs_node_t *node;
    uint64_t offset;
    uint8_t *frame;
    alias_t *aliases;
    bool dirty;
} cached_t;

enum { BUCKETS = 32 };
static cached_t *buckets[BUCKETS];
static unsigned resident;

unsigned proc_page_cache_pages(void)
{
    return resident;
}

static cached_t **bucket(uint64_t offset)
{
    return &buckets[offset / PAGE_SIZE % BUCKETS];
}

static cached_t *find(fs_node_t *node, uint64_t offset)
{
    for (cached_t *c = *bucket(offset); c; c = c->next)
        if (c->offset == offset && fs_same_object(node, c->node))
            return c;
    return NULL;
}

static void *lookup(fs_node_t *node, uint64_t offset)
{
    cached_t *c = find(node, offset);
    return c ? c->frame : NULL;
}

static bool busy(fs_node_t *node)
{
    for (unsigned i = 0; i < BUCKETS; i++)
        for (cached_t *c = buckets[i]; c; c = c->next)
            if (fs_same_object(node, c->node))
                return true;
    return false;
}

static unsigned sample(cached_t *c, unsigned clear)
{
    unsigned flags = 0;
    for (alias_t *a = c->aliases; a; a = a->next)
        flags |= user_space_sample(a->space, a->page, clear);
    return flags;
}

static fs_result_t writeback(cached_t *c)
{
    c->dirty |= !!(sample(c, VM_DIRTY) & VM_DIRTY);
    if (!c->dirty)
        return FS_OK;
    uint64_t size = fs_size(c->node);
    if (c->offset >= size)
        return FS_ERR_IO;
    fs_result_t r = fs_write_at(c->node, c->offset, c->frame, MIN(PAGE_SIZE, size - c->offset));
    if (!r)
        c->dirty = false;
    return r;
}

static void discard(cached_t **link)
{
    cached_t *c = *link;
    *link = c->next;
    while (c->aliases) {
        alias_t *a = c->aliases;
        c->aliases = a->next;
        user_space_sample(a->space, a->page, VM_EVICT);
        kfree(a);
    }
    pmm_free_frame(c->frame);
    fs_drop(c->node);
    kfree(c);
    if (!--resident)
        fs_pages = NULL;
}

static void resize(fs_node_t *node, uint64_t old)
{
    uint64_t end = MIN(old, node->size);
    for (unsigned i = 0; i < BUCKETS; i++)
        for (cached_t **link = buckets + i; *link;) {
            cached_t *c = *link;
            if (fs_same_object(node, c->node)) {
                if (c->offset >= node->size) {
                    discard(link);
                    continue;
                }
                /* Never publish stores to padding past the old or new EOF. */
                if (c->offset <= end && end - c->offset < PAGE_SIZE)
                    memset(c->frame + (end - c->offset), 0, PAGE_SIZE - (end - c->offset));
            }
            link = &c->next;
        }
}

static fs_result_t flush(mount_t *mount)
{
    for (unsigned i = 0; i < BUCKETS; i++)
        for (cached_t **link = buckets + i; *link;) {
            cached_t *c = *link;
            if (c->node->vnode.mount == mount) {
                fs_result_t r = writeback(c);
                if (r)
                    return r;
                if (!c->aliases) {
                    discard(link);
                    continue;
                }
            }
            link = &c->next;
        }
    return FS_OK;
}

void *proc_cache_map(process_t *p, uintptr_t address, fs_node_t *node, uint64_t offset)
{
    static const fs_pages_t ops = {lookup, resize, flush, busy};
    if (!storage_online(node->vnode.mount) || offset >= fs_size(node))
        return NULL;
    alias_t *a = kmalloc(sizeof(*a));
    if (!a)
        return NULL;
    cached_t *c = find(node, offset);
    if (!c) {
        unsigned len = MIN(PAGE_SIZE, fs_size(node) - offset);
        c = kcalloc(1, sizeof(*c));
        if (!c || pmm_free_bytes() < 128 * 1024 || !(c->frame = pmm_alloc_frame()) ||
            !fs_read_at(node, offset, c->frame, len)) {
            if (c && c->frame)
                pmm_free_frame(c->frame);
            kfree(c);
            kfree(a);
            return NULL;
        }
        memset(c->frame + len, 0, PAGE_SIZE - len);
        fs_hold(node);
        c->node = node;
        c->offset = offset;
        c->next = *bucket(offset);
        *bucket(offset) = c;
        resident++;
        fs_pages = &ops;
    }
    *a = (alias_t){c->aliases, &p->space, address};
    c->aliases = a;
    return c->frame;
}

fs_result_t proc_cache_sync(fs_node_t *node, uint64_t first, uint64_t end, unsigned flags)
{
    for (unsigned i = 0; i < BUCKETS; i++)
        for (cached_t **link = buckets + i; *link;) {
            cached_t *c = *link;
            if (first <= c->offset && c->offset < end && fs_same_object(node, c->node)) {
                fs_result_t r = writeback(c);
                if (r)
                    return r;
                if (flags & CIEL_MS_INVALIDATE) {
                    discard(link);
                    continue;
                }
            }
            link = &c->next;
        }
    return flags & CIEL_MS_SYNC ? storage_flush(node->vnode.mount) : FS_OK;
}

void proc_cache_release(process_t *p, uintptr_t start, uintptr_t end)
{
    if (!resident)
        return;
    for (unsigned i = 0; i < BUCKETS; i++)
        for (cached_t **link = buckets + i; *link;) {
            cached_t *c = *link;
            for (alias_t **ref = &c->aliases; *ref;) {
                alias_t *a = *ref;
                if (a->space == &p->space && start <= a->page && a->page < end) {
                    c->dirty |= !!(user_space_sample(a->space, a->page, VM_EVICT) & VM_DIRTY);
                    *ref = a->next;
                    kfree(a);
                } else
                    ref = &a->next;
            }
            /* Failed writes remain available for retry at the next sync. */
            if (!c->aliases && (!storage_online(c->node->vnode.mount) || !writeback(c)))
                discard(link);
            else
                link = &c->next;
        }
}

/* Second chance: scan a single bucket per BSP turn. Never evict an anonymous
 * page, and bound synchronous disk work to a single dirty page per turn. */
void proc_cache_reclaim(void)
{
    static unsigned hand;
    if (!resident)
        return;
    bool wrote = false;
    for (cached_t **link = &buckets[hand++ % BUCKETS]; *link;) {
        cached_t *c = *link;
        unsigned flags = sample(c, VM_ACCESSED);
        if (!(flags & VM_ACCESSED)) {
            bool dirty = c->dirty || (flags & VM_DIRTY);
            if (!dirty || (!wrote && !writeback(c))) {
                wrote |= dirty;
                discard(link);
                continue;
            }
            wrote = true;
        }
        link = &c->next;
    }
}
