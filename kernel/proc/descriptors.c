#include "internal.h"
#include <ciel/core/accounts.h>
#include <ciel/fs/storage.h>
#include <ciel/lib/printf.h>
#include <ciel/tty/console.h>
#include <ciel/mm/heap.h>
#include <ciel/net/socket.h>

/* The open description owns the staging node, not its path. Cancellation
 * must never remove a different file subsequently created at that path. */
static void discard_stage(file_t *file)
{
    fs_node_t *node = file->node;
    bool remove = !node->unlinked && node->refs == 1;
    fs_drop(node);
    if (remove)
        fs_remove_node(node, false);
}

int process_file_open(const char *path, uint32_t flags)
{
    unsigned status = flags & CIEL_O_NONBLOCK;
    flags &= ~CIEL_O_NONBLOCK;
    bool staged = flags & CIEL_O_STAGED;
    bool exclusive = flags & CIEL_O_EXCL;
    if (exclusive && (!(flags & CIEL_O_CREAT) || staged))
        return CIEL_ERR_INVALID;
    flags &= ~CIEL_O_EXCL;
    flags &= ~CIEL_O_STAGED;
    if (staged && flags != CIEL_O_WRONLY && flags != CIEL_O_RDWR)
        return CIEL_ERR_INVALID;
    bool writable = (flags & 3u) != CIEL_O_RDONLY;
    if (!proc_current || path[0] != '/' ||
        (flags & ~(CIEL_O_WRONLY | CIEL_O_RDWR | CIEL_O_CREAT |
                   CIEL_O_TRUNC | CIEL_O_APPEND)) ||
        (flags & 3u) == 3u ||
        (!writable && (flags & (CIEL_O_TRUNC | CIEL_O_APPEND))))
        return -1;
    int available = proc_free_fd();
    if (available < 0)
        return CIEL_ERR_NO_DESCRIPTORS;
    fs_node_t *node;
    fs_result_t result = fs_walk(fs_root(), path, !staged && !exclusive, &node);
    if ((staged || exclusive) && !result)
        return CIEL_ERR_EXISTS;
    if (result == FS_ERR_NOENT && ((flags & CIEL_O_CREAT) || staged))
        result = fs_create(fs_root(), path, &node);
    if (!result) {
        result = node->type == FS_DIR && !flags ? file_opendir(node, &proc_current->files[available]) :
                 file_open(node, flags & ~CIEL_O_CREAT, &proc_current->files[available]);
        if (!result)
            proc_current->files[available]->flags |= status;
        if (staged && result)
            fs_remove_node(node, false);
        else if (staged)
            proc_current->files[available]->release = discard_stage;
    }
    return result ? fs_public_error(result) : available;
}

unsigned proc_fd_limit(void)
{
    uint64_t ram = pmm_total_bytes();
    if (ram >= 30u * 1024u * 1024u)
        return CIEL_FDS;
    if (ram >= 14u * 1024u * 1024u)
        return 48u;
    return 32u;
}

file_t *proc_descriptor(int fd)
{
    return proc_current && proc_current->files && fd >= 0 &&
           fd < (int)proc_current->fd_limit ? proc_current->files[fd] : NULL;
}

int proc_free_fd(void)
{
    int limit = proc_current ? (int)proc_current->fd_limit : 0;
    for (int fd = 3; fd < limit; fd++)
        if (!proc_descriptor(fd))
            return fd;
    return CIEL_ERR_NO_DESCRIPTORS;
}

int process_file_flags(int fd, unsigned set, unsigned flags)
{
    file_t *file = proc_descriptor(fd);
    if (!file)
        return CIEL_ERR_BAD_DESCRIPTOR;
    if (!file->node && !file->channel && !net_is_socket(file) && !proc_shm_info(file, NULL))
        return CIEL_ERR_UNSUPPORTED;
    unsigned change = CIEL_O_NONBLOCK;
    if (file->node && !file->directory && (file->flags & 3u))
        change |= CIEL_O_APPEND;
    if (!set)
        return file->flags & (change | 3u);
    if (set != 1 || flags & ~(change | 3u))
        return CIEL_ERR_INVALID;
    file->flags = (file->flags & ~change) | (flags & change);
    return 0;
}

