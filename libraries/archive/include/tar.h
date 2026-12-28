#pragma once
#include <archive.h>

#ifdef __cplusplus
extern "C" {
#endif
/* Accept plain ustar or one gzip member, detected from the header. */
int ciel_tar_read(int fd, unsigned max_entries, uint32_t max_payload, ciel_archive_sink_t sink);
int ciel_tar_write(int fd, int gzip, ciel_archive_source_t source);
#ifdef __cplusplus
}
#endif
