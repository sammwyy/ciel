#include "internal.h"
#include <ciel/core/module.h>
#include <ciel/fs/block.h>
#include <ciel/gfx/graphics.h>
#include <ciel/mm/compress.h>
#include <ciel/mm/dma.h>
#include <ciel/mm/heap.h>
#include <ciel/mm/memory.h>
#include <ciel/audio/user_audio.h>
#include <ciel/sched/kernel_lock.h>
#include <ciel/user_window.h>

process_t **proc_table;
unsigned proc_slots;

static uint32_t retired_ms;

bool process_active(void)
{
    return proc_current != NULL;
}

uint32_t process_current_pid(void)
{
    return proc_current ? proc_current->pid : 0;
}

int process_kill_child(uint32_t child_pid)
{
    if (!proc_current || !child_pid)
        return -1;
    for (size_t i = 0; i < proc_slots; i++)
        if (proc_table[i]->pid == child_pid &&
            proc_table[i]->parent_pid == proc_current->pid)
            return process_kill(child_pid) ? 0 : -1;
    return -1;
}

bool process_info(size_t index, process_info_t *out)
{
    size_t count = 0;
    for (size_t i = 0; i < proc_slots; i++) {
        process_t *p = proc_table[i];
        if (p->state == PROCESS_UNUSED || count++ != index)
            continue;
        *out = (process_info_t){
            .pid = p->pid, .parent_pid = p->parent_pid,
            .state = p->state, .status = p->status,
            .pages = p->state == PROCESS_EXITED ? 0 : user_space_pages(&p->space),
            .cpu_ticks = p->cpu_ticks,
            .executable = p->executable, .app_id = p->app_id,
        };
        return true;
    }
    return false;
}

void process_load(ciel_load_info_t *info)
{
    uint32_t ticks = 0, pages = 0, live = 0;
    for (unsigned i = 0; i < proc_slots; i++) {
        process_t *p = proc_table[i];
        if (p->state == PROCESS_UNUSED || p->state == PROCESS_EXITED)
            continue;
        ticks += p->cpu_ticks;
        pages += user_space_pages(&p->space);
        live++;
    }
    info->user_ms = ticks * (1000u / TIMER_HZ) + retired_ms;
    info->user_kib = pages * (PAGE_SIZE / 1024);
    info->processes = live;
    info->process_max = 0;
}

void process_memory_map(ciel_memory_map_t *out)
{
    memset(out, 0, sizeof(*out));
    heap_stats_t heap;
    heap_get_stats(&heap);

    uint32_t priv_pages = 0, pt_pages = 0;
    for (unsigned i = 0; i < proc_slots; i++) {
        process_t *p = proc_table[i];
        if (p->state == PROCESS_UNUSED || p->state == PROCESS_EXITED)
            continue;
        size_t total = user_space_pages(&p->space);
        size_t shared = user_space_shared_pages(&p->space);
        priv_pages += (uint32_t)(total > shared ? total - shared : 0);
        pt_pages += (uint32_t)user_space_pagetable_pages(&p->space);
        if (p->kernel_stack)
            pt_pages += PROCESS_KERNEL_STACK_FRAMES;
    }

    const uint32_t page_kib = PAGE_SIZE / 1024;
    out->total_kib              = (uint32_t)(pmm_total_bytes() / 1024);
    out->managed_kib            = (uint32_t)(pmm_managed_bytes() / 1024);
    out->used_kib               = (uint32_t)(pmm_used_bytes() / 1024);
    out->free_kib               = (uint32_t)(pmm_free_bytes() / 1024);
    out->peak_kib               = pmm_peak_kib();
    out->kernel_kib             = pmm_kernel_kib();
    out->reserved_kib           = pmm_reserved_kib();
    out->framebuffer_kib        = gfx_backbuffer_kib();
    out->drivers_kib            = module_memory_kib();
    out->dma_kib                = dma_memory_kib();
    out->heap_arenas_kib        = heap_arenas_kib();
    out->heap_used_kib          = (uint32_t)(heap.heap_used / 1024);
    out->heap_free_kib          = (uint32_t)(heap.heap_free / 1024);
    out->pagetables_kib         = paging_kernel_tables_kib() + pt_pages * page_kib;
    out->user_private_kib       = priv_pages * page_kib;
    out->shared_libs_kib        = dynlink_pages(true) * page_kib;
    out->shared_libs_cached_kib = dynlink_pages(false) * page_kib;
    out->shared_libs_count      = dynlink_library_count();
    out->shared_libs_mapped_kib = dynlink_mapped_pages() * page_kib;
    out->shmem_kib              = (proc_shared_pages() + proc_views_pages()) * page_kib;
    out->ramfs_pages_kib        = fs_ramfs_pages_kib();
    out->ramfs_total_kib        = (uint32_t)(fs_total_bytes() / 1024);
    out->page_cache_kib         = proc_page_cache_pages() * page_kib;
    out->block_cache_kib        = block_cache_pages_kib();
    out->preview_cache_kib      = proc_preview_pages() * page_kib;
    out->compressed_kib         = compressed_memory_kib();
}

