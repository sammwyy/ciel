#ifndef CIEL_NTFS_H
#define CIEL_NTFS_H

#include <ciel/fs/storage.h>

typedef struct ntfs_log ntfs_log_t;
typedef struct {
    unsigned cluster, records, bitmap, first_data;
    uint64_t clusters;
    uint8_t mft[1024], record[1024], index[4096];
    ntfs_log_t *log;
} ntfs_t;

bool ntfs_fixup(uint8_t *r, unsigned bytes, const char *signature);
bool ntfs_bytes(mount_t *m, uint64_t pos, void *out, size_t len);
fs_result_t ntfs_managed(mount_t *m, const uint8_t *boot, bool dirty);
void ntfs_end(mount_t *m);
fs_result_t ntfs_enable(mount_t *m);
fs_result_t ntfs_validate(mount_t *m);
fs_result_t ntfs_page(mount_t *m, uint32_t lcn, uint8_t **buf);
fs_result_t ntfs_commit(mount_t *m, fs_result_t status);
fs_result_t ntfs_create(fs_node_t *dir, fs_node_t *n);
fs_result_t ntfs_remove(fs_node_t *n);
fs_result_t ntfs_rename(fs_node_t *n, fs_node_t *dir, const char *name);
fs_result_t ntfs_resize(fs_node_t *n, uint64_t size);
fs_result_t ntfs_swap(fs_node_t *dest, fs_node_t *stage);
int ntfs_write(fs_node_t *n, uint64_t off, const void *buf, unsigned len);

#endif
