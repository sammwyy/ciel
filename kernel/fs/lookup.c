#include "internal.h"
#include <ciel/core/accounts.h>
#include <ciel/mm/heap.h>

fs_node_t *fs_next(const fs_node_t *dir, fs_iter_t *it)
{
    if (!dir || dir->type != FS_DIR || it->error)
        return NULL;
    if (dir->unlinked || ((it->previous || it->pos) && it->generation != dir->revision)) {
        it->error = FS_ERR_BUSY;
        return NULL;
    }
    it->generation = dir->revision;
    it->recorded_date = 0;
    mount_t *m = dir->vnode.mount;
    if (!m || (vfs_is_app_overlay(dir) && !it->factory_done)) {
        fs_node_t *entry = it->previous ? it->previous->next : dir->children;
        while (entry && entry->vnode.mount && !entry->mountpoint)
            entry = entry->next;
        if (entry)
            return it->previous = entry;
        if (!m) {
            it->error = FS_ERR_NOENT;
            return NULL;
        }
        it->factory_done = true;
    }
    if (!storage_online(m)) {
        it->error = FS_ERR_REMOVED;
        return NULL;
    }
    bool shadow;
    do {
        memset(&it->entry, 0, sizeof(it->entry));
        it->entry.vnode.mount = m;
        it->entry.parent = (fs_node_t *)dir;
        it->error = m->fs->next(dir, it);
        shadow = false;
        if (!it->error && vfs_is_app_overlay(dir))
            for (fs_node_t *c = dir->children; c; c = c->next)
                if (c->vnode.mount != m && !strcmp(c->name, it->entry.name))
                    shadow = true;
    } while (shadow);
    if (!it->error && it->entry.type == FS_DIR) {
        unsigned depth = 0;
        for (const fs_node_t *p = dir; p && p->vnode.mount == m; p = p->parent)
            if (p->vnode.id == it->entry.vnode.id || ++depth > 32) {
                it->error = FS_ERR_LOOP;
                return NULL;
            }
    }
    return it->error ? NULL : &it->entry;
}

static bool matches(const fs_node_t *node, const char *name)
{
    mount_t *m = node->vnode.mount;
    if (m && node != m->root && m->fs->fold_case)
        return !kstrcasecmp(node->name, name) ||
               (*node->alias && !kstrcasecmp(node->alias, name));
    return !strcmp(node->name, name);
}

fs_result_t fs_lookup(const fs_node_t *dir, const char *name, fs_node_t **out)
{
    if (!dir || dir->type != FS_DIR)
        return FS_ERR_NOTDIR;
    if (!storage_online(dir->vnode.mount))
        return FS_ERR_REMOVED;
    if (account_installed() && dir->readonly && dir->parent == fs_root() && !strcmp(dir->name, "users") &&
        strcmp(name, account_current()->username))
        return FS_ERR_ACCESS;
    for (fs_node_t *c = dir->children; c; c = c->next)
        if (matches(c, name)) {
            *out = c;
            return FS_OK;
        }
    if (!dir->vnode.mount)
        return FS_ERR_NOENT;
    fs_iter_t it = {0};
    mount_t *m = dir->vnode.mount;
    bool hinted = m->hint.pos && m->hint.directory == dir->vnode.id &&
                  m->hint.generation == fs_generation() && !strcmp(name, m->hint.name) &&
                  !vfs_is_app_overlay(dir);
    if (hinted) {
        it.pos = m->hint.pos;
        it.cursor = m->hint.cursor;
        it.generation = dir->revision;
    }
    for (;;) {
        fs_node_t *c = fs_next(dir, &it);
        if (hinted && (!c || !matches(c, name))) {
            hinted = false;
            it = (fs_iter_t){0};
            continue;
        }
        if (!c)
            return it.error;
        if (!matches(c, name))
            continue;
        fs_node_t *cached = vfs_node_alloc(c->name, c->type);
        if (!cached)
            return FS_ERR_NOMEM;
        *cached = *c;
        cached->next = dir->children;
        ((fs_node_t *)dir)->children = cached;
        *out = cached;
        return FS_OK;
    }
}

