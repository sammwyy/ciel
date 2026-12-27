/* The root uses heap-backed bytes or directly borrows immutable initrd data. */
#include <ciel/mm/heap.h>
#include <ciel/fs/storage.h>
#include <ciel/lib/string.h>

static size_t total_bytes;

size_t fs_total_bytes(void)
{
    return total_bytes;
}

void ramfs_release(fs_node_t *node)
{
    if (node->data && !node->data_borrowed) {
        total_bytes -= node->capacity;
        kfree(node->data);
    }
}

fs_result_t fs_bind_external(fs_node_t *file, const void *data, size_t len)
{
    if (!fs_writable(file))
        return FS_ERR_ROFS;
    if (!file)
        return FS_ERR_NOENT;
    if (file->type != FS_FILE)
        return FS_ERR_ISDIR;
    if (file->vnode.mount || (!data && len))
        return FS_ERR_INVAL;
    ramfs_release(file);
    file->data = (uint8_t *)data;
    file->size = len;
    file->capacity = 0;
    file->data_borrowed = true;
    file->modified = fs_clock_ms();
    file->revision = fs_generation();
    return FS_OK;
}

static fs_result_t ensure_capacity(fs_node_t *file, size_t needed)
{
    if (!file->data_borrowed && file->capacity >= needed)
        return FS_OK;

    size_t capacity = file->capacity ? file->capacity : 64;
    size_t minimum = file->data_borrowed && file->size > needed ?
                     file->size : needed;
    while (capacity < minimum) {
        if (capacity > (size_t)-1 / 2)
            return FS_ERR_NOMEM;
        capacity *= 2;
    }

    uint8_t *buf = file->data_borrowed ? kmalloc(capacity) :
                                         krealloc(file->data, capacity);
    if (!buf)
        return FS_ERR_NOMEM;
    if (file->data_borrowed && file->size)
        memcpy(buf, file->data, file->size);
    total_bytes += capacity - file->capacity;
    file->data     = buf;
    file->capacity = capacity;
    file->data_borrowed = false;
    return FS_OK;
}

static fs_result_t resize(fs_node_t *file, uint64_t size)
{
    if (size > SIZE_MAX)
        return FS_ERR_NOMEM;
    if (size > file->size) {
        fs_result_t r = ensure_capacity(file, size);
        if (r)
            return r;
        memset(file->data + file->size, 0, size - file->size);
    } else if (!size) {
        ramfs_release(file);
        file->data = NULL;
        file->capacity = 0;
        file->data_borrowed = false;
    }
    file->size = size;
    return FS_OK;
}

static int transfer(fs_node_t *file, fs_cursor_t *cursor, uint64_t offset,
                    void *data, size_t len, bool write)
{
    if (offset > SIZE_MAX || len > SIZE_MAX - offset)
        return -FS_ERR_INVAL;
    if (!write) {
        if (file->read_at)
            return file->read_at(file, offset, data, len) ? (int)len : -FS_ERR_IO;
        if (!file->data)
            return -FS_ERR_IO;
        memcpy(data, file->data + offset, len);
        return len;
    }
    size_t end = offset + len;
    fs_result_t result = ensure_capacity(file, end);
    if (result != FS_OK)
        return -(int)result;
    if (offset > file->size)
        memset(file->data + file->size, 0, offset - file->size);
    memcpy(file->data + offset, data, len);
    if (end > file->size)
        file->size = end;
    return len;
}

const filesystem_t ramfs_fs = {
    .name = "ramfs", .transfer = transfer, .truncate = resize,
};
