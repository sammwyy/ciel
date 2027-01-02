#include <fcntl.h>
#include <limits.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "internal.h"

struct __stream {
    pthread_mutex_t mutex;
    uintptr_t owner;
    unsigned depth, refs;
    int fd, pushed;
    unsigned char eof, error, owned, readable, writable;
    unsigned char mode, allocated, append;
    unsigned char *buffer;
    size_t capacity, pos, end, output;
};

static FILE streams[] = {
    {.fd = 0, .pushed = EOF, .readable = 1},
    {.fd = 1, .pushed = EOF, .writable = 1},
    {.fd = 2, .pushed = EOF, .writable = 1},
};
#undef stdin
#undef stdout
#undef stderr
FILE *stdin = streams, *stdout = streams + 1, *stderr = streams + 2;
FILE *__ciel_stdin(void)  { return stdin; }
FILE *__ciel_stdout(void) { return stdout; }
FILE *__ciel_stderr(void) { return stderr; }
static FILE *registry[FOPEN_MAX] = {streams, streams + 1, streams + 2};
static pthread_mutex_t registry_lock;

static int acquire(FILE *f, int try)
{
    uintptr_t self = (uintptr_t)__tcb();
    if (__atomic_load_n(&f->owner, __ATOMIC_RELAXED) != self) {
        if (try) {
            if (pthread_mutex_trylock(&f->mutex))
                return -1;
        } else {
            while (pthread_mutex_lock(&f->mutex))
                invoke(CIEL_SYS_YIELD, 0, 0, 0);
        }
        __atomic_store_n(&f->owner, self, __ATOMIC_RELAXED);
    }
    f->depth++;
    return 0;
}

void flockfile(FILE *f) { acquire(f, 0); }
int ftrylockfile(FILE *f) { return acquire(f, 1); }

void funlockfile(FILE *f)
{
    if (!--f->depth) {
        __atomic_store_n(&f->owner, 0, __ATOMIC_RELAXED);
        pthread_mutex_unlock(&f->mutex);
    }
}

static void release(FILE *f)
{
    if (f->owned && !__atomic_sub_fetch(&f->refs, 1, __ATOMIC_ACQ_REL))
        free(f);
}

static int drain(FILE *f)
{
    size_t sent = 0;
    while (sent < f->output) {
        ssize_t n = write(f->fd, f->buffer + sent, f->output - sent);
        if (n <= 0) {
            if (!n)
                errno = EIO;
            f->error = 1;
            f->output -= sent;
            memmove(f->buffer, f->buffer + sent, f->output);
            return EOF;
        }
        sent += n;
    }
    f->output = 0;
    return 0;
}

static off_t unread(FILE *f)
{
    return (off_t)(f->end - f->pos) + (f->pushed != EOF);
}

static int synchronize(FILE *f)
{
    off_t back = unread(f);
    if (back && lseek(f->fd, -back, SEEK_CUR) < 0)
        return EOF;
    f->pushed = EOF;
    f->pos = f->end = 0;
    return drain(f);
}

static int parse(const char *mode)
{
    int flags;
    switch (*mode++) {
    case 'r': flags = O_RDONLY; break;
    case 'w': flags = O_WRONLY | O_CREAT | O_TRUNC; break;
    case 'a': flags = O_WRONLY | O_CREAT | O_APPEND; break;
    default: return -1;
    }
    for (; *mode; mode++) {
        if (*mode == '+')
            flags = (flags & ~O_ACCMODE) | O_RDWR;
        else if (*mode == 'x' && (flags & O_TRUNC))
            flags |= O_EXCL;
        else if (*mode != 'b')
            return -1;
    }
    return flags;
}

static FILE *stream_for(int fd, int flags)
{
    FILE *f = calloc(1, sizeof(*f));
    if (!f)
        return NULL;
    *f = (FILE){.fd = fd, .pushed = EOF, .owned = 1, .refs = 1,
                .readable = (flags & O_ACCMODE) != O_WRONLY, .append = !!(flags & O_APPEND),
                .writable = (flags & O_ACCMODE) != O_RDONLY, .mode = _IOFBF, .capacity = BUFSIZ};
    pthread_mutex_lock(&registry_lock);
    unsigned i = 3;
    while (i < FOPEN_MAX && registry[i])
        i++;
    if (i < FOPEN_MAX)
        registry[i] = f;
    pthread_mutex_unlock(&registry_lock);
    if (i == FOPEN_MAX) {
        free(f);
        errno = EMFILE;
        return NULL;
    }
    return f;
}

