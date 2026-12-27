#include "draft.h"
#include <ciel/api.h>
#include <ciel/string.h>

/* The open version is our claim on a slot. Conditional replacement also
 * protects a newer draft if two windows try to recover the same one. */
static unsigned claimed;
typedef struct { char magic[8]; unsigned pid, length; } footer_t;

static int slot(draft_t *draft, unsigned index, bool create, uint64_t *size)
{
    if (claimed & (1u << index))
        return -1;
    char name[] = "draft-0.bin";
    name[6] += index;
    char *path = draft->path;
    if (ciel_path(CIEL_APP_DATA, name, path, sizeof(draft->path)))
        return -1;
    int fd = ciel_open(path);
    if (create && fd == CIEL_ERR_NOT_FOUND && !ciel_replace_file(path, -1, NULL, 0))
        fd = ciel_open(path);
    if (fd >= 0 && ciel_file_size(fd, size)) {
        ciel_close(fd);
        return -1;
    }
    return fd;
}

static bool snapshot(draft_t *draft, ciel_document_t *d, int fd)
{
    /* Borrow the gap for the footer, not another document-sized buffer. */
    footer_t footer = {"CielEd1", ciel_getpid(), d->length};
    char *data = ciel_doc_flatten(d);
    memcpy(data + d->length, &footer, sizeof(footer));
    return !ciel_replace_file(draft->path, fd, data, d->length + sizeof(footer));
}

bool draft_save(draft_t *draft, ciel_document_t *d)
{
    if (d->length > CIEL_ARENA_MAX - sizeof(footer_t) ||
        !ciel_doc_reserve(d, d->length + sizeof(footer_t)))
        return false;
    if (draft->fd >= 0)
        return snapshot(draft, d, draft->fd);
    for (unsigned i = 0; i < 8; i++) {
        uint64_t size;
        int fd = slot(draft, i, true, &size);
        if (fd < 0)
            continue;
        if (!size && snapshot(draft, d, fd)) {
            draft->fd = fd;
            draft->index = i;
            claimed |= 1u << i;
            return true;
        }
        ciel_close(fd);
    }
    return false;
}

bool draft_restore(draft_t *draft, ciel_document_t *d)
{
    if (draft->fd >= 0 || d->length)
        return false;
    for (unsigned i = 0; i < 8; i++) {
        uint64_t size;
        int fd = slot(draft, i, false, &size);
        if (fd < 0)
            continue;
        footer_t footer;
        ciel_task_info_t task;
        if (size >= sizeof(footer) && size <= CIEL_ARENA_MAX &&
            ciel_seek(fd, size - sizeof(footer)) >= 0 &&
            ciel_read(fd, &footer, sizeof(footer)) == sizeof(footer) &&
            !memcmp(footer.magic, "CielEd1", 8) && footer.length == size - sizeof(footer) &&
            (footer.pid == (unsigned)ciel_getpid() || ciel_task_info(footer.pid, &task) < 0) &&
            ciel_doc_reserve(d, size) && !ciel_seek(fd, 0)) {
            unsigned done = 0;
            while (done < footer.length) {
                int n = ciel_read(fd, d->data + done, footer.length - done);
                if (n <= 0)
                    break;
                done += n;
            }
            if (done == footer.length && ciel_doc_reset(d, done)) {
                if (snapshot(draft, d, fd)) {
                    draft->fd = fd;
                    draft->index = i;
                    claimed |= 1u << i;
                    return true;
                }
                ciel_doc_reset(d, 0);
            }
        }
        ciel_close(fd);
    }
    return false;
}

void draft_clear(draft_t *draft)
{
    if (draft->fd >= 0) {
        ciel_replace_file(draft->path, draft->fd, NULL, 0);
        ciel_close(draft->fd);
        claimed &= ~(1u << draft->index);
        draft->fd = -1;
    }
}
