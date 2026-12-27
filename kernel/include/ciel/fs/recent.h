#ifndef CIEL_RECENT_H
#define CIEL_RECENT_H

#include <ciel/fs/vfs.h>

#define RECENT_LIMIT 10
typedef struct {
    unsigned count;
    char paths[RECENT_LIMIT][FS_PATH_MAX];
} recent_files_t;

recent_files_t *recent_load(void);
void recent_record(const char *path);
bool recent_clear(void);

#endif
