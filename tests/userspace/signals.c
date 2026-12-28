#include <errno.h>
#include <poll.h>
#include <pty.h>
#include <pthread.h>
#include <semaphore.h>
#include <signal.h>
#include <string.h>
#include <unistd.h>
#include <ciel/api.h>

static volatile sig_atomic_t seen;
static pthread_t origin;
static volatile sig_atomic_t calls;
static sem_t ready, resume;
static volatile sig_atomic_t depth, peak, delivered, failed;

static void nested(int sig, siginfo_t *info, void *context)
{
    int n = ++delivered;
    if (++depth > peak)
        peak = depth;
    if (!info || info->si_signo != sig || info->si_pid != getpid() ||
        info->si_uid != getuid() || info->si_code != (n == 1 ? SI_USER : SI_TKILL) || context)
        failed = 1;
    errno = n;
    if (n < 6 && (raise(sig) || errno != n))
        failed = 1;
    depth--;
}

static void masked(int sig)
{
    sigset_t current;
    if (sig == SIGUSR2 && !sigprocmask(0, NULL, &current) &&
        sigismember(&current, SIGUSR2) && sigismember(&current, SIGTERM) &&
        !sigismember(&current, SIGKILL))
        calls++;
}

static int actions(void)
{
    struct sigaction act = {.sa_handler = masked, .sa_flags = SA_RESETHAND}, old;
    sigset_t block, current;
    sigemptyset(&block);
    if (sigaddset(&block, SIGUSR2) || sigaddset(&block, SIGKILL) ||
        sigaddset(&act.sa_mask, SIGTERM) || sigaction(SIGUSR2, &act, &old) ||
        old.sa_handler != SIG_DFL || sigprocmask(SIG_BLOCK, &block, NULL) ||
        raise(SIGUSR2) || raise(SIGUSR2) || calls || sigpending(&current) ||
        !sigismember(&current, SIGUSR2) || sigprocmask(SIG_UNBLOCK, &block, NULL) ||
        calls != 1 || sigaction(SIGUSR2, NULL, &old) || old.sa_handler != SIG_DFL ||
        sigprocmask(0, NULL, &current) || current)
        return 7;
    if (sigprocmask(SIG_BLOCK, &block, NULL) || kill(getpid(), SIGUSR2) ||
        signal(SIGUSR2, SIG_IGN) != SIG_DFL || sigpending(&current) || current ||
        sigprocmask(SIG_UNBLOCK, &block, NULL))
        return 8;
    act = (struct sigaction){.sa_sigaction = nested, .sa_flags = SA_SIGINFO | SA_NODEFER};
    errno = EIO;
    if (sigaction(SIGUSR2, &act, NULL) || kill(getpid(), SIGUSR2) || errno != EIO ||
        delivered != 6 || peak != 4 || depth || failed ||
        sigaction(SIGUSR2, NULL, &old) || old.sa_sigaction != nested)
        return 14;
    return 0;
}

static void handle(int sig)
{
    unsigned short control = 0x077f;
    __asm__ volatile("fldcw %0" : : "m"(control));
    errno = EIO;
    if (pthread_equal(origin, pthread_self()))
        seen = sig;
}

static void *worker(void *arg)
{
    origin = pthread_self();
    sigset_t mask;
    if (pthread_sigmask(0, NULL, &mask) || !sigismember(&mask, SIGUSR1) ||
        raise(SIGUSR1) || seen || pthread_sigmask(SIG_UNBLOCK, &mask, NULL) || seen != SIGUSR1)
        return NULL;
    seen = 0;
    unsigned short control = 0x0b7f, after;
    __asm__ volatile("fldcw %0" : : "m"(control));
    errno = ENOMEM;
    if (raise(SIGUSR1) || seen != SIGUSR1 || errno != ENOMEM)
        return NULL;
    __asm__ volatile("fnstcw %0" : "=m"(after));
    if (after != control)
        return NULL;
    seen = 0;
    if (pthread_sigmask(SIG_BLOCK, &mask, NULL))
        return NULL;
    sem_post(&ready);
    sigset_t pending;
    if (sem_wait(&resume) || seen || sigpending(&pending) || !sigismember(&pending, SIGUSR1) ||
        pthread_sigmask(SIG_UNBLOCK, &mask, NULL) || seen != SIGUSR1)
        return NULL;
    return arg;
}