int process_dup(int from, int to)
{
    file_t *file = proc_descriptor(from);
    if (!file)
        return CIEL_ERR_BAD_DESCRIPTOR;
    if (to == from)
        return from;
    if (to == -1) {
        to = proc_free_fd();
        if (to < 0)
            return to;
    }
    if (to < 0 || to >= (int)proc_current->fd_limit || !file_share(file))
        return CIEL_ERR_BAD_DESCRIPTOR;
    if (proc_current->files[to])
        process_file_close(to);
    proc_current->files[to] = file;
    return to;
}

int process_pair(int pair[2], unsigned kind)
{
    if (kind > CIEL_PAIR_MESSAGES)
        return CIEL_ERR_INVALID;
    int a = -1;
    int limit = (int)proc_current->fd_limit;
    for (int i = 3; i < limit; i++) {
        if (proc_current->files[i])
            continue;
        if (a < 0) {
            a = i;
            continue;
        }
        file_t **first = &proc_current->files[a], **second = &proc_current->files[i];
        bool created = kind == CIEL_PAIR_MESSAGES ? proc_message_pair(first, second) :
                       channel_pair(first, second, kind == CIEL_PAIR_PTY);
        if (!created)
            return CIEL_ERR_NO_MEMORY;
        pair[0] = a;
        pair[1] = i;
        return 0;
    }
    return CIEL_ERR_NO_DESCRIPTORS;
}

void process_channel_wake(channel_t *ch)
{
    proc_file_changed(NULL, ch);
}

void process_socket_changed(file_t *file)
{
    proc_file_changed(file, NULL);
}

void proc_file_changed_events(file_t *file, channel_t *ch, unsigned events)
{
    void *key = file ? (void *)file : (void *)ch;
    for (unsigned i = 0; i < proc_slots; i++) {
        process_t *p = proc_table[i];
        if (p->threads)
            proc_thread_wake(p, THREAD_CHANNEL, (uintptr_t)key);
        if (p->state == PROCESS_BLOCKED && p->wait_set && !p->wait_set->changed) {
            for (unsigned j = 0; j < p->frame.ecx; j++) {
                const ciel_wait_item_t *item = p->wait_set->items + j;
                if (item->kind != CIEL_WAIT_FD && item->kind != CIEL_WAIT_POLL)
                    continue;
                if (!(item->events & events))
                    continue;
                if (item->handle < 0 || item->handle >= (int)p->fd_limit || !p->files)
                    continue;
                file_t *watched = p->files[item->handle];
                if (watched && (file ? watched == file : watched->channel == ch)) {
                    p->wait_set->changed = true;
                    proc_wake_notify(p);
                    break;
                }
            }
        }
        if (key && p->state == PROCESS_BLOCKED && p->blocked_io == key) {
            p->blocked_io = NULL;
            p->state = PROCESS_READY;
            proc_wake_notify(p);
        }
    }
}

void proc_file_changed(file_t *file, channel_t *ch)
{
    proc_file_changed_events(file, ch, CIEL_READABLE | CIEL_WRITABLE);
}

/* Retry in the owner's address space and revalidate all pointers, including
 * when a sibling drained or closed the descriptor before dispatch. */
NORETURN void proc_retry_io(regs_t *frame, void *key)
{
    if (proc_current->threads)
        proc_thread_retry(frame, THREAD_CHANNEL, (uintptr_t)key);
    proc_current->frame = *frame;
    proc_current->frame.eip -= 2;
    proc_current->blocked_io = key;
    proc_current->state = PROCESS_BLOCKED;
    arch_leave_user(0);
}

