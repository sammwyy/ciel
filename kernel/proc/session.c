#include "internal.h"
#include <ciel/desktop_shell.h>
#include <ciel/fs/disk.h>
#include <ciel/mm/heap.h>
#include <uapi/ciel/errors.h>
#include <uapi/ciel/signal.h>

void process_console_key(unsigned pid, char c)
{
    process_t *p = proc_live(pid);
    if (p && (p->control || channel_control(p->files[0], CIEL_TTY_SIZE, 0) > 0))
        channel_input((p->control ? p->control : p->files[0])->channel, c);
}

void process_hangup(unsigned session)
{
    for (unsigned i = 0; session && i < proc_slots; i++)
        if (proc_table[i]->session == session && proc_table[i]->state != PROCESS_EXITED)
            proc_table[i]->hungup = true;
}

void process_signal(unsigned session, unsigned group, unsigned sig)
{
    process_t *owner = proc_live(session);
    if (!owner || !group || owner->foreground != group)
        return;
    for (unsigned i = 0; i < proc_slots; i++) {
        process_t *p = proc_table[i];
        if (p->session != session || p->group != group || p->state == PROCESS_EXITED)
            continue;
        if (!sig)
            p->stopped = true;
        else
            proc_notify(p, sig);
    }
    if (!sig && owner->waiting_pid) {
        owner->waiting_pid = owner->waiting_status_address = 0;
        owner->frame.eax = CIEL_STOPPED;
        owner->state = PROCESS_READY;
    }
}

int process_job(unsigned op, unsigned id)
{
    process_t *s = proc_current;
    if (op == CIEL_JOB_SESSION) {
        if (s->control || !channel_attach(proc_descriptor(0), s->pid))
            return -1;
        s->session = s->pid;
        s->group = 0;
        s->control = file_share(proc_descriptor(0));
        op = CIEL_JOB_PROMPT;
    }
    if (!s->control)
        return -1;
    if (op == CIEL_JOB_PROMPT) {
        s->foreground = 0;
        channel_foreground(s->control->channel, 0);
        return 0;
    }
    if (!id)
        return -1;
    if (op == CIEL_JOB_KILL) {
        process_t *p = proc_live(id);
        return p && p->session == s->pid && p != s && process_kill(id) ? 0 : -1;
    }
    if (op == CIEL_JOB_REAP) {
        for (unsigned i = 0; i < proc_slots; i++) {
            process_t *p = proc_table[i];
            if (p->pid == id && p->state == PROCESS_EXITED && p->session == s->pid &&
                !p->parent_pid)
                return process_reap(id, NULL) ? 0 : -1;
        }
        return -1;
    }
    if (op > CIEL_JOB_STOP)
        return -1;
    bool found = false;
    for (unsigned i = 0; i < proc_slots; i++) {
        process_t *p = proc_table[i];
        if (p->state == PROCESS_UNUSED || p->session != s->pid || p->group != id)
            continue;
        p->stopped = op == CIEL_JOB_STOP;
        p->held = false;
        found = true;
    }
    if (found && op == CIEL_JOB_FG) {
        s->foreground = id;
        channel_foreground(s->control->channel, id);
    }
    return found ? 0 : -1;
}

bool process_session_authorized(void)
{
    return proc_current->control && proc_current->authorized;
}

/* Only one writer can plan multi-call partition updates. This is a process
 * reference, not an inheritable descriptor or a reusable application ID. */
static process_t *disk_owner;

int process_disk_access(bool request)
{
    process_t *p = proc_current;
    if (!p->disk_prompt || p->user->gid != CIEL_GROUP_ADMINS)
        return CIEL_ERR_ACCESS;
    if (disk_owner == p)
        return 0;
    if (!request)
        return CIEL_ERR_ACCESS;
    if (disk_owner)
        return CIEL_ERR_BUSY;
    int status = shell_disk_prompt(p->pid);
    if (!status)
        disk_owner = p;
    else if (status != CIEL_AGAIN)
        p->disk_prompt = false;
    return status;
}

void proc_disk_release(process_t *p)
{
    shell_disk_release(p->pid);
    if (disk_owner == p) {
        disk_image_cancel();
        disk_owner = NULL;
    }
}

bool process_foreground_terminal(unsigned pid, unsigned *terminal)
{
    process_t *p = proc_live(pid);
    process_t *s = p ? proc_live(p->session) : NULL;
    if (!s || !s->authorized || !s->control || p->parent_pid != s->pid ||
        p->group != s->foreground || !p->group || p->files[0] != s->control ||
        p->stopped || p->hungup)
        return false;
    *terminal = s->parent_pid;
    return true;
}

const ciel_user_t *process_user(void)
{
    return proc_current->user;
}

int process_environment(char *block, unsigned length, bool set)
{
    if (length > CIEL_ENV_MAX || !process_user_buffer((uintptr_t)block, length, !set))
        return -1;
    if (!set) {
        if (length < proc_current->env_size)
            return -1;
        if (proc_current->env_size)
            memcpy(block, proc_current->environment, proc_current->env_size);
        return proc_current->env_size;
    }
    if (length && block[length - 1])
        return -1;
    char *copy = length ? kmalloc(length) : NULL;
    if (length && !copy)
        return -1;
    if (length)
        memcpy(copy, block, length);
    kfree(proc_current->environment);
    proc_current->environment = copy;
    proc_current->env_size = length;
    return 0;
}