static void memory_usage(process_t *p, ciel_memory_info_t *info)
{
    info->shared_kib = user_space_shared_pages(&p->space) * (PAGE_SIZE / 1024);
    info->private_kib = user_space_pages(&p->space) * (PAGE_SIZE / 1024) - info->shared_kib;
    info->graphics_kib = (p->space.graphics + 1023) / 1024;
    info->cache_kib = 0;
    desktop_user_window_memory(p->pid, info);
}

bool process_memory(unsigned pid, ciel_memory_info_t *info)
{
    process_t *p = proc_live(pid);
    if (!p)
        return false;
    memory_usage(p, info);
    return true;
}

bool process_task_info(unsigned pid, ciel_task_info_t *info)
{
    process_t *p = proc_live(pid);
    if (!p)
        return false;
    memory_usage(p, &info->memory);
    strlcpy(info->username, p->user ? p->user->username : "system", sizeof(info->username));
    if (p->instance_key)
        desktop_user_window_tool(pid, info);
    info->threads = proc_threads_count(p);
    return true;
}

const char *process_app_id(uint32_t pid)
{
    process_t *p = proc_live(pid);
    return p ? p->app_id : NULL;
}

process_t *proc_live(unsigned pid)
{
    for (unsigned i = 0; pid && i < proc_slots; i++) {
        process_t *p = proc_table[i];
        if (p->pid == pid && p->state != PROCESS_UNUSED && p->state != PROCESS_EXITED)
            return p;
    }
    return NULL;
}

void proc_release(process_t *p)
{
    retired_ms += p->cpu_ticks * (1000u / TIMER_HZ);
    p->cpu_ticks = 0;
    user_audio_release(p->pid);
    proc_disk_release(p);
    display_dev_release_pid(p->pid);
    desktop_user_window_release(p->pid);
    if (p->control) {
        channel_detach(p->control->channel);
        process_hangup(p->pid);
        file_close(p->control);
        p->control = NULL;
    }
    kfree(p->environment);
    proc_wait_set_release(p);
    kfree(p->wait_buf);
    p->wait_buf = NULL;
    p->wait_buf_cap = 0;
    net_async_cancel(p->pid);
    kfree(p->reply);
    proc_unlock_files(p, NULL);
    if (p->files) {
        for (size_t i = 0; i < p->fd_limit; i++)
            file_close(p->files[i]);
        kfree(p->files);
        p->files = NULL;
    }
    p->fd_limit = 0;
    proc_unmap_all(p);
    proc_view_release(p, USER_MAP_BASE, USER_MAP_END);
    user_space_destroy(&p->space);
    if (p->code.file) {
        p->code.file->pins--;
        fs_drop(p->code.file);
        p->code.file = NULL;
    }
    kfree(p->cwd);
    kfree(p->activation);
    p->activation = NULL;
    kfree(p->instance_key);
    p->instance_key = NULL;
    proc_threads_free(p);
    proc_signals_free(p);
    kfree(p->fpu);
    p->fpu = NULL;
    if (p->libraries) {
        dynlink_release(p->libraries);
        if (p->libraries->private_lib)
            fs_drop(p->libraries->private_lib);
        kfree(p->libraries);
        p->libraries = NULL;
    }
    if (p->bundle) {
        p->bundle->pins--;
        fs_drop(p->bundle);
    }
    pmm_free_contig(p->kernel_stack, PROCESS_KERNEL_STACK_FRAMES);
    p->kernel_stack = NULL;
}

#define EXIT_HISTORY_SIZE 32u
static struct {
    uint32_t pid;
    uint8_t reason;
} exit_history[EXIT_HISTORY_SIZE];
static unsigned exit_history_pos;

static void record_exit_reason(uint32_t pid, uint8_t reason)
{
    if (!pid)
        return;
    exit_history[exit_history_pos].pid = pid;
    exit_history[exit_history_pos].reason = reason ? reason : CIEL_EXIT_NORMAL;
    exit_history_pos = (exit_history_pos + 1) % EXIT_HISTORY_SIZE;
}

