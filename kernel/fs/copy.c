#include "internal.h"
#include <ciel/mm/heap.h>

static fs_result_t copy_link(fs_node_t *src, fs_node_t *dir, const char *name, fs_node_t **out)
{
    char target[FS_PATH_MAX];
    fs_result_t r = fs_readlink(src, target);
    if (!r)
        r = fs_symlink(dir, name, target);
    return !r && out ? fs_lookup(dir, name, out) : r;
}

static fs_result_t copy_node(fs_node_t *src, fs_node_t *dst_dir,
                             const char *new_name, bool recursive,
                             fs_node_t **out, unsigned depth)
{
    if (depth >= 16)
        return FS_ERR_LOOP;
    if (!src || !dst_dir || dst_dir->type != FS_DIR)
        return FS_ERR_INVAL;
    if (!fs_writable(dst_dir))
        return FS_ERR_ROFS;
    fs_result_t r = vfs_validate_name(new_name);
    if (r != FS_OK)
        return r;
    if (src->type == FS_DIR && !recursive)
        return FS_ERR_ISDIR;
    if (src->type == FS_DIR && fs_is_ancestor(src, dst_dir))
        return FS_ERR_LOOP;

    if (src->type == FS_SYMLINK)
        return copy_link(src, dst_dir, new_name, out);
    fs_node_t *clash = fs_child(dst_dir, new_name);
    if (clash) {
        if (clash == src)
            return FS_ERR_EXIST;
        if (clash->type == FS_DIR || src->type == FS_DIR)
            return FS_ERR_EXIST;
        if (dst_dir->vnode.mount)
            return FS_ERR_EXIST;
        r = fs_remove_node(clash, false);
        if (r)
            return r;
    }

    fs_node_t *copy;
    r = vfs_create_at(dst_dir, new_name, src->type, &copy);
    if (r)
        return r;

    if (src->type == FS_FILE) {
        r = FS_OK;
        file_t *in = NULL, *dest = NULL;
        uint8_t *chunk = kmalloc(1024);
        r = chunk ? file_open(src, 0, &in) : FS_ERR_NOMEM;
        if (!r)
            r = file_open(copy, 1, &dest);
        while (!r) {
            int n = file_read(in, chunk, 1024);
            if (!n)
                break;
            if (n < 0 || file_write(dest, chunk, n) != n)
                r = FS_ERR_IO;
        }
        file_close(in);
        file_close(dest);
        kfree(chunk);
        if (r != FS_OK) {
            fs_remove_node(copy, false);
            return r;
        }
    } else {
        fs_iter_t it = {0};
        for (fs_node_t *child; (child = fs_next(src, &it)); ) {
            r = copy_node(child, copy, child->name, true, NULL, depth + 1);
            if (r != FS_OK) {
                fs_remove_node(copy, true);
                return r;
            }
        }
        if (it.error != FS_ERR_NOENT)
            return it.error;
    }
    if (out)
        *out = copy;
    return FS_OK;
}

fs_result_t fs_copy_node(fs_node_t *src, fs_node_t *dst_dir,
                         const char *new_name, bool recursive,
                         fs_node_t **out)
{
    return copy_node(src, dst_dir, new_name, recursive, out, 0);
}

fs_result_t fs_copy(fs_node_t *cwd, const char *src, const char *dst,
                    bool recursive)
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
        target_dir = existing;
        strlcpy(new_name, node->name, sizeof(new_name));
    } else {
        r = fs_resolve_parent(cwd, dst, &target_dir, new_name,
                              sizeof(new_name));
        if (r != FS_OK)
            return r;
    }
    if (target_dir == node->parent && strcmp(new_name, node->name) == 0)
        return FS_ERR_EXIST; /* copying a file onto itself */

    return fs_copy_node(node, target_dir, new_name, recursive, NULL);
}
