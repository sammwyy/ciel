/* Keep small files compact. Large Live files grow by independent frames. */
#include <ciel/mm/heap.h>
#include <ciel/mm/memory.h>
#include <ciel/fs/storage.h>
#include <ciel/lib/string.h>

static size_t total_bytes;
static size_t page_backed_bytes;

struct ram_pages {
    size_t slots;
    uint8_t *frame[];
};

size_t fs_total_bytes(void)
{
    return total_bytes;
}

uint32_t fs_ramfs_pages_kib(void)
{
    return (uint32_t)(page_backed_bytes / 1024);
}

void ramfs_release(fs_node_t *node)
{
    if (node->pages) {
        for (size_t i = 0; i < node->capacity / PAGE_SIZE; i++)
            pmm_free_frame(node->pages->frame[i]);
        kfree(node->pages);
        node->pages = NULL;
        page_backed_bytes -= node->capacity;
        total_bytes -= node->capacity;
    } else if (node->data && !node->data_borrowed) {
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

static void range(fs_node_t *file, size_t offset, void *data, size_t length, bool write)
{
    uint8_t *p = data;
    while (length) {
        size_t inside = offset % PAGE_SIZE;
        size_t n = file->pages && length > PAGE_SIZE - inside ? PAGE_SIZE - inside : length;
        uint8_t *bytes = file->pages ? file->pages->frame[offset / PAGE_SIZE] + inside :
                                       file->data + offset;
        if (!p)
            memset(bytes, 0, n);
        else if (write)
            memcpy(bytes, p, n);
        else
            memcpy(p, bytes, n);
        if (p)
            p += n;
        offset += n;
        length -= n;
    }
}

static fs_result_t grow_pages(fs_node_t *file, size_t needed)
{
    if (needed > SIZE_MAX - (PAGE_SIZE - 1))
        return FS_ERR_NOMEM;
    size_t count = (needed + PAGE_SIZE - 1) / PAGE_SIZE;
    size_t old = file->pages ? file->capacity / PAGE_SIZE : 0;
    /* Leave space for the shell and cleanup even on a diskless boot. */
    if (pmm_free_bytes() < (uint64_t)(count - old) * PAGE_SIZE + 256 * 1024)
        return FS_ERR_NOMEM;
    struct ram_pages *pages = file->pages;
    if (!pages || count > pages->slots) {
        size_t slots = 16;
        while (slots < count)
            slots *= 2;
        pages = krealloc(pages, sizeof(*pages) + slots * sizeof(*pages->frame));
        if (!pages)
            return FS_ERR_NOMEM;
        pages->slots = slots;
        if (old)
            file->pages = pages;
    }
    /* Reserve the entire write before modifying existing content. */
    for (size_t i = old; i < count; i++) {
        pages->frame[i] = pmm_alloc_frame();
        if (!pages->frame[i]) {
            while (i > old)
                pmm_free_frame(pages->frame[--i]);
            if (!old)
                kfree(pages);
            return FS_ERR_NOMEM;
        }
    }
    if (!old) {
        file->pages = pages;
        range(file, 0, file->data, file->size, true);
        if (!file->data_borrowed)
            kfree(file->data);
        file->data = NULL;
        file->data_borrowed = false;
    }
    page_backed_bytes += (count - old) * PAGE_SIZE;
    total_bytes += count * PAGE_SIZE - file->capacity;
    file->capacity = count * PAGE_SIZE;
    return FS_OK;
}

static fs_result_t ensure_capacity(fs_node_t *file, size_t needed)
{
    if (!file->data_borrowed && file->capacity >= needed)
        return FS_OK;

    size_t capacity = file->capacity ? file->capacity : 64;
    size_t minimum = file->data_borrowed && file->size > needed ?
                     file->size : needed;
    if (minimum > 2 * PAGE_SIZE || file->pages)
        return grow_pages(file, minimum);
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
        range(file, file->size, NULL, size - file->size, true);
    } else if (!size) {
        ramfs_release(file);
        file->data = NULL;
        file->capacity = 0;
        file->data_borrowed = false;
    } else if (file->pages) {
        size_t keep = (size + PAGE_SIZE - 1) / PAGE_SIZE;
        while (file->capacity / PAGE_SIZE > keep) {
            file->capacity -= PAGE_SIZE;
            total_bytes -= PAGE_SIZE;
            pmm_free_frame(file->pages->frame[file->capacity / PAGE_SIZE]);
        }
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
        if (!file->data && !file->pages)
            return -FS_ERR_IO;
        range(file, offset, data, len, false);
        return len;
    }
    size_t end = offset + len;
    fs_result_t result = ensure_capacity(file, end);
    if (result != FS_OK)
        return -(int)result;
    if (offset > file->size)
        range(file, file->size, NULL, offset - file->size, true);
    range(file, offset, data, len, true);
    if (end > file->size)
        file->size = end;
    return len;
}

static fs_result_t swap_contents(fs_node_t *a, fs_node_t *b)
{
    if (a->read_at || b->read_at || a->read_stream || b->read_stream)
        return FS_ERR_UNSUPPORTED;
#define SWAP(field) do { __typeof__(a->field) tmp = a->field; a->field = b->field; b->field = tmp; } while (0)
    SWAP(data);
    SWAP(pages);
    SWAP(capacity);
    SWAP(size);
    SWAP(data_borrowed);
#undef SWAP
    return FS_OK;
}

const filesystem_t ramfs_fs = {
    .name = "ramfs", .transfer = transfer, .truncate = resize,
    .swap_contents = swap_contents,
};