unsigned process_exit_reason(uint32_t pid)
{
    if (!pid)
        return CIEL_EXIT_UNKNOWN;
    for (unsigned i = 0; i < proc_slots; i++) {
        process_t *p = proc_table[i];
        if (p->pid == pid && p->state == PROCESS_EXITED)
            return p->exit_reason ? p->exit_reason : CIEL_EXIT_NORMAL;
    }
    for (unsigned i = 0; i < EXIT_HISTORY_SIZE; i++) {
        unsigned idx = (exit_history_pos + EXIT_HISTORY_SIZE - 1 - i) % EXIT_HISTORY_SIZE;
        if (exit_history[idx].pid == pid)
            return exit_history[idx].reason;
    }
    return CIEL_EXIT_UNKNOWN;
}

void proc_complete(process_t *p)
{
    record_exit_reason(p->pid, p->exit_reason);
    for (size_t i = 0; i < proc_slots; i++)
        if (proc_table[i]->parent_pid == p->pid)
            proc_table[i]->parent_pid = 0;

    for (size_t i = 0; i < proc_slots; i++) {
        process_t *parent = proc_table[i];
        if (parent->pid != p->parent_pid ||
            parent->state != PROCESS_BLOCKED ||
            parent->waiting_pid != p->pid)
            continue;
        parent->waited_pid = p->pid;
        parent->waited_status = p->status;
        parent->waiting_pid = 0;
        parent->wait_ready = true;
        parent->state = PROCESS_READY;
        proc_wake_notify(parent);
        memset(p, 0, sizeof(*p));
        return;
    }
    desktop_user_window_child_exit(p->parent_pid, p->pid, p->status);
    process_t *parent = proc_live(p->parent_pid);
    if (parent && parent->threads)
        proc_thread_wake(parent, THREAD_CHILD, p->pid);
    if (parent && parent->wait_set) {
        parent->wait_set->changed = true;
        proc_wake_notify(parent);
    }
    if (parent && parent->control && parent->state == PROCESS_BLOCKED &&
        parent->blocked_io == parent->control->channel && !parent->foreground) {
        parent->blocked_io = NULL;
        parent->frame.eip += 2;
        parent->frame.eax = CIEL_CHILD_CHANGED;
        parent->state = PROCESS_READY;
        proc_wake_notify(parent);
    }
}

bool proc_terminate(process_t *p, unsigned status)
{
    if (!p)
        return false;
    if (p->state == PROCESS_RUNNING && p != proc_current) {
        p->pending_kill = true;
        p->pending_kill_status = status;
        if (!p->exit_reason)
            p->exit_reason = CIEL_EXIT_KILLED;
        proc_nudge_running(p);
        return true;
    }
    if (p->state != PROCESS_READY && p->state != PROCESS_BLOCKED)
        return false;
    p->status = status;
    if (!p->exit_reason)
        p->exit_reason = CIEL_EXIT_KILLED;
    p->state = PROCESS_EXITED;
    proc_release(p);
    klog("[proc] killed pid %u\n", p->pid);
    proc_complete(p);
    return true;
}

bool process_kill(uint32_t pid)
{
    process_t *p = proc_live(pid);
    if (p)
        p->exit_reason = CIEL_EXIT_KILLED;
    return proc_terminate(p, 130);
}

void process_end_session(void)
{
    kernel_lock_acquire();
    proc_drain_aps(true);
    proc_shm_clear();
    proc_ipc_clear();
    KASSERT(!proc_current);
    for (unsigned i = 0; i < proc_slots; i++)
        if (proc_table[i]->state != PROCESS_UNUSED && proc_table[i]->state != PROCESS_EXITED)
            process_kill(proc_table[i]->pid);
    while (proc_slots) {
        process_t *p = proc_table[--proc_slots];
        KASSERT(p->state == PROCESS_UNUSED || p->state == PROCESS_EXITED);
        kfree(p);
    }
    kfree(proc_table);
    proc_table = NULL;
    dynlink_reclaim();
    preview_reclaim();
    clipboard_clear();
    proc_drain_aps(false);
    kernel_lock_release();
}

bool process_reap(uint32_t pid, int *status)
{
    for (size_t i = 0; i < proc_slots; i++) {
        process_t *p = proc_table[i];
        if (p->pid != pid || p->state != PROCESS_EXITED ||
            p->parent_pid != 0)
            continue;
        if (status)
            *status = p->status;
        memset(p, 0, sizeof(*p));
        return true;
    }
    return false;
}
