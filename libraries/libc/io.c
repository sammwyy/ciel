#include <dirent.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>
#include "internal.h"

static int path_call(unsigned call, const char *path, unsigned arg)
{
    size_t n = strnlen(path, CIEL_PATH_MAX);
    if (!n || n == CIEL_PATH_MAX) {
        errno = n ? ENAMETOOLONG : ENOENT;
        return -1;
    }
    return __result(invoke(call, (uintptr_t)path, n, arg));
}

int open(const char *path, int flags, ...)
{
    if (flags & ~(O_ACCMODE | O_CREAT | O_EXCL | O_APPEND | O_TRUNC | O_NONBLOCK))
        return __result(CIEL_ERR_UNSUPPORTED);
    return path_call(CIEL_SYS_OPEN, path, flags);
}

int fcntl(int fd, int command, ...)
{
    if (command == F_GETFL)
        return __result(invoke(CIEL_SYS_FILE_FLAGS, fd, 0, 0));
    if (command != F_SETFL && command != F_GETLK && command != F_SETLK && command != F_SETLKW)
        return __result(CIEL_ERR_UNSUPPORTED);
    va_list args;
    va_start(args, command);
    if (command == F_SETFL) {
        int flags = va_arg(args, int);
        va_end(args);
        return __result(invoke(CIEL_SYS_FILE_FLAGS, fd, 1, flags));
    }
    struct flock *lock = va_arg(args, struct flock *);
    va_end(args);
    if (!lock) {
        errno = EFAULT;
        return -1;
    }
    ciel_file_lock_t request = {.type = lock->l_type, .origin = lock->l_whence,
                                .start = lock->l_start, .length = lock->l_len};
    unsigned op = command == F_GETLK ? CIEL_LOCK_QUERY :
                  command == F_SETLK ? CIEL_LOCK_TRY : CIEL_LOCK_WAIT;
    int rc = __result(invoke(CIEL_SYS_FILE_LOCK, fd, op, (uintptr_t)&request));
    if (!rc && command == F_GETLK)
        *lock = (struct flock){request.type, request.origin, request.start, request.length, request.owner};
    return rc;
}

int creat(const char *path, mode_t mode)
{
    return open(path, O_CREAT | O_TRUNC | O_WRONLY, mode);
}

int getpagesize(void) { return 4096; }

long sysconf(int name)
{
    switch (name) {
    case _SC_PAGESIZE: return getpagesize();
    case _SC_OPEN_MAX: return OPEN_MAX;
    default: errno = EINVAL; return -1;
    }
}

int close(int fd)
{
    return __result(invoke(CIEL_SYS_CLOSE, fd, 0, 0));
}

static int transfer(unsigned call, int fd, uintptr_t buf, size_t n)
{
    int result = invoke(call, fd, n ? buf : (uintptr_t)&call, n);
    if (result == CIEL_ERR_ACCESS)
        result = CIEL_ERR_BAD_DESCRIPTOR;
    return __result(result);
}

ssize_t read(int fd, void *buf, size_t n)
{
    return transfer(CIEL_SYS_READ, fd, (uintptr_t)buf, n);
}

ssize_t write(int fd, const void *buf, size_t n)
{
    return transfer(CIEL_SYS_WRITE, fd, (uintptr_t)buf, n);
}

static ssize_t at(unsigned call, int fd, void *buf, size_t bytes, off_t offset)
{
    ciel_file_range_t range = {offset, buf, bytes};
    int rc = invoke(call, fd, (uintptr_t)&range, 0);
    if (rc == CIEL_ERR_UNSUPPORTED) {
        errno = ESPIPE;
        return -1;
    }
    return __result(rc);
}

ssize_t pread(int fd, void *buf, size_t bytes, off_t offset)
{
    return at(CIEL_SYS_PREAD, fd, buf, bytes, offset);
}

ssize_t pwrite(int fd, const void *buf, size_t bytes, off_t offset)
{
    return at(CIEL_SYS_PWRITE, fd, (void *)buf, bytes, offset);
}

int ftruncate(int fd, off_t size)
{
    return __result(invoke(CIEL_SYS_FTRUNCATE, fd, (unsigned)size, (uint64_t)size >> 32));
}

int fdatasync(int fd) { return fsync(fd); }

