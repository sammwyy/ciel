#include <signal.h>
#include <stdlib.h>
#include <unistd.h>
#include "internal.h"

static _Noreturn void dispatch(int sig, sighandler_t handler)
{
    int saved = errno;
    handler(sig);
    errno = saved;
    invoke(CIEL_SYS_SIGNAL_RETURN, 0, 0, 0);
    _exit(139);
}

sighandler_t signal(int sig, sighandler_t handler)
{
    int old = invoke(CIEL_SYS_SIGNAL, sig, (uintptr_t)handler, (uintptr_t)dispatch);
    return (sighandler_t)__result(old);
}

int kill(pid_t pid, int sig)
{
    if (pid <= 0)
        return __result(CIEL_ERR_UNSUPPORTED);
    int result = invoke(CIEL_SYS_NOTIFY, pid, sig, 0);
    if (result == CIEL_ERR_NOT_FOUND || result == CIEL_ERR_ACCESS) {
        errno = result == CIEL_ERR_NOT_FOUND ? ESRCH : EPERM;
        return -1;
    }
    return __result(result);
}

int raise(int sig)
{
    return sig ? kill(getpid(), sig) : __result(CIEL_ERR_INVALID);
}

_Noreturn void abort(void)
{
    raise(SIGABRT);
    _exit(134);
}
