#include <ciel/arch.h>
#include <ciel/catalog.h>
#include <ciel/channel.h>
#include <ciel/console.h>
#include <ciel/dynlink.h>
#include <ciel/elf.h>
#include <ciel/fs.h>
#include <ciel/heap.h>
#include <ciel/io.h>
#include <ciel/kernel.h>
#include <ciel/lapic.h>
#include <ciel/mm.h>
#include <ciel/net.h>
#include <ciel/path.h>
#include <ciel/printf.h>
#include <ciel/process.h>
#include <ciel/smp.h>
#include <ciel/string.h>
#include <ciel/thread.h>
#include <ciel/user_vm.h>
#include <ciel/user_window.h>
#include <ciel/user_audio.h>
#include <uapi/ciel/syscall.h>

extern int arch_enter_user(uintptr_t entry, uintptr_t stack);
extern int arch_resume_user(const regs_t *frame);
extern NORETURN void arch_leave_user(int status);

#define PROCESS_KERNEL_STACK_FRAMES 4
#define PROCESS_SLICE_TICKS 5

typedef struct {
    user_space_t space;
    elf_backing_t code;
    file_t *files[CIEL_FDS], *control;
    channel_t *blocked_channel;
    unsigned session, group, foreground;
    bool stopped, held, hungup, authorized;
    char *environment;
    unsigned env_size, network;
    net_job_result_t *reply;
    regs_t frame;
    void *kernel_stack;
    void *fpu;
    uintptr_t entry, user_sp;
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
    bool started;
    bool blocked_audio;
    uint32_t audio_threshold;
    uintptr_t blocked_gui_address;
    uint64_t deadline;
    uint32_t cpu_ticks;
    char executable[FS_NAME_MAX], app_id[FS_NAME_MAX];
    fs_node_t *bundle;
    bool graphical_entry, activation_notified;
    char *activation;
    char *cwd;
} process_t;

static process_t *running;
static uint8_t kernel_fx[512] __attribute__((aligned(16)));
static bool user_fx_active;

bool process_stack_fault(uintptr_t address, uintptr_t sp)
{
    return running && address >= USER_STACK_LOW && address < USER_STACK_TOP &&
           sp >= USER_STACK_LOW && sp <= USER_STACK_TOP && address >= sp - 64 &&
           user_space_map(&running->space, ALIGN_DOWN(address, 4096u));
}

/* The BSP alone enters ring 3. TS defers both allocation and register
 * switching until the first floating point instruction of a slice. */
bool process_fpu_fault(void)
{
    if (!running || user_fx_active)
        return false;
    if (!running->fpu) {
        running->fpu = kcalloc(1, 512 + 15);
        if (!running->fpu)
            return false;
        uint32_t *fx = (uint32_t *)ALIGN_UP((uintptr_t)running->fpu, 16u);
        fx[0] = 0x037f;
        fx[6] = 0x1f80;
    }
    arch_user_fpu_enable();
    __asm__ volatile("fxsave %0; fxrstor (%1)" : "=m"(kernel_fx)
                     : "r"(ALIGN_UP((uintptr_t)running->fpu, 16u)) : "memory");
    user_fx_active = true;
    return true;
}
static process_t processes[PROCESS_MAX];
static uint32_t next_pid = 1;
static uint32_t retired_ms;

uint32_t process_retired_ms(void)
{
    return retired_ms;
}
static size_t next_slot;

static bool pid_in_use(uint32_t pid)
{
    for (size_t i = 0; i < PROCESS_MAX; i++)
        if (processes[i].state != PROCESS_UNUSED &&
            (processes[i].pid == pid || processes[i].group == pid || processes[i].session == pid))
            return true;
    return false;
}

bool process_active(void)
{
    return running != NULL;
}

uint32_t process_current_pid(void)
{
    return running ? running->pid : 0;
}

int process_library_open(const char *name, unsigned origin)
{
    if (!running)
        return -1;
    if (origin > 2)
        return -1;
    running->libraries->required_origin = origin;
    int handle = dynlink_open(name, &running->space, running->libraries);
    running->libraries->required_origin = 0;
    return handle;
}

int process_library_close(int handle)
{
    if (!running)
        return -1;
    return dynlink_close(handle, &running->space, running->libraries);
}

int process_library_prepare_close(int handle)
{
    return running ? dynlink_prepare_close(handle, running->libraries) : -1;
}

uintptr_t process_library_symbol(int handle, const char *name)
{
    if (!running)
        return 0;
    return dynlink_symbol(handle, name, &running->space,
                          running->libraries, NULL);
}

uintptr_t process_library_versioned_symbol(int handle, const char *name,
                                           const char *version)
{
    return running ? dynlink_symbol(handle, name, &running->space,
                                    running->libraries, version) : 0;
}

uintptr_t process_library_initializer(void)
{
    return running ? dynlink_next_initializer(running->libraries) : 0;
}

uintptr_t process_library_finalizer(void)
{
    return running ? dynlink_next_finalizer(running->libraries) : 0;
}

uintptr_t process_library_close_finalizer(void)
{
    return running ? dynlink_close_next_finalizer(running->libraries) : 0;
}

