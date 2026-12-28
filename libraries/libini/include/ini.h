#pragma once
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif
enum {
    INI_OK = 0,
    INI_ERR_SYNTAX = -1,
    INI_ERR_OVERFLOW = -2,
    INI_ERR_IO = -3,
    INI_ERR_ABORT = -4,
};

enum {
    /* Exact key=value lines with no surrounding whitespace trimming. */
    INI_STRICT = 1,
};

/* Borrowed NUL-terminated strings valid only for the callback.
 * Return zero to continue, nonzero to abort parsing. */
typedef struct {
    void *ctx;
    int (*section)(void *ctx, const char *section, unsigned line);
    int (*entry)(void *ctx, const char *section, const char *key,
                 const char *value, unsigned line);
} ini_handler_t;

typedef int (*ini_read_fn)(void *ctx, void *dst, unsigned count);
typedef int (*ini_write_fn)(void *ctx, const void *src, unsigned count);

int ini_parse(const char *data, size_t length, unsigned flags,
                   ini_handler_t handler, char *scratch, size_t scratch_cap);
int ini_read(ini_read_fn read, void *io_ctx, size_t max_bytes,
                  unsigned flags, ini_handler_t handler,
                  char *scratch, size_t scratch_cap);
int ini_read_fd(int fd, size_t max_bytes, unsigned flags,
                     ini_handler_t handler);

typedef struct {
    ini_write_fn write;
    void *ctx;
    unsigned used;
    int error;
    char buf[256];
} ini_writer_t;

void ini_writer_init(ini_writer_t *w, ini_write_fn write, void *ctx);
int ini_write_section(ini_writer_t *w, const char *section);
int ini_write_pair(ini_writer_t *w, const char *key, const char *value);
int ini_write_int(ini_writer_t *w, const char *key, int64_t value);
int ini_write_bool(ini_writer_t *w, const char *key, int value);
int ini_write_comment(ini_writer_t *w, const char *text);
int ini_writer_flush(ini_writer_t *w);
#ifdef __cplusplus
}
#endif
