#include "internal.h"

static bool pinned_tree(const fs_node_t *node)
{
    if (node->pins)
        return true;
    for (fs_node_t *child = node->children; child; child = child->next)
        if (pinned_tree(child))
            return true;
    return false;
}

/* Creation and removal */

fs_result_t vfs_validate_name(const char *name)
{
    if (name[0] == '\0')
        return FS_ERR_INVAL;
    if (strlen(name) >= FS_NAME_MAX)
        return FS_ERR_NAMETOOLONG;
    if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0)
        return FS_ERR_INVAL;
    if (strchr(name, '/'))
        return FS_ERR_INVAL;
    return FS_OK;
}

static fs_result_t create_at(fs_node_t *cwd, const char *path, fs_type_t type,
                             fs_node_t **out, const char *target)
{
    fs_node_t *dir;
    char       name[FS_NAME_MAX];

    fs_result_t r = fs_resolve_parent(cwd, path, &dir, name, sizeof(name));
    if (r != FS_OK)
        return r;
    r = vfs_validate_name(name);
    if (r != FS_OK)
        return r;
    if (!fs_writable(dir))
        return FS_ERR_ROFS;
    fs_node_t *existing;
    r = fs_lookup(dir, name, &existing);
    if (r == FS_OK)
        return FS_ERR_EXIST;
    if (r != FS_ERR_NOENT)
        return r;

    fs_node_t *node = vfs_node_alloc(name, type);
    if (!node)
        return FS_ERR_NOMEM;
    mount_t *m = dir->vnode.mount;
    if (type == FS_SYMLINK) {
        node->vnode.mount = m;
        if (m)
            r = m->fs->symlink ? m->fs->symlink(dir, node, target) : FS_ERR_UNSUPPORTED;
        else {
            fs_cursor_t cursor = {0};
            int n = ramfs_fs.transfer(node, &cursor, 0, (void *)target, strlen(target), true);
            r = n < 0 ? (fs_result_t)-n : FS_OK;
        }
        if (r) {
            vfs_node_free(node);
            return r;
        }
    } else if (m) {
        node->vnode.mount = m;
        r = m->fs->create ? m->fs->create(dir, node) : FS_ERR_UNSUPPORTED;
        if (r != FS_OK) {
            vfs_node_free(node);
            return r;
        }
    }
    vfs_node_link(dir, node);
    if (out)
        *out = node;
    return FS_OK;
}

fs_result_t vfs_create_at(fs_node_t *cwd, const char *path, fs_type_t type, fs_node_t **out)
{
    if (type != FS_FILE && type != FS_DIR)
        return FS_ERR_INVAL;
    return create_at(cwd, path, type, out, NULL);
}

fs_result_t fs_symlink(fs_node_t *cwd, const char *path, const char *target)
{
    if (!target || !*target || strlen(target) >= FS_PATH_MAX)
        return FS_ERR_INVAL;
    return create_at(cwd, path, FS_SYMLINK, NULL, target);
}

fs_result_t fs_mkdir(fs_node_t *cwd, const char *path, fs_node_t **out)
{
    return vfs_create_at(cwd, path, FS_DIR, out);
}

fs_result_t fs_create(fs_node_t *cwd, const char *path, fs_node_t **out)
{
    return vfs_create_at(cwd, path, FS_FILE, out);
}

fs_result_t fs_mkdir_p(fs_node_t *cwd, const char *path, fs_node_t **out)
{
    if (!path || !fs_root())
        return FS_ERR_INVAL;

    fs_node_t  *node = (*path == '/') ? fs_root() : (cwd ? cwd : fs_root());
    const char *p    = path;
    while (*p == '/')
        p++;

    char component[FS_NAME_MAX];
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

        fs_node_t *child;
        fs_result_t r = fs_lookup(node, component, &child);
        if (!r && child->type == FS_SYMLINK)
            r = fs_walk(node, component, true, &child);
        if (r == FS_ERR_NOENT)
            r = fs_mkdir(node, component, &child);
        if (r != FS_OK)
            return r;
        node = child;
    }
    if (out)
        *out = node;
    return FS_OK;
}

fs_result_t fs_touch(fs_node_t *cwd, const char *path, fs_node_t **out)
{
    fs_node_t  *node;
    fs_result_t r = fs_walk(cwd, path, true, &node);
    if (r == FS_OK) {
        if (!fs_writable(node))
            return FS_ERR_ROFS;
        node->modified = fs_clock_ms();
        vfs_notify(node, CIEL_WATCH_MODIFY);
        if (out)
            *out = node;
        return FS_OK;
    }
    if (r != FS_ERR_NOENT)
        return r;
    return fs_create(cwd, path, out);
}

fs_result_t fs_remove_node(fs_node_t *node, bool recursive)
{
    if (!node)
        return FS_ERR_NOENT;
    if (node == fs_root())
        return FS_ERR_ROOT;
    if (node->mountpoint || !fs_writable(node) || pinned_tree(node))
        return FS_ERR_ROFS;
    mount_t *m = node->vnode.mount;
    if (m) {
        if (node == m->root || node->refs)
            return FS_ERR_BUSY;
        if (!m->fs->remove)
            return FS_ERR_UNSUPPORTED;
        if (recursive && node->type == FS_DIR) {
            for (;;) {
                fs_iter_t it = {0};
                fs_node_t *child = fs_next(node, &it);
                if (!child) {
                    if (it.error != FS_ERR_NOENT)
                        return it.error;
                    break;
                }
                fs_node_t *cached;
                fs_result_t r = fs_lookup(node, child->name, &cached);
                if (r || (r = fs_remove_node(cached, true)))
                    return r;
            }
        }
        fs_result_t r = m->fs->remove(node);
        if (r != FS_OK)
            return r;
    } else if (node->type == FS_DIR && node->children && !recursive)
        return FS_ERR_NOTEMPTY;

    vfs_node_unlink(node);
    vfs_node_free_tree(node);
    return FS_OK;
}