FILE *fdopen(int fd, const char *mode)
{
    int flags = parse(mode);
    if (flags < 0) {
        errno = EINVAL;
        return NULL;
    }
    int actual = fcntl(fd, F_GETFL);
    if (actual < 0)
        return NULL;
    if (((actual & O_ACCMODE) == O_RDONLY && (flags & O_ACCMODE) != O_RDONLY) ||
        ((actual & O_ACCMODE) == O_WRONLY && (flags & O_ACCMODE) != O_WRONLY)) {
        errno = EINVAL;
        return NULL;
    }
    if ((flags & O_APPEND) && !(actual & O_APPEND) && fcntl(fd, F_SETFL, actual | O_APPEND))
        return NULL;
    return stream_for(fd, flags);
}

FILE *fopen(const char *path, const char *mode)
{
    int flags = parse(mode);
    if (flags < 0) {
        errno = EINVAL;
        return NULL;
    }
    int fd = open(path, flags, 0666);
    if (fd < 0)
        return NULL;
    FILE *f = stream_for(fd, flags);
    if (!f)
        close(fd);
    return f;
}

FILE *freopen(const char *path, const char *mode, FILE *f)
{
    int flags = parse(mode);
    flockfile(f);
    drain(f);
    if (!path || flags < 0) {
        funlockfile(f);
        fclose(f);
        errno = path ? EINVAL : ENOTSUP;
        return NULL;
    }
    int fd = open(path, flags, 0666);
    if (fd < 0 || (f->fd >= 0 && dup2(fd, f->fd) < 0)) {
        int error = errno;
        if (fd >= 0)
            close(fd);
        funlockfile(f);
        fclose(f);
        errno = error;
        return NULL;
    }
    if (f->fd >= 0 && f->fd != fd)
        close(fd);
    f->fd = f->fd < 0 ? fd : f->fd;
    f->pushed = EOF;
    f->pos = f->end = f->output = f->eof = f->error = 0;
    f->append = !!(flags & O_APPEND);
    f->readable = (flags & O_ACCMODE) != O_WRONLY;
    f->writable = (flags & O_ACCMODE) != O_RDONLY;
    funlockfile(f);
    return f;
}

int setvbuf(FILE *f, char *buf, int mode, size_t size)
{
    if ((unsigned)mode > _IOFBF || (mode && !size))
        return __result(CIEL_ERR_INVALID);
    flockfile(f);
    int rc = synchronize(f);
    if (!rc) {
        if (f->allocated)
            free(f->buffer);
        f->mode = mode;
        f->buffer = mode ? (unsigned char *)buf : NULL;
        f->capacity = mode ? size : 0;
        f->allocated = 0;
    }
    funlockfile(f);
    return rc;
}

void setbuf(FILE *f, char *buf) { setvbuf(f, buf, buf ? _IOFBF : _IONBF, BUFSIZ); }

int fclose(FILE *f)
{
    flockfile(f);
    if (f->owned) {
        pthread_mutex_lock(&registry_lock);
        for (unsigned i = 3; i < FOPEN_MAX; i++)
            if (registry[i] == f)
                registry[i] = NULL;
        pthread_mutex_unlock(&registry_lock);
    }
    int rc = drain(f);
    if (close(f->fd))
        rc = EOF;
    f->fd = -1;
    if (f->allocated)
        free(f->buffer);
    f->buffer = NULL;
    f->allocated = f->mode = f->output = f->pos = f->end = 0;
    funlockfile(f);
    release(f);
    return rc;
}

int fileno(FILE *f) { flockfile(f); int fd = f->fd; funlockfile(f); return fd; }
int feof(FILE *f) { flockfile(f); int eof = f->eof; funlockfile(f); return eof; }
int ferror(FILE *f) { flockfile(f); int error = f->error; funlockfile(f); return error; }
void clearerr(FILE *f) { flockfile(f); f->eof = f->error = 0; funlockfile(f); }

