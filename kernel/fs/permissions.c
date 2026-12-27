#include "internal.h"

bool fs_same_object(const fs_node_t *a, const fs_node_t *b)
{
    if (!a || !b)
        return false;
    return a == b || (a->vnode.mount && a->vnode.mount == b->vnode.mount &&
           a->vnode.mount->fs->link && a->vnode.id == b->vnode.id);
}

static bool writable_path(const fs_node_t *node)
{
    mount_t *m = node ? node->vnode.mount : NULL;
    if (m && (!m->writable || m->failed || !storage_online(m)))
        return false;
    for (; node && node->vnode.mount == m; node = node->parent)
        if (node->readonly || node->pins)
            return false;
    return true;
}

/* Hard links are uncommon. Only their cached names need alias checks;
 * a pinned name is never evicted. */
static bool aliases(fs_node_t *dir, const fs_node_t *file, bool update)
{
    for (fs_node_t *c = dir->children; c; c = c->next) {
        if (c->vnode.mount != file->vnode.mount)
            continue;
        if (fs_same_object(c, file)) {
            if (!update && !writable_path(c))
                return false;
            if (update) {
                c->size = file->size;
                c->revision = file->revision;
                if (c != file)
                    vfs_notify(c, CIEL_WATCH_MODIFY);
            }
        }
        if (c->children && !aliases(c, file, update))
            return false;
    }
    return true;
}

bool fs_writable(const fs_node_t *node)
{
    if (!node || !writable_path(node))
        return false;
    if (!node->vnode.multiple_links)
        return true;
    mount_t *m = node->vnode.mount;
    /* The image may contain another link under /apps that is not cached.
     * Never allow edits through a second path into the managed tree. */
    return !vfs_is_data_root(m->root) && aliases(m->root, node, false);
}

void vfs_modified(fs_node_t *node)
{
    node->revision = vfs_touch_generation();
    node->modified = fs_clock_ms();
    vfs_notify(node, CIEL_WATCH_MODIFY);
    if (node->vnode.multiple_links) {
        mount_t *m = node->vnode.mount;
        aliases(vfs_is_data_root(m->root) ? fs_root() : m->root, node, true);
    }
}