fs_result_t fs_remove(fs_node_t *cwd, const char *path, bool recursive)
{
    fs_node_t  *node;
    fs_result_t r = fs_walk(cwd, path, false, &node);
    if (r != FS_OK)
        return r;
    return fs_remove_node(node, recursive);
}

fs_result_t fs_link(fs_node_t *dir, const char *name, fs_node_t *source)
{
    if (!dir || !source || source->type != FS_FILE || vfs_validate_name(name))
        return FS_ERR_INVAL;
    mount_t *m = dir->vnode.mount;
    if (m != source->vnode.mount)
        return FS_ERR_CROSSDEV;
    if (!m || !m->fs->link)
        return FS_ERR_UNSUPPORTED;
    if (!fs_writable(dir) || !fs_writable(source))
        return FS_ERR_ROFS;
    fs_node_t *node;
    fs_result_t r = fs_lookup(dir, name, &node);
    if (r != FS_ERR_NOENT)
        return r ?: FS_ERR_EXIST;
    node = vfs_node_alloc(name, FS_FILE);
    if (!node)
        return FS_ERR_NOMEM;
    r = m->fs->link(dir, node, source);
    if (r)
        vfs_node_free(node);
    else
        vfs_node_link(dir, node);
    return r;
}

static void relocate(fs_node_t *node, fs_node_t *dir, const char *name)
{
    vfs_invalidate_path(node);
    vfs_node_unlink(node);
    strlcpy(node->name, name, sizeof(node->name));
    vfs_node_link(dir, node);
    node->modified = fs_clock_ms();
}

fs_result_t fs_rename(fs_node_t *node, const char *new_name)
{
    if (!node)
        return FS_ERR_NOENT;
    if (node == fs_root())
        return FS_ERR_ROOT;
    if (node->mountpoint || !fs_writable(node) || pinned_tree(node))
        return FS_ERR_ROFS;
    fs_result_t r = vfs_validate_name(new_name);
    if (r != FS_OK)
        return r;
    if (strcmp(node->name, new_name) == 0)
        return FS_OK;
    fs_node_t *other;
    r = fs_lookup(node->parent, new_name, &other);
    if (r != FS_ERR_NOENT)
        return r ?: FS_ERR_EXIST;

    fs_node_t *dir = node->parent;
    mount_t *m = node->vnode.mount;
    if (m) {
        if (m->root == node || !m->fs->rename)
            return FS_ERR_UNSUPPORTED;
        r = m->fs->rename(node, dir, new_name);
        if (r != FS_OK)
            return r;
    }
    relocate(node, dir, new_name);
    return FS_OK;
}

/* Move and copy */

fs_result_t fs_move(fs_node_t *cwd, const char *src, const char *dst)
{
    fs_node_t  *node;
    fs_result_t r = fs_walk(cwd, src, false, &node);
    if (r != FS_OK)
        return r;
    if (node == fs_root())
        return FS_ERR_ROOT;

    fs_node_t *target_dir = NULL;
    char       new_name[FS_NAME_MAX];

    fs_node_t *existing = NULL;
    if (fs_walk(cwd, dst, false, &existing) == FS_OK && existing->type == FS_DIR) {
        /* Moving into an existing directory keeps the original name. */
        target_dir = existing;
        strlcpy(new_name, node->name, sizeof(new_name));
        if (fs_child(target_dir, new_name) == node)
            return FS_OK; /* already there */
    } else {
        r = fs_resolve_parent(cwd, dst, &target_dir, new_name,
                              sizeof(new_name));
        if (r != FS_OK)
            return r;
        r = vfs_validate_name(new_name);
        if (r != FS_OK)
            return r;
    }

    if (node->mountpoint)
        return FS_ERR_ROFS;
    if (node->vnode.mount != target_dir->vnode.mount)
        return FS_ERR_CROSSDEV;
    if (!fs_writable(node) || pinned_tree(node) || !fs_writable(target_dir))
        return FS_ERR_ROFS;
    if (fs_is_ancestor(node, target_dir))
        return FS_ERR_LOOP;

    fs_node_t *clash = NULL;
    r = fs_lookup(target_dir, new_name, &clash);
    if (r && r != FS_ERR_NOENT)
        return r;
    mount_t *m = node->vnode.mount;
    if (m) {
        if (clash)
            return FS_ERR_EXIST;
        if (node == m->root || !m->fs->rename)
            return FS_ERR_UNSUPPORTED;
        r = m->fs->rename(node, target_dir, new_name);
        if (r != FS_OK)
            return r;
    }
    if (clash && clash != node) {
        if (clash->type == FS_DIR)
            return FS_ERR_EXIST; /* never silently replace a directory */
        if (node->type == FS_DIR)
            return FS_ERR_EXIST;
        r = fs_remove_node(clash, false);
        if (r)
            return r;
    }

    relocate(node, target_dir, new_name);
    return FS_OK;
}