static int wait_socket(regs_t *frame, file_t *file, unsigned op, uint64_t deadline)
{
    if (file->flags & CIEL_O_NONBLOCK)
        return CIEL_AGAIN;
    unsigned ms = net_socket_timeout(file, op);
    if (ms) {
        uint64_t now = timer_ticks();
        if (deadline && now >= deadline)
            return op == CIEL_SOCKET_CONNECT ? CIEL_ERR_IN_PROGRESS : CIEL_AGAIN;
        proc_read_timer(proc_current)->deadline = deadline ? deadline : now + ms;
    }
    proc_retry_io(frame, file);
}

int process_socket(regs_t *frame)
{
    channel_timer_t *timer = proc_read_timer(proc_current);
    uint64_t deadline = timer->deadline;
    timer->deadline = 0;
    bool wide = frame->ebx & CIEL_SOCKET_WIDE;
    unsigned op = frame->ebx & ~CIEL_SOCKET_WIDE;
    if (op == CIEL_SOCKET_STREAM || op == CIEL_SOCKET_DATAGRAM) {
        int fd = proc_free_fd();
        if (fd < 0)
            return fd;
        int rc = net_socket_open(&proc_current->files[fd], op == CIEL_SOCKET_DATAGRAM,
                                 frame->edx & CIEL_SOCKET_IPV6);
        if (!rc)
            proc_current->files[fd]->flags = CIEL_O_RDWR | (frame->edx & CIEL_O_NONBLOCK);
        return rc ? rc : fd;
    }
    file_t *file = proc_descriptor(frame->ecx);
    if (!net_is_socket(file))
        return file ? CIEL_ERR_NOT_SOCKET : CIEL_ERR_BAD_DESCRIPTOR;
    ciel_socket_io_t io = {0};
    unsigned length = wide ? sizeof(io) : sizeof(ciel_socket_io_v4_t);
    if (!process_user_buffer(frame->edx, length, true))
        return CIEL_ERR_INVALID;
    void *user = (void *)frame->edx;
    if (wide)
        memcpy(&io, user, sizeof(io));
    else {
        ciel_socket_io_v4_t old;
        memcpy(&old, user, sizeof(old));
        io.peer.address = old.address;
        io.peer.port = old.port;
        io.buffer = old.buffer;
        io.size = old.size;
        io.flags = old.flags;
    }
    if (io.peer.ipv6 > 1)
        return CIEL_ERR_INVALID;
    if (io.peer.ipv6)
        io.peer.address = 0;
    else
        io.peer.address6 = (ciel_ip6_t){0};
    if (io.flags & ~(CIEL_SOCKET_NOWAIT | CIEL_SOCKET_PEEK) ||
        (io.flags && op != CIEL_SOCKET_RECEIVE && op != CIEL_SOCKET_SEND))
        return CIEL_ERR_INVALID;
    if ((op == CIEL_SOCKET_RECEIVE || op == CIEL_SOCKET_SEND) && io.size &&
        !process_user_buffer((uintptr_t)io.buffer, net_socket_bytes(file, op, io.size),
                             op == CIEL_SOCKET_RECEIVE))
        return CIEL_ERR_INVALID;
    int fd = op == CIEL_SOCKET_ACCEPT ? proc_free_fd() : 0;
    if (fd < 0)
        return fd;
    int rc = net_socket_request(file, op, &io, fd ? &proc_current->files[fd] : NULL);
    if (rc == CIEL_AGAIN && !(io.flags & CIEL_SOCKET_NOWAIT))
        return wait_socket(frame, file, op, deadline);
    if (!rc && fd)
        proc_current->files[fd]->flags = CIEL_O_RDWR;
    if (rc >= 0 && (op == CIEL_SOCKET_ACCEPT || op == CIEL_SOCKET_LOCAL ||
                    op == CIEL_SOCKET_PEER || op == CIEL_SOCKET_RECEIVE)) {
        if (wide)
            memcpy(user, &io, sizeof(io));
        else {
            ciel_socket_io_v4_t old = {io.peer.address, io.peer.port, 0, io.buffer, io.size, io.flags};
            memcpy(user, &old, sizeof(old));
        }
    }
    return rc == 0 && fd ? fd : rc;
}

