#ifndef CIEL_FS_DISK_H
#define CIEL_FS_DISK_H

#include <ciel/fs/storage.h>
#include <uapi/ciel/disk.h>

int disk_list(ciel_disk_info_t *info);
fs_result_t disk_apply(const ciel_disk_request_t *request);
fs_result_t disk_transfer(block_device_t *d, uint64_t at, unsigned count, void *data, bool write);
void disk_restore_mounts(void);
void disk_end_session(void);
unsigned disk_arrival(block_device_t *disk, bool mount);

#endif
