#include <ciel/api.h>
#include <deflate.h>
#include <fcntl.h>
#include <string.h>
#include <tar.h>
#include <unistd.h>
#include <zip.h>

enum { SIZE = 257 * 256 };
typedef struct { unsigned entries, bytes; } result_t;

static int entry(void *ctx, const char *path, uint32_t size, int dir)
{
    result_t *r = ctx;
    switch (r->entries++) {
    case 0: return !dir || size || strcmp(path, "dir");
    case 1: return dir || size != 3 || strcmp(path, "dir/tiny");
    case 2: return dir || size != SIZE || strcmp(path, "data") || r->bytes != 3;
    default: return 1;
    }
}

static int data(void *ctx, const void *block, unsigned n)
{
    result_t *r = ctx;
    const unsigned char *p = block;
    while (n--) {
        unsigned i = r->bytes++;
        if (*p++ != (i < 3 ? 'a' + i : (i - 3) % 256))
            return 1;
    }
    return 0;
}

typedef struct { unsigned idx, pos; } gen_t;

static int gen_next(void *ctx, char *path, unsigned cap, uint32_t *size, int *dir)
{
    gen_t *g = ctx;
    (void)cap;
    g->pos = 0;
    switch (g->idx++) {
    case 0: strcpy(path, "dir"); *size = 0; *dir = 1; return 1;
    case 1: strcpy(path, "dir/tiny"); *size = 3; *dir = 0; return 1;
    case 2: strcpy(path, "data"); *size = SIZE; *dir = 0; return 1;
    default: return 0;
    }
}

static int gen_read(void *ctx, void *dst, unsigned bytes)
{
    gen_t *g = ctx;
    unsigned total = g->idx == 2 ? 3 : SIZE;
    unsigned left = total - g->pos;
    if (bytes > left)
        bytes = left;
    unsigned char *p = dst;
    for (unsigned i = 0; i < bytes; i++) {
        unsigned off = g->pos++;
        p[i] = (unsigned char)(g->idx == 2 ? 'a' + off : off % 256);
    }
    return (int)bytes;
}

static int check_drop(void)
{
    char path[CIEL_PATH_MAX], tiny[4];
    ciel_dirent_t file;
    for (int i = 0; i < 2; i++) {
        int base = i ? CIEL_PATH_DESKTOP : CIEL_PATH_DOCUMENTS;
        if (ciel_path(base, "data", path, sizeof(path)) || ciel_stat(path, &file) != 1 ||
            file.size != SIZE || ciel_path(base, "dir/tiny", path, sizeof(path)))
            return 41 + i;
        int fd = open(path, O_RDONLY);
        if (fd < 0 || read(fd, tiny, sizeof(tiny)) != 3 || memcmp(tiny, "abc", 3) || close(fd))
            return 43 + i;
    }
    if (ciel_path(CIEL_PATH_DESKTOP, "dir - Copy", path, sizeof(path)) ||
        ciel_stat(path, &file) != CIEL_ERR_NOT_FOUND ||
        ciel_path(CIEL_PATH_DOCUMENTS, "dir/data", path, sizeof(path)) ||
        ciel_stat(path, &file) != 1 || file.size != SIZE ||
        ciel_path(CIEL_PATH_DOCUMENTS, "archive.zip", path, sizeof(path)))
        return 45;
    int fd = open(path, O_RDONLY);
    result_t result = {0};
    archive_sink_t sink = {&result, entry, data};
    return fd < 0 || zip_read(fd, 3, SIZE + 3, sink, NULL) || close(fd) ||
           result.entries != 3 || result.bytes != SIZE + 3 ? 46 : 0;
}

int main(int argc, char **argv)
{
    if (argc > 1 && !strcmp(argv[1], "drop"))
        return check_drop();
    if (deflate_crc32(0, "123456789", 9) != 0xcbf43926u)
        return 1;
    for (int i = 0; i < 2; i++) {
        int fd = open(i ? "/tests/lib/pack.tgz" : "/tests/lib/pack.zip", O_RDONLY);
        int (*visit)(int, unsigned, uint32_t, archive_sink_t) = i ? ciel_tar_read : ciel_zip_read;
        result_t result = {0};
        archive_sink_t sink = {&result, entry, data};
        if (fd < 0 || lseek(fd, 7, SEEK_SET) != 7 || visit(fd, 3, SIZE + 3, sink) ||
            result.entries != 3 || result.bytes != SIZE + 3 || lseek(fd, 0, SEEK_CUR) != 7)
            return 2 + i;
        result = (result_t){0};
        if (!visit(fd, 3, SIZE + 2, sink) || result.bytes > 3 || close(fd))
            return 4 + i;
    }
    const int methods[] = {ZIP_STORE, ZIP_DEFLATE, ZIP_BZIP2, ZIP_LZMA, ZIP_ZSTD};
    int aes = argc > 1 && !strcmp(argv[1], "aes");
    for (int i = 0; i < (aes ? 15 : 10); i++) {
        int is_tar = i < 5;
        const char *path = "/tmp/rw-archive";
        int fd = ciel_open_flags("/tmp/rw-archive.tmp", CIEL_O_RDWR | CIEL_O_STAGED);
        if (fd < 0)
            return 6;
        zip_options_t opt = {methods[i % 5], i >= 10 ? "probe" : NULL};
        gen_t g = {0};
        archive_source_t src = {&g, gen_next, gen_read};
        int rc = is_tar ? tar_write(fd, i, src) : zip_write(fd, &opt, src);
        if (rc || lseek(fd, 0, SEEK_CUR) != 0 || ciel_publish_file(path, -1, fd))
            return 10 + i;
        fd = open(path, O_RDONLY);
        result_t result = {0};
        archive_sink_t sink = {&result, entry, data};
        int rd = is_tar ? tar_read(fd, 3, SIZE + 3, sink) :
                          zip_read(fd, 3, SIZE + 3, sink, &opt);
        close(fd);
        unlink(path);
        if (rd || result.entries != 3 || result.bytes != SIZE + 3)
            return 30 + i;
    }
    return 0;
}
