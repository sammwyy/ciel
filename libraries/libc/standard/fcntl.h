#pragma once
#include <sys/types.h>
#include <ciel/syscall.h>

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
#define O_ACCMODE 3
int fcntl(int fd, int command, ...);
int open(const char *path, int flags, ...);
int creat(const char *path, mode_t mode);
