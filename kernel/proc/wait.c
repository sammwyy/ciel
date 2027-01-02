#include "internal.h"
#include <ciel/mm/heap.h>
#include <ciel/audio/user_audio.h>
#include <ciel/user_window.h>
#include <uapi/ciel/settings.h>

NORETURN void process_block_audio(regs_t *frame, uint32_t maximum)
{
    KASSERT(proc_current != NULL && (frame->cs & 3) == 3);
    memcpy(&proc_current->frame, frame, sizeof(*frame));
    proc_current->audio_threshold = maximum;
    proc_current->blocked_audio = true;
    proc_current->state = PROCESS_BLOCKED;
    klog("[proc] pid %u waiting for PCM queue\n", proc_current->pid);
    arch_leave_user(0);
}

void process_audio_wake(void)
{
    for (size_t i = 0; i < proc_slots; i++) {
        process_t *p = proc_table[i];
        if (p->state != PROCESS_BLOCKED || !p->blocked_audio)
            continue;
        int ready = user_audio_wait_ready(p->pid, 1, p->audio_threshold);
        if (ready == 0)
            continue;
        p->frame.eax = ready < 0 ? (uint32_t)-1 : 0;
        p->blocked_audio = false;
        p->state = PROCESS_READY;
    }
}

int process_network(regs_t *frame, unsigned kind, const char *host, const char *path,
                    const char *agent)
{
    if (proc_current->reply || !net_available() ||
        (kind != NET_JOB_DHCP && kind != NET_JOB_DNS && kind != NET_JOB_DNS6 &&
         !net_config()->configured))
        return -1;
    proc_current->reply = kmalloc(sizeof(*proc_current->reply));
    if (!proc_current->reply)
        return -1;
    unsigned channel = frame && frame->eax == CIEL_SYS_NETWORK ? frame->ebx >> CIEL_NET_CHANNEL_SHIFT : 0;
    proc_current->network = net_async_submit(proc_current->pid, channel, kind, host, path, agent,
                                             kind == NET_JOB_SEND ? frame->edx : 0);
    if (!proc_current->network) {
        kfree(proc_current->reply);
        proc_current->reply = NULL;
        return -1;
    }
    proc_current->network_async = !frame;
    if (!frame)
        return 0;
    proc_current->frame = *frame;
    proc_current->state = PROCESS_BLOCKED;
    arch_leave_user(0);
}

int process_network_poll(void)
{
    process_t *p = proc_current;
    if (!p->network_async || !p->reply)
        return -1;
    if (p->network)
        return CIEL_AGAIN;
    int value = p->reply->success ? p->reply->value : -1;
    kfree(p->reply);
    p->reply = NULL;
    p->network_async = false;
    return value;
}

void proc_network_wake(void)
{
    net_job_result_t result;
    while (net_async_take_result(&result))
        for (unsigned i = 0; i < proc_slots; i++) {
            process_t *p = proc_table[i];
            if (p->state != PROCESS_UNUSED && p->state != PROCESS_EXITED &&
                p->network == result.id && p->reply) {
                *p->reply = result;
                p->network = 0;
                if (!p->network_async) {
                    p->state = PROCESS_READY;
                    proc_wake_notify(p);
                }
                break;
            }
        }
}

NORETURN void process_block_gui(regs_t *frame, uintptr_t event_address)
{
    KASSERT(proc_current != NULL && (frame->cs & 3) == 3);
    if (proc_current->threads)
        proc_thread_retry(frame, THREAD_GUI, 0);
    memcpy(&proc_current->frame, frame, sizeof(*frame));
    proc_current->blocked_gui_address = event_address;
    proc_current->state = PROCESS_BLOCKED;
    arch_leave_user(0);
}

void process_gui_wake(uint32_t pid)
{
    process_t *p = proc_live(pid);
    if (p && p->threads)
        proc_thread_wake(p, THREAD_GUI, 0);
    if (!p || p->state != PROCESS_BLOCKED)
        return;
    if (p->wait_set) {
        p->wait_set->changed = true;
        proc_wake_notify(p);
    }
    if (p->blocked_gui_address && ((p->activation && !p->activation_notified) ||
        desktop_user_window_ready(pid, p->frame.ebx) == 1)) {
        p->state = PROCESS_READY;
        proc_wake_notify(p);
    }
}