off_t lseek(int fd, off_t offset, int origin)
{
    unsigned lo = CIEL_SYS_LSEEK, hi = (uint64_t)offset >> 32;
    __asm__ volatile("int $0x80" : "+a"(lo), "+d"(hi)
                     : "b"(fd), "c"((unsigned)offset), "S"(origin) : "memory");
    off_t result = (off_t)(((uint64_t)hi << 32) | lo);
    if (result == CIEL_ERR_UNSUPPORTED) {
        errno = ESPIPE;
        return -1;
    }
    return result < 0 ? __result((int)result) : result;
}

int fsync(int fd)
{
    return __result(invoke(CIEL_SYS_IOCTL, fd, CIEL_IOCTL_FILE_SYNC, 0));
}

int dup2(int fd, int target)
{
    if (target < 0 || target >= CIEL_FDS)
        return __result(CIEL_ERR_BAD_DESCRIPTOR);
    int r = invoke(CIEL_SYS_DUP, fd, target, 0);
    return r < 0 ? __result(CIEL_ERR_BAD_DESCRIPTOR) : r;
}

int dup(int fd)
{
    return __result(invoke(CIEL_SYS_DUP, fd, -1, 0));
}

int pipe(int pair[2])
{
    return __result(invoke(CIEL_SYS_PAIR, (uintptr_t)pair, CIEL_PAIR_PIPE, 0));
}

int poll(struct pollfd *fds, nfds_t count, int timeout)
{
    if (count > CIEL_WAIT_MAX)
        return __result(CIEL_ERR_INVALID);
    ciel_wait_item_t items[CIEL_WAIT_MAX];
    for (unsigned i = 0; i < count; i++)
        items[i] = (ciel_wait_item_t){CIEL_WAIT_POLL, fds[i].fd,
                                       fds[i].events & (POLLIN | POLLOUT), 0};
    if (!count && timeout < 0) {
        items[0] = (ciel_wait_item_t){CIEL_WAIT_POLL, -1, 0, 0};
        return __result(invoke(CIEL_SYS_WAIT_MANY, (uintptr_t)items, 1, -1));
    }
    int rc = __result(invoke(CIEL_SYS_WAIT_MANY, (uintptr_t)items, count,
                             timeout < 0 ? -1 : timeout));
    if (rc >= 0)
        for (unsigned i = 0; i < count; i++)
            fds[i].revents = items[i].ready;
    return rc;
}

int chdir(const char *path)
{
    return path_call(CIEL_SYS_CHDIR, path, 0);
}

char *getcwd(char *buf, size_t size)
{
    if (!buf || !size || invoke4(CIEL_SYS_LOCATION, CIEL_PATH_CWD,
                                 (uintptr_t)".", (uintptr_t)buf, size)) {
        errno = !buf || !size ? EINVAL : ERANGE;
        return NULL;
    }
    return buf;
}

int mkdir(const char *path, mode_t mode)
{
    (void)mode;
    return path_call(CIEL_SYS_MKDIR, path, 0);
}

int unlink(const char *path)
{
    return path_call(CIEL_SYS_UNLINK, path, 0);
}

int rmdir(const char *path)
{
    return path_call(CIEL_SYS_RMDIR, path, 0);
}

/* Access is governed by the session namespace, not mutable Unix mode bits. */
int fchmod(int fd, mode_t mode)
{
    struct stat st;
    if (fstat(fd, &st))
        return -1;
    return (st.st_mode & 07777) == (mode & 07777) ? 0 : __result(CIEL_ERR_UNSUPPORTED);
}

int fchown(int fd, uid_t uid, gid_t gid)
{
    struct stat st;
    if (fstat(fd, &st))
        return -1;
    return (uid == (uid_t)-1 || st.st_uid == uid) && (gid == (gid_t)-1 || st.st_gid == gid) ?
           0 : __result(CIEL_ERR_UNSUPPORTED);
}

int utimes(const char *path, const struct timeval times[2])
{
    if (times)
        return __result(CIEL_ERR_UNSUPPORTED);
    return path_call(CIEL_SYS_TOUCH_EXISTING, path, 0);
}

int access(const char *path, int mode)
{
    struct stat st;
    if (mode & ~(R_OK | W_OK | X_OK))
        return __result(CIEL_ERR_INVALID);
    if (stat(path, &st))
        return -1;
    if ((mode & ~(st.st_mode >> 6)) != 0)
        return __result(CIEL_ERR_ACCESS);
    return 0;
}

