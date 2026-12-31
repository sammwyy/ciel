#include <errno.h>
#include <poll.h>
#include <pthread.h>
#include <sched.h>
#include <semaphore.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>
#include <ciel/api.h>

static pthread_mutex_t mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t ready = PTHREAD_COND_INITIALIZER;
static sem_t started;
static int pair[2], released, total, initial, dynamic;
static unsigned *owner_ie, *owner_gd;

static void *templates(void *arg)
{
    unsigned *ie = ciel_dlsym(initial, "ciel_tls_counter");
    unsigned *gd = ciel_dlsym(dynamic, "ciel_gd_counter");
    unsigned (*step)(void) = ciel_dlsym(initial, "ciel_tls_next");
    unsigned (*next)(void) = ciel_dlsym(dynamic, "ciel_gd_next");
    unsigned (*zero)(void) = ciel_dlsym(dynamic, "ciel_gd_zero_next");
    if (!ie || !gd || !step || !next || !zero || ie == owner_ie || gd == owner_gd ||
        *ie != 5 || *gd != 3 || step() != 6 || next() != 4 || zero() != 1)
        return NULL;
    if (ciel_set_fs_base(&arg) || ciel_set_fs_base((void *)1) != CIEL_ERR_INVALID)
        return NULL;
    sched_yield();
    void *saved;
    __asm__ volatile("movl %%fs:0, %0" : "=r"(saved) : : "memory");
    return saved == arg && !ciel_set_fs_base(NULL) &&
           *ie == 6 && *gd == 4 && zero() == 2 ? arg : NULL;
}
static unsigned running;
static pid_t parent;

static void *worker(void *arg)
{
    int id = (uintptr_t)arg;
    if (getpid() != parent || errno || pthread_join(pthread_self(), NULL) != EDEADLK)
        return NULL;
    unsigned short control = 0x037f | (id << 10), restored;
    __asm__ volatile("fldcw %0" : : "m"(control));
    errno = id;
    pthread_mutex_lock(&mutex);
    sem_post(&started);
    while (!released)
        if (pthread_cond_wait(&ready, &mutex))
            return NULL;
    pthread_mutex_unlock(&mutex);
    for (int i = 0; i < 64; i++) {
        int *data = malloc(200 + i);
        if (!data)
            return NULL;
        *data = id;
        pthread_mutex_lock(&mutex);
        int old = total;
        if (!(i % 16))
            sched_yield();
        total = old + *data;
        pthread_mutex_unlock(&mutex);
        free(data);
        __asm__ volatile("fnstcw %0" : "=m"(restored));
        if (errno != id || restored != control)
            return NULL;
    }
    return arg;
}

static void *producer(void *arg)
{
    /* Neither CPU-bound loop yields. Both need scheduler preemption. */
    __atomic_store_n(&running, 1, __ATOMIC_RELEASE);
    while (__atomic_load_n(&running, __ATOMIC_ACQUIRE) == 1)
        ;
    if (nanosleep(&(struct timespec){0, 3000000}, NULL) || write(pair[1], "x", 1) != 1 ||
        nanosleep(&(struct timespec){0, 3000000}, NULL) || write(pair[1], "y", 1) != 1)
        return NULL;
    pthread_exit(arg);
}

int main(void)
{
    struct timespec until;
    if (clock_gettime(CLOCK_REALTIME, &until))
        return 40;
    until.tv_nsec += 10000000;
    if (until.tv_nsec >= 1000000000) {
        until.tv_sec++;
        until.tv_nsec -= 1000000000;
    }
    if (pthread_mutex_lock(&mutex) || pthread_cond_timedwait(&ready, &mutex, &until) != ETIMEDOUT ||
        pthread_mutex_trylock(&mutex) != EBUSY || pthread_mutex_unlock(&mutex))
        return 41;
    parent = getpid();
    pthread_t threads[3];
    ciel_task_info_t info;
    if (sem_init(&started, 0, 0) || sem_trywait(&started) != -1 || errno != EAGAIN)
        return 1;
    errno = 71;
    for (unsigned i = 0; i < 3; i++)
        if (pthread_create(&threads[i], NULL, worker, (void *)(i + 1)))
            return 2;
    for (unsigned i = 0; i < 3; i++)
        if (sem_wait(&started))
            return 3;
    if (errno != 71 || ciel_task_info(parent, &info) || info.threads != 4)
        return 4;
    pthread_mutex_lock(&mutex);
    released = 1;
    pthread_cond_broadcast(&ready);
    pthread_mutex_unlock(&mutex);
    void *result;
    for (unsigned i = 0; i < 3; i++)
        if (pthread_join(threads[i], &result) || result != (void *)(i + 1))
            return 5;
    if (total != 384 || errno != 71 || ciel_task_info(parent, &info) || info.threads != 1)
        return 6;
    if (pipe(pair) || pthread_create(&threads[0], NULL, producer, &running))
        return 7;
    while (!__atomic_load_n(&running, __ATOMIC_ACQUIRE))
        ;
    __atomic_store_n(&running, 2, __ATOMIC_RELEASE);
    char byte;
    struct pollfd fds[] = {{pair[0], POLLIN, 0}, {-1, POLLIN, 0}};
    if (poll(fds, 2, 1000) != 1 || fds[0].revents != POLLIN || fds[1].revents ||
        read(pair[0], &byte, 1) != 1 || byte != 'x' ||
        read(pair[0], &byte, 1) != 1 || byte != 'y' ||
        pthread_join(threads[0], &result) || result != &running)
        return 8;
    if (poll(fds, 2, 2) != 0 || close(pair[1]) ||
        poll(fds, 2, 0) != 1 || !(fds[0].revents & POLLHUP) || close(pair[0]) ||
        poll(fds, 2, 0) != 1 || fds[0].revents != POLLNVAL)
        return 9;
    initial = ciel_dlopen("libcieltls.so");
    dynamic = ciel_dlopen("libcielgd.so");
    owner_ie = ciel_dlsym(initial, "ciel_tls_counter");
    owner_gd = ciel_dlsym(dynamic, "ciel_gd_counter");
    if (!owner_ie || !owner_gd)
        return 10;
    *owner_ie = *owner_gd = 42;
    for (int i = 0; i < 3; i++)
        if (pthread_create(&threads[i], NULL, templates, &threads[i]))
            return 11;
    for (int i = 0; i < 3; i++)
        if (pthread_join(threads[i], &result) || result != &threads[i])
            return 12;
    if (*owner_ie != 42 || *owner_gd != 42 || ciel_dlclose(dynamic) || ciel_dlclose(initial))
        return 13;
    return pthread_mutex_destroy(&mutex) ||
           pthread_cond_destroy(&ready) || sem_destroy(&started);
}