int process_wait(uint32_t pid, uintptr_t status_address, regs_t *frame)
{
    if (!proc_current || !pid)
        return -1;
    for (size_t i = 0; i < proc_slots; i++) {
        process_t *child = proc_table[i];
        if (child->state == PROCESS_UNUSED || child->pid != pid ||
            child->parent_pid != proc_current->pid)
            continue;
        if (child->state == PROCESS_EXITED) {
            if (status_address)
                *(int *)status_address = child->status;
            memset(child, 0, sizeof(*child));
            return (int)pid;
        }
        if (child->stopped && proc_current->control)
            return CIEL_STOPPED;
        if (!frame)
            return 0;
        if (proc_current->threads)
            proc_thread_retry(frame, THREAD_CHILD, pid);
        proc_current->waiting_pid = pid;
        proc_current->waiting_status_address = status_address;
        memcpy(&proc_current->frame, frame, sizeof(*frame));
        proc_current->state = PROCESS_BLOCKED;
        arch_leave_user(0);
    }
    return -1;
}

void proc_wait_set_release(process_t *p)
{
    if (p->wait_set && p->wait_set != p->wait_buf)
        kfree(p->wait_set);
    p->wait_set = NULL;
}

/* The caller has restored this task's address space. A buffer validated
 * at syscall entry may have been evicted during the wait. */
void proc_finish_wait(process_t *p)
{
    if (p->wait_set) {
        unsigned bytes = p->frame.ecx * sizeof(ciel_wait_item_t);
        if ((int)p->frame.eax >= 0 && bytes) {
            if (process_user_buffer(p->frame.ebx, bytes, true))
                memcpy((void *)p->frame.ebx, p->wait_set->items, bytes);
            else
                p->frame.eax = CIEL_ERR_INVALID;
        }
        proc_wait_set_release(p);
    }
    if (p->reply && !p->network_async) {
        net_job_result_t *reply = p->reply;
        if (p->frame.eax == CIEL_SYS_IOCTL) {
            if (p->frame.ecx == CIEL_IOCTL_NET_DNS || p->frame.ecx == CIEL_IOCTL_NET_DNS6) {
                bool wide = p->frame.ecx == CIEL_IOCTL_NET_DNS6;
                unsigned bytes = wide ? sizeof(ciel_dns6_probe_t) : sizeof(ciel_dns_probe_t);
                if (!process_user_buffer(p->frame.edx, bytes, true))
                    reply->success = false;
                else if (!wide)
                    ((ciel_dns_probe_t *)p->frame.edx)->address = reply->value;
                else if (reply->success)
                    memcpy(((ciel_dns6_probe_t *)p->frame.edx)->address, reply->text, 16);
            }
            p->frame.eax = !reply->success ? -1 :
                           p->frame.ecx == CIEL_IOCTL_NET_PING ? reply->value : 0;
        } else if (p->frame.ebx >= CIEL_NET_GET) {
            if (reply->value > 0 && (p->frame.ebx & 255) != CIEL_NET_SEND) {
                if (process_user_buffer(p->frame.esi, reply->value, true))
                    memcpy((void *)p->frame.esi, reply->text, reply->value);
                else
                    reply->value = CIEL_ERR_INVALID;
            }
            p->frame.eax = reply->value;
        } else if (process_user_buffer(p->frame.esi, CIEL_NET_BLOCK, true)) {
            strcpy((char *)p->frame.esi, reply->text);
            p->frame.eax = reply->success ? 0 : 1;
        } else
            p->frame.eax = CIEL_ERR_INVALID;
        kfree(p->reply);
        p->reply = NULL;
    }
    if (p->blocked_gui_address) {
        ciel_gui_event_t event;
        if (process_user_buffer(p->blocked_gui_address, sizeof(event), true)) {
            KASSERT(desktop_user_window_next(p->pid, p->frame.ebx, &event) == 1);
            memcpy((void *)p->blocked_gui_address, &event, sizeof(event));
            p->frame.eax = 1;
        } else
            p->frame.eax = CIEL_ERR_INVALID;
        p->blocked_gui_address = 0;
    }
    if (p->wait_ready) {
        p->frame.eax = p->waited_pid;
        if (p->waiting_status_address) {
            if (process_user_buffer(p->waiting_status_address, sizeof(int), true))
                *(int *)p->waiting_status_address = p->waited_status;
            else
                p->frame.eax = CIEL_ERR_INVALID;
        }
        p->waiting_status_address = 0;
        p->wait_ready = false;
    }
}
