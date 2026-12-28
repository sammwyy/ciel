#pragma once
#include <sys/types.h>

#define S_IFMT 0170000
#define S_IFDIR 0040000
#define S_IFREG 0100000
#define S_ISDIR(m) (((m) & S_IFMT) == S_IFDIR)
#define S_ISREG(m) (((m) & S_IFMT) == S_IFREG)

struct stat {
    off_t st_size;
    mode_t st_mode;
};

int stat(const char *path, struct stat *out);
int mkdir(const char *path, mode_t mode);