fs_node_t *fs_child(const fs_node_t *dir, const char *name)
{
    fs_node_t *node;
    return fs_lookup(dir, name, &node) == FS_OK ? node : NULL;
}

size_t fs_child_count(const fs_node_t *dir)
{
    size_t n = 0;
    if (!dir || dir->type != FS_DIR)
        return 0;
    fs_iter_t it = {0};
    while (fs_next(dir, &it))
        n++;
    return n;
}

bool fs_is_ancestor(const fs_node_t *ancestor, const fs_node_t *node)
{
    for (const fs_node_t *n = node; n; n = n->parent)
        if (n == ancestor)
            return true;
    return false;
}

/* Copy the next path component into `out`, returning the position after it. */
const char *vfs_next_component(const char *p, char *out, size_t out_size,
                               bool *too_long)
{
    size_t n = 0;
    *too_long = false;
    while (*p && *p != '/') {
        if (n + 1 < out_size)
            out[n] = *p;
        else
            *too_long = true;
        n++;
        p++;
    }
    out[n < out_size ? n : out_size - 1] = '\0';
    while (*p == '/')
        p++;
    return p;
}

fs_result_t fs_readlink(const fs_node_t *node, char target[FS_PATH_MAX])
{
    if (!node || node->type != FS_SYMLINK || !node->size)
        return FS_ERR_INVAL;
    if (node->size >= FS_PATH_MAX)
        return FS_ERR_NAMETOOLONG;
    if (!storage_online(node->vnode.mount))
        return FS_ERR_REMOVED;
    const filesystem_t *driver = node->vnode.mount ? node->vnode.mount->fs : &ramfs_fs;
    fs_cursor_t cursor = {0};
    int n = driver->transfer((fs_node_t *)node, &cursor, 0, target, node->size, false);
    if (n < 0 || (unsigned)n != node->size)
        return FS_ERR_IO;
    target[n] = 0;
    return strlen(target) == (size_t)n ? FS_OK : FS_ERR_CORRUPT;
}

static fs_result_t resolve(fs_node_t *cwd, const char *path, fs_node_t **out,
                           bool follow_last, char **scratch)
{
    if (!path || !fs_root())
        return FS_ERR_INVAL;

    fs_node_t *node = (*path == '/') ? fs_root() : (cwd ? cwd : fs_root());
    const char *p   = path;
    while (*p == '/')
        p++;

    char component[FS_NAME_MAX];
    unsigned links = 0;
    while (*p) {
        bool too_long;
        p = vfs_next_component(p, component, sizeof(component), &too_long);
        if (too_long)
            return FS_ERR_NAMETOOLONG;
        if (component[0] == '\0' || strcmp(component, ".") == 0)
            continue;
        if (strcmp(component, "..") == 0) {
            node = node->parent ? node->parent : fs_root();
            continue;
        }
        if (node->type != FS_DIR)
            return FS_ERR_NOTDIR;
        fs_result_t r = fs_lookup(node, component, &node);
        if (r != FS_OK)
            return r;
        if (node->type == FS_SYMLINK && scratch && (*p || follow_last)) {
            if (++links > 16)
                return FS_ERR_LOOP;
            if (!*scratch && !(*scratch = kmalloc(FS_PATH_MAX)))
                return FS_ERR_NOMEM;
            /* Save the suffix at the far end before replacing the target.
             * The suffix may already point into this same scratch buffer. */
            size_t tail = strlen(p), len = node->size;
            if (node->size >= FS_PATH_MAX || len + (tail ? 1 + tail : 0) >= FS_PATH_MAX)
                return FS_ERR_NAMETOOLONG;
            if (tail)
                memmove(*scratch + len + 1, p, tail + 1);
            r = fs_readlink(node, *scratch);
            if (r)
                return r;
            if (tail)
                (*scratch)[len] = '/';
            p = *scratch;
            node = *p == '/' ? fs_root() : node->parent;
            while (*p == '/')
                p++;
        }
    }

    if (out)
        *out = node;
    return FS_OK;
}

