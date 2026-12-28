#include "internal.h"
#include <tar.h>

enum { TAR_NEXT, TAR_HEAD, TAR_DATA, TAR_PAD, TAR_TAIL, TAR_DONE };

typedef struct {
    archive_source_t src;
    int fd, state;
    uint32_t offset, left;
    unsigned pos;
    uint8_t header[512];
} tar_writer_t;

static void put_octal(uint8_t *dst, unsigned width, uint32_t value)
{
    dst[width - 1] = 0;
    for (unsigned i = width - 1; i--;) {
        dst[i] = (uint8_t)('0' + (value & 7));
        value >>= 3;
    }
}

static int build_header(tar_writer_t *w, char *path, uint32_t size, int dir)
{
    if (dir && size)
        return -1;
    size_t raw_len = strnlen(path, CIEL_PATH_MAX);
    if (raw_len >= CIEL_PATH_MAX)
        return -1;
    int n = archive_valid_path(path, (unsigned)raw_len, dir);
    if (n < 0)
        return -1;
    memset(w->header, 0, sizeof(w->header));
    if (n <= 100) {
        memcpy(w->header, path, (size_t)n);
    } else {
        int split = -1;
        for (int i = n - 1; i > 0; i--)
            if (path[i] == '/' && i <= 155 && n - i - 1 <= 100) {
                split = i;
                break;
            }
        if (split < 0)
            return -1;
        memcpy(w->header + 345, path, (size_t)split);
        memcpy(w->header, path + split + 1, (size_t)(n - split - 1));
    }
    put_octal(w->header + 100, 8, dir ? 0755 : 0644);
    put_octal(w->header + 108, 8, 0);
    put_octal(w->header + 116, 8, 0);
    put_octal(w->header + 124, 12, size);
    put_octal(w->header + 136, 12, 0);
    memset(w->header + 148, ' ', 8);
    w->header[156] = dir ? '5' : '0';
    memcpy(w->header + 257, "ustar", 6);
    memcpy(w->header + 263, "00", 2);
    put_octal(w->header + 329, 8, 0);
    put_octal(w->header + 337, 8, 0);
    unsigned sum = 0;
    for (unsigned i = 0; i < 512; i++)
        sum += w->header[i];
    put_octal(w->header + 148, 7, sum);
    w->header[155] = ' ';
    return 0;
}

static int tar_pull(void *ctx, void *dst, unsigned count)
{
    tar_writer_t *w = ctx;
    uint8_t *out = dst;
    unsigned total = 0;
    while (total < count && w->state != TAR_DONE) {
        if (w->state == TAR_NEXT) {
            char path[CIEL_PATH_MAX];
            uint32_t size = 0;
            int dir = 0;
            int rc = w->src.next(w->src.ctx, path, sizeof(path), &size, &dir);
            if (rc < 0)
                return -1;
            if (!rc) {
                w->left = 1024;
                w->state = TAR_TAIL;
                continue;
            }
            if (build_header(w, path, size, dir))
                return -1;
            w->pos = 0;
            w->left = size;
            w->state = TAR_HEAD;
        } else if (w->state == TAR_HEAD) {
            unsigned take = 512 - w->pos;
            if (take > count - total)
                take = count - total;
            memcpy(out + total, w->header + w->pos, take);
            w->pos += take;
            total += take;
            if (w->pos == 512)
                w->state = w->left ? TAR_DATA : TAR_NEXT;
        } else if (w->state == TAR_DATA) {
            unsigned take = count - total;
            if (take > w->left)
                take = w->left;
            int got = w->src.read(w->src.ctx, out + total, take);
            if (got <= 0 || (unsigned)got > take)
                return -1;
            w->left -= (uint32_t)got;
            w->pos = (w->pos + (unsigned)got) & 511u;
            total += (unsigned)got;
            if (!w->left) {
                w->left = (512u - w->pos) & 511u;
                w->state = w->left ? TAR_PAD : TAR_NEXT;
            }
        } else {
            unsigned take = count - total;
            if (take > w->left)
                take = w->left;
            memset(out + total, 0, take);
            w->left -= take;
            total += take;
            if (!w->left)
                w->state = w->state == TAR_PAD ? TAR_NEXT : TAR_DONE;
        }
    }
    return (int)total;
}

static int tar_push(void *ctx, const void *src, unsigned n)
{
    tar_writer_t *w = ctx;
    if (archive_write_exact(w->fd, w->offset, src, n))
        return -1;
    w->offset += n;
    return 0;
}

int tar_write(int fd, int compression, archive_source_t source)
{
    struct stat st;
    if (!source.next || !source.read || fstat(fd, &st) || !S_ISREG(st.st_mode))
        return -1;
    tar_writer_t w = {.src = source, .fd = fd, .state = TAR_NEXT};
    if ((unsigned)compression > TAR_COMP_ZSTD)
        return -1;
    return archive_compress((codec_stream_t){&w, tar_pull, tar_push}, compression);
}

int ciel_tar_write(int fd, int gzip, archive_source_t source)
{
    return tar_write(fd, gzip ? TAR_COMP_GZIP : TAR_COMP_NONE, source);
}
