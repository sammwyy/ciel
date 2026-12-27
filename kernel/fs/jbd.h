#ifndef CIEL_JBD_H
#define CIEL_JBD_H

#include <ciel/fs/storage.h>

typedef struct journal journal_t;
fs_result_t jbd_open(mount_t *m, journal_t **out, uint32_t blocks, uint32_t first,
                     uint32_t length, bool recovery);
void jbd_close(journal_t *j);
bool jbd_read(journal_t *j, uint64_t pos, void *data, unsigned len);
fs_result_t jbd_stage(journal_t *j, uint64_t pos, const void *data, unsigned len);
fs_result_t jbd_finish(journal_t *j, fs_result_t status);
fs_result_t jbd_checkpoint(journal_t *j);

#endif
