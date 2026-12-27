#include "internal.h"
#include <ciel/mm/heap.h>

static size_t     node_count;
static uint32_t   generation;
static uint32_t   namespace_generation;

uint32_t fs_namespace_generation(void)
{
    return namespace_generation;
}

/* Every structural or content change bumps the generation counter so that
 * open file explorer windows can notice work done from a terminal. */
uint32_t vfs_touch_generation(void)
{
    return ++generation;
}

uint32_t fs_generation(void)
{
    return generation;
}

/* Node bookkeeping */

fs_node_t *vfs_node_alloc(const char *name, fs_type_t type)
{
    fs_node_t *node = kcalloc(1, sizeof(fs_node_t));
    if (!node)
        return NULL;
    strlcpy(node->name, name, sizeof(node->name));
    node->type     = type;
    node->modified = fs_clock_ms();
    node_count++;
    return node;
}

void vfs_node_free(fs_node_t *node)
{
    mount_t *m = node->vnode.mount;
    if (m && m->root == node) {
        if (m->fs && m->fs->unmount)
            m->fs->unmount(m);
        block_device_t *disk = m->device->parent ? m->device->parent : m->device;
        if (!--disk->refs)
            block_invalidate(disk);
        kfree(m);
    }
    if (!m)
        ramfs_release(node);
    node_count--;
    kfree(node);
}

/* Insert into the parent's child list, keeping it sorted by name. */
void vfs_node_link(fs_node_t *dir, fs_node_t *node)
{
    node->parent   = dir;
    fs_node_t **pp = &dir->children;
    while (*pp && strcmp((*pp)->name, node->name) < 0)
        pp = &(*pp)->next;
    node->next = *pp;
    *pp        = node;
    dir->modified = fs_clock_ms();
    namespace_generation = dir->revision = vfs_touch_generation();
    vfs_notify(node, CIEL_WATCH_CREATE);
}

void vfs_node_unlink(fs_node_t *node)
{
    fs_node_t *dir = node->parent;
    if (!dir)
        return;
    vfs_notify(node, CIEL_WATCH_REMOVE);
    for (fs_node_t **pp = &dir->children; *pp; pp = &(*pp)->next) {
        if (*pp == node) {
            *pp = node->next;
            break;
        }
    }
    node->next    = NULL;
    node->parent  = NULL;
    dir->modified = fs_clock_ms();
    namespace_generation = dir->revision = vfs_touch_generation();
}

void fs_hold(fs_node_t *node)
{
    if (node->vnode.mount)
        node->vnode.mount->refs++;
    node->refs++;
}

void fs_drop(fs_node_t *node)
{
    mount_t *m = node->vnode.mount;
    if (m)
        m->refs--;
    if (!--node->refs && node->unlinked && (!m || node != m->root))
        vfs_node_free(node);
    if (m && !m->refs && m->root->unlinked)
        vfs_node_free(m->root);
}

void vfs_node_free_tree(fs_node_t *node)
{
    vfs_end_watches(node);
    fs_node_t *child = node->children;
    while (child) {
        fs_node_t *next = child->next;
        vfs_node_free_tree(child);
        child = next;
    }
    node->children = node->parent = node->next = NULL;
    node->unlinked = true;
    mount_t *m = node->vnode.mount;
    if (!node->refs && !(m && m->root == node && m->refs))
        vfs_node_free(node);
}

size_t fs_node_count(void)
{
    return node_count;
}

void fs_detach(fs_node_t *node)
{
    vfs_node_unlink(node);
    vfs_node_free_tree(node);
}

static void trim(fs_node_t *dir)
{
    fs_node_t **p = &dir->children;
    while (*p) {
        fs_node_t *c = *p;
        if (c->children && c->vnode.mount)
            trim(c);
        mount_t *m = c->vnode.mount;
        if (m && !c->mountpoint && c != m->root && !c->refs && !c->pins &&
            !c->children && !c->watches) {
            *p = c->next;
            vfs_node_free(c);
        } else {
            p = &c->next;
        }
    }
}

void fs_reclaim(void)
{
    if (fs_root()) {
        fs_node_t *dir = fs_child(fs_root(), "volumes");
        if (dir) {
            for (fs_node_t *d = dir->children; d; ) {
                fs_node_t *next = d->next;
                mount_t *m = d->vnode.mount;
                if (m && !storage_online(m)) {
                    /* Wake a paged directory browser even if its iterator
                     * still holds the reference that prevents unmount. */
                    if (m->refs)
                        vfs_invalidate_path(d);
                    else
                        storage_unmount(m);
                }
                d = next;
            }
            trim(dir);
        }
        trim(fs_root());
    }
}
