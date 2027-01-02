#include "internal.h"
#include <ciel/gfx/graphics.h>
#include <ciel/mm/heap.h>
#include <ciel/user_window.h>
#include <ciel/net/socket.h>

static int fd_ready(process_t *p, int fd, unsigned events)
{
    if (fd < 0 || fd >= (int)p->fd_limit || !p->files || !p->files[fd])
        return CIEL_ERR_BAD_DESCRIPTOR;
    if (!events || (events & ~(CIEL_READABLE | CIEL_WRITABLE)))
        return CIEL_ERR_INVALID;
    file_t *f = p->files[fd];
    if (net_is_socket(f))
        return net_socket_ready(f, events);
    if (f->channel)
        return channel_ready(f, events, p->group);
    if (file_is_watch(f))
        return events == CIEL_READABLE ? file_watch_ready(f) : CIEL_ERR_ACCESS;
    if (!f->node) {
        if (proc_ipc_is_listener(f))
            return proc_ipc_listener_ready(f, events);
        return proc_message_ready(f, events);
    }
    if (f->directory)
        return CIEL_ERR_IS_DIRECTORY;
    if (((events & CIEL_READABLE) && (f->flags & 3) == CIEL_O_WRONLY) ||
        ((events & CIEL_WRITABLE) && !(f->flags & 3)))
        return CIEL_ERR_ACCESS;
    return events;
}

static int item_ready(process_t *p, const ciel_wait_item_t *item, uint64_t elapsed)
{
    int handle = item->handle;
    switch (item->kind) {
    case CIEL_WAIT_FD:
        return fd_ready(p, handle, item->events);
    case CIEL_WAIT_POLL: {
        if (handle < 0)
            return 0;
        if (handle >= (int)p->fd_limit || !p->files || !p->files[handle])
            return CIEL_INVALID_FD;
        file_t *f = p->files[handle];
        if (net_is_socket(f))
            return net_socket_ready(f, item->events);
        int ready = f->channel ? channel_ready(f, 0, p->group) : 0;
        for (unsigned bit = CIEL_READABLE; bit <= CIEL_WRITABLE; bit <<= 1) {
            if (!(item->events & bit))
                continue;
            int event = fd_ready(p, handle, bit);
            if (event >= 0)
                ready |= event;
            else if (event != CIEL_ERR_ACCESS)
                ready |= CIEL_POLL_ERROR;
        }
        return ready;
    }
    case CIEL_WAIT_PROCESS:
        if (handle <= 0 || item->events != CIEL_EXITED)
            return CIEL_ERR_INVALID;
        for (unsigned i = 0; i < proc_slots; i++) {
            process_t *child = proc_table[i];
            if (child->pid == (unsigned)handle && child->parent_pid == p->pid)
                return child->state == PROCESS_EXITED ? CIEL_EXITED : 0;
        }
        return CIEL_ERR_NOT_FOUND;
    case CIEL_WAIT_WINDOW: {
        if (item->events != CIEL_EVENT)
            return CIEL_ERR_INVALID;
        int queued = desktop_user_window_ready(p->pid, handle);
        if (queued < 0)
            return CIEL_ERR_BAD_DESCRIPTOR;
        return queued || (p->activation && !p->activation_notified) ? CIEL_EVENT : 0;
    }
    case CIEL_WAIT_TIMER:
        if (handle < 0 || item->events != CIEL_EXPIRED)
            return CIEL_ERR_INVALID;
        return elapsed >= (unsigned)handle ? CIEL_EXPIRED : 0;
    case CIEL_WAIT_DISPLAY:
        if (item->events != CIEL_EVENT)
            return CIEL_ERR_INVALID;
        return display_dev_input_ready(p->pid) ? CIEL_EVENT : 0;
    default:
        return CIEL_ERR_INVALID;
    }
}

static int scan(process_t *p, ciel_wait_item_t *items, unsigned count, uint64_t elapsed)
{
    int total = 0;
    for (unsigned i = 0; i < count; i++) {
        int ready = item_ready(p, items + i, elapsed);
        if (ready < 0)
            return ready;
        items[i].ready = ready;
        total += ready != 0;
    }
    return total;
}

int process_wait_many(regs_t *frame, ciel_wait_item_t *items, unsigned count, int timeout)
{
    process_t *p = proc_current;
    uint64_t start = timer_ticks();
    int result = scan(p, items, count, 0);
    if (result || !timeout)
        return result;
    if (!count && p->threads)
        proc_thread_sleep(frame, timeout);

    unsigned bytes = count * sizeof(*items);
    wait_set_t *set;
    if (!p->threads) {
        if (!p->wait_buf || p->wait_buf_cap < bytes) {
            unsigned cap = MAX(bytes, (unsigned)(4u * sizeof(*items)));
            wait_set_t *nb = kmalloc(sizeof(*set) + cap);
            if (!nb)
                return CIEL_ERR_NO_MEMORY;
            kfree(p->wait_buf);
            p->wait_buf = nb;
            p->wait_buf_cap = cap;
        }
        set = p->wait_buf;
    } else {
        set = kmalloc(sizeof(*set) + bytes);
        if (!set)
            return CIEL_ERR_NO_MEMORY;
    }
    set->changed = false;
    set->start = start;
    set->deadline = timeout < 0 ? ~(uint64_t)0 : start + timeout;
    for (unsigned i = 0; i < count; i++)
        if (items[i].kind == CIEL_WAIT_TIMER)
            set->deadline = MIN(set->deadline, start + items[i].handle);
    memcpy(set->items, items, bytes);
    if (p->threads)
        proc_thread_wait_set(frame, set);
    p->wait_set = set;
    p->frame = *frame;
    p->state = PROCESS_BLOCKED;
    arch_leave_user(0);
}

/* The BSP checks readiness just before dispatch, not at notification time:
 * another reader may already have drained a shared pipe. */
bool proc_wait_result(process_t *p, wait_set_t *set, regs_t *frame)
{
    uint64_t now = timer_ticks();
    if (!set->changed && now < set->deadline && !display_dev_input_ready(p->pid))
        return false;
    set->changed = false;
    int result = scan(p, set->items, frame->ecx, now - set->start);
    if (!result && now < set->deadline)
        return false;
    frame->eax = result;
    return true;
}

void proc_check_wait_set(process_t *p)
{
    if (proc_wait_result(p, p->wait_set, &p->frame))
        p->state = PROCESS_READY;
}
