#pragma once
#include <sys/types.h>
#include <ciel/syscall.h>
#include <ciel/file.h>

#define O_RDONLY CIEL_O_RDONLY
#define O_WRONLY CIEL_O_WRONLY
#define O_RDWR CIEL_O_RDWR
#define O_CREAT CIEL_O_CREAT
#define O_TRUNC CIEL_O_TRUNC
#define O_APPEND CIEL_O_APPEND
#define O_EXCL CIEL_O_EXCL
#define O_NONBLOCK CIEL_O_NONBLOCK
#define F_GETFL 3
#define F_SETFL 4
#define F_GETLK 5
#define F_SETLK 6
#define F_SETLKW 7
#define F_RDLCK CIEL_LOCK_SHARED
#define F_WRLCK CIEL_LOCK_EXCLUSIVE
#define F_UNLCK CIEL_LOCK_RELEASE
struct flock {
    short l_type, l_whence;
    off_t l_start, l_len;
    pid_t l_pid;
};
#define O_ACCMODE 3
int fcntl(int fd, int command, ...);
int open(const char *path, int flags, ...);
int creat(const char *path, mode_t mode);
