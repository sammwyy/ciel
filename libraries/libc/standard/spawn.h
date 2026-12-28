#pragma once
#include <sys/types.h>

typedef struct __spawn_actions posix_spawn_file_actions_t;
typedef struct __spawn_attributes posix_spawnattr_t;
int posix_spawn(pid_t *pid, const char *path, const posix_spawn_file_actions_t *actions,
                const posix_spawnattr_t *attributes, char *const argv[], char *const envp[]);
