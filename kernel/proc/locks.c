/* Process-owned advisory locks. An open descriptor pins each locked node.
 * Closing any alias releases that process's locks for the whole file. */
#include "internal.h"
#include <ciel/mm/heap.h>
#include <uapi/ciel/file.h>

typedef struct lock {
    struct lock *next;
    fs_node_t *node;
    process_t *owner;
    uint64_t start, end;
    unsigned type;
} lock_t;

static lock_t *locks;
static unsigned used;

static void changed(fs_node_t *node)
{
    for (unsigned i = 0; i < proc_slots; i++) {
        process_t *p = proc_table[i];
        if ((!p->blocked_io && !p->threads) || p->state == PROCESS_EXITED || p->state == PROCESS_UNUSED)
            continue;
        if (!p->files)
            continue;
        for (unsigned fd = 0; fd < p->fd_limit; fd++) {
            file_t *f = p->files[fd];
            if (!f || !fs_same_object(node, f->node))
                continue;
            if (p->threads)
                proc_thread_wake(p, THREAD_CHANNEL, (uintptr_t)f);
            if (p->state == PROCESS_BLOCKED && p->blocked_io == f) {
                p->blocked_io = NULL;
                p->state = PROCESS_READY;
            }
        }
    }
}

static void remove_lock(lock_t **link)
{
    lock_t *old = *link;
    *link = old->next;
    kfree(old);
    used--;
}

void proc_unlock_files(process_t *p, fs_node_t *node)
{
    for (lock_t **link = &locks; *link;) {
        lock_t *l = *link;
        if (l->owner == p && (!node || fs_same_object(l->node, node))) {
            changed(l->node);
            remove_lock(link);
        } else
            link = &l->next;
    }
}

static void insert(lock_t *l)
{
    l->next = locks;
    locks = l;
    used++;
}

static int replace(lock_t request)
{
    /* Disjoint ranges per owner: at most one old range can split. Reserve
     * both pieces before changing anything, even on an unlock. */
    bool adding = request.type != CIEL_LOCK_RELEASE, split = false;
    unsigned removed = 0;
    for (lock_t *l = locks; l; l = l->next) {
        if (l->owner != request.owner || !fs_same_object(l->node, request.node))
            continue;
        if (l->start < request.start && request.end < l->end)
            split = true;
        if (request.start <= l->start && l->end <= request.end)
            removed++;
    }
    if (used - removed + adding + split > 256)
        return CIEL_ERR_NO_MEMORY;
    lock_t *add = adding ? kmalloc(sizeof(*add)) : NULL;
    lock_t *tail = split ? kmalloc(sizeof(*tail)) : NULL;
    if ((adding && !add) || (split && !tail)) {
        kfree(add);
        kfree(tail);
        return CIEL_ERR_NO_MEMORY;
    }
    for (lock_t **link = &locks; *link;) {
        lock_t *l = *link;
        if (l->owner == request.owner && fs_same_object(l->node, request.node) &&
            l->start < request.end && request.start < l->end) {
            if (l->start < request.start) {
                if (request.end < l->end) {
                    *tail = *l;
                    tail->start = request.end;
                }
                l->end = request.start;
            } else if (request.end < l->end)
                l->start = request.end;
            else {
                remove_lock(link);
                continue;
            }
        }
        link = &l->next;
    }
    if (tail)
        insert(tail);
    if (add) {
        for (lock_t **link = &locks; *link;) {
            lock_t *l = *link;
            if (l->owner == request.owner && l->type == request.type &&
                fs_same_object(l->node, request.node) &&
                (l->end == request.start || l->start == request.end)) {
                request.start = MIN(request.start, l->start);
                request.end = MAX(request.end, l->end);
                remove_lock(link);
            } else
                link = &l->next;
        }
        *add = request;
        insert(add);
    }
    changed(request.node);
    return 0;
}

int process_file_lock(regs_t *frame)
{
    unsigned op = frame->ecx;
    file_t *file = proc_descriptor(frame->ebx);
    if (!file)
        return CIEL_ERR_BAD_DESCRIPTOR;
    if (!file->node || file->directory || file->node->read_stream)
        return CIEL_ERR_UNSUPPORTED;
    if (op > CIEL_LOCK_WAIT || !process_user_buffer(frame->edx, sizeof(ciel_file_lock_t),
                                                   op == CIEL_LOCK_QUERY))
        return CIEL_ERR_INVALID;
    ciel_file_lock_t *arg = (void *)frame->edx, q = *arg;
    if (q.origin > 2 || q.type > CIEL_LOCK_RELEASE ||
        (op == CIEL_LOCK_QUERY && q.type == CIEL_LOCK_RELEASE))
        return CIEL_ERR_INVALID;
    if (op != CIEL_LOCK_QUERY && ((q.type == CIEL_LOCK_SHARED && (file->flags & 3) == CIEL_O_WRONLY) ||
                                  (q.type == CIEL_LOCK_EXCLUSIVE && !(file->flags & 3))))
        return CIEL_ERR_BAD_DESCRIPTOR;
    uint64_t base = q.origin == 2 ? fs_size(file->node) : q.origin ? file->offset : 0;
    int64_t a, b;
    if (__builtin_add_overflow(base, q.start, &a) || a < 0 ||
        __builtin_add_overflow(a, q.length, &b) || b < 0)
        return CIEL_ERR_INVALID;
    lock_t request = {.node = file->node, .owner = proc_current, .type = q.type,
                      .start = MIN(a, b), .end = q.length ? (uint64_t)MAX(a, b) : ~(uint64_t)0};
    if (q.type == CIEL_LOCK_RELEASE)
        return replace(request);
    lock_t *conflict = NULL;
    for (lock_t *l = locks; l; l = l->next)
        if (l->owner != proc_current && fs_same_object(l->node, file->node) &&
            (l->type == CIEL_LOCK_EXCLUSIVE || q.type == CIEL_LOCK_EXCLUSIVE) &&
            l->start < request.end && request.start < l->end &&
            (!conflict || l->start < conflict->start))
            conflict = l;
    if (op == CIEL_LOCK_QUERY) {
        if (!conflict)
            arg->type = CIEL_LOCK_RELEASE;
        else
            *arg = (ciel_file_lock_t){.type = conflict->type, .owner = conflict->owner->pid,
                .start = conflict->start, .length = conflict->end == ~(uint64_t)0 ? 0 :
                                                   conflict->end - conflict->start};
        return 0;
    }
    if (!conflict)
        return replace(request);
    if (op == CIEL_LOCK_WAIT)
        proc_retry_io(frame, file);
    return CIEL_AGAIN;
}