int fflush(FILE *f)
{
    if (f) {
        flockfile(f);
        int rc = synchronize(f);
        funlockfile(f);
        return rc;
    }
    int rc = 0;
    for (unsigned i = 0; i < FOPEN_MAX; i++) {
        /* Pin one stream, but never hold the registry across blocking I/O. */
        pthread_mutex_lock(&registry_lock);
        f = registry[i];
        if (f && f->owned)
            __atomic_add_fetch(&f->refs, 1, __ATOMIC_RELAXED);
        pthread_mutex_unlock(&registry_lock);
        if (f) {
            flockfile(f);
            if (drain(f))
                rc = EOF;
            funlockfile(f);
            release(f);
        }
    }
    return rc;
}

__attribute__((destructor(101))) static void finish_stdio(void)
{
    fflush(NULL);
}

static size_t transfer(FILE *f, void *buf, size_t size, size_t count, int writing)
{
    size_t n, done = 0;
    if (!size || !count)
        return 0;
    if (__builtin_mul_overflow(size, count, &n)) {
        f->error = 1;
        errno = EOVERFLOW;
        return 0;
    }
    if (writing ? !f->writable : !f->readable) {
        f->error = 1;
        errno = EBADF;
        return 0;
    }
    if (!writing && f->eof)
        return 0;
    if ((writing && unread(f) && synchronize(f)) || (!writing && drain(f))) {
        f->error = 1;
        return 0;
    }
    if (f->mode && !f->buffer) {
        f->buffer = malloc(f->capacity);
        if (f->buffer)
            f->allocated = 1;
        else
            f->mode = _IONBF;
    }
    unsigned char *data = buf;
    if (!writing && f->pushed != EOF) {
        data[done++] = f->pushed;
        f->pushed = EOF;
    }
    while (done < n) {
        if (writing && f->mode) {
            size_t take = f->capacity - f->output;
            if (take > n - done)
                take = n - done;
            unsigned char *newline = f->mode == _IOLBF ? memchr(data + done, '\n', take) : NULL;
            if (newline)
                take = newline - (data + done) + 1;
            memcpy(f->buffer + f->output, data + done, take);
            f->output += take;
            int flush = f->output == f->capacity || newline;
            if (flush && drain(f))
                break;
            done += take;
            continue;
        }
        if (!writing && f->mode) {
            if (f->pos == f->end) {
                ssize_t got = read(f->fd, f->buffer, f->capacity);
                if (got <= 0) {
                    if (!got) f->eof = 1;
                    else f->error = 1;
                    break;
                }
                f->pos = 0;
                f->end = got;
            }
            size_t take = f->end - f->pos;
            if (take > n - done)
                take = n - done;
            memcpy(data + done, f->buffer + f->pos, take);
            f->pos += take;
            done += take;
            continue;
        }
        ssize_t r = writing ? write(f->fd, data + done, n - done) :
                              read(f->fd, data + done, n - done);
        if (r <= 0) {
            if (!r && !writing)
                f->eof = 1;
            else {
                f->error = 1;
                if (!r)
                    errno = EIO;
            }
            break;
        }
        done += r;
    }
    return done / size;
}

size_t fread(void *data, size_t size, size_t count, FILE *f)
{
    flockfile(f);
    size_t n = transfer(f, data, size, count, 0);
    funlockfile(f);
    return n;
}

size_t fwrite(const void *data, size_t size, size_t count, FILE *f)
{
    flockfile(f);
    size_t n = transfer(f, (void *)data, size, count, 1);
    funlockfile(f);
    return n;
}

int getc_unlocked(FILE *f)
{
    unsigned char c;
    return transfer(f, &c, 1, 1, 0) ? c : EOF;
}

int putc_unlocked(int c, FILE *f)
{
    unsigned char byte = c;
    return transfer(f, &byte, 1, 1, 1) ? byte : EOF;
}

int fgetc(FILE *f)
{
    unsigned char c;
    return fread(&c, 1, 1, f) ? c : EOF;
}

int getc(FILE *f) { return fgetc(f); }
int getchar(void) { return fgetc(stdin); }

int ungetc(int c, FILE *f)
{
    flockfile(f);
    int rc = EOF;
    if (c != EOF && f->readable && f->pushed == EOF && !drain(f)) {
        f->eof = 0;
        rc = f->pushed = (unsigned char)c;
    }
    funlockfile(f);
    return rc;
}