int process_transfer(regs_t *frame)
{
    channel_timer_t *timer = proc_read_timer(proc_current);
    channel_timer_t saved = *timer;
    timer->deadline = 0;
    file_t *f = proc_descriptor(frame->ebx);
    bool write = frame->eax == CIEL_SYS_WRITE;
    if (!f)
        return CIEL_ERR_BAD_DESCRIPTOR;
    if (net_is_socket(f)) {
        unsigned op = write ? CIEL_SOCKET_SEND : CIEL_SOCKET_RECEIVE;
        if (!frame->edx)
            return 0;
        if (!process_user_buffer(frame->ecx, net_socket_bytes(f, op, frame->edx), !write))
            return CIEL_ERR_INVALID;
        ciel_socket_io_t io = {.size = frame->edx, .buffer = (void *)frame->ecx};
        int rc = net_socket_request(f, op, &io, NULL);
        if (rc == CIEL_AGAIN)
            return wait_socket(frame, f, op, saved.deadline);
        return rc;
    }
    /* Writes use the validated source directly, not the read bounce buffer. */
    unsigned n = MIN(frame->edx, write && f->node ? 16384u : 1024u);
    if (!process_user_buffer(frame->ecx, n, !write))
        return -1;
    void *buf = (void *)frame->ecx;
    if (!f->channel) {
        if (file_is_watch(f))
            return write ? CIEL_ERR_ACCESS : file_watch_read(f, buf, n);
        if (!f->node)
            return CIEL_ERR_UNSUPPORTED;
        if (f->directory)
            return CIEL_ERR_IS_DIRECTORY;
        if (write ? !(f->flags & 3) : (f->flags & 3) == CIEL_O_WRONLY)
            return CIEL_ERR_ACCESS;
        char bounce[1024];
        int count = write ? file_write(f, buf, n) : file_read(f, bounce, n);
        if (count < 0)
            return fs_public_error(-count);
        if (!write && count > 0)
            memcpy(buf, bounce, count);
        return count;
    }
    int count = channel_transfer(f, buf, n, write, proc_current->group, &saved);
    if (count != CIEL_AGAIN || (f->flags & CIEL_O_NONBLOCK))
        return count;
    if (!write)
        *timer = saved;
    proc_retry_io(frame, f->channel);
}

int process_tty(regs_t *frame)
{
    int fd = frame->ebx;
    unsigned op = frame->ecx, value = frame->edx;
    if (op == CIEL_TTY_RAW || op == CIEL_TTY_COOKED ||
        op == CIEL_TTY_SET_MODE || op == CIEL_TTY_SET_ATTR || op == CIEL_TTY_FLUSH_INPUT ||
        op == CIEL_TTY_FLUSH_OUTPUT || op == CIEL_TTY_FLUSH_BOTH) {
        for (unsigned i = 0; proc_current->session && i < proc_slots; i++) {
            process_t *owner = proc_table[i];
            if (owner->pid == proc_current->session && owner->control &&
                proc_descriptor(fd) == owner->control && proc_current->group != owner->foreground)
                return CIEL_ERR_ACCESS;
        }
    }
    file_t *file = proc_descriptor(fd);
    if (!file)
        return CIEL_ERR_BAD_DESCRIPTOR;
    int rc = channel_control(file, op, value);
    if (rc == CIEL_AGAIN && (op == CIEL_TTY_DRAIN || op == CIEL_TTY_SET_ATTR))
        proc_retry_io(frame, file->channel);
    return rc;
}

static void watch_wake(file_t *file)
{
    proc_file_changed(file, NULL);
}

