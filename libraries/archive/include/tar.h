#pragma once
#include <archive.h>

#ifdef __cplusplus
extern "C" {
#endif
enum {
    TAR_COMP_NONE = ARCHIVE_NONE, TAR_COMP_GZIP = ARCHIVE_GZIP,
    TAR_COMP_BZIP2 = ARCHIVE_BZIP2, TAR_COMP_XZ = ARCHIVE_XZ, TAR_COMP_ZSTD = ARCHIVE_ZSTD,
    TAR_ERR_NOT_TAR = -2
};
int tar_read(int fd, unsigned max_entries, uint32_t max_payload, archive_sink_t sink);
int tar_read_gzip(int fd, unsigned max_entries, uint32_t max_payload, archive_sink_t sink);
int tar_write(int fd, int compression, archive_source_t source);

/* Legacy boolean compression API. */
int ciel_tar_read(int fd, unsigned max_entries, uint32_t max_payload, archive_sink_t sink);
int ciel_tar_write(int fd, int gzip, archive_source_t source);
#ifdef __cplusplus
}
#endif
