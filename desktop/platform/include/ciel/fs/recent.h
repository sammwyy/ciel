#ifndef CIEL_R3_RECENT_H
#define CIEL_R3_RECENT_H

#include <ciel/fs/vfs.h>

#define RECENT_FILES_MAX 8
#define RECENT_LIMIT     RECENT_FILES_MAX

typedef struct {
    size_t count;
    char paths[RECENT_FILES_MAX][FS_PATH_MAX];
} recent_files_t;

recent_files_t *recent_load(void);
bool            recent_clear(void);

#endif
