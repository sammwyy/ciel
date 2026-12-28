#pragma once
#include <sys/types.h>
#include <ciel/signal.h>

typedef int sig_atomic_t;
typedef unsigned sigset_t;
typedef void (*sighandler_t)(int);
typedef struct {
    int si_signo, si_errno, si_code;
    pid_t si_pid;
    uid_t si_uid;
} siginfo_t;
struct sigaction {
    union {
        sighandler_t sa_handler;
        void (*sa_sigaction)(int, siginfo_t *, void *);
    };
    sigset_t sa_mask;
    int sa_flags;
};
#define SIG_DFL ((sighandler_t)0)
#define SIG_IGN ((sighandler_t)CIEL_SIGNAL_IGNORE)
#define SIG_ERR ((sighandler_t)-1)
#define SIGINT CIEL_SIGINT
#define SIGABRT CIEL_SIGABRT
#define SIGKILL CIEL_SIGKILL
#define SIGUSR1 CIEL_SIGUSR1
#define SIGUSR2 CIEL_SIGUSR2
#define SIGTERM CIEL_SIGTERM
#define SIGWINCH CIEL_SIGWINCH
#define SIG_BLOCK CIEL_SIG_BLOCK
#define SIG_UNBLOCK CIEL_SIG_UNBLOCK
#define SIG_SETMASK CIEL_SIG_SET
#define SA_RESETHAND CIEL_SA_RESET
#define SA_RESTART CIEL_SA_RESTART
#define SA_SIGINFO CIEL_SA_INFO
#define SA_NODEFER CIEL_SA_NODEFER
#define SI_USER CIEL_SI_USER
#define SI_KERNEL CIEL_SI_KERNEL
#define SI_TKILL CIEL_SI_THREAD

int sigemptyset(sigset_t *set);
int sigfillset(sigset_t *set);
int sigaddset(sigset_t *set, int sig);
int sigdelset(sigset_t *set, int sig);
int sigismember(const sigset_t *set, int sig);
int sigaction(int sig, const struct sigaction *action, struct sigaction *old);
int sigprocmask(int how, const sigset_t *set, sigset_t *old);
int pthread_sigmask(int how, const sigset_t *set, sigset_t *old);
int sigpending(sigset_t *set);

sighandler_t signal(int sig, sighandler_t handler);
int kill(pid_t pid, int sig);
int raise(int sig);
