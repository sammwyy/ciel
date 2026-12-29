#include "internal.h"
#include <ciel/lib/printf.h>

/* One BSP operation: no userspace window between validation and publication.
 * Never overwrite an unrelated file, including a pre-existing staging name. */
static fs_result_t replace(fs_node_t *cwd, const char *path, file_t *expected,
                           const void *data, size_t size, fs_node_t *stage)
{
    fs_node_t *dir, *dest = NULL;
    char name[FS_NAME_MAX];
    fs_result_t r = fs_resolve_parent(cwd, path, &dir, name, sizeof(name));
    if (r || (r = vfs_validate_name(name)))
        return r;
    r = fs_lookup(dir, name, &dest);
    if (r && r != FS_ERR_NOENT)
        return r;
    if (expected) {
        if (!r && dest->type == FS_SYMLINK) {
            r = fs_walk(dir, name, true, &dest);
            if (r)
                return r;
            dir = dest->parent;
            strlcpy(name, dest->name, sizeof(name));
        }
        if (r || !file_matches(expected, dest))
            return FS_ERR_BUSY;
        if (dest->type != FS_FILE)
            return FS_ERR_ISDIR;
        if (!fs_writable(dest))
            return FS_ERR_ROFS;
    } else if (!r)
        return FS_ERR_EXIST;
    if (!fs_writable(dir))
        return FS_ERR_ROFS;
    mount_t *m = dir->vnode.mount;
    if (fs_pages && ((dest && fs_pages->busy(dest)) || (stage && fs_pages->busy(stage))))
        return FS_ERR_BUSY;
    /* Reject unsupported saves before creating a temporary file. Only
     * the selected FAT profile permits staged, non-journaled replacement. */
    if (dest && m && (!m->fs->swap_contents || (m->fs == &fat_fs && !vfs_is_data_root(m->root))))
        return FS_ERR_UNSUPPORTED;
    if (stage) {
        if (stage->parent != dir || stage->vnode.mount != m)
            return FS_ERR_CROSSDEV;
        if (stage->type != FS_FILE || fs_same_object(stage, dest) ||
            stage->vnode.multiple_links || !fs_writable(stage))
            return FS_ERR_INVAL;
        if (m && (r = storage_sync(m)))
            return r;
        if (!dest)
            return fs_rename(stage, name);
        r = (m ? m->fs : &ramfs_fs)->swap_contents(dest, stage);
        if (!r) {
            vfs_modified(dest);
            vfs_modified(stage);
        }
    } else if (!m && dest) {
        /* RAMFS reserves any growth before touching the original bytes. */
        r = fs_write(dest, data, size);
    } else {
        char tmp[32];
        unsigned seed = fs_generation();
        r = FS_ERR_EXIST;
        for (unsigned i = 0; i < 32 && r == FS_ERR_EXIST; i++) {
            ksnprintf(tmp, sizeof(tmp), ".save-%08x", seed + i);
            if (strcmp(tmp, name))
                r = fs_create(dir, tmp, &stage);
        }
        if (r)
            return r;
        r = fs_write_at(stage, 0, data, size);
        if (!r)
            r = storage_sync(m);
        if (!r && dest) {
            r = m->fs->swap_contents(dest, stage);
            if (!r)
                vfs_modified(dest);
        } else if (!r) {
            r = fs_rename(stage, name);
            if (!r)
                return storage_sync(m);
        }
        /* A failed metadata commit needs recovery, not another mutation. */
        if (!m || !m->failed) {
            fs_result_t cleanup = fs_remove_node(stage, false);
            fs_result_t sync = storage_sync(m);
            if (!r)
                r = cleanup ? cleanup : sync;
        }
    }
    if (!r && expected) {
        expected->revision = expected->opened_revision = dest->revision;
        expected->cursor = (fs_cursor_t){0};
    }
    return r;
}

fs_result_t fs_replace(const char *path, file_t *expected, const void *data, size_t size)
{
    return replace(fs_root(), path, expected, data, size, NULL);
}

fs_result_t vfs_replace_at(fs_node_t *dir, const char *path, file_t *expected,
                           const void *data, size_t size)
{
    return replace(dir, path, expected, data, size, NULL);
}

fs_result_t fs_publish(const char *path, file_t *expected, fs_node_t *stage)
{
    return stage ? replace(fs_root(), path, expected, NULL, 0, stage) : FS_ERR_INVAL;
}
