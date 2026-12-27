/* File operations run on the BSP, between user slices. An open description
 * owns one node reference regardless of the number of descriptor aliases. */
#include <ciel/fs/vfs.h>
#include <ciel/mm/heap.h>
#include <ciel/fs/storage.h>
#include <uapi/ciel/syscall.h>

fs_result_t file_open(fs_node_t *node, unsigned flags, file_t **out)
{
    unsigned mode = flags & 3;
    if (!node || !out || mode == 3 ||
        flags & ~(3u | CIEL_O_CREAT | CIEL_O_APPEND | CIEL_O_TRUNC) ||
        (!mode && flags))
        return FS_ERR_INVAL;
    if (node->type != FS_FILE)
        return FS_ERR_ISDIR;
    if (!storage_online(node->vnode.mount))
        return FS_ERR_REMOVED;
    if (mode && !fs_writable(node))
        return FS_ERR_ROFS;
    file_t *file = kcalloc(1, sizeof(*file));
    if (!file)
        return FS_ERR_NOMEM;
    if (flags & CIEL_O_TRUNC) {
        fs_result_t result = fs_truncate(node, 0);
        if (result != FS_OK) {
            kfree(file);
            return result;
        }
    }
    fs_hold(node);
    file->refs = 1;
    file->flags = flags;
    file->revision = file->opened_revision = node->revision;
    file->node = node;
    *out = file;
    return FS_OK;
}

fs_result_t file_opendir(fs_node_t *node, file_t **out)
{
    if (!node || node->type != FS_DIR)
        return FS_ERR_NOTDIR;
    if (!storage_online(node->vnode.mount))
        return FS_ERR_REMOVED;
    file_t *file = kcalloc(1, sizeof(*file));
    if (!file || !(file->directory = kcalloc(1, sizeof(fs_iter_t)))) {
        kfree(file);
        return FS_ERR_NOMEM;
    }
    fs_hold(node);
    file->node = node;
    file->refs = 1;
    *out = file;
    return FS_OK;
}

file_t *file_share(file_t *file)
{
    if (!file || file->refs == UINT32_MAX)
        return NULL;
    file->refs++;
    return file;
}

void file_close(file_t *file)
{
    if (!file || --file->refs)
        return;
    if (file->release)
        file->release(file);
    else
        fs_drop(file->node);
    kfree(file->directory);
    kfree(file);
}

/* Reads may advance the cursor revision, but only a successful conditional
 * save can update the version against which the next save is checked. */
bool file_matches(const file_t *file, const fs_node_t *node)
{
    return file && node && file->node == node && file->opened_revision == node->revision;
}

int64_t file_seek(file_t *file, uint64_t offset)
{
    if (!file || !file->node || file->node->read_stream || file->directory || offset > 0x7fffffffffffffffULL)
        return -1;
    file->offset = offset;
    return (int64_t)offset;
}

int file_read(file_t *file, void *data, size_t size)
{
    if (!file || !file->node || file->directory || (file->flags & 3) == CIEL_O_WRONLY || size > INT32_MAX)
        return -FS_ERR_INVAL;
    if (!storage_online(file->node->vnode.mount))
        return -FS_ERR_REMOVED;
    if (file->node->read_stream) {
        int got = file->node->read_stream(data, size > 1024 ? 1024 : size);
        return got < 0 ? -FS_ERR_IO : got;
    }
    uint64_t end = fs_size(file->node);
    if (file->offset >= end || !size)
        return 0;
    if (size > end - file->offset)
        size = end - file->offset;
    if (file->revision != file->node->revision) {
        file->cursor = (fs_cursor_t){0};
        file->revision = file->node->revision;
    }
    int n = fs_transfer(file->node, &file->cursor, file->offset, data, size, false);
    if (n > 0)
        file->offset += n;
    return n;
}

int file_write(file_t *file, const void *data, size_t size)
{
    if (!file || !file->node || !(file->flags & 3) || size > INT32_MAX)
        return -FS_ERR_INVAL;
    uint64_t pos = file->flags & CIEL_O_APPEND ? fs_size(file->node) : file->offset;
    if (pos > 0x7fffffffffffffffULL - size)
        return -FS_ERR_INVAL;
    if (file->revision != file->node->revision)
        file->cursor = (fs_cursor_t){0};
    int n = fs_transfer(file->node, &file->cursor, pos, (void *)data, size, true);
    file->revision = file->node->revision;
    if (n > 0)
        file->offset = pos + n;
    return n;
}
