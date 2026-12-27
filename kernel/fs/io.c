/* Queue range reads on the BSP. Pump one quantum per tick so there is no
 * outstanding worker touching a buffer after cancellation or close. */
#include <ciel/fs/vfs.h>
#include <ciel/mm/heap.h>

struct fs_io_request {
    struct fs_io_request *next;
    file_t *file;
    fs_io_complete_fn complete;
    void *arg;
    size_t size, done;
    bool cancelled, notified;
    uint8_t data[];
};

static fs_io_request_t *requests;

fs_io_request_t *fs_read_async(fs_node_t *node, uint64_t offset, size_t size,
                               fs_io_complete_fn complete, void *arg)
{
    if (!complete || size > 16384 || offset > fs_size(node))
        return NULL;
    fs_io_request_t *r = kcalloc(1, sizeof(*r) + size);
    if (!r)
        return NULL;
    if (file_open(node, 0, &r->file) != FS_OK || file_seek(r->file, offset) < 0) {
        file_close(r->file);
        kfree(r);
        return NULL;
    }
    r->size = size;
    r->complete = complete;
    r->arg = arg;
    r->next = requests;
    requests = r;
    return r;
}

bool fs_io_pending(void)
{
    for (fs_io_request_t *r = requests; r; r = r->next)
        if (!r->notified)
            return true;
    return false;
}

void fs_io_poll(void)
{
    for (fs_io_request_t *r = requests; r; r = r->next) {
        if (r->notified)
            continue;
        size_t left = r->size - r->done;
        int n = r->cancelled ? -1 :
                file_read(r->file, r->data + r->done, left > 1024 ? 1024 : left);
        if (n > 0)
            r->done += n;
        if (n <= 0 || r->done == r->size) {
            r->notified = true;
            r->complete(r, r->arg);
        }
        return; /* The callback may release any request. */
    }
}

void fs_io_cancel(fs_io_request_t *r)
{
    if (r && !r->notified)
        r->cancelled = true;
}

bool fs_io_ok(const fs_io_request_t *r)
{
    return r && r->notified && !r->cancelled && r->done == r->size;
}

const uint8_t *fs_io_data(const fs_io_request_t *r)
{
    return r ? r->data : NULL;
}

size_t fs_io_size(const fs_io_request_t *r)
{
    return r ? r->done : 0;
}

void fs_io_release(fs_io_request_t *r)
{
    for (fs_io_request_t **p = &requests; *p; p = &(*p)->next) {
        if (*p == r) {
            *p = r->next;
            file_close(r->file);
            kfree(r);
            return;
        }
    }
}
