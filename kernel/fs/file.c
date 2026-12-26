/* File operations run on the BSP, between user slices. An open description
 * owns one node reference regardless of the number of descriptor aliases. */
#include <ciel/fs.h>
#include <ciel/heap.h>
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
    if (mode && !fs_writable(node))
        return FS_ERR_ROFS;
    file_t *file = kcalloc(1, sizeof(*file));
    if (!file)
        return FS_ERR_NOMEM;
    if (flags & CIEL_O_TRUNC) {
        fs_result_t result = fs_write(node, NULL, 0);
        if (result != FS_OK) {
            kfree(file);
            return result;
        }
    }
    fs_hold(node);
    file->refs = 1;
    file->flags = flags;
    file->node = node;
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
    fs_drop(file->node);
    kfree(file->private_data);
    kfree(file);
}

int64_t file_seek(file_t *file, uint64_t offset)
{
    if (!file || offset > 0x7fffffffffffffffULL)
        return -1;
    file->offset = offset;
    return (int64_t)offset;
}

int file_read(file_t *file, void *data, size_t size)
{
    if (!file || (file->flags & 3) == CIEL_O_WRONLY || size > INT32_MAX)
        return -1;
    uint64_t end = fs_size(file->node);
    if (file->offset >= end || !size)
        return 0;
    if (size > end - file->offset)
        size = end - file->offset;
    if (!fs_read_at(file->node, file->offset, data, size))
        return -1;
    file->offset += size;
    return (int)size;
}

int file_write(file_t *file, const void *data, size_t size)
{
    if (!file || !(file->flags & 3) || size > INT32_MAX)
        return -1;
    uint64_t pos = file->flags & CIEL_O_APPEND ? fs_size(file->node) : file->offset;
    if (pos > 0x7fffffffffffffffULL - size ||
        fs_write_at(file->node, pos, data, size) != FS_OK)
        return -1;
    file->offset = pos + size;
    return (int)size;
}
