#include "internal.h"
#include <ciel/fs/storage.h>
#include <ciel/mm/memory.h>
#include <ciel/mm/memory_policy.h>

/* Advisory, untrusted ARGB previews, never a substitute for file contents.
 * The BSP checks an open descriptor for every copy. No file references
 * are retained, so cached previews cannot prevent unmount or replacement. */
typedef struct {
    unsigned uid, revision, generation;
    uintptr_t volume;
    uint64_t object, size;
} preview_key_t;

typedef struct {
    preview_key_t key;
    void *pixels;
    unsigned dimensions, pages, recent;
} preview_t;

static preview_t entries[4];
static unsigned clock, used;

unsigned proc_preview_pages(void)
{
    return used;
}

static void discard(preview_t *e)
{
    if (e->pixels) {
        pmm_free_contig(e->pixels, e->pages);
        used -= e->pages;
        *e = (preview_t){0};
    }
}

void preview_reclaim(void)
{
    if (used)
        for (unsigned i = 0; i < ARRAY_SIZE(entries); i++)
            discard(entries+i);
}

static preview_t *reserve(unsigned pages)
{
    unsigned limit = memory_policy()->cache_windows ? 64 : 32;
    if (pages > limit || pmm_free_bytes() < 1024 * 1024 + pages * PAGE_SIZE)
        return NULL;
    for (;;) {
        preview_t *oldest = NULL, *free = NULL;
        for (unsigned i = 0; i < ARRAY_SIZE(entries); i++) {
            preview_t *e = entries+i;
            if (!e->pixels)
                free = e;
            else if (!oldest || clock - e->recent > clock - oldest->recent)
                oldest = e;
        }
        if (free && used + pages <= limit)
            return free;
        if (!oldest)
            return NULL;
        discard(oldest);
    }
}

int process_preview(int fd, uintptr_t pixels, unsigned capacity, unsigned dimensions)
{
    file_t *file = proc_descriptor(fd);
    const ciel_user_t *user = process_user();
    if (!file || !file->node || file->node->type != FS_FILE || file->node->read_stream)
        return CIEL_ERR_BAD_DESCRIPTOR;
    if (!user || (file->flags & 3) == CIEL_O_WRONLY)
        return CIEL_ERR_ACCESS;
    const fs_node_t *node = file->node;
    const mount_t *mount = node->vnode.mount;
    if (!storage_online(mount) || node->unlinked || !file_matches(file, node))
        return CIEL_ERR_BUSY;
    /* Disk nodes may be reconstituted with filesystem-local revisions
     * after trim. Invalidate conservatively on any VFS generation change. */
    preview_key_t key = {
        user->uid, node->revision, mount ? fs_generation() : 0, (uintptr_t)mount,
        mount ? node->vnode.id : (uintptr_t)node, node->size
    };
    preview_t *hit = NULL;
    for (unsigned i = 0; i < ARRAY_SIZE(entries); i++) {
        preview_t *e = entries+i;
        if (e->pixels && e->key.uid == key.uid && e->key.volume == key.volume &&
            e->key.object == key.object) {
            if (e->key.revision != key.revision || e->key.size != key.size ||
                e->key.generation != key.generation)
                discard(e);
            else
                hit = e;
        }
    }
    bool publish = dimensions != 0;
    if (!publish) {
        if (!hit)
            return CIEL_ERR_NOT_FOUND;
        dimensions = hit->dimensions;
    }
    unsigned w = dimensions & 65535, h = dimensions >> 16;
    if (!w || !h || w > CIEL_GUI_IMAGE_WIDTH || h > CIEL_GUI_IMAGE_HEIGHT)
        return CIEL_ERR_INVALID;
    unsigned bytes = w * h * sizeof(uint32_t);
    if (w*h > capacity || !process_user_buffer(pixels, bytes, !publish))
        return CIEL_ERR_INVALID;
    if (!publish) {
        memcpy((void *)pixels, hit->pixels, bytes);
        hit->recent = ++clock;
        return dimensions;
    }
    unsigned pages = ALIGN_UP(bytes, PAGE_SIZE) / PAGE_SIZE;
    if (hit)
        discard(hit);
    preview_t *e = reserve(pages);
    void *copy = e ? pmm_alloc_contig(pages) : NULL;
    if (!copy)
        return CIEL_ERR_NO_MEMORY;
    memcpy(copy, (const void *)pixels, bytes);
    *e = (preview_t){key, copy, dimensions, pages, ++clock};
    used += pages;
    return 0;
}
