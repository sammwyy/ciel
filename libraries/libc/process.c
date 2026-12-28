#include <limits.h>
#include <pthread.h>
#include <spawn.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>
#include "internal.h"

pid_t getpid(void)
{
    return invoke(CIEL_SYS_GETPID, 0, 0, 0);
}

static unsigned identity(int group)
{
    ciel_user_t user;
    if (invoke(CIEL_SYS_ACCOUNT, CIEL_CURRENT_USER, (uintptr_t)&user, 0) != 1)
        return (unsigned)-1;
    return group ? user.gid : user.uid;
}

uid_t getuid(void) { return identity(0); }
gid_t getgid(void) { return identity(1); }
uid_t geteuid(void) { return getuid(); }
gid_t getegid(void) { return getgid(); }

char *getenv(const char *name)
{
    static char environment[CIEL_ENV_MAX];
    size_t n = strlen(name);
    if (!n || strchr(name, '='))
        return NULL;
    int bytes = invoke(CIEL_SYS_ENV, (uintptr_t)environment, sizeof(environment), 0);
    for (int i = 0; i < bytes; i += strlen(environment + i) + 1) {
        char *var = environment + i;
        if (!strncmp(var, name, n) && var[n] == '=')
            return var + n + 1;
    }
    return NULL;
}

static int update_env(const char *name, const char *value, int overwrite)
{
    static pthread_mutex_t lock;
    char block[CIEL_ENV_MAX];
    if (!name || !*name || strchr(name, '='))
        return __result(CIEL_ERR_INVALID);
    size_t n = strlen(name);
    pthread_mutex_lock(&lock);
    int bytes = invoke(CIEL_SYS_ENV, (uintptr_t)block, sizeof(block), 0);
    int rc = -1;
    if (bytes < 0)
        goto done;
    for (int i = 0; i < bytes;) {
        char *var = block + i;
        int len = strlen(var) + 1;
        if (!strncmp(var, name, n) && var[n] == '=') {
            if (!overwrite) {
                rc = 0;
                goto done;
            }
            bytes -= len;
            memmove(var, var + len, bytes - i);
        } else
            i += len;
    }
    if (value) {
        size_t size = strlen(value) + 1;
        if (n >= sizeof(block) - bytes || size > sizeof(block) - bytes - n - 1) {
            errno = E2BIG;
            goto done;
        }
        memcpy(block + bytes, name, n);
        bytes += n;
        block[bytes++] = '=';
        memcpy(block + bytes, value, size);
        bytes += size;
    }
    rc = __result(invoke(CIEL_SYS_ENV, (uintptr_t)block, bytes, 1));
done:
    pthread_mutex_unlock(&lock);
    return rc;
}

int setenv(const char *name, const char *value, int overwrite)
{
    return value ? update_env(name, value, overwrite) : __result(CIEL_ERR_INVALID);
}

int unsetenv(const char *name) { return update_env(name, NULL, 1); }

int posix_spawn(pid_t *pid, const char *path, const posix_spawn_file_actions_t *actions,
                const posix_spawnattr_t *attributes, char *const argv[], char *const envp[])
{
    if (actions || attributes || envp)
        return ENOTSUP;
    unsigned argc = 0;
    while (argv[argc])
        if (++argc > 16)
            return E2BIG;
    if (!argc)
        return EINVAL;
    int result = invoke4(CIEL_SYS_SPAWN, (uintptr_t)path, strlen(path), argc, (uintptr_t)argv);
    if (result < 0) {
        int saved = errno;
        __result(result);
        int error = errno;
        errno = saved;
        return error;
    }
    if (pid)
        *pid = result;
    return 0;
}

pid_t waitpid(pid_t pid, int *status, int options)
{
    if (pid <= 0 || (options & ~WNOHANG))
        return __result(CIEL_ERR_UNSUPPORTED);
    int code;
    int result = invoke(options ? CIEL_SYS_WAIT_POLL : CIEL_SYS_WAIT, pid, (uintptr_t)&code, 0);
    if (result < 0) {
        errno = result == CIEL_STOPPED || result == CIEL_ERR_INTERRUPTED ? EINTR : ECHILD;
        return -1;
    }
    if (result && status)
        *status = (code & 255) << 8;
    return result;
}

int system(const char *command)
{
    if (!command)
        return 1;
    char *argv[] = {"shell", "-c", (char *)command, NULL};
    pid_t child;
    int error = posix_spawn(&child, "/system/bin/shell.elf", NULL, NULL, argv, NULL);
    if (error) {
        errno = error;
        return -1;
    }
    int status;
    while (waitpid(child, &status, 0) < 0)
        if (errno != EINTR)
            return -1;
    return status;
}

int clock_gettime(clockid_t clock, struct timespec *out)
{
    if (clock != CLOCK_REALTIME && clock != CLOCK_MONOTONIC)
        return __result(CIEL_ERR_INVALID);
    uint64_t ticks;
    if (__result(invoke(clock == CLOCK_REALTIME ? CIEL_SYS_WALL_TIME : CIEL_SYS_CLOCK_MS,
                        (uintptr_t)&ticks, 0, 0)) < 0)
        return -1;
    out->tv_sec = clock == CLOCK_REALTIME ? ticks : ticks / 1000;
    out->tv_nsec = clock == CLOCK_REALTIME ? 0 : (ticks % 1000) * 1000000;
    return 0;
}

int gettimeofday(struct timeval *tv, void *zone)
{
    (void)zone;
    struct timespec now;
    if (clock_gettime(CLOCK_REALTIME, &now))
        return -1;
    *tv = (struct timeval){now.tv_sec, now.tv_nsec / 1000};
    return 0;
}

int usleep(unsigned us)
{
    return nanosleep(&(struct timespec){us / 1000000, (us % 1000000) * 1000}, NULL);
}

time_t time(time_t *out)
{
    struct timespec now;
    time_t value = clock_gettime(CLOCK_REALTIME, &now) ? -1 : now.tv_sec;
    if (out)
        *out = value;
    return value;
}

int nanosleep(const struct timespec *duration, struct timespec *remaining)
{
    (void)remaining;
    if (duration->tv_sec < 0 || duration->tv_nsec < 0 || duration->tv_nsec >= 1000000000)
        return __result(CIEL_ERR_INVALID);
    time_t seconds = duration->tv_sec;
    while (seconds >= INT_MAX / 1000) {
        if (__result(invoke(CIEL_SYS_WAIT_MANY, 0, 0, INT_MAX / 1000 * 1000)) < 0)
            return -1;
        seconds -= INT_MAX / 1000;
    }
    unsigned ms = seconds * 1000 + (duration->tv_nsec + 999999) / 1000000;
    return __result(invoke(CIEL_SYS_WAIT_MANY, 0, 0, ms));
}

unsigned sleep(unsigned seconds)
{
    return nanosleep(&(struct timespec){seconds, 0}, NULL) ? seconds : 0;
}
