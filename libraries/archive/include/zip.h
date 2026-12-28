#pragma once
#include <archive.h>

#ifdef __cplusplus
extern "C" {
#endif
enum { ZIP_STORE = 0, ZIP_DEFLATE = 8, ZIP_BZIP2 = 12, ZIP_LZMA = 14, ZIP_ZSTD = 93 };
enum {
    ZIP_ERR_INVALID = -1, ZIP_ERR_PASSWORD = -2, ZIP_ERR_BAD_PASSWORD = -3,
    ZIP_ERR_AUTH = -4, ZIP_ERR_ENTROPY = -5
};
typedef struct {
    int method; /* writer only */
    const char *password; /* NULL for plaintext */
} zip_options_t;

/* A NULL options pointer selects DEFLATE without encryption. Passwords
 * are byte strings. AE-2 authenticates ciphertext, not entry metadata. */
int zip_read(int fd, unsigned max_entries, uint32_t max_payload, archive_sink_t sink,
             const zip_options_t *options);
int zip_write(int fd, const zip_options_t *options, archive_source_t source);

/* Legacy boolean compression API. */
int ciel_zip_read(int fd, unsigned max_entries, uint32_t max_payload, archive_sink_t sink);
int ciel_zip_write(int fd, int compress, archive_source_t source);
#ifdef __cplusplus
}
#endif
