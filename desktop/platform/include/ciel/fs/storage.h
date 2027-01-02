#ifndef CIEL_R3_STORAGE_H
#define CIEL_R3_STORAGE_H

#include <ciel/fs/vfs.h>

fs_result_t storage_sync_all(void);
fs_result_t storage_unmount(void *mount);
bool        storage_profile_persistent(void);

#endif
