#pragma once
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif
enum {
    CIEL_INI_OK = 0,
    CIEL_INI_ERR_SYNTAX = -1,
    CIEL_INI_ERR_OVERFLOW = -2,
    CIEL_INI_ERR_IO = -3,
    CIEL_INI_ERR_ABORT = -4,
};

enum {
    /* Exact key=value lines with no surrounding whitespace trimming. */
    CIEL_INI_STRICT = 1,
};

/* Borrowed NUL-terminated strings valid only for the callback.
 * Return zero to continue, nonzero to abort parsing. */
typedef struct {
    void *ctx;
    int (*section)(void *ctx, const char *section, unsigned line);
    int (*entry)(void *ctx, const char *section, const char *key,
                 const char *value, unsigned line);
} ciel_ini_handler_t;

typedef int (*ciel_ini_read_fn)(void *ctx, void *dst, unsigned count);
typedef int (*ciel_ini_write_fn)(void *ctx, const void *src, unsigned count);

int ciel_ini_parse(const char *data, size_t length, unsigned flags,
                   ciel_ini_handler_t handler, char *scratch, size_t scratch_cap);
int ciel_ini_read(ciel_ini_read_fn read, void *io_ctx, size_t max_bytes,
                  unsigned flags, ciel_ini_handler_t handler,
                  char *scratch, size_t scratch_cap);
int ciel_ini_read_fd(int fd, size_t max_bytes, unsigned flags,
                     ciel_ini_handler_t handler);

typedef struct {
    ciel_ini_write_fn write;
    void *ctx;
    unsigned used;
    int error;
    char buf[256];
} ciel_ini_writer_t;

void ciel_ini_writer_init(ciel_ini_writer_t *w, ciel_ini_write_fn write, void *ctx);
int ciel_ini_write_section(ciel_ini_writer_t *w, const char *section);
int ciel_ini_write_pair(ciel_ini_writer_t *w, const char *key, const char *value);
int ciel_ini_write_int(ciel_ini_writer_t *w, const char *key, int64_t value);
int ciel_ini_write_bool(ciel_ini_writer_t *w, const char *key, int value);
int ciel_ini_write_comment(ciel_ini_writer_t *w, const char *text);
int ciel_ini_writer_flush(ciel_ini_writer_t *w);
#ifdef __cplusplus
}
#endif
