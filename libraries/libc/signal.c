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

static _Noreturn void dispatch_info(int sig, void (*handler)(int, siginfo_t *, void *),
                                    int code, pid_t pid, uid_t uid)
{
    int saved = errno;
    siginfo_t info = {.si_signo = sig, .si_code = code, .si_pid = pid, .si_uid = uid};
    handler(sig, &info, NULL);
    errno = saved;
    invoke(CIEL_SYS_SIGNAL_RETURN, 0, 0, 0);
    _exit(139);
}

sighandler_t signal(int sig, sighandler_t handler)
{
    int old = invoke(CIEL_SYS_SIGNAL, sig, (uintptr_t)handler, (uintptr_t)dispatch);
    return (sighandler_t)__result(old);
}

#define SIGNALS (CIEL_SIGNAL_MASK | (1u << SIGKILL))

int sigemptyset(sigset_t *set) { *set = 0; return 0; }
int sigfillset(sigset_t *set) { *set = SIGNALS; return 0; }

int sigismember(const sigset_t *set, int sig)
{
    if ((unsigned)sig >= CIEL_SIGNAL_COUNT || !(SIGNALS & (1u << sig)))
        return __result(CIEL_ERR_INVALID);
    return !!(*set & (1u << sig));
}

int sigaddset(sigset_t *set, int sig)
{
    if (sigismember(set, sig) < 0)
        return -1;
    *set |= 1u << sig;
    return 0;
}

int sigdelset(sigset_t *set, int sig)
{
    if (sigismember(set, sig) < 0)
        return -1;
    *set &= ~(1u << sig);
    return 0;
}

int sigaction(int sig, const struct sigaction *action, struct sigaction *old)
{
    ciel_sigaction_t next, previous;
    if (action)
        next = (ciel_sigaction_t){(uintptr_t)action->sa_handler,
            action->sa_flags & SA_SIGINFO ? (uintptr_t)dispatch_info : (uintptr_t)dispatch,
            action->sa_mask, action->sa_flags};
    int rc = __result(invoke(CIEL_SYS_SIGACTION, sig, action ? (uintptr_t)&next : 0,
                             old ? (uintptr_t)&previous : 0));
    if (!rc && old)
        *old = (struct sigaction){.sa_handler = (sighandler_t)previous.handler,
                                  .sa_mask = previous.mask, .sa_flags = previous.flags};
    return rc;
}

int sigprocmask(int how, const sigset_t *set, sigset_t *old)
{
    if (set && how != SIG_BLOCK && how != SIG_UNBLOCK && how != SIG_SETMASK)
        return __result(CIEL_ERR_INVALID);
    int rc = __result(invoke(CIEL_SYS_SIGMASK, set ? how : CIEL_SIG_QUERY, set ? *set : 0, 0));
    if (rc < 0)
        return -1;
    if (old)
        *old = rc;
    return 0;
}

int pthread_sigmask(int how, const sigset_t *set, sigset_t *old)
{
    int saved = errno;
    int error = sigprocmask(how, set, old) ? errno : 0;
    errno = saved;
    return error;
}

int sigpending(sigset_t *set)
{
    int rc = __result(invoke(CIEL_SYS_SIGMASK, CIEL_SIG_PENDING, 0, 0));
    if (rc < 0)
        return -1;
    *set = rc;
    return 0;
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
    return __result(invoke(CIEL_SYS_RAISE, sig, 0, 0));
}

_Noreturn void abort(void)
{
    raise(SIGABRT);
    _exit(134);
}