int symlink(const char *target, const char *path)
{
    return __result(invoke4(CIEL_SYS_FS_ACTION, CIEL_FS_SYMLINK, (uintptr_t)path,
                            (uintptr_t)target, 0));
}

ssize_t readlink(const char *path, char *buf, size_t size)
{
    if (!size)
        return __result(CIEL_ERR_INVALID);
    char text[CIEL_PATH_MAX];
    int n = __result(invoke4(CIEL_SYS_FS_ACTION, CIEL_FS_READLINK,
                             (uintptr_t)path, (uintptr_t)text, sizeof(text)));
    if (n < 0)
        return -1;
    if (size > (size_t)n)
        size = n;
    memcpy(buf, text, size);
    return size;
}

static int metadata(struct stat *out, unsigned kind, uint64_t size)
{
    if (size > INT64_MAX) {
        errno = EOVERFLOW;
        return -1;
    }
    out->st_size = size;
    out->st_mode = kind == CIEL_DIRENT_DIR ? S_IFDIR :
                   kind == CIEL_DIRENT_SYMLINK ? S_IFLNK :
                   kind == CIEL_DIRENT_PIPE ? S_IFIFO :
                   kind == CIEL_DIRENT_SOCKET ? S_IFSOCK :
                   kind == CIEL_DIRENT_CHAR ? S_IFCHR : S_IFREG;
    return 0;
}

/* Keep the original 12-byte stat ABI for already linked applications. */
int legacy_fstat(int fd, struct stat *out) __asm__("fstat");
int legacy_stat(const char *path, struct stat *out) __asm__("stat");
int legacy_fstat(int fd, struct stat *out)
{
    uint64_t size;
    int kind = __result(invoke(CIEL_SYS_FSTAT, fd, (uintptr_t)&size, 0));
    return kind < 0 ? -1 : metadata(out, kind, size);
}

int legacy_stat(const char *path, struct stat *out)
{
    ciel_dirent_t e;
    if (path_call(CIEL_SYS_STAT, path, (uintptr_t)&e) < 0)
        return -1;
    return metadata(out, e.type, e.size);
}

static int details(int kind, const ciel_file_info_t *info, struct stat *out)
{
    if (kind < 0 || metadata(out, kind, info->size))
        return -1;
    out->st_mode |= 0400 | (info->writable ? 0200 : 0) | (kind == CIEL_DIRENT_DIR ? 0100 : 0);
    out->st_dev = info->device;
    out->st_ino = info->inode;
    out->st_uid = info->uid;
    out->st_gid = info->gid;
    out->st_nlink = info->links;
    out->st_blksize = 4096;
    return 0;
}

int stat(const char *path, struct stat *out)
{
    ciel_file_info_t info;
    return details(path_call(CIEL_SYS_FILE_INFO, path, (uintptr_t)&info), &info, out);
}

int lstat(const char *path, struct stat *out)
{
    ciel_file_info_t info;
    return details(path_call(CIEL_SYS_LINK_INFO, path, (uintptr_t)&info), &info, out);
}

int fstat(int fd, struct stat *out)
{
    ciel_file_info_t info;
    return details(__result(invoke(CIEL_SYS_FD_INFO, fd, (uintptr_t)&info, 0)), &info, out);
}

struct __directory {
    int fd;
    struct dirent entry;
};

DIR *opendir(const char *path)
{
    DIR *d = malloc(sizeof(*d));
    if (!d)
        return NULL;
    d->fd = path_call(CIEL_SYS_OPENDIR, path, 0);
    if (d->fd >= 0)
        return d;
    free(d);
    return NULL;
}

struct dirent *readdir(DIR *d)
{
    ciel_dirent_t e;
    if (__result(invoke(CIEL_SYS_READDIR, d->fd, (uintptr_t)&e, 0)) <= 0)
        return NULL;
    d->entry.d_type = e.type == CIEL_DIRENT_DIR ? DT_DIR :
                      e.type == CIEL_DIRENT_SYMLINK ? DT_LNK : DT_REG;
    memcpy(d->entry.d_name, e.name, sizeof(e.name));
    return &d->entry;
}

int closedir(DIR *d)
{
    int result = close(d->fd);
    free(d);
    return result;
}

int dirfd(DIR *d)
{
    return d->fd;
}
