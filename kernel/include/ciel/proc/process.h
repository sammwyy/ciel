#ifndef CIEL_PROCESS_H
#define CIEL_PROCESS_H

#include <ciel/kernel.h>
#include <arch/platform.h>
#include <ciel/fs/vfs.h>
#include <ciel/device/input.h>
#include <ciel/types.h>
#include <uapi/ciel/desktop.h>
#include <uapi/ciel/session.h>
#include <uapi/ciel/file.h>

typedef enum {
    PROCESS_UNUSED,
    PROCESS_READY,
    PROCESS_RUNNING,
    PROCESS_BLOCKED,
    PROCESS_EXITED,
} process_state_t;

typedef struct {
    uint32_t pid;
    uint32_t parent_pid;
    process_state_t state;
    int status;
    uint32_t pages;     /* user pages currently mapped */
    uint32_t cpu_ticks; /* PIT ticks spent running, at TIMER_HZ */
    const char *executable, *app_id;
} process_info_t;

int process_spawn(fs_node_t *file, const char *cwd, int argc,
                  const char *const argv[]);
int process_spawn_io(fs_node_t *file, const char *cwd, int argc,
                     const char *const argv[], const ciel_spawn_io_t *io);
int process_pair(int pair[2], unsigned kind);
int process_message_send(int fd, const ciel_message_t *message);
int process_message_receive(int fd, ciel_message_t *message);
int process_ipc_bind(const char *name);
int process_ipc_accept(int listen_fd);
int process_ipc_connect(const char *name);
unsigned process_exit_reason(uint32_t pid);
int process_shared_create(unsigned bytes);
int process_shared_readonly(int fd);
int process_shared_size(int fd);
bool process_memory(unsigned pid, ciel_memory_info_t *info);
bool process_task_info(unsigned pid, ciel_task_info_t *info);
uintptr_t process_shared_map(int fd, unsigned access);
int process_shared_unmap(uintptr_t address);
int process_dup(int from, int to);
int process_file_flags(int fd, unsigned set, unsigned flags);
int process_file_range(regs_t *frame);
void process_node_info(fs_node_t *node, ciel_file_info_t *info);
int process_fd_info(int fd, ciel_file_info_t *info);
int process_file_lock(regs_t *frame);
int process_transfer(regs_t *frame);
int process_socket(regs_t *frame);
int process_thread_call(regs_t *frame);
int process_signal_call(regs_t *frame);
int process_tty(regs_t *frame);
int process_job(unsigned op, unsigned id);
int process_environment(char *block, unsigned length, bool set);
bool process_session_authorized(void);
int process_disk_access(bool request);
struct disk_operation *process_disk_operation(void);
bool process_foreground_terminal(unsigned pid, unsigned *terminal);
void process_console_key(unsigned pid, char c);
int process_network(regs_t *frame, unsigned kind, const char *host, const char *path,
                    const char *agent);
int process_network_poll(void);
int process_launch(const char *id, const char *cwd, const char *argument);
int process_open(const char *cwd, unsigned kind, const char *key,
                 const char *id, const char *argument);
bool process_activation_event(uint32_t pid);
int process_activation(char *out, unsigned capacity);
const char *process_missing(void);
const char *process_cwd(void);
int process_chdir(const char *path);
fs_node_t *process_command(const char *name, int *error);
uint32_t process_current_pid(void);
int process_wait(uint32_t pid, uintptr_t status_address, regs_t *frame);
int process_wait_many(regs_t *frame, ciel_wait_item_t *items, unsigned count, int timeout);
void process_schedule(void);
size_t process_schedule_ap(void);
bool process_ap_has_work(void);
void process_cpu_init_bsp(uint32_t apic_id);
bool process_cpu_init_ap(uint32_t apic_id);
uint32_t process_ap_runs(void);
uint32_t process_context_switches(void);
uint64_t process_next_wakeup(void);
void process_prefetch_text(void);
bool process_fpu_fault(void);
bool process_data_fault(uintptr_t address, uintptr_t sp, bool write);
uintptr_t process_map(unsigned length, unsigned flags);
int process_mprotect(uintptr_t base, unsigned length, unsigned prot);
int process_mapping_limit(unsigned kib);
int process_memory_budget(unsigned total, unsigned graphics, ciel_budget_t *out);
size_t process_graphics_room(unsigned pid);
void process_graphics_update(unsigned pid, size_t bytes);
int process_file_map(int fd, ciel_view_t view);
int process_msync(uintptr_t base, unsigned bytes, unsigned flags);
int process_shm(const char *name, unsigned flags, bool remove);
bool process_unmap(uintptr_t base, unsigned length);
uintptr_t process_map_physical(void *phys_base, size_t bytes, bool writable);
void process_unmap_physical(uint32_t pid, uintptr_t va, size_t bytes);
void process_text_fault(regs_t *frame, uintptr_t address);
void process_reclaim_text(void);
bool process_info(size_t index, process_info_t *out);
void process_load(ciel_load_info_t *info);
void process_memory_map(ciel_memory_map_t *out);
const char *process_app_id(uint32_t pid);
bool process_location(unsigned kind, const char *relative, char out[FS_PATH_MAX]);
bool process_kill(uint32_t pid);
void process_end_session(void);
void clipboard_clear(void);
size_t clipboard_history_count(void);
const char *clipboard_history_at(size_t index, size_t *len);
bool clipboard_history_select(size_t index);
bool process_reap(uint32_t pid, int *status);
NORETURN void process_block_audio(regs_t *frame, uint32_t maximum);
void process_audio_wake(void);
int process_kill_child(uint32_t child_pid);
NORETURN void process_block_gui(regs_t *frame, uintptr_t event_address);
void process_gui_wake(uint32_t pid);
void process_on_tick(regs_t *frame);
void process_on_ap_tick(regs_t *frame);
void process_maybe_preempt(regs_t *frame);
bool process_active(void);
bool process_user_buffer(uintptr_t address, size_t length, bool writable);
uintptr_t process_arena(unsigned bytes);
const ciel_user_t *process_user(void);
int process_replace(const char *path, int expected, const void *data, unsigned size);
int process_publish(const char *path, int expected, int staged);
int process_file_current(const char *path, int expected);
int process_file_sync(int fd);
int process_file_size(int fd, uint64_t *size);
int process_file_stat(int fd, uint64_t *size);
int process_preview(int fd, uintptr_t pixels, unsigned capacity, unsigned dimensions);
void preview_reclaim(void);
int process_file_open(const char *path, uint32_t flags);
int64_t process_file_seek(int fd, int64_t offset, unsigned origin);
int process_file_close(int fd);
int process_opendir(const char *path, bool watch);
int process_readdir(int fd, ciel_dirent_t *entry, uint32_t *date);
int process_file_mkdir(const char *path);
int process_file_unlink(const char *path);
int process_file_transfer(const char *source, const char *destination,
                          bool copy);
int process_library_open(const char *name, unsigned origin);
int process_library_close(int handle);
int process_library_prepare_close(int handle);
uintptr_t process_library_symbol(int handle, const char *name);
uintptr_t process_library_versioned_symbol(int handle, const char *name,
                                           const char *version);
uintptr_t process_library_initializer(void);
uintptr_t process_library_finalizer(void);
uintptr_t process_library_close_finalizer(void);
NORETURN void process_abort(int reason);

#endif /* CIEL_PROCESS_H */