static int watch_size(void)
{
    origin = pthread_self();
    sigset_t mask, pending;
    sigemptyset(&mask);
    sigaddset(&mask, SIGWINCH);
    struct winsize size;
    char c;
    /* The newline is sent after the resize. Mask WINCH so a fast parent
     * cannot deliver it between the ready marker and the blocking read. */
    if (signal(SIGWINCH, handle) == SIG_ERR || sigprocmask(SIG_BLOCK, &mask, NULL) ||
        write(1, "!", 1) != 1 || read(0, &c, 1) != 1 || c != '\n' || seen ||
        sigpending(&pending) || !sigismember(&pending, SIGWINCH) ||
        sigprocmask(SIG_UNBLOCK, &mask, NULL) || seen != SIGWINCH ||
        ioctl(0, TIOCGWINSZ, &size) || size.ws_row != 21 || size.ws_col != 67)
        return 11;
    return 24;
}

static int resize_job(void)
{
    int master, slave, status;
    if (openpty(&master, &slave, NULL, NULL, NULL) || dup2(slave, 0) != 0 ||
        ciel_job(CIEL_JOB_SESSION, 0))
        return 12;
    const char *argv[] = {"/tests/signals.elf", "watch"};
    ciel_spawn_io_t job = {{slave, slave, 2}, 0};
    int pid = ciel_spawn_io(argv[0], 2, argv, &job);
    struct pollfd event = {master, POLLIN, 0};
    struct winsize size = {.ws_row = 21, .ws_col = 67};
    char c;
    if (pid <= 0 || ciel_job(CIEL_JOB_FG, pid) || poll(&event, 1, 3000) != 1 ||
        read(master, &c, 1) != 1 || c != '!' || ioctl(master, TIOCSWINSZ, &size) ||
        write(master, "\n", 1) != 1 || ciel_wait(pid, &status) != pid || status != 24)
        return 13;
    return 0;
}

int main(int argc, char **argv)
{
    if (argc == 2 && !strcmp(argv[1], "watch"))
        return watch_size();
    if (argc == 2 && !strcmp(argv[1], "resize"))
        return resize_job();
    if (argc > 1) {
        origin = pthread_self();
        int restart = !strcmp(argv[1], "restart");
        struct sigaction act = {.sa_handler = handle, .sa_flags = restart ? SA_RESTART : 0};
        if (sigaction(SIGINT, &act, NULL))
            return 1;
        write(1, "waiting for interrupt\n", 22);
        if (restart) {
            char c;
            if (read(0, &c, 1) != 1 || c != 'x')
                return 10;
        } else if (!strcmp(argv[1], "read")) {
            char c;
            if (read(0, &c, 1) != -1 || errno != EINTR)
                return 2;
        } else {
            while (!seen)
                ;
        }
        return seen == SIGINT ? 0 : 3;
    }
    if (signal(SIGKILL, handle) != SIG_ERR || errno != EINVAL ||
        signal(SIGUSR1, SIG_IGN) != SIG_DFL || raise(SIGUSR1) || seen ||
        signal(SIGUSR1, handle) != SIG_IGN || kill(getpid(), 0))
        return 4;
    int rc = actions();
    if (rc)
        return rc;
    sigset_t mask;
    sigemptyset(&mask);
    sigaddset(&mask, SIGUSR1);
    if (pthread_sigmask(SIG_BLOCK, &mask, NULL))
        return 9;
    pthread_t id;
    void *result;
    if (sem_init(&ready, 0, 0) || sem_init(&resume, 0, 0) ||
        pthread_create(&id, NULL, worker, &id) || sem_wait(&ready) ||
        kill(getpid(), SIGUSR1) || sem_post(&resume) ||
        pthread_join(id, &result) || result != &id)
        return 5;
    if (pthread_sigmask(0, NULL, &mask) || !sigismember(&mask, SIGUSR1) ||
        signal(SIGUSR1, SIG_DFL) != handle)
        return 6;
    return 0;
}
