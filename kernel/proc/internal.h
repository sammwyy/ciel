#ifndef CIEL_PROCESS_INTERNAL_H
#define CIEL_PROCESS_INTERNAL_H

#include <arch/acpi.h>
#include <ciel/fs/catalog.h>
#include <ciel/fs/disk.h>
#include <ciel/tty/channel.h>
#include <ciel/proc/dynlink.h>
#include <ciel/proc/elf.h>
#include <ciel/net/net.h>
#include <ciel/proc/process.h>
#include <ciel/sched/smp.h>
#include <ciel/lib/string.h>
#include <uapi/ciel/syscall.h>

#define PROCESS_KERNEL_STACK_FRAMES 4

/* Cumulative QMP samples; not part of the user ABI. */
typedef struct {
    uint32_t elf_cycles, link_cycles, page_cycles, pages;
} load_stats_t;
extern load_stats_t load_stats;

typedef struct {
    uint64_t start, deadline;
    bool changed;
    ciel_wait_item_t items[];
} wait_set_t;

typedef struct {
    unsigned mask, raised;
    struct signal_frame *active;
} thread_signals_t;

typedef struct {
    user_space_t space;
    unsigned arena_bytes;
    elf_backing_t code;
    uintptr_t read_ahead;
    unsigned reclaim_cursor;
    file_t **files, *control;
    unsigned fd_limit;
    void *blocked_io;
    channel_timer_t read_timer;
    wait_set_t *wait_set;
    wait_set_t *wait_buf;
    unsigned wait_buf_cap;
    struct shared_mapping *mappings;
    struct file_view *views;
    unsigned session, group, foreground;
    bool stopped, held, hungup, authorized;
    char *environment;
    const ciel_user_t *user;
    unsigned env_size, network;
    bool network_async;
    net_job_result_t *reply;
    regs_t frame;
    struct thread_group *threads;
    struct signal_state *signals;
    thread_signals_t main_signals;
    void *kernel_stack;
    void *fpu;
    uintptr_t entry, user_sp, fs_base;
    uint32_t pid;
    uint32_t parent_pid;
    dynlink_state_t *libraries;
    uint32_t waiting_pid;
    uintptr_t waiting_status_address;
    uint32_t waited_pid;
    int waited_status;
    bool wait_ready;
    process_state_t state;
    int status;
    uint8_t exit_reason;
    bool started;
    bool blocked_audio;
    uint32_t audio_threshold;
    uintptr_t blocked_gui_address;
    uint64_t deadline;
    uint64_t slice_start;
    uint32_t cpu_ticks;
    uint8_t last_cpu;
    uint8_t running_cpu;
    bool pending_kill;
    unsigned pending_kill_status;
    char executable[FS_NAME_MAX], app_id[FS_NAME_MAX];
    fs_node_t *bundle;
    bool graphical_entry, activation_notified, disk_prompt, disk_authorized;
    disk_operation_t disk;
    char *activation, *instance_key;
    char *cwd;
} process_t;

/* Every online CPU dispatches Ring-3 userspace independently with its own
 * proc_current slot while Ring-0 kernel transitions serialize on kernel_lock. */
/* Keep task addresses stable for locks and blocked I/O. Entries below
 * proc_slots are allocated once and reused until logout. */
extern process_t **proc_table;
extern unsigned proc_slots;
extern process_t *proc_current_by_cpu[ACPI_MAX_CPUS];

static inline process_t **proc_current_slot(void)
{
    return &proc_current_by_cpu[smp_cpu_index()];
}
#define proc_current (*proc_current_slot())

void proc_wake_notify(const process_t *p);
void proc_nudge_running(const process_t *p);
void proc_drain_aps(bool drain);

process_t *proc_live(unsigned pid);
void proc_release(process_t *p);
void proc_disk_release(process_t *p);
void proc_unmap_all(process_t *p);
bool proc_view_fill(process_t *p, uintptr_t page, bool write);
bool proc_view_release(process_t *p, uintptr_t start, uintptr_t end);
void *proc_cache_map(process_t *p, uintptr_t address, fs_node_t *node, uint64_t offset);
void proc_cache_release(process_t *p, uintptr_t start, uintptr_t end);
fs_result_t proc_cache_sync(fs_node_t *node, uint64_t first, uint64_t end, unsigned flags);
void proc_cache_reclaim(void);
unsigned proc_shared_pages(void);
unsigned proc_views_pages(void);
unsigned proc_page_cache_pages(void);
unsigned proc_preview_pages(void);
bool proc_shm_info(file_t *file, ciel_file_info_t *info);
void proc_shm_clear(void);
int proc_shm_resize(file_t *file, uint64_t size);
void proc_complete(process_t *p);
bool proc_terminate(process_t *p, unsigned status);
void proc_notify(process_t *p, unsigned sig);
int proc_signal_enter(process_t *p);
void proc_signal_restore(process_t *p);
void proc_signal_clear(thread_signals_t *thread);
void proc_signals_free(process_t *p);
thread_signals_t *proc_thread_signals(process_t *p);
void proc_threads_discard(process_t *p, unsigned bit);
unsigned proc_signal_next(process_t *p, const thread_signals_t *thread);
bool proc_signal_restart(process_t *p, unsigned sig);
int proc_spawn_image(fs_node_t *file, const char *cwd, int argc,
                     const char *const argv[], const app_entry_t *app, bool graphical,
                     const ciel_spawn_io_t *io, bool separate);
unsigned proc_fd_limit(void);
file_t *proc_descriptor(int fd);
void proc_unlock_files(process_t *p, fs_node_t *node);
NORETURN void proc_retry_io(regs_t *frame, void *key);
int proc_free_fd(void);
bool proc_message_pair(file_t **a, file_t **b);
int proc_message_ready(file_t *file, unsigned events);
bool proc_ipc_is_listener(file_t *file);
int proc_ipc_listener_ready(file_t *file, unsigned events);
void proc_ipc_clear(void);
void proc_file_changed(file_t *file, channel_t *channel);
void proc_file_changed_events(file_t *file, channel_t *channel, unsigned events);
bool proc_inherit(process_t *p, process_t *parent, const ciel_spawn_io_t *io, bool separate);
void proc_network_wake(void);
void proc_finish_wait(process_t *p);
void proc_wait_set_release(process_t *p);
void proc_check_wait_set(process_t *p);
bool proc_wait_result(process_t *p, wait_set_t *set, regs_t *frame);
bool proc_page_in(process_t *p);

enum thread_wait { THREAD_RUN, THREAD_WORD, THREAD_TIMER, THREAD_JOIN, THREAD_SET,
                   THREAD_CHANNEL, THREAD_GUI, THREAD_CHILD, THREAD_DONE };
void proc_threads_free(process_t *p);
unsigned proc_threads_count(const process_t *p);
uintptr_t proc_thread_tls(const process_t *p);
channel_timer_t *proc_read_timer(process_t *p);
void proc_threads_save(process_t *p);
bool proc_threads_pick(process_t *p);
uint64_t proc_threads_deadline(const process_t *p);
NORETURN void proc_thread_retry(regs_t *frame, enum thread_wait kind, uintptr_t key);
NORETURN void proc_thread_sleep(regs_t *frame, unsigned ms);
NORETURN void proc_thread_wait_set(regs_t *frame, wait_set_t *set);
void proc_thread_wake(process_t *p, enum thread_wait kind, uintptr_t key);

#endif
