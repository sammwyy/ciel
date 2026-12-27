#include "internal.h"
#include <ciel/mm/heap.h>
#include <uapi/ciel/errors.h>
#include <uapi/ciel/session.h>

#define WATCH_DEPTH 4u

/* Weak directory references keep cache entries resident without preventing
 * removal or unmount. The last descriptor releases the whole allocation. */
typedef struct file_watch {
    file_t file;
    struct file_watch *next;
    fs_node_t *dir;
    void (*wake)(file_t *);
    unsigned head, count;
    ciel_file_event_t pending[WATCH_DEPTH];
} watch_t;

static void release(file_t *file)
{
    watch_t *w = (watch_t *)file;
    if (!w->dir)
        return;
    watch_t **link = &w->dir->watches;
    while (*link != w)
        link = &(*link)->next;
    *link = w->next;
}

fs_result_t file_watch_open(fs_node_t *dir, void (*wake)(file_t *), file_t **out)
{
    if (dir->type != FS_DIR)
        return FS_ERR_NOTDIR;
    if (!storage_online(dir->vnode.mount))
        return FS_ERR_REMOVED;
    watch_t *w = kcalloc(1, sizeof(*w));
    if (!w)
        return FS_ERR_NOMEM;
    w->file = (file_t){ .refs = 1, .release = release };
    w->wake = wake;
    w->dir = dir;
    w->next = dir->watches;
    dir->watches = w;
    *out = &w->file;
    return FS_OK;
}

bool file_is_watch(const file_t *file)
{
    return file && file->release == release;
}

int file_watch_ready(file_t *file)
{
    watch_t *w = (watch_t *)file;
    if (!w->dir)
        return CIEL_READABLE | CIEL_HANGUP;
    return w->count ? CIEL_READABLE : 0;
}

int file_watch_read(file_t *file, void *buffer, size_t size)
{
    watch_t *w = (watch_t *)file;
    if (!size || !w->dir)
        return 0;
    if (size < sizeof(ciel_file_event_t))
        return CIEL_ERR_INVALID;
    if (!w->count)
        return CIEL_AGAIN;
    memcpy(buffer, &w->pending[w->head], sizeof(ciel_file_event_t));
    w->head = (w->head + 1) % WATCH_DEPTH;
    w->count--;
    return sizeof(ciel_file_event_t);
}

void vfs_notify(fs_node_t *node, unsigned type)
{
    if (!node->parent)
        return;
    for (watch_t *w = node->parent->watches; w; w = w->next) {
        unsigned tail = (w->head + w->count) % WATCH_DEPTH;
        if (w->count) {
            ciel_file_event_t *last = &w->pending[(tail + WATCH_DEPTH - 1) % WATCH_DEPTH];
            if (last->type == CIEL_WATCH_RESCAN ||
                (type == CIEL_WATCH_MODIFY && last->type == type && !strcmp(last->name, node->name)))
                continue;
        }
        if (w->count == WATCH_DEPTH) {
            w->pending[0] = (ciel_file_event_t){ .type = CIEL_WATCH_RESCAN };
            w->head = 0;
            w->count = 1;
            continue;
        }
        ciel_file_event_t *event = &w->pending[tail];
        *event = (ciel_file_event_t){ .type = type };
        strlcpy(event->name, node->name, sizeof(event->name));
        if (++w->count == 1 && w->wake)
            w->wake(&w->file);
    }
}

void vfs_end_watches(fs_node_t *dir)
{
    while (dir->watches) {
        watch_t *w = dir->watches;
        dir->watches = w->next;
        w->dir = NULL;
        w->next = NULL;
        if (w->wake)
            w->wake(&w->file);
    }
}

void vfs_invalidate_path(fs_node_t *node)
{
    if (node->type != FS_DIR)
        return;
    vfs_end_watches(node);
    for (fs_node_t *child = node->children; child; child = child->next)
        vfs_invalidate_path(child);
}