ssize_t getdelim(char **line, size_t *capacity, int delimiter, FILE *f)
{
    if (!line || !capacity) {
        errno = EINVAL;
        return -1;
    }
    flockfile(f);
    size_t used = 0;
    for (;;) {
        if (!*line || used + 1 >= *capacity) {
            if (used >= SSIZE_MAX) {
                errno = EOVERFLOW;
                f->error = 1;
                break;
            }
            size_t n = used < 64 ? 128 : used * 2;
            char *p = realloc(*line, n);
            if (!p) {
                f->error = 1;
                break;
            }
            *capacity = n;
            *line = p;
        }
        int c = getc_unlocked(f);
        if (c == EOF)
            break;
        (*line)[used++] = c;
        if (c == (unsigned char)delimiter)
            break;
    }
    if (used)
        (*line)[used] = 0;
    ssize_t result = used && !f->error ? (ssize_t)used : -1;
    funlockfile(f);
    return result;
}

ssize_t getline(char **line, size_t *capacity, FILE *f)
{
    return getdelim(line, capacity, '\n', f);
}

char *fgets(char *buf, int size, FILE *f)
{
    if (size < 1)
        return NULL;
    flockfile(f);
    int i = 0;
    while (i < size - 1) {
        int c = getc_unlocked(f);
        if (c == EOF) {
            if (!i || f->error) {
                funlockfile(f);
                return NULL;
            }
            break;
        }
        buf[i++] = c;
        if (c == '\n')
            break;
    }
    buf[i] = 0;
    funlockfile(f);
    return buf;
}

int fputc(int c, FILE *f)
{
    unsigned char byte = c;
    return fwrite(&byte, 1, 1, f) ? byte : EOF;
}

int putc(int c, FILE *f) { return fputc(c, f); }
int putchar(int c) { return fputc(c, stdout); }

int fputs(const char *s, FILE *f)
{
    size_t n = strlen(s);
    return fwrite(s, 1, n, f) == n ? 0 : EOF;
}

int puts(const char *s)
{
    flockfile(stdout);
    int rc = fputs(s, stdout) == EOF ? EOF : putc_unlocked('\n', stdout);
    funlockfile(stdout);
    return rc;
}

void perror(const char *prefix)
{
    int saved = errno;
    flockfile(stderr);
    if (prefix && *prefix) {
        fputs(prefix, stderr);
        fputs(": ", stderr);
    }
    fputs(strerror(saved), stderr);
    fputc('\n', stderr);
    funlockfile(stderr);
    errno = saved;
}

int fseeko(FILE *f, off_t offset, int origin)
{
    flockfile(f);
    int rc = -1;
    if (origin == SEEK_CUR && __builtin_sub_overflow(offset, unread(f), &offset)) {
        errno = EOVERFLOW;
    } else if (!drain(f) && lseek(f->fd, offset, origin) >= 0) {
        f->pushed = EOF;
        f->pos = f->end = f->eof = 0;
        rc = 0;
    }
    funlockfile(f);
    return rc;
}

off_t ftello(FILE *f)
{
    flockfile(f);
    off_t pos = f->append && drain(f) ? -1 : lseek(f->fd, 0, SEEK_CUR);
    if (pos >= 0 && __builtin_add_overflow(pos, (off_t)f->output - unread(f), &pos)) {
        pos = -1;
        errno = EOVERFLOW;
    }
    funlockfile(f);
    return pos;
}

int fseek(FILE *f, long offset, int origin) { return fseeko(f, offset, origin); }
long ftell(FILE *f)
{
    off_t pos = ftello(f);
    if (pos > LONG_MAX) {
        errno = EOVERFLOW;
        return -1;
    }
    return pos;
}

int fgetpos(FILE *f, fpos_t *pos)
{
    *pos = ftello(f);
    return *pos < 0 ? -1 : 0;
}

int fsetpos(FILE *f, const fpos_t *pos) { return fseeko(f, *pos, SEEK_SET); }
void rewind(FILE *f) { fseek(f, 0, SEEK_SET); clearerr(f); }
int remove(const char *path) { return unlink(path); }
int rename(const char *source, const char *dest)
{
    return __result(invoke4(CIEL_SYS_RENAME, (uintptr_t)source, strlen(source),
                            (uintptr_t)dest, strlen(dest)));
}
