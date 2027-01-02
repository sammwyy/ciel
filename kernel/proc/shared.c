#include "internal.h"
#include <ciel/mm/heap.h>
#include <ciel/mm/memory.h>

typedef struct region {
    file_t file;
    struct region *source; /* read-only views pin the original description */
    unsigned pages, bytes;
    void *frames[];
} region_t;

typedef struct shared_mapping {
    struct shared_mapping *next;
    uintptr_t base;
    region_t *region;
} mapping_t;

static unsigned allocated_pages;

unsigned proc_shared_pages(void)
{
    return allocated_pages;
}

static void release_region(file_t *file)
{
    region_t *r = (region_t *)file;
    if (r->source) {
        file_close(&r->source->file);
        return;
    }
    for (unsigned i = 0; i < r->pages; i++)
        pmm_free_frame(r->frames[i]);
    allocated_pages -= r->pages;
}

static region_t *lookup(int fd)
{
    file_t *file = proc_descriptor(fd);
    return file && file->release == release_region ? (region_t *)file : NULL;
}

int process_shared_create(unsigned bytes)
{
    if (!bytes || bytes > CIEL_SHARED_MAX)
        return CIEL_ERR_INVALID;
    int fd = proc_free_fd();
    if (fd < 0)
        return fd;
    unsigned pages = ALIGN_UP(bytes, PAGE_SIZE) / PAGE_SIZE;
    /* Unmapped descriptors and queued attachments also pin physical RAM. */
    if ((allocated_pages + pages) * PAGE_SIZE > pmm_total_bytes() / 8 ||
        pmm_free_bytes() < pages * PAGE_SIZE + 512 * 1024)
        return CIEL_ERR_NO_MEMORY;
    region_t *r = kcalloc(1, sizeof(*r) + pages * sizeof(void *));
    if (!r)
        return CIEL_ERR_NO_MEMORY;
    r->file = (file_t){ .release = release_region, .refs = 1 };
    r->bytes = bytes;
    while (r->pages < pages) {
        void *frame = pmm_alloc_frame();
        if (!frame) {
            file_close(&r->file);
            return CIEL_ERR_NO_MEMORY;
        }
        memset(frame, 0, PAGE_SIZE);
        r->frames[r->pages++] = frame;
        allocated_pages++;
    }
    proc_current->files[fd] = &r->file;
    return fd;
}

int process_shared_size(int fd)
{
    region_t *r = lookup(fd);
    if (!r)
        return CIEL_ERR_BAD_DESCRIPTOR;
    return r->source ? r->source->bytes : r->bytes;
}

int process_shared_readonly(int fd)
{
    region_t *r = lookup(fd);
    if (!r)
        return CIEL_ERR_BAD_DESCRIPTOR;
    if (r->source)
        return process_dup(fd, -1);
    int slot = proc_free_fd();
    if (slot < 0)
        return slot;
    region_t *view = kcalloc(1, sizeof(*view));
    if (!view)
        return CIEL_ERR_NO_MEMORY;
    view->file = (file_t){ .release = release_region, .refs = 1 };
    view->source = (region_t *)file_share(&r->file);
    proc_current->files[slot] = &view->file;
    return slot;
}

uintptr_t process_shared_map(int fd, unsigned access)
{
    region_t *r = lookup(fd);
    bool write = access & CIEL_MAP_WRITE;
    if (!r || !(access & CIEL_MAP_READ) || (access & ~(CIEL_MAP_READ | CIEL_MAP_WRITE)) ||
        (r->source && write))
        return 0;
    if (r->source)
        r = r->source;

    /* Sorted, page-aligned mappings leave the ELF and stack ranges untouched. */
    uintptr_t base = USER_SHARED_BASE;
    mapping_t **link = &proc_current->mappings;
    while (*link && base + r->pages * PAGE_SIZE > (*link)->base) {
        base = (*link)->base + (*link)->region->pages * PAGE_SIZE;
        link = &(*link)->next;
    }
    if (base + r->pages * PAGE_SIZE > USER_TLS_BASE)
        return 0;
    mapping_t *m = kmalloc(sizeof(*m));
    if (!m)
        return 0;
    user_space_t *space = &proc_current->space;
    for (unsigned i = 0; i < r->pages; i++) {
        if (!user_space_map_shared(space, base + i * PAGE_SIZE, r->frames[i], write)) {
            while (i)
                user_space_unmap(space, base + --i * PAGE_SIZE);
            kfree(m);
            return 0;
        }
    }
    file_share(&r->file);
    *m = (mapping_t){ .base = base, .region = r, .next = *link };
    *link = m;
    return base;
}

static void unmap(process_t *p, mapping_t **link)
{
    mapping_t *m = *link;
    *link = m->next;
    for (unsigned i = 0; i < m->region->pages; i++)
        user_space_unmap(&p->space, m->base + i * PAGE_SIZE);
    file_close(&m->region->file);
    kfree(m);
}

int process_shared_unmap(uintptr_t address)
{
    for (mapping_t **link = &proc_current->mappings; *link; link = &(*link)->next) {
        if ((*link)->base == address) {
            unmap(proc_current, link);
            return 0;
        }
    }
    return CIEL_ERR_INVALID;
}

void proc_unmap_all(process_t *p)
{
    while (p->mappings)
        unmap(p, &p->mappings);
}
