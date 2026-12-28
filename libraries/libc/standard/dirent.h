#pragma once
#include <limits.h>

#define DT_UNKNOWN 0
#define DT_DIR 4
#define DT_REG 8
#define DT_LNK 10

typedef struct __directory DIR;
struct dirent {
    unsigned char d_type;
    char d_name[NAME_MAX + 1];
};
DIR *opendir(const char *path);
struct dirent *readdir(DIR *dir);
int closedir(DIR *dir);
int dirfd(DIR *dir);
