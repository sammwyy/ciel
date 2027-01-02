#include "internal.h"
#include <ciel/mm/heap.h>
#include <ciel/mm/memory.h>

/* Names, open descriptions and mappings have independent lifetimes. Sparse
 * chunks cover 256 KiB apiece, with no frame array at all before first use. */
typedef struct chunk {
    struct chunk *next;
    unsigned index;
    void *frames[64];
} chunk_t;

typedef struct object {
    struct object *next;
    unsigned uid, id, refs, views, size;
    chunk_t *chunks;
    char name[];
} object_t;

typedef struct {
    file_t file;
    object_t *object;
} handle_t;

typedef struct file_view {
    struct file_view *next;
    file_t *file;
    uintptr_t start, end;
    uint64_t offset;
    bool shared;
} view_t;

static object_t *names;
static unsigned objects, next_id, pages;

unsigned proc_views_pages(void)
{
    return pages;
}

static void shrink(object_t *o, unsigned bytes)
{
    for (chunk_t **link = &o->chunks; *link;) {
        chunk_t *c = *link;
        for (unsigned i = 0; i < ARRAY_SIZE(c->frames); i++) {
            unsigned start = (c->index * 64 + i) * PAGE_SIZE;
            if (!c->frames[i])
                continue;
            if (start >= bytes) {
                pmm_free_frame(c->frames[i]);
                c->frames[i] = NULL;
                pages--;
            } else if (start + PAGE_SIZE > bytes)
                memset((char *)c->frames[i] + bytes - start, 0, start + PAGE_SIZE - bytes);
        }
        if (c->index * 64 * PAGE_SIZE >= bytes) {
            *link = c->next;
            kfree(c);
        } else
            link = &c->next;
    }
}

static void drop(object_t *o)
{
    if (!--o->refs) {
        shrink(o, 0);
        kfree(o);
        objects--;
    }
}

static void close_handle(file_t *f)
{
    drop(((handle_t *)f)->object);
}

static object_t *object(file_t *f)
{
    return f && f->release == close_handle ? ((handle_t *)f)->object : NULL;
}

void proc_shm_clear(void)
{
    while (names) {
        object_t *o = names;
        names = o->next;
        o->name[0] = 0;
        drop(o);
    }
}

bool proc_shm_info(file_t *f, ciel_file_info_t *info)
{
    object_t *o = object(f);
    if (o && info)
        *info = (ciel_file_info_t){.size = o->size, .inode = o->id, .device = ~0u,
            .uid = o->uid, .gid = process_user()->gid, .links = !!o->name[0],
            .writable = !!(f->flags & CIEL_O_RDWR)};
    return o != NULL;
}

int proc_shm_resize(file_t *f, uint64_t bytes)
{
    object_t *o = object(f);
    if (!(f->flags & CIEL_O_RDWR))
        return CIEL_ERR_ACCESS;
    if (bytes > USER_MAP_END - USER_MAP_BASE)
        return CIEL_ERR_INVALID;
    if (bytes < o->size) {
        if (o->views)
            return CIEL_ERR_BUSY;
        shrink(o, bytes);
    }
    o->size = bytes;
    return 0;
}