int process_opendir(const char *path, bool watch)
{
    fs_node_t *dir;
    fs_result_t r = fs_walk(fs_root(), path, true, &dir);
    if (r)
        return fs_public_error(r);
    int fd = proc_free_fd();
    if (fd < 0)
        return fd;
    file_t **slot = &proc_current->files[fd];
    r = watch ? file_watch_open(dir, watch_wake, slot) : file_opendir(dir, slot);
    return r ? fs_public_error(r) : fd;
}

int process_readdir(int fd, ciel_dirent_t *entry, uint32_t *date)
{
    file_t *file = proc_descriptor(fd);
    if (!file || !file->directory)
        return CIEL_ERR_BAD_DESCRIPTOR;
    uint64_t pos = file->directory->pos;
    fs_cursor_t cursor = file->directory->cursor;
    fs_node_t *node = fs_next(file->node, file->directory);
    if (!node)
        return file->directory->error == FS_ERR_NOENT ? 0 : fs_public_error(file->directory->error);
    mount_t *m = file->node->vnode.mount;
    if (m && pos && node == &file->directory->entry && node->type == FS_FILE && !m->fs->fold_case) {
        m->hint.directory = file->node->vnode.id;
        m->hint.generation = fs_generation();
        m->hint.pos = pos;
        m->hint.cursor = cursor;
        strlcpy(m->hint.name, node->name, sizeof(m->hint.name));
    }
    *entry = (ciel_dirent_t){ .type = node->type, .size = fs_size(node) };
    strlcpy(entry->name, node->name, sizeof(entry->name));
    if (date)
        *date = node->vnode.mount ? file->directory->recorded_date : fs_session_date(node->modified);
    return 1;
}

int64_t process_file_seek(int fd, int64_t offset, unsigned origin)
{
    file_t *f = proc_descriptor(fd);
    if (!f)
        return CIEL_ERR_BAD_DESCRIPTOR;
    if (!f->node || f->node->read_stream || f->directory)
        return CIEL_ERR_UNSUPPORTED;
    uint64_t base = origin == 2 ? fs_size(f->node) : origin == 1 ? f->offset : 0;
    int64_t pos;
    if (origin > 2 || __builtin_add_overflow(base, offset, &pos) || pos < 0)
        return CIEL_ERR_INVALID;
    return file_seek(f, pos);
}

int process_file_mkdir(const char *path)
{
    if (!proc_current || path[0] != '/')
        return -1;
    return fs_public_error(fs_mkdir(fs_root(), path, NULL));
}

int process_file_unlink(const char *path)
{
    if (!proc_current || path[0] != '/')
        return -1;
    return fs_public_error(fs_remove(fs_root(), path, false));
}

int process_file_transfer(const char *source, const char *destination,
                          bool copy)
{
    if (!proc_current || !source || source[0] != '/' ||
        !destination || destination[0] != '/')
        return -1;
    fs_node_t *node, *existing;
    fs_result_t r = fs_walk(fs_root(), source, false, &node);
    if (r || node == fs_root())
        return r ? fs_public_error(r) : CIEL_ERR_ACCESS;
    r = fs_walk(fs_root(), destination, false, &existing);
    if (r != FS_ERR_NOENT)
        return r ? fs_public_error(r) : CIEL_ERR_EXISTS;
    fs_result_t result = copy ?
        fs_copy(fs_root(), source, destination, true) :
        fs_move(fs_root(), source, destination);
    if (!result && !copy && proc_current->files)
        for (unsigned i = 0; i < proc_current->fd_limit; i++) {
            file_t *f = proc_current->files[i];
            if (f && f->node == node && f->release == discard_stage)
                f->release = NULL;
        }
    return fs_public_error(result);
}