bool process_user_buffer(uintptr_t address, size_t length, bool writable)
{
    if (!running || address < USER_BASE || address >= USER_REGION_END ||
        length > USER_REGION_END - address)
        return false;
    uintptr_t end = address + length;
    for (uintptr_t page = address & ~0xfffu; page < end; page += 4096) {
        size_t index = (page - USER_BASE) / 4096;
        if ((running->space.table[index] & (writable ? 0x7u : 0x5u)) !=
            (writable ? 0x7u : 0x5u))
            return false;
    }
    return true;
}

NORETURN void process_block_audio(regs_t *frame, uint32_t maximum)
{
    KASSERT(running != NULL && (frame->cs & 3) == 3);
    memcpy(&running->frame, frame, sizeof(*frame));
    running->audio_threshold = maximum;
    running->blocked_audio = true;
    running->state = PROCESS_BLOCKED;
    klog("[proc] pid %u waiting for PCM queue\n", running->pid);
    arch_leave_user(0);
}

void process_audio_wake(void)
{
    for (size_t i = 0; i < PROCESS_MAX; i++) {
        process_t *p = &processes[i];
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

int process_network(regs_t *frame, const char *host, const char *path)
{
    if (!net_available() || !net_config()->configured)
        return -1;
    running->reply = kmalloc(sizeof(*running->reply));
    if (!running->reply)
        return -1;
    running->network = net_async_submit(frame->ebx, host, path);
    if (!running->network) {
        kfree(running->reply);
        running->reply = NULL;
        return -1;
    }
    running->frame = *frame;
    running->state = PROCESS_BLOCKED;
    arch_leave_user(0);
}

static void network_wake(void)
{
    net_job_result_t result;
    while (net_async_take_result(&result))
        for (unsigned i = 0; i < PROCESS_MAX; i++) {
            process_t *p = processes + i;
            if (p->state == PROCESS_BLOCKED && p->network == result.id) {
                *p->reply = result;
                p->state = PROCESS_READY;
                break;
            }
        }
}

int process_kill_child(uint32_t child_pid)
{
    if (!running || !child_pid)
        return -1;
    for (size_t i = 0; i < PROCESS_MAX; i++)
        if (processes[i].pid == child_pid &&
            processes[i].parent_pid == running->pid)
            return process_kill(child_pid) ? 0 : -1;
    return -1;
}

NORETURN void process_block_gui(regs_t *frame, uintptr_t event_address)
{
    KASSERT(running != NULL && (frame->cs & 3) == 3);
    memcpy(&running->frame, frame, sizeof(*frame));
    running->blocked_gui_address = event_address;
    running->state = PROCESS_BLOCKED;
    arch_leave_user(0);
}

void process_gui_wake(uint32_t pid)
{
    for (size_t i = 0; i < PROCESS_MAX; i++)
        if (processes[i].pid == pid && processes[i].state == PROCESS_BLOCKED &&
            processes[i].blocked_gui_address) {
            processes[i].state = PROCESS_READY;
            return;
        }
}

size_t process_list(process_info_t *out, size_t capacity)
{
    size_t count = 0;
    for (size_t i = 0; i < PROCESS_MAX; i++) {
        process_t *p = &processes[i];
        if (p->state == PROCESS_UNUSED)
            continue;
        if (count < capacity) {
            out[count] = (process_info_t){
                .pid = p->pid, .parent_pid = p->parent_pid,
                .state = p->state, .status = p->status,
                .pages = p->state == PROCESS_EXITED ? 0 :
                         (uint32_t)user_space_pages(&p->space),
                .cpu_ticks = p->cpu_ticks,
                .executable = p->executable, .app_id = p->app_id,
            };
        }
        count++;
    }
    return count;
}

const char *process_app_id(uint32_t pid)
{
    for (size_t i = 0; pid && i < PROCESS_MAX; i++)
        if (processes[i].pid == pid && processes[i].state != PROCESS_UNUSED &&
            processes[i].state != PROCESS_EXITED)
            return processes[i].app_id;
    return NULL;
}

const char *process_cwd(void)
{
    return running && running->cwd ? running->cwd : "/";
}

int process_chdir(const char *path)
{
    char absolute[FS_PATH_MAX];
    fs_node_t *dir;
    path_join(process_cwd(), path, absolute, sizeof(absolute));
    if (!running || !*absolute || fs_resolve(fs_root(), absolute, &dir) != FS_OK ||
        dir->type != FS_DIR)
        return -1;
    char *copy = kstrdup(absolute);
    if (!copy)
        return -1;
    kfree(running->cwd);
    running->cwd = copy;
    return 0;
}

fs_node_t *process_command(const char *name, int *error)
{
    *error = CIEL_APP_INVALID;
    fs_node_t *cwd = NULL;
    if (fs_resolve(fs_root(), process_cwd(), &cwd) != FS_OK && name &&
        *name != '/' && strchr(name, '/'))
        return NULL;
    return command_lookup(cwd ? cwd : fs_root(), name, error);
}

bool process_location(unsigned kind, const char *relative, char out[FS_PATH_MAX])
{
    if (kind == CIEL_COMMAND_PATH) {
        int error;
        return fs_path(process_command(relative, &error), out, FS_PATH_MAX) != 0;
    }
    if (kind == CIEL_PATH_CWD) {
        path_join(process_cwd(), relative, out, FS_PATH_MAX);
        return *out != 0;
    }
    if (relative && !fs_relative_path(relative))
        return false;
    const char *base = known_path(kind);
    if (!base) {
        if (!running || !running->bundle)
            return false;
        if (kind == CIEL_APP_ID)
            return !relative && strlcpy(out, running->app_id, FS_PATH_MAX) < FS_PATH_MAX;
        if (kind == CIEL_APP_BUNDLE) {
            if (!fs_path(running->bundle, out, FS_PATH_MAX))
                return false;
        } else {
            switch (kind) {
            case CIEL_APP_CONFIG: base = known_path(CIEL_PATH_USER_CONFIG); break;
            case CIEL_APP_DATA: base = CIEL_DEFAULT_HOME "/.data"; break;
            case CIEL_APP_CACHE: base = CIEL_DEFAULT_HOME "/.cache"; break;
            case CIEL_APP_GLOBAL_CONFIG: base = known_path(CIEL_PATH_CONFIG); break;
            case CIEL_APP_GLOBAL_DATA: base = "/data"; break;
            default: return false;
            }
            if (ksnprintf(out, FS_PATH_MAX, "%s/apps/%s", base, running->app_id)
                    >= FS_PATH_MAX || fs_mkdir_p(fs_root(), out, NULL) != FS_OK)
                return false;
        }
    } else {
        strlcpy(out, base, FS_PATH_MAX);
    }
    if (relative) {
        size_t used = strlen(out);
        if (used + 1 + strlen(relative) >= FS_PATH_MAX)
            return false;
        out[used++] = '/';
        strcpy(out + used, relative);
    }
    return true;
}

int process_file_open(const char *path, uint32_t flags)
{
    bool writable = (flags & 3u) != CIEL_O_RDONLY;
    if (!running || path[0] != '/' ||
        (flags & ~(CIEL_O_WRONLY | CIEL_O_RDWR | CIEL_O_CREAT |
                   CIEL_O_TRUNC | CIEL_O_APPEND)) ||
        (flags & 3u) == 3u ||
        (!writable && (flags & (CIEL_O_CREAT | CIEL_O_TRUNC |
                                CIEL_O_APPEND))))
        return -1;
    int available = -1;
    for (int fd = 3; fd < (int)ARRAY_SIZE(running->files); fd++) {
        if (!running->files[fd]) {
            available = fd;
            break;
        }
    }
    if (available < 0)
        return -1;
    fs_node_t *node;
    fs_result_t result = fs_resolve(fs_root(), path, &node);
    if (result == FS_ERR_NOENT && (flags & CIEL_O_CREAT))
        result = fs_create(fs_root(), path, &node);
    if (result != FS_OK || file_open(node, flags, &running->files[available]) != FS_OK)
        return -1;
    return available;
}

static file_t *descriptor(int fd)
{
    return running && fd >= 0 && fd < (int)ARRAY_SIZE(running->files) ?
           running->files[fd] : NULL;
}

int process_dup(int from, int to)
{
    file_t *file = descriptor(from);
    if (to == -1) {
        for (to = 3; to < CIEL_FDS && descriptor(to); to++)
            ;
    }
    if (to < 0 || to >= CIEL_FDS || !file_share(file))
        return -1;
    file_close(running->files[to]);
    running->files[to] = file;
    return to;
}

int process_pair(int pair[2], bool terminal)
{
    int a = -1;
    for (int i = 3; i < CIEL_FDS; i++) {
        if (running->files[i])
            continue;
        if (a < 0) {
            a = i;
            continue;
        }
        if (!channel_pair(&running->files[a], &running->files[i], terminal))
            return -1;
        pair[0] = a;
        pair[1] = i;
        return 0;
    }
    return -1;
}

void process_channel_wake(channel_t *ch)
{
    for (unsigned i = 0; i < PROCESS_MAX; i++) {
        process_t *p = processes + i;
        if (p->state == PROCESS_BLOCKED && p->blocked_channel == ch) {
            p->blocked_channel = NULL;
            p->state = PROCESS_READY;
        }
    }
}

int process_transfer(regs_t *frame)
{
    file_t *f = descriptor(frame->ebx);
    bool write = frame->eax == CIEL_SYS_WRITE;
    unsigned n = MIN(frame->edx, 1024u);
    if (!f || !process_user_buffer(frame->ecx, n, !write))
        return -1;
    void *buf = (void *)frame->ecx;
    if (!f->channel) {
        if (write)
            return file_write(f, buf, n);
        char bounce[1024];
        int count = file_read(f, bounce, n);
        if (count > 0)
            memcpy(buf, bounce, count);
        return count;
    }
    int count = channel_transfer(f, buf, n, write, running->group);
    if (count != CIEL_AGAIN || channel_control(f, CIEL_TTY_MASTER, 0) == 1)
        return count;
    /* No bytes transferred: retry int $0x80 in the owner's address space.
     * A competing reader may consume the data before this slot runs. */
    running->frame = *frame;
    running->frame.eip -= 2;
    running->blocked_channel = f->channel;
    running->state = PROCESS_BLOCKED;
    arch_leave_user(0);
}

int process_tty(int fd, unsigned op, unsigned value)
{
    if (op == CIEL_TTY_RAW || op == CIEL_TTY_COOKED) {
        for (unsigned i = 0; running->session && i < PROCESS_MAX; i++) {
            process_t *owner = processes + i;
            if (owner->pid == running->session && owner->control &&
                descriptor(fd) == owner->control && running->group != owner->foreground)
                return -1;
        }
    }
    return channel_control(descriptor(fd), op, value);
}

static process_t *live(unsigned pid)
{
    for (unsigned i = 0; pid && i < PROCESS_MAX; i++)
        if (processes[i].pid == pid && processes[i].state != PROCESS_UNUSED &&
            processes[i].state != PROCESS_EXITED)
            return processes + i;
    return NULL;
}

void process_console_key(unsigned pid, char c)
{
    process_t *p = live(pid);
    if (p && (p->control || channel_control(p->files[0], CIEL_TTY_SIZE, 0) > 0))
        channel_input((p->control ? p->control : p->files[0])->channel, c);
}

void process_hangup(unsigned session)
{
    for (unsigned i = 0; session && i < PROCESS_MAX; i++)
        if (processes[i].session == session && processes[i].state != PROCESS_EXITED)
            processes[i].hungup = true;
}

void process_signal(unsigned session, unsigned group, bool stop)
{
    process_t *owner = live(session);
    if (!owner || !group || owner->foreground != group)
        return;
    for (unsigned i = 0; i < PROCESS_MAX; i++) {
        process_t *p = processes + i;
        if (p->session != session || p->group != group)
            continue;
        if (stop)
            p->stopped = true;
        else
            process_kill(p->pid);
    }
    if (stop && owner->waiting_pid) {
        owner->waiting_pid = owner->waiting_status_address = 0;
        owner->frame.eax = CIEL_STOPPED;
        owner->state = PROCESS_READY;
    }
}

int process_job(unsigned op, unsigned id)
{
    process_t *s = running;
    if (op == CIEL_JOB_SESSION) {
        if (s->control || !channel_attach(descriptor(0), s->pid))
            return -1;
        s->session = s->pid;
        s->group = 0;
        s->control = file_share(descriptor(0));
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
        process_t *p = live(id);
        return p && p->session == s->pid && p != s && process_kill(id) ? 0 : -1;
    }
    if (op == CIEL_JOB_REAP) {
        for (unsigned i = 0; i < PROCESS_MAX; i++) {
            process_t *p = processes + i;
            if (p->pid == id && p->state == PROCESS_EXITED && p->session == s->pid &&
                !p->parent_pid)
                return process_reap(id, NULL) ? 0 : -1;
        }
        return -1;
    }
    if (op > CIEL_JOB_STOP)
        return -1;
    bool found = false;
    for (unsigned i = 0; i < PROCESS_MAX; i++) {
        process_t *p = processes + i;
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
    return running->control && running->authorized;
}

int process_environment(char *block, unsigned length, bool set)
{
    if (length > CIEL_ENV_MAX || !process_user_buffer((uintptr_t)block, length, !set))
        return -1;
    if (!set) {
        if (length < running->env_size)
            return -1;
        if (running->env_size)
            memcpy(block, running->environment, running->env_size);
        return running->env_size;
    }
    if (length && block[length - 1])
        return -1;
    char *copy = length ? kmalloc(length) : NULL;
    if (length && !copy)
        return -1;
    if (length)
        memcpy(copy, block, length);
    kfree(running->environment);
    running->environment = copy;
    running->env_size = length;
    return 0;
}

int process_opendir(const char *path)
{
    fs_node_t *dir;
    if (!running || fs_resolve(fs_root(), path, &dir))
        return -1;
    for (int i = 3; i < (int)ARRAY_SIZE(running->files); i++)
        if (!running->files[i])
            return file_opendir(dir, &running->files[i]) ? -1 : i;
    return -1;
}

int process_readdir(int fd, ciel_dirent_t *entry)
{
    file_t *file = descriptor(fd);
    if (!file || !file->directory)
        return -1;
    fs_node_t *node = fs_next(file->node, file->directory);
    if (!node)
        return file->directory->error == FS_ERR_NOENT ? 0 : -1;
    *entry = (ciel_dirent_t){ .type = node->type, .size = fs_size(node) };
    strlcpy(entry->name, node->name, sizeof(entry->name));
    return 1;
}

int64_t process_file_seek(int fd, uint64_t offset)
{
    return file_seek(descriptor(fd), offset);
}

int process_file_mkdir(const char *path)
{
    if (!running || path[0] != '/')
        return -1;
    return fs_mkdir(fs_root(), path, NULL) == FS_OK ? 0 : -1;
}

int process_file_unlink(const char *path)
{
    if (!running || path[0] != '/')
        return -1;
    return fs_remove(fs_root(), path, false) == FS_OK ? 0 : -1;
}

int process_file_transfer(const char *source, const char *destination,
                          bool copy)
{
    if (!running || !source || source[0] != '/' ||
        !destination || destination[0] != '/')
        return -1;
    fs_node_t *node, *existing;
    if (fs_resolve(fs_root(), source, &node) != FS_OK ||
        node == fs_root() ||
        fs_resolve(fs_root(), destination, &existing) != FS_ERR_NOENT)
        return -1;
    fs_result_t result = copy ?
        fs_copy(fs_root(), source, destination, true) :
        fs_move(fs_root(), source, destination);
    return result == FS_OK ? 0 : -1;
}

int process_file_close(int fd)
{
    file_t *file = descriptor(fd);
    if (!file)
        return -1;
    running->files[fd] = NULL;
    file_close(file);
    return 0;
}

NORETURN void process_abort(int reason)
{
    klog("[proc] user exception %d\n", reason);
    arch_leave_user(128 + reason);
}

static bool map_image_page(void *context, uintptr_t page)
{
    return user_space_map(context, page);
}

static void protect_image_page(void *context, uintptr_t page)
{
    user_space_readonly(context, page);
}

static bool prepare_user_stack(int argc, const char *const argv[],
                               uintptr_t *user_sp)
{
    uintptr_t top = USER_STACK_TOP;
    uintptr_t pointers[16];
    for (int i = argc - 1; i >= 0; i--) {
        if (!argv[i])
            return false;
        size_t length = strlen(argv[i]);
        if (length >= FS_PATH_MAX ||
            top < USER_STACK_TOP - 4096 + length + 1 + 128)
            return false;
        top -= length + 1;
        memcpy((void *)top, argv[i], length + 1);
        pointers[i] = top;
    }
    top &= ~(uintptr_t)3;
    if (top - (size_t)(argc + 2) * sizeof(uint32_t) <
        USER_STACK_TOP - 4096 + 128)
        return false;
    top -= (size_t)(argc + 2) * sizeof(uint32_t);
    uint32_t *frame = (uint32_t *)top;
    frame[0] = (uint32_t)argc;
    for (int i = 0; i < argc; i++)
        frame[i + 1] = (uint32_t)pointers[i];
    frame[argc + 1] = 0;
    *user_sp = top;
    return true;
}

static void release_process(process_t *p)
{
    retired_ms += p->cpu_ticks * (1000u / TIMER_HZ);
    p->cpu_ticks = 0;
    user_audio_release(p->pid);
    desktop_user_window_release(p->pid);
    if (p->control) {
        channel_detach(p->control->channel);
        process_hangup(p->pid);
        file_close(p->control);
        p->control = NULL;
    }
    kfree(p->environment);
    kfree(p->reply);
    for (size_t i = 0; i < ARRAY_SIZE(p->files); i++)
        file_close(p->files[i]);
    user_space_destroy(&p->space);
    if (p->code.file) {
        p->code.file->pins--;
        fs_drop(p->code.file);
        p->code.file = NULL;
    }
    kfree(p->cwd);
    kfree(p->activation);
    p->activation = NULL;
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

static void complete_process(process_t *p)
{
    for (size_t i = 0; i < PROCESS_MAX; i++)
        if (processes[i].parent_pid == p->pid)
            processes[i].parent_pid = 0;

    for (size_t i = 0; i < PROCESS_MAX; i++) {
        process_t *parent = &processes[i];
        if (parent->pid != p->parent_pid ||
            parent->state != PROCESS_BLOCKED ||
            parent->waiting_pid != p->pid)
            continue;
        parent->waited_pid = p->pid;
        parent->waited_status = p->status;
        parent->waiting_pid = 0;
        parent->wait_ready = true;
        parent->state = PROCESS_READY;
        memset(p, 0, sizeof(*p));
        return;
    }
    desktop_user_window_child_exit(p->parent_pid, p->pid, p->status);
    process_t *parent = live(p->parent_pid);
    if (parent && parent->control && parent->state == PROCESS_BLOCKED &&
        parent->blocked_channel == parent->control->channel && !parent->foreground) {
        parent->blocked_channel = NULL;
        parent->frame.eip += 2;
        parent->frame.eax = CIEL_CHILD_CHANGED;
        parent->state = PROCESS_READY;
    }
}

static char shell_missing[FS_NAME_MAX];

const char *process_missing(void)
{
    return running ? running->libraries->child_missing : shell_missing;
}

static bool inherit(process_t *p, process_t *parent, const ciel_spawn_io_t *io, bool separate)
{
    if (!parent || separate) {
        p->files[0] = channel_console(!parent && vga_text_active());
        p->files[1] = file_share(p->files[0]);
        p->files[2] = file_share(p->files[0]);
        return p->files[0] != NULL;
    }
    if (parent->env_size) {
        p->environment = kmalloc(parent->env_size);
        if (!p->environment)
            return false;
        memcpy(p->environment, parent->environment, parent->env_size);
        p->env_size = parent->env_size;
    }
    p->session = parent->session;
    p->group = parent->group;
    if (io && io->group != -1) {
        process_t *leader = live(io->group);
        if (!parent->control || (io->group && (!leader || !leader->held ||
            leader->parent_pid != parent->pid || leader->group != leader->pid)))
            return false;
        p->held = true;
        p->group = io->group;
    }
    for (int i = 0; i < 3; i++) {
        int fd = io ? io->fd[i] : i;
        if (fd == -1 || (!io && !descriptor(fd)))
            continue;
        if (!(p->files[i] = file_share(descriptor(fd))))
            return false;
    }
    return true;
}

static int spawn_image(fs_node_t *file, const char *cwd, int argc,
                       const char *const argv[], const app_entry_t *app, bool graphical,
                       const ciel_spawn_io_t *io, bool separate)
{
    process_t *parent = running;
    process_t *p = NULL;
    for (size_t i = 0; i < PROCESS_MAX; i++)
        if (processes[i].state == PROCESS_UNUSED) {
            p = &processes[i];
            break;
        }
    if (!p)
        for (size_t i = 0; i < PROCESS_MAX; i++)
            if (processes[i].state == PROCESS_EXITED &&
                processes[i].parent_pid == 0) {
                p = &processes[i];
                break;
            }
    if (!p)
        return -1;
    memset(p, 0, sizeof(*p));

    p->kernel_stack = pmm_alloc_contig(PROCESS_KERNEL_STACK_FRAMES);
    if (!p->kernel_stack)
        return -1;
    p->libraries = kcalloc(1, sizeof(*p->libraries));
    if (!p->libraries || !user_space_init(&p->space) ||
        !user_space_map(&p->space, USER_STACK_TOP - 4096) ||
        !user_space_map(&p->space, USER_STACK_TOP - 8192) ||
        !user_space_map(&p->space, USER_TLS_BASE)) {
        release_process(p);
        return -1;
    }
    if (!inherit(p, parent, io, separate) || (strcmp(cwd, "/") && !(p->cwd = kstrdup(cwd)))) {
        release_process(p);
        return -1;
    }
    strlcpy(p->executable, file->name, sizeof(p->executable));
    if (argc == 1 && (!parent || !strcmp(parent->app_id, "org.ciel.terminal"))) {
        fs_node_t *trusted;
        p->authorized = !fs_resolve(fs_root(), "/system/bin/shell.elf", &trusted) &&
                        fs_same_object(file, trusted);
    }
    p->graphical_entry = graphical;
    if (app) {
        strlcpy(p->app_id, app->id, sizeof(p->app_id));
        if (fs_resolve(fs_root(), app->bundle, &p->bundle)) {
            release_process(p);
            return -1;
        }
        p->bundle->pins++;
        fs_hold(p->bundle);
        p->libraries->private_lib = fs_child(p->bundle, "lib");
    } else if (file->parent == fs_child(fs_root(), "tests") && file->parent->readonly) {
        p->libraries->private_lib = fs_child(file->parent, "lib");
    }
    if (p->libraries->private_lib)
        fs_hold(p->libraries->private_lib);
    bool tls_interrupts = irq_save();
    user_space_activate(&p->space);
    *(uint32_t *)USER_TLS_TOP = USER_TLS_TOP;
    if (parent)
        user_space_activate(&parent->space);
    else
        user_space_kernel();
    irq_restore(tls_interrupts);

    bool interrupts = irq_save();
    user_space_activate(&p->space);
    void *entry = NULL;
    char *missing = parent ? parent->libraries->child_missing : shell_missing;
    *missing = 0;
    p->libraries->missing_out = missing;
    elf_program_t program;
    bool loaded = elf_user_load(file, &program, &p->code, map_image_page, &p->space,
                                protect_image_page, &entry);
    if (loaded)
        loaded = dynlink_load(&program, sizeof(program), &p->space, p->libraries);
    p->libraries->missing_out = NULL;
    if (loaded)
        loaded = prepare_user_stack(argc, argv, &p->user_sp);
    if (parent)
        user_space_activate(&parent->space);
    else
        user_space_kernel();
    irq_restore(interrupts);
    if (!loaded) {
        release_process(p);
        return *missing ? CIEL_APP_DEPENDENCY : -1;
    }
    p->entry = (uintptr_t)entry;
    p->parent_pid = parent ? parent->pid : 0;
    do {
        p->pid = next_pid;
        next_pid = next_pid == INT32_MAX ? 1 : next_pid + 1;
    } while (pid_in_use(p->pid));
    if (p->held && !p->group)
        p->group = p->pid;
    p->state = PROCESS_READY;
    klog("[proc] spawned pid %u %s: %u KiB free\n", p->pid, p->executable,
         (unsigned)(pmm_free_bytes() / 1024));
    return (int)p->pid;
}

/* A single pending document belongs to the process, not the lossy mouse
 * queue. A second sender gets BUSY until the owner consumes the first. */
bool process_activation_event(uint32_t pid)
{
    if (!running || running->pid != pid || !running->activation || running->activation_notified)
        return false;
    running->activation_notified = true;
    return true;
}

int process_activation(char *out, unsigned capacity)
{
    if (!running->activation || !running->activation_notified ||
        strlen(running->activation) >= capacity)
        return -1;
    strcpy(out, running->activation);
    kfree(running->activation);
    running->activation = NULL;
    return 0;
}

static int reactivate(process_t *p, const app_entry_t *app, const char *cwd,
                      int argc, const char *const argv[])
{
    char *pending = NULL;
    if (argc > 1) {
        if (argc != 2 || (!app->extensions && !app->mime) || !argv[1] || !*argv[1])
            return CIEL_APP_REFUSED;
        if (p->activation)
            return CIEL_APP_BUSY;
        char path[FS_PATH_MAX];
        path_join(cwd, argv[1], path, sizeof(path));
        if (!*path || !(pending = kstrdup(path)))
            return CIEL_APP_FAILED;
    }
    if (!desktop_activate(p->pid)) {
        kfree(pending);
        return CIEL_APP_BUSY;
    }
    if (pending) {
        p->activation = pending;
        p->activation_notified = false;
        process_gui_wake(p->pid);
    }
    return CIEL_APP_ACTIVATED;
}

static int start(fs_node_t *file, const char *cwd, int argc, const char *const argv[],
                 const ciel_spawn_io_t *io, bool separate)
{
    if (!file || file->type != FS_FILE || !fs_size(file) ||
        argc < 1 || argc > 16 || !argv || thread_current() ||
        lapic_id() != smp_bsp_apic_id())
        return -1;
    const app_entry_t *app = catalog_owner(file);
    if (app && app->compatibility)
        return app->compatibility;
    bool graphical = app && app->single_instance && catalog_desktop(app) == file;
    if (graphical) {
        if (argc > 1 && (argc != 2 || (!app->extensions && !app->mime)))
            return CIEL_APP_REFUSED;
        fs_node_t *bundle;
        if (fs_resolve(fs_root(), app->bundle, &bundle))
            return CIEL_APP_FAILED;
        /* The BSP owns the only login session and publishes READY before
         * returning a PID. Never use a remembered PID or a CLI helper. */
        for (unsigned i = 0; i < PROCESS_MAX; i++) {
            process_t *p = &processes[i];
            if (p->state != PROCESS_UNUSED && p->state != PROCESS_EXITED &&
                p->graphical_entry && p->bundle == bundle && !strcmp(p->app_id, app->id))
                return reactivate(p, app, cwd, argc, argv);
        }
    }
    fs_hold(file);
    file->pins++;
    int pid = spawn_image(file, cwd, argc, argv, app, graphical, io, separate);
    file->pins--;
    fs_drop(file);
    return pid;
}

int process_spawn(fs_node_t *file, const char *cwd, int argc, const char *const argv[])
{
    return start(file, cwd, argc, argv, NULL, false);
}

int process_spawn_io(fs_node_t *file, const char *cwd, int argc, const char *const argv[],
                     const ciel_spawn_io_t *io)
{
    return start(file, cwd, argc, argv, io, false);
}

int process_launch(const char *id, const char *cwd, const char *argument)
{
    const app_entry_t *app = catalog_find(id);
    if (!app || !app->exec)
        return CIEL_APP_INVALID;
    if (app->compatibility)
        return app->compatibility;
    if (!desktop_available())
        return CIEL_APP_NO_GUI;
    const char *argv[] = { app->id, argument };
    fs_node_t *file = catalog_desktop(app);
    if (!file)
        return catalog_available(app) ? CIEL_APP_ELF : CIEL_APP_FAILED;
    /* Opening a document is not a terminal job. Keep wait ownership, but
     * don't retain a pipe writer or discard the editor on PTY hangup. */
    int result = start(file, cwd, argument ? 2 : 1, argv, NULL, true);
    return result == -1 ? CIEL_APP_FAILED : result;
}

int process_open(const char *cwd, unsigned kind, const char *key,
                 const char *id, const char *argument)
{
    char path[FS_PATH_MAX];
    if (kind == CIEL_DOCUMENT) {
        if (!key || !*key || argument)
            return CIEL_APP_INVALID;
        path_join(cwd, key, path, sizeof(path));
        if (!*path)
            return CIEL_APP_INVALID;
        argument = key = path;
        fs_node_t *dir;
        if (!id && !fs_resolve(fs_root(), path, &dir) && dir->type == FS_DIR) {
            const app_entry_t *app = catalog_owner(dir);
            if (app && app->exec && !strcmp(app->bundle, path))
                return process_launch(app->id, cwd, NULL);
        }
    } else if (kind != CIEL_ROLE)
        return CIEL_APP_INVALID;
    ciel_handler_t handler;
    int result = handler_query(kind, key, CIEL_DEFAULT_HANDLER, id, &handler);
    if (result != 1)
        return result;
    return process_launch(handler.app.id, cwd, argument);
}

int process_wait(uint32_t pid, uintptr_t status_address, regs_t *frame)
{
    if (!running || !pid)
        return -1;
    for (size_t i = 0; i < PROCESS_MAX; i++) {
        process_t *child = &processes[i];
        if (child->state == PROCESS_UNUSED || child->pid != pid ||
            child->parent_pid != running->pid)
            continue;
        if (child->state == PROCESS_EXITED) {
            if (status_address)
                *(int *)status_address = child->status;
            memset(child, 0, sizeof(*child));
            return (int)pid;
        }
        if (child->stopped && running->control)
            return CIEL_STOPPED;
        if (!frame)
            return 0;
        running->waiting_pid = pid;
        running->waiting_status_address = status_address;
        memcpy(&running->frame, frame, sizeof(*frame));
        running->state = PROCESS_BLOCKED;
        arch_leave_user(0);
    }
    return -1;
}

void process_maybe_preempt(regs_t *frame)
{
    if (!running || (frame->cs & 3) != 3 ||
        timer_ticks() < running->deadline)
        return;
    memcpy(&running->frame, frame, sizeof(*frame));
    running->state = PROCESS_READY;
    arch_leave_user(0);
}

void process_on_tick(regs_t *frame)
{
    if (running)
        running->cpu_ticks++;
    process_maybe_preempt(frame);
}

void process_text_fault(regs_t *frame, uintptr_t address)
{
    elf_backing_t *code = &running->code;
    uintptr_t page = ALIGN_DOWN(address, PAGE_SIZE);
    if (!code->file || code->pending || page < ALIGN_DOWN(code->address, PAGE_SIZE) ||
        page >= code->address + code->memsz)
        return;
    /* Leave the interrupt context. The BSP run loop services the read before
     * the next dispatch; this path must never call VFS or wait for a disk. */
    code->pending = page;
    running->frame = *frame;
    running->state = PROCESS_READY;
    arch_leave_user(0);
}

static bool page_in(process_t *p)
{
    elf_backing_t *code = &p->code;
    uintptr_t page = code->pending;
    uintptr_t start = MAX(page, code->address);
    uintptr_t end = MIN(page + PAGE_SIZE, code->address + code->filesz);
    if (!user_space_map(&p->space, page))
        return false;
    uint32_t entry = p->space.table[(page - USER_BASE) / PAGE_SIZE];
    uint8_t *frame = (void *)(entry & ~(PAGE_SIZE - 1));
    if (end > start && !fs_read_at(code->file, (uint64_t)code->offset + (start - code->address),
                                   frame + (start - page), end - start))
        return false;
    user_space_readonly(&p->space, page);
    code->pending = 0;
    if (page == ALIGN_DOWN(code->address, PAGE_SIZE))
        klog("[page] %s first text page from medium\n", p->executable);
    return true;
}

void process_reclaim_text(void)
{
    for (unsigned i = 0; i < PROCESS_MAX; i++) {
        process_t *p = &processes[i];
        if (p->state != PROCESS_BLOCKED || !p->code.file)
            continue;
        for (uintptr_t page = ALIGN_DOWN(p->code.address, PAGE_SIZE);
             page < p->code.address + p->code.memsz; page += PAGE_SIZE)
            user_space_unmap(&p->space, page);
    }
}

void process_schedule(void)
{
    if (running || thread_current() || lapic_id() != smp_bsp_apic_id())
        return;
    network_wake();
    for (unsigned i = 0; i < PROCESS_MAX; i++)
        if (processes[i].hungup && processes[i].state != PROCESS_EXITED)
            process_kill(processes[i].pid);
    process_t *p = NULL;
    for (size_t i = 0; i < PROCESS_MAX; i++) {
        next_slot = (next_slot + 1) % PROCESS_MAX;
        if (processes[next_slot].state == PROCESS_READY && !processes[next_slot].held &&
            !processes[next_slot].stopped && !processes[next_slot].hungup) {
            p = &processes[next_slot];
            break;
        }
    }
    if (!p)
        return;

    if (p->code.pending && !page_in(p)) {
        klog("[page] unable to read pid %u text\n", p->pid);
        p->state = PROCESS_EXITED;
        p->status = 142;
        release_process(p);
        complete_process(p);
        return;
    }
    bool interrupts = irq_save();
    running = p;
    p->state = PROCESS_RUNNING;
    p->deadline = timer_ticks() + PROCESS_SLICE_TICKS;
    user_space_activate(&p->space);
    if (p->reply) {
        strcpy((char *)p->frame.esi, p->reply->text);
        p->frame.eax = p->reply->success ? 0 : 1;
        p->network = 0;
        kfree(p->reply);
        p->reply = NULL;
    }
    if (p->blocked_gui_address) {
        ciel_gui_event_t event;
        KASSERT(desktop_user_window_next(p->pid, 1, &event) == 1);
        memcpy((void *)p->blocked_gui_address, &event, sizeof(event));
        p->frame.eax = 1;
        p->blocked_gui_address = 0;
    }
    if (p->wait_ready) {
        if (p->waiting_status_address)
            *(int *)p->waiting_status_address = p->waited_status;
        p->frame.eax = p->waited_pid;
        p->waiting_status_address = 0;
        p->wait_ready = false;
    }
    gdt_set_kernel_stack((uintptr_t)p->kernel_stack +
                         PROCESS_KERNEL_STACK_FRAMES * 4096);
    gdt_set_user_tls(USER_TLS_TOP);
    arch_user_fpu_disable();
    int status;
    if (!p->started) {
        p->started = true;
        klog("[proc] entering ring 3 at 0x%08x\n", (uint32_t)p->entry);
        status = arch_enter_user(p->entry, p->user_sp);
    } else {
        status = arch_resume_user(&p->frame);
    }
    arch_user_fpu_enable();
    if (user_fx_active) {
        __asm__ volatile("fxsave (%0); fxrstor %1" : :
                         "r"(ALIGN_UP((uintptr_t)p->fpu, 16u)), "m"(kernel_fx) : "memory");
        user_fx_active = false;
    }
    user_space_kernel();
    running = NULL;
    if (p->state == PROCESS_RUNNING) {
        p->status = status;
        p->state = PROCESS_EXITED;
        klog("[proc] ring 3 exit status %d\n", status);
        unsigned pages = user_space_pages(&p->space);
        release_process(p);
        klog("[mem ] exit %s: %u mapped pages, %u KiB free, %u KiB peak, libs %u active/%u idle pages\n",
             p->executable, pages, (unsigned)(pmm_free_bytes() / 1024), pmm_peak_kib(),
             dynlink_pages(true), dynlink_pages(false));
        complete_process(p);
    }
    irq_restore(interrupts);
}

bool process_kill(uint32_t pid)
{
    for (size_t i = 0; i < PROCESS_MAX; i++) {
        process_t *p = &processes[i];
        if (p->pid != pid ||
            (p->state != PROCESS_READY && p->state != PROCESS_BLOCKED))
            continue;
        p->status = 130;
        p->state = PROCESS_EXITED;
        release_process(p);
        klog("[proc] killed pid %u\n", pid);
        complete_process(p);
        return true;
    }
    return false;
}

bool process_reap(uint32_t pid, int *status)
{
    for (size_t i = 0; i < PROCESS_MAX; i++) {
        process_t *p = &processes[i];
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