int process_shm(const char *name, unsigned flags, bool remove)
{
    if (*name != '/' || !name[1] || strchr(name + 1, '/') ||
        !strcmp(name, "/.") || !strcmp(name, "/..") ||
        (flags & ~(CIEL_O_RDWR | CIEL_O_CREAT | CIEL_O_EXCL | CIEL_O_TRUNC)) ||
        ((flags & CIEL_O_TRUNC) && !(flags & CIEL_O_RDWR)))
        return CIEL_ERR_INVALID;
    unsigned uid = process_user()->uid;
    object_t **slot = &names;
    while (*slot && ((*slot)->uid != uid || strcmp(name, (*slot)->name)))
        slot = &(*slot)->next;
    object_t *o = *slot;
    if (!o && (remove || !(flags & CIEL_O_CREAT)))
        return CIEL_ERR_NOT_FOUND;
    if (remove) {
        *slot = o->next;
        o->name[0] = 0;
        drop(o);
        return 0;
    }
    if (o && (flags & CIEL_O_CREAT) && (flags & CIEL_O_EXCL))
        return CIEL_ERR_EXISTS;
    int fd = proc_free_fd();
    if (fd < 0)
        return fd;
    if (!o && objects >= 64)
        return CIEL_ERR_NO_SPACE;
    handle_t *h = kcalloc(1, sizeof(*h));
    if (!h)
        return CIEL_ERR_NO_MEMORY;
    if (!o) {
        o = kcalloc(1, sizeof(*o) + strlen(name) + 1);
        if (!o) {
            kfree(h);
            return CIEL_ERR_NO_MEMORY;
        }
        o->uid = uid;
        o->id = ++next_id;
        o->refs = 1;
        memcpy(o->name, name, strlen(name) + 1);
        *slot = o;
        objects++;
    }
    o->refs++;
    h->object = o;
    h->file = (file_t){.release = close_handle, .refs = 1, .flags = flags & CIEL_O_RDWR};
    if ((flags & CIEL_O_TRUNC) && proc_shm_resize(&h->file, 0)) {
        file_close(&h->file);
        return CIEL_ERR_BUSY;
    }
    proc_current->files[fd] = &h->file;
    return fd;
}

static void *shared_frame(object_t *o, unsigned offset)
{
    if (offset >= o->size)
        return NULL;
    unsigned page = offset / PAGE_SIZE;
    chunk_t **link = &o->chunks;
    while (*link && (*link)->index != page / 64)
        link = &(*link)->next;
    if (*link && (*link)->frames[page % 64])
        return (*link)->frames[page % 64];
    if ((pages + 1) * PAGE_SIZE > pmm_total_bytes() / 8 || pmm_free_bytes() < 512 * 1024)
        return NULL;
    if (!*link) {
        *link = kcalloc(1, sizeof(chunk_t));
        if (!*link)
            return NULL;
        (*link)->index = page / 64;
    }
    void *frame = pmm_alloc_frame();
    if (frame) {
        memset(frame, 0, PAGE_SIZE);
        (*link)->frames[page % 64] = frame;
        pages++;
    }
    return frame;
}

int process_file_map(int fd, ciel_view_t v)
{
    file_t *f = proc_descriptor(fd);
    if (!f)
        return CIEL_ERR_BAD_DESCRIPTOR;
    if (!v.bytes || v.offset < 0 || v.offset % PAGE_SIZE ||
        v.flags & ~(CIEL_VIEW_WRITE | CIEL_VIEW_SHARED | CIEL_VIEW_POPULATE))
        return CIEL_ERR_INVALID;
    object_t *o = object(f);
    if (o) {
        if (!(v.flags & CIEL_VIEW_SHARED))
            return CIEL_ERR_UNSUPPORTED;
        if ((v.flags & CIEL_VIEW_WRITE) && !(f->flags & CIEL_O_RDWR))
            return CIEL_ERR_ACCESS;
        if ((uint64_t)v.offset + v.bytes > o->size)
            return CIEL_ERR_INVALID;
    } else {
        if (!f->node || f->directory || f->node->read_stream)
            return CIEL_ERR_UNSUPPORTED;
        if ((f->flags & 3) == CIEL_O_WRONLY)
            return CIEL_ERR_ACCESS;
        if ((v.flags & (CIEL_VIEW_SHARED | CIEL_VIEW_WRITE)) == (CIEL_VIEW_SHARED | CIEL_VIEW_WRITE) &&
            (!(f->flags & CIEL_O_RDWR) || !fs_writable(f->node)))
            return CIEL_ERR_ACCESS;
    }
    view_t *m = kmalloc(sizeof(*m));
    if (!m)
        return CIEL_ERR_NO_MEMORY;
    uintptr_t base = process_map(v.bytes, 0);
    if (!user_space_back(&proc_current->space, base, v.bytes, v.flags & CIEL_VIEW_WRITE)) {
        kfree(m);
        return CIEL_ERR_NO_MEMORY;
    }
    if (o)
        o->views++;
    *m = (view_t){proc_current->views, file_share(f), base, ALIGN_UP(base + v.bytes, PAGE_SIZE),
                  v.offset, !!(v.flags & CIEL_VIEW_SHARED)};
    proc_current->views = m;
    if ((v.flags & CIEL_VIEW_POPULATE) && !process_user_buffer(base, v.bytes, false)) {
        process_unmap(base, v.bytes);
        return CIEL_ERR_NO_MEMORY;
    }
    return base;
}

