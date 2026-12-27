#include "internal.h"
#include <ciel/tty/console.h>
#include <ciel/mm/heap.h>

int process_file_open(const char *path, uint32_t flags)
{
    bool writable = (flags & 3u) != CIEL_O_RDONLY;
    if (!proc_current || path[0] != '/' ||
        (flags & ~(CIEL_O_WRONLY | CIEL_O_RDWR | CIEL_O_CREAT |
                   CIEL_O_TRUNC | CIEL_O_APPEND)) ||
        (flags & 3u) == 3u ||
        (!writable && (flags & (CIEL_O_CREAT | CIEL_O_TRUNC |
                                CIEL_O_APPEND))))
        return -1;
    int available = -1;
    for (int fd = 3; fd < (int)ARRAY_SIZE(proc_current->files); fd++) {
        if (!proc_current->files[fd]) {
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
    if (result != FS_OK || file_open(node, flags, &proc_current->files[available]) != FS_OK)
        return -1;
    return available;
}

file_t *proc_descriptor(int fd)
{
    return proc_current && fd >= 0 && fd < (int)ARRAY_SIZE(proc_current->files) ?
           proc_current->files[fd] : NULL;
}

int process_dup(int from, int to)
{
    file_t *file = proc_descriptor(from);
    if (to == -1) {
        for (to = 3; to < CIEL_FDS && proc_descriptor(to); to++)
            ;
    }
    if (to < 0 || to >= CIEL_FDS || !file_share(file))
        return -1;
    file_close(proc_current->files[to]);
    proc_current->files[to] = file;
    return to;
}

int process_pair(int pair[2], bool terminal)
{
    int a = -1;
    for (int i = 3; i < CIEL_FDS; i++) {
        if (proc_current->files[i])
            continue;
        if (a < 0) {
            a = i;
            continue;
        }
        if (!channel_pair(&proc_current->files[a], &proc_current->files[i], terminal))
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
        process_t *p = proc_table + i;
        if (p->state == PROCESS_BLOCKED && p->blocked_channel == ch) {
            p->blocked_channel = NULL;
            p->state = PROCESS_READY;
        }
    }
}

int process_transfer(regs_t *frame)
{
    file_t *f = proc_descriptor(frame->ebx);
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
    int count = channel_transfer(f, buf, n, write, proc_current->group);
    if (count != CIEL_AGAIN || channel_control(f, CIEL_TTY_MASTER, 0) == 1)
        return count;
    /* No bytes transferred: retry int $0x80 in the owner's address space.
     * A competing reader may consume the data before this slot runs. */
    proc_current->frame = *frame;
    proc_current->frame.eip -= 2;
    proc_current->blocked_channel = f->channel;
    proc_current->state = PROCESS_BLOCKED;
    arch_leave_user(0);
}

int process_tty(int fd, unsigned op, unsigned value)
{
    if (op == CIEL_TTY_RAW || op == CIEL_TTY_COOKED) {
        for (unsigned i = 0; proc_current->session && i < PROCESS_MAX; i++) {
            process_t *owner = proc_table + i;
            if (owner->pid == proc_current->session && owner->control &&
                proc_descriptor(fd) == owner->control && proc_current->group != owner->foreground)
                return -1;
        }
    }
    return channel_control(proc_descriptor(fd), op, value);
}

int process_opendir(const char *path)
{
    fs_node_t *dir;
    if (!proc_current || fs_resolve(fs_root(), path, &dir))
        return -1;
    for (int i = 3; i < (int)ARRAY_SIZE(proc_current->files); i++)
        if (!proc_current->files[i])
            return file_opendir(dir, &proc_current->files[i]) ? -1 : i;
    return -1;
}

int process_readdir(int fd, ciel_dirent_t *entry)
{
    file_t *file = proc_descriptor(fd);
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
    return file_seek(proc_descriptor(fd), offset);
}

int process_file_mkdir(const char *path)
{
    if (!proc_current || path[0] != '/')
        return -1;
    return fs_mkdir(fs_root(), path, NULL) == FS_OK ? 0 : -1;
}

int process_file_unlink(const char *path)
{
    if (!proc_current || path[0] != '/')
        return -1;
    return fs_remove(fs_root(), path, false) == FS_OK ? 0 : -1;
}

int process_file_transfer(const char *source, const char *destination,
                          bool copy)
{
    if (!proc_current || !source || source[0] != '/' ||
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
    file_t *file = proc_descriptor(fd);
    if (!file)
        return -1;
    proc_current->files[fd] = NULL;
    file_close(file);
    return 0;
}

bool proc_inherit(process_t *p, process_t *parent, const ciel_spawn_io_t *io, bool separate)
{
    if (!parent || separate) {
        p->files[0] = channel_console(!parent && console_active());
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
        process_t *leader = proc_live(io->group);
        if (!parent->control || (io->group && (!leader || !leader->held ||
            leader->parent_pid != parent->pid || leader->group != leader->pid)))
            return false;
        p->held = true;
        p->group = io->group;
    }
    for (int i = 0; i < 3; i++) {
        int fd = io ? io->fd[i] : i;
        if (fd == -1 || (!io && !proc_descriptor(fd)))
            continue;
        if (!(p->files[i] = file_share(proc_descriptor(fd))))
            return false;
    }
    return true;
}
