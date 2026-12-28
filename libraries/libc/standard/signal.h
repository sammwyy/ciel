#pragma once
#include <sys/types.h>
#include <ciel/signal.h>

typedef int sig_atomic_t;
typedef void (*sighandler_t)(int);
#define SIG_DFL ((sighandler_t)0)
#define SIG_IGN ((sighandler_t)CIEL_SIGNAL_IGNORE)
#define SIG_ERR ((sighandler_t)-1)
#define SIGINT CIEL_SIGINT
#define SIGABRT CIEL_SIGABRT
#define SIGKILL CIEL_SIGKILL
#define SIGUSR1 CIEL_SIGUSR1
#define SIGUSR2 CIEL_SIGUSR2
#define SIGTERM CIEL_SIGTERM

sighandler_t signal(int sig, sighandler_t handler);
int kill(pid_t pid, int sig);
int raise(int sig);
