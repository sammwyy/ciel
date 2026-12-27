#include "draft.h"
#include <ciel/api.h>
#include <ciel/string.h>

/* The open version is our claim on a slot. Conditional replacement also
 * protects a newer draft if two windows try to recover the same one. */
static int current = -1;
static char path[CIEL_PATH_MAX];
typedef struct { char magic[8]; unsigned pid, length; } footer_t;

static int slot(unsigned index, bool create, uint64_t *size)
{
    char name[] = "draft-0.bin";
    name[6] += index;
    if (ciel_path(CIEL_APP_DATA, name, path, sizeof(path)))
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

static bool snapshot(ciel_document_t *d, int fd)
{
    /* Borrow the gap for the footer, not another document-sized buffer. */
    footer_t footer = {"CielEd1", ciel_getpid(), d->length};
    char *data = ciel_doc_flatten(d);
    memcpy(data + d->length, &footer, sizeof(footer));
    return !ciel_replace_file(path, fd, data, d->length + sizeof(footer));
}

bool draft_save(ciel_document_t *d)
{
    if (d->length > CIEL_ARENA_MAX - sizeof(footer_t) ||
        !ciel_doc_reserve(d, d->length + sizeof(footer_t)))
        return false;
    if (current >= 0)
        return snapshot(d, current);
    for (unsigned i = 0; i < 8; i++) {
        uint64_t size;
        int fd = slot(i, true, &size);
        if (fd < 0)
            continue;
        if (!size && snapshot(d, fd)) {
            current = fd;
            return true;
        }
        ciel_close(fd);
    }
    return false;
}

bool draft_restore(ciel_document_t *d)
{
    if (current >= 0 || d->length)
        return false;
    for (unsigned i = 0; i < 8; i++) {
        uint64_t size;
        int fd = slot(i, false, &size);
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
                if (snapshot(d, fd)) {
                    current = fd;
                    return true;
                }
                ciel_doc_reset(d, 0);
            }
        }
        ciel_close(fd);
    }
    return false;
}

void draft_clear(void)
{
    if (current >= 0) {
        ciel_replace_file(path, current, NULL, 0);
        ciel_close(current);
        current = -1;
    }
}
