#pragma once
#include <sys/types.h>

#define WNOHANG 1
#define WIFEXITED(status) (((status) & 127) == 0)
#define WEXITSTATUS(status) (((status) >> 8) & 255)
pid_t waitpid(pid_t pid, int *status, int options);
