#include <errno.h>
#include <pthread.h>
#include <signal.h>
#include <string.h>
#include <unistd.h>

static volatile sig_atomic_t seen;
static pthread_t origin;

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
    unsigned short control = 0x0b7f, after;
    __asm__ volatile("fldcw %0" : : "m"(control));
    errno = ENOMEM;
    if (raise(SIGUSR1) || seen != SIGUSR1 || errno != ENOMEM)
        return NULL;
    __asm__ volatile("fnstcw %0" : "=m"(after));
    return after == control ? arg : NULL;
}

int main(int argc, char **argv)
{
    if (argc > 1) {
        origin = pthread_self();
        if (signal(SIGINT, handle) != SIG_DFL)
            return 1;
        write(1, "waiting for interrupt\n", 22);
        if (!strcmp(argv[1], "read")) {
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
    pthread_t id;
    void *result;
    if (pthread_create(&id, NULL, worker, &id) || pthread_join(id, &result) || result != &id)
        return 5;
    if (signal(SIGUSR1, SIG_DFL) != handle)
        return 6;
    return 0;
}