fs_result_t fs_resolve(fs_node_t *cwd, const char *path, fs_node_t **out)
{
    return resolve(cwd, path, out, false, NULL);
}

fs_result_t fs_walk(fs_node_t *cwd, const char *path, bool follow_last, fs_node_t **out)
{
    char *scratch = NULL;
    fs_result_t r = resolve(cwd, path, out, follow_last, &scratch);
    kfree(scratch);
    return r;
}

fs_result_t fs_resolve_parent(fs_node_t *cwd, const char *path,
                              fs_node_t **parent, char *name, size_t name_size)
{
    if (!path || !fs_root())
        return FS_ERR_INVAL;

    /* Trim trailing slashes so "a/b/" behaves like "a/b". */
    size_t len = strlen(path);
    while (len > 1 && path[len - 1] == '/')
        len--;
    if (len == 0 || (len == 1 && path[0] == '/'))
        return FS_ERR_ROOT;

    /* Split at the final separator. */
    size_t split = len;
    while (split > 0 && path[split - 1] != '/')
        split--;

    const char *leaf     = path + split;
    size_t      leaf_len = len - split;
    if (leaf_len == 0)
        return FS_ERR_INVAL;
    if (leaf_len >= name_size || leaf_len >= FS_NAME_MAX)
        return FS_ERR_NAMETOOLONG;

    char leaf_buf[FS_NAME_MAX];
    memcpy(leaf_buf, leaf, leaf_len);
    leaf_buf[leaf_len] = '\0';

    fs_node_t *dir = NULL;
    if (split == 0) {
        dir = cwd ? cwd : fs_root();
    } else {
        char prefix[FS_PATH_MAX];
        size_t plen = split;
        if (plen >= sizeof(prefix))
            return FS_ERR_NAMETOOLONG;
        memcpy(prefix, path, plen);
        prefix[plen] = '\0';
        fs_result_t r = fs_walk(cwd, prefix, true, &dir);
        if (r != FS_OK)
            return r;
    }

    /* "." and ".." as the final component refer to a directory, not a name. */
    if (strcmp(leaf_buf, ".") == 0 || strcmp(leaf_buf, "..") == 0)
        return FS_ERR_INVAL;
    if (dir->type != FS_DIR)
        return FS_ERR_NOTDIR;

    strlcpy(name, leaf_buf, name_size);
    *parent = dir;
    return FS_OK;
}

size_t fs_path(const fs_node_t *node, char *buf, size_t size)
{
    if (!node || size == 0)
        return 0;

    size_t pos = size - 1;
    buf[pos] = '\0';
    do {
        size_t len = node->parent ? strlen(node->name) : 0;
        if (pos <= len) {
            buf[0] = '\0';
            return 0;
        }
        pos -= len;
        memcpy(buf + pos, node->name, len);
        buf[--pos] = '/';
        node = node->parent;
    } while (node && node->parent);
    memmove(buf, buf + pos, size - pos);
    return size - pos - 1;
}

bool fs_relative_path(const char *path)
{
    if (!path || !*path || strlen(path) >= FS_PATH_MAX)
        return false;
    for (const char *start = path; ; path++) {
        if (*path && *path != '/') {
            if ((unsigned char)*path < 32 || *path == '\\' || *path == ':')
                return false;
            continue;
        }
        size_t n = path - start;
        if (!n || n >= FS_NAME_MAX || (n == 1 && *start == '.') ||
            (n == 2 && !memcmp(start, "..", 2)))
            return false;
        if (!*path)
            return true;
        start = path + 1;
    }
}
