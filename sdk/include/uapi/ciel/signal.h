#pragma once

enum {
    CIEL_SIGINT = 2, CIEL_SIGABRT = 6, CIEL_SIGKILL = 9, CIEL_SIGUSR1 = 10,
    CIEL_SIGUSR2 = 12, CIEL_SIGTERM = 15, CIEL_SIGWINCH = 16, CIEL_SIGNAL_COUNT = 17
};
#define CIEL_SIGNAL_IGNORE 1u
#define CIEL_SIGNAL_MASK ((1u << CIEL_SIGINT) | (1u << CIEL_SIGABRT) | \
                          (1u << CIEL_SIGUSR1) | (1u << CIEL_SIGUSR2) | \
                          (1u << CIEL_SIGTERM) | (1u << CIEL_SIGWINCH))
enum { CIEL_SIG_QUERY, CIEL_SIG_BLOCK, CIEL_SIG_UNBLOCK, CIEL_SIG_SET, CIEL_SIG_PENDING };
enum { CIEL_SA_RESET = 1, CIEL_SA_RESTART = 2, CIEL_SA_INFO = 4, CIEL_SA_NODEFER = 8 };
enum { CIEL_SI_USER, CIEL_SI_KERNEL, CIEL_SI_THREAD };
typedef struct {
    unsigned handler, entry, mask, flags;
} ciel_sigaction_t;
