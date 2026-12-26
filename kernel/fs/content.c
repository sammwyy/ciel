#include "internal.h"

/* Heap-backed writes reserve the destination before shrinking it. */
fs_result_t fs_write(fs_node_t *file, const void *data, size_t len)
{
    if (!file || file->type != FS_FILE)
        return file ? FS_ERR_ISDIR : FS_ERR_NOENT;
    if (!fs_writable(file))
        return FS_ERR_ROFS;
    if (file->vnode.mount) {
        fs_result_t r = fs_truncate(file, 0);
        if (r)
            return r;
    }
    fs_result_t r = fs_write_at(file, 0, data, len);
    if (!r && file->size > len)
        r = fs_truncate(file, len);
    return r;
}

fs_result_t fs_append(fs_node_t *file, const void *data, size_t len)
{
    return fs_write_at(file, fs_size(file), data, len);
}

fs_result_t fs_write_at(fs_node_t *file, uint64_t offset, const void *data, size_t len)
{
    fs_cursor_t cursor = {0};
    int n = fs_transfer(file, &cursor, offset, (void *)data, len, true);
    return n < 0 ? (fs_result_t)-n : (size_t)n == len ? FS_OK : FS_ERR_IO;
}

fs_result_t fs_write_path(fs_node_t *cwd, const char *path, const void *data,
                          size_t len, bool append)
{
    fs_node_t  *file = NULL;
    fs_result_t r    = fs_resolve(cwd, path, &file);

    if (r == FS_ERR_NOENT) {
        r = fs_create(cwd, path, &file);
        if (r != FS_OK)
            return r;
    } else if (r != FS_OK) {
        return r;
    }
    if (file->type != FS_FILE)
        return FS_ERR_ISDIR;

    return append ? fs_append(file, data, len) : fs_write(file, data, len);
}

const uint8_t *fs_data(const fs_node_t *file)
{
    return file && file->type == FS_FILE ? file->data : NULL;
}

bool fs_read_at(const fs_node_t *file, uint64_t offset, void *buffer,
                size_t length)
{
    if (!file || file->type != FS_FILE || (!buffer && length) ||
        offset > file->size || length > file->size - offset)
        return false;
    fs_cursor_t cursor = {0};
    int n = fs_transfer((fs_node_t *)file, &cursor, offset, buffer, length, false);
    return n >= 0 && (size_t)n == length;
}

uint64_t fs_size(const fs_node_t *file)
{
    return file ? file->size : 0;
}

uint64_t fs_size_recursive(const fs_node_t *node)
{
    if (!node)
        return 0;
    if (node->type == FS_FILE)
        return node->size;
    uint64_t total = 0;
    fs_iter_t it = {0};
    for (fs_node_t *c; (c = fs_next(node, &it)); )
        total += fs_size_recursive(c);
    return total;
}

fs_result_t fs_truncate(fs_node_t *node, uint64_t size)
{
    if (!node || node->type != FS_FILE)
        return FS_ERR_INVAL;
    if (!fs_writable(node))
        return FS_ERR_ROFS;
    mount_t *m = node->vnode.mount;
    const filesystem_t *driver = m ? m->fs : &ramfs_fs;
    fs_result_t r = driver->truncate ? driver->truncate(node, size) : FS_ERR_UNSUPPORTED;
    if (!r)
        vfs_modified(node);
    return r;
}

int fs_transfer(fs_node_t *node, fs_cursor_t *cursor, uint64_t offset,
                void *buffer, size_t size, bool write)
{
    if (!node || node->type != FS_FILE || size > INT32_MAX ||
        (size && !buffer) || offset + size < offset)
        return -FS_ERR_INVAL;
    mount_t *m = node->vnode.mount;
    if (!storage_online(m))
        return -FS_ERR_REMOVED;
    if (write && !fs_writable(node))
        return -FS_ERR_ROFS;
    const filesystem_t *driver = m ? m->fs : &ramfs_fs;
    if (!size)
        return 0;
    if (!write && (offset > node->size || size > node->size - offset))
        return -FS_ERR_INVAL;
    int n = driver->transfer(node, cursor, offset, buffer, size, write);
    if (write && n > 0)
        vfs_modified(node);
    return n;
}