int process_file_stat(int fd, uint64_t *size)
{
    file_t *file = proc_descriptor(fd);
    if (!file)
        return CIEL_ERR_BAD_DESCRIPTOR;
    *size = 0;
    ciel_file_info_t info;
    if (proc_shm_info(file, &info)) {
        *size = info.size;
        return CIEL_DIRENT_FILE;
    }
    if (net_is_socket(file))
        return CIEL_DIRENT_SOCKET;
    if (file->channel)
        return channel_is_pipe(file) ? CIEL_DIRENT_PIPE : CIEL_DIRENT_CHAR;
    if (!file->node)
        return CIEL_ERR_UNSUPPORTED;
    if (!storage_online(file->node->vnode.mount))
        return CIEL_ERR_DEVICE_REMOVED;
    *size = fs_size(file->node);
    return file->directory ? CIEL_DIRENT_DIR : CIEL_DIRENT_FILE;
}

void process_node_info(fs_node_t *node, ciel_file_info_t *info)
{
    static unsigned next_device, next_ram_inode;
    mount_t *mount = node->vnode.mount;
    if (mount && !mount->device_id)
        mount->device_id = ++next_device;
    if (!mount && !node->vnode.id)
        node->vnode.id = ++next_ram_inode;
    const ciel_user_t *user = process_user();
    /* FAT has no inode, and the first cluster changes on truncate. */
    *info = (ciel_file_info_t){
        .device = mount ? mount->device_id : 0,
        .inode = mount && !mount->fs->link && node->location ? node->location : node->vnode.id,
        .size = fs_size(node), .writable = fs_writable(node),
        .links = node->unlinked ? 0 : node->vnode.multiple_links ? 2 : 1,
        .uid = user->uid, .gid = user->gid
    };
}

int process_fd_info(int fd, ciel_file_info_t *info)
{
    if (proc_shm_info(proc_descriptor(fd), info))
        return CIEL_DIRENT_FILE;
    int kind = process_file_stat(fd, &info->size);
    if (kind >= 0 && proc_descriptor(fd)->node)
        process_node_info(proc_descriptor(fd)->node, info);
    return kind;
}

int process_file_size(int fd, uint64_t *size)
{
    file_t *file = proc_descriptor(fd);
    if (!file || !file->node || file->node->type != FS_FILE)
        return CIEL_ERR_BAD_DESCRIPTOR;
    if (!storage_online(file->node->vnode.mount))
        return CIEL_ERR_DEVICE_REMOVED;
    *size = fs_size(file->node);
    return 0;
}

int process_file_range(regs_t *frame)
{
    file_t *file = proc_descriptor(frame->ebx);
    if (!file)
        return CIEL_ERR_BAD_DESCRIPTOR;
    if (frame->eax == CIEL_SYS_FTRUNCATE && proc_shm_info(file, NULL))
        return proc_shm_resize(file, ((uint64_t)frame->edx << 32) | frame->ecx);
    if (!file->node || file->node->read_stream)
        return CIEL_ERR_UNSUPPORTED;
    if (file->directory)
        return CIEL_ERR_IS_DIRECTORY;
    bool write = frame->eax != CIEL_SYS_PREAD;
    if (write ? !(file->flags & 3) : (file->flags & 3) == CIEL_O_WRONLY)
        return CIEL_ERR_BAD_DESCRIPTOR;
    if (!storage_online(file->node->vnode.mount))
        return CIEL_ERR_DEVICE_REMOVED;
    if (frame->eax == CIEL_SYS_FTRUNCATE) {
        int64_t size = ((uint64_t)frame->edx << 32) | frame->ecx;
        return size < 0 ? CIEL_ERR_INVALID : fs_public_error(fs_truncate(file->node, size));
    }
    if (!process_user_buffer(frame->ecx, sizeof(ciel_file_range_t), false))
        return CIEL_ERR_INVALID;
    ciel_file_range_t range = *(const ciel_file_range_t *)frame->ecx;
    unsigned n = MIN(range.size, 16384u);
    if (range.offset < 0 || (n && !process_user_buffer((uintptr_t)range.buffer, n, !write)))
        return CIEL_ERR_INVALID;
    /* Borrow the open node for this syscall, never its shared cursor. */
    file_t view = {.node = file->node, .flags = file->flags & ~CIEL_O_APPEND,
                   .offset = range.offset};
    int rc = write ? file_write(&view, range.buffer, n) : file_read(&view, range.buffer, n);
    /* pwrite leaves the offset alone, but the descriptor owns this new
     * revision too. Otherwise publishing a staged archive reports BUSY. */
    if (write && rc > 0 && file->revision != view.revision) {
        file->revision = view.revision;
        file->cursor = (fs_cursor_t){0};
    }
    return rc < 0 ? fs_public_error(-rc) : rc;
}

