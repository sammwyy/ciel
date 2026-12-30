#ifndef CIEL_FS_DISK_H
#define CIEL_FS_DISK_H

#include <ciel/fs/storage.h>
#include <uapi/ciel/disk.h>

typedef struct disk_operation {
    uint32_t device;
    struct image_copy *image;
} disk_operation_t;

block_device_t *disk_device(uint32_t registration);
fs_result_t disk_lock(disk_operation_t *op, block_device_t *disk);
void disk_finish(disk_operation_t *op);
int disk_list(ciel_disk_info_t *info, const disk_operation_t *op);
fs_result_t disk_image(disk_operation_t *op, ciel_image_t *image, bool update);
bool disk_image_format_range(const disk_operation_t *op, const ciel_disk_io_t *io);
fs_result_t disk_apply(const ciel_disk_request_t *request, const disk_operation_t *op);
fs_result_t disk_transfer(block_device_t *d, uint64_t at, unsigned count, void *data, bool write);
void disk_restore_mounts(void);
void disk_end_session(void);
unsigned disk_arrival(block_device_t *disk, bool mount);

#endif
