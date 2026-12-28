#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "internal.h"

struct __stream {
    int fd, pushed;
    unsigned char eof, error, owned, readable, writable;
};

static FILE streams[] = {
    {.fd = 0, .pushed = EOF, .readable = 1},
    {.fd = 1, .pushed = EOF, .writable = 1},
    {.fd = 2, .pushed = EOF, .writable = 1},
};
FILE *stdin = streams, *stdout = streams + 1, *stderr = streams + 2;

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
    FILE *f = malloc(sizeof(*f));
    if (f)
        *f = (FILE){.fd = fd, .pushed = EOF, .owned = 1,
                    .readable = (flags & O_ACCMODE) != O_WRONLY,
                    .writable = (flags & O_ACCMODE) != O_RDONLY};
    return f;
}

FILE *fdopen(int fd, const char *mode)
{
    int flags = parse(mode);
    if (flags < 0 || (flags & O_APPEND)) {
        errno = flags < 0 ? EINVAL : ENOTSUP;
        return NULL;
    }
    if (dup2(fd, fd) < 0)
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
    if (!path || flags < 0) {
        fclose(f);
        errno = path ? EINVAL : ENOTSUP;
        return NULL;
    }
    int fd = open(path, flags, 0666);
    if (fd < 0 || (f->fd >= 0 && dup2(fd, f->fd) < 0)) {
        int error = errno;
        if (fd >= 0)
            close(fd);
        fclose(f);
        errno = error;
        return NULL;
    }
    if (f->fd >= 0 && f->fd != fd)
        close(fd);
    *f = (FILE){.fd = f->fd < 0 ? fd : f->fd, .owned = f->owned, .pushed = EOF,
                .readable = (flags & O_ACCMODE) != O_WRONLY,
                .writable = (flags & O_ACCMODE) != O_RDONLY};
    return f;
}

int setvbuf(FILE *f, char *buf, int mode, size_t size)
{
    (void)f;
    (void)buf;
    (void)size;
    return mode == _IONBF ? 0 : __result(CIEL_ERR_UNSUPPORTED);
}

int fclose(FILE *f)
{
    int rc = close(f->fd);
    if (f->owned)
        free(f);
    else
        f->fd = -1;
    return rc;
}

int fileno(FILE *f) { return f->fd; }
int feof(FILE *f) { return f->eof; }
int ferror(FILE *f) { return f->error; }
void clearerr(FILE *f) { f->eof = f->error = 0; }

/* No pending output or read-ahead. The only buffered byte is ungetc. */
int fflush(FILE *f)
{
    if (f && f->pushed != EOF)
        return fseeko(f, 0, SEEK_CUR);
    return 0;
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
    unsigned char *data = buf;
    if (!writing && f->pushed != EOF) {
        data[done++] = f->pushed;
        f->pushed = EOF;
    }
    while (done < n) {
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
    return transfer(f, data, size, count, 0);
}

size_t fwrite(const void *data, size_t size, size_t count, FILE *f)
{
    return transfer(f, (void *)data, size, count, 1);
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
    if (c == EOF || !f->readable || f->pushed != EOF)
        return EOF;
    f->eof = 0;
    return f->pushed = (unsigned char)c;
}

char *fgets(char *buf, int size, FILE *f)
{
    if (size < 1)
        return NULL;
    int i = 0;
    while (i < size - 1) {
        int c = fgetc(f);
        if (c == EOF) {
            if (!i || ferror(f))
                return NULL;
            break;
        }
        buf[i++] = c;
        if (c == '\n')
            break;
    }
    buf[i] = 0;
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
    return fputs(s, stdout) == EOF ? EOF : putchar('\n');
}

void perror(const char *prefix)
{
    int saved = errno;
    if (prefix && *prefix) {
        fputs(prefix, stderr);
        fputs(": ", stderr);
    }
    fputs(strerror(saved), stderr);
    fputc('\n', stderr);
    errno = saved;
}

int fseeko(FILE *f, off_t offset, int origin)
{
    if (origin == SEEK_CUR && f->pushed != EOF && __builtin_sub_overflow(offset, 1, &offset)) {
        errno = EOVERFLOW;
        return -1;
    }
    if (lseek(f->fd, offset, origin) < 0)
        return -1;
    f->pushed = EOF;
    f->eof = 0;
    return 0;
}

off_t ftello(FILE *f)
{
    off_t pos = lseek(f->fd, 0, SEEK_CUR);
    return pos > 0 && f->pushed != EOF ? pos - 1 : pos;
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
