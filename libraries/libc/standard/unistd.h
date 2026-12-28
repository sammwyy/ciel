#pragma once
#include <sys/types.h>
#ifdef __cplusplus
extern "C" {
#endif

#define STDIN_FILENO 0
#define STDOUT_FILENO 1
#define STDERR_FILENO 2
#define SEEK_SET 0
#define SEEK_CUR 1
#define SEEK_END 2
#define _SC_PAGESIZE 1
#define _SC_PAGE_SIZE _SC_PAGESIZE
#define _SC_OPEN_MAX 2

long sysconf(int name);
int getpagesize(void);
int close(int fd);
int isatty(int fd);
ssize_t read(int fd, void *buf, size_t bytes);
ssize_t write(int fd, const void *buf, size_t bytes);
ssize_t pread(int fd, void *buf, size_t bytes, off_t offset);
ssize_t pwrite(int fd, const void *buf, size_t bytes, off_t offset);
int ftruncate(int fd, off_t size);
int fdatasync(int fd);
off_t lseek(int fd, off_t offset, int origin);
int fsync(int fd);
int dup(int fd);
int dup2(int fd, int target);
int pipe(int pair[2]);
pid_t getpid(void);
uid_t getuid(void);
uid_t geteuid(void);
gid_t getgid(void);
gid_t getegid(void);
int fchown(int fd, uid_t uid, gid_t gid);
int chdir(const char *path);
char *getcwd(char *buf, size_t size);
int unlink(const char *path);
int rmdir(const char *path);
#define F_OK 0
#define X_OK 1
#define W_OK 2
#define R_OK 4
int access(const char *path, int mode);
int usleep(unsigned microseconds);
int symlink(const char *target, const char *path);
ssize_t readlink(const char *path, char *buf, size_t size);
unsigned sleep(unsigned seconds);
_Noreturn void _exit(int status);
#ifdef __cplusplus
}
#endif