bool proc_view_fill(process_t *p, uintptr_t page, bool write)
{
    view_t *m = p->views;
    while (m && (page < m->start || page >= m->end))
        m = m->next;
    if (!m)
        return false;
    uint64_t pos = m->offset + (page - m->start);
    object_t *o = object(m->file);
    bool copying = user_space_cow(&p->space, page);
    if (!copying && (p->space.charged >= p->space.limit || !user_space_has_page(&p->space)))
        return false;
    bool cow = !m->shared && !write;
    void *frame;
    if (o)
        frame = shared_frame(o, pos);
    else if (m->shared || cow)
        frame = proc_cache_map(p, page, m->file->node, pos);
    else {
        fs_node_t *node = m->file->node;
        uint64_t size = fs_size(node);
        if (pos >= size || pmm_free_bytes() < 128 * 1024 || !(frame = pmm_alloc_frame()))
            return false;
        unsigned n = MIN(size - pos, PAGE_SIZE);
        if (!fs_read_at(node, pos, frame, n)) {
            pmm_free_frame(frame);
            return false;
        }
        if (n < PAGE_SIZE)
            memset((char *)frame + n, 0, PAGE_SIZE - n);
        /* fs_read_at observes the shared frame, including pending writes.
         * Detach only once the private copy has succeeded. */
        if (copying)
            proc_cache_release(p, page, page + PAGE_SIZE);
    }
    if (!frame)
        return false;
    user_space_fill(&p->space, page, frame, m->shared || cow, cow);
    return true;
}

int process_msync(uintptr_t base, unsigned bytes, unsigned flags)
{
    if (!bytes || (base & (PAGE_SIZE - 1)) || base < USER_MAP_BASE || base >= USER_MAP_END ||
        bytes > USER_MAP_END - base || flags & ~(CIEL_MS_SYNC | CIEL_MS_ASYNC | CIEL_MS_INVALIDATE) ||
        !!(flags & CIEL_MS_SYNC) == !!(flags & CIEL_MS_ASYNC))
        return CIEL_ERR_INVALID;
    uintptr_t end = ALIGN_UP(base + bytes, PAGE_SIZE);
    while (base < end) {
        view_t *m = proc_current->views;
        while (m && (base < m->start || base >= m->end))
            m = m->next;
        if (!m)
            return CIEL_ERR_NO_MEMORY;
        uintptr_t next = MIN(end, m->end);
        if (m->shared && m->file->node) {
            uint64_t pos = m->offset + (base - m->start);
            fs_result_t r = proc_cache_sync(m->file->node, pos, pos + (next - base), flags);
            if (r)
                return fs_public_error(r);
        }
        base = next;
    }
    return 0;
}

bool proc_view_release(process_t *p, uintptr_t start, uintptr_t end)
{
    bool cached = false;
    for (view_t **link = &p->views; *link;) {
        view_t *m = *link;
        object_t *o = object(m->file);
        cached |= !o && start < m->end && end > m->start;
        if (start <= m->start && end >= m->end) {
            *link = m->next;
            if (o)
                o->views--;
            file_close(m->file);
            kfree(m);
            continue;
        }
        if (start < m->end && end > m->start) {
            if (start > m->start && end < m->end) {
                view_t *tail = kmalloc(sizeof(*tail));
                if (!tail)
                    return false;
                *tail = *m;
                tail->offset += end - m->start;
                tail->start = end;
                file_share(m->file);
                if (o)
                    o->views++;
                m->next = tail;
            }
            if (start > m->start)
                m->end = start;
            else {
                m->offset += end - m->start;
                m->start = end;
            }
        }
        link = &m->next;
    }
    if (cached)
        proc_cache_release(p, start, end);
    return true;
}