int process_file_sync(int fd)
{
    file_t *file = proc_descriptor(fd);
    if (!file || !file->node || file->node->read_stream)
        return CIEL_ERR_BAD_DESCRIPTOR;
    return fs_public_error(storage_sync(file->node->vnode.mount));
}

int process_file_current(const char *path, int expected)
{
    file_t *file = proc_descriptor(expected);
    if (expected != -1 && (!file || !file->node || file->directory))
        return CIEL_ERR_BAD_DESCRIPTOR;
    fs_node_t *node;
    fs_result_t r = fs_walk(fs_root(), path, true, &node);
    if (r == FS_ERR_NOENT)
        return expected == -1;
    return r ? fs_public_error(r) : file_matches(file, node);
}

int process_replace(const char *path, int expected, const void *data, unsigned size)
{
    file_t *file = proc_descriptor(expected);
    if (expected != -1 && (!file || !file->node || file->directory))
        return CIEL_ERR_BAD_DESCRIPTOR;
    return fs_public_error(fs_replace(path, file, data, size));
}

int process_publish(const char *path, int expected, int staged)
{
    file_t *file = proc_descriptor(expected), *stage = proc_descriptor(staged);
    if (!stage || stage->release != discard_stage || stage == file ||
        (expected != -1 && (!file || !file->node || file->directory)))
        return CIEL_ERR_BAD_DESCRIPTOR;
    if (stage->refs != 1 || stage->node->refs != 1 || stage->node->unlinked ||
        stage->node->revision != stage->revision)
        return CIEL_ERR_BUSY;
    fs_result_t result = fs_publish(path, file, stage->node);
    if (result)
        return fs_public_error(result);
    /* A rename retained the staged node. After a swap it now owns the
     * previous contents, so the normal close path must discard it. */
    if (!file)
        stage->release = NULL;
    process_file_close(staged);
    return 0;
}

int process_file_close(int fd)
{
    file_t *file = proc_descriptor(fd);
    if (!file)
        return CIEL_ERR_BAD_DESCRIPTOR;
    proc_current->files[fd] = NULL;
    if (file->node)
        proc_unlock_files(proc_current, file->node);
    if (proc_current->threads)
        proc_thread_wake(proc_current, THREAD_CHANNEL, file->channel ?
                         (uintptr_t)file->channel : (uintptr_t)file);
    file_close(file);
    return 0;
}

bool proc_inherit(process_t *p, process_t *parent, const ciel_spawn_io_t *io, bool separate)
{
    p->user = parent ? parent->user : account_current();
    if (!parent || separate) {
        char vars[256];
        const ciel_user_t *u = p->user;
        int length = ksnprintf(vars, sizeof(vars),
            "USER=%s%cHOME=%s%cDISPLAY_NAME=%s%cUID=%u%cGID=%u%cGROUP=%s",
            u->username, 0, known_path(CIEL_PATH_HOME), 0, u->display_name, 0,
            u->uid, 0, u->gid, 0, u->gid == CIEL_GROUP_ADMINS ? "admins" : "users");
        if (length < 0 || (unsigned)length >= sizeof(vars) ||
            !(p->environment = kmalloc(length + 1)))
            return false;
        p->env_size = length + 1;
        memcpy(p->environment, vars, p->env_size);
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
