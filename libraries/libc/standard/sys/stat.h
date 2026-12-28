#pragma once
#include <sys/types.h>

#define S_IFMT 0170000
#define S_IFIFO 0010000
#define S_IFCHR 0020000
#define S_IFDIR 0040000
#define S_IFREG 0100000
#define S_IFLNK 0120000
#define S_ISLNK(m) (((m) & S_IFMT) == S_IFLNK)
#define S_IFSOCK 0140000
#define S_ISSOCK(m) (((m) & S_IFMT) == S_IFSOCK)
#define S_ISDIR(m) (((m) & S_IFMT) == S_IFDIR)
#define S_ISREG(m) (((m) & S_IFMT) == S_IFREG)
#define S_ISFIFO(m) (((m) & S_IFMT) == S_IFIFO)
#define S_ISCHR(m) (((m) & S_IFMT) == S_IFCHR)

struct stat {
    off_t st_size;
    mode_t st_mode;
    dev_t st_dev;
    ino_t st_ino;
    uid_t st_uid;
    gid_t st_gid;
    unsigned st_nlink, st_blksize;
};

int stat(const char *path, struct stat *out) __asm__("__stat2");
int fstat(int fd, struct stat *out) __asm__("__fstat2");
int lstat(const char *path, struct stat *out);
int fchmod(int fd, mode_t mode);
int mkdir(const char *path, mode_t mode);
