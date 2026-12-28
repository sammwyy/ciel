#pragma once
#include <archive.h>

#ifdef __cplusplus
extern "C" {
#endif
int ciel_zip_read(int fd, unsigned max_entries, uint32_t max_payload, ciel_archive_sink_t sink);
int ciel_zip_write(int fd, int compress, ciel_archive_source_t source);
#ifdef __cplusplus
}
#endif
