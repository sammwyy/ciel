#pragma once
#include <sys/types.h>

#define MAP_FAILED ((void *)-1)
#define MAP_PRIVATE 1
#define MAP_SHARED 2
#define MAP_FIXED 4
#define MAP_ANONYMOUS 8
#define MAP_ANON MAP_ANONYMOUS
#define MAP_POPULATE 16
#define PROT_NONE 0
#define PROT_READ 1
#define PROT_WRITE 2
#define PROT_EXEC 4

void *mmap(void *hint, size_t length, int prot, int flags, int fd, off_t offset);
int munmap(void *base, size_t length);
int shm_open(const char *name, int flags, mode_t mode);
int shm_unlink(const char *name);
