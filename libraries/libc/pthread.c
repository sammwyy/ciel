#include <limits.h>
#include <pthread.h>
#include <sched.h>
#include <semaphore.h>
#include <sys/mman.h>
#include "internal.h"

#define PAGE_BYTES 4096u
#define STACK_BYTES (64u * 1024u + PAGE_BYTES) /* Includes the low guard. */
#define TCB_OFFSET (STACK_BYTES + PAGE_BYTES - CIEL_TLS_TCB_BYTES)

pthread_t pthread_self(void)
{
    return (pthread_t)__tcb();
}

int pthread_equal(pthread_t a, pthread_t b) { return a == b; }
int sched_yield(void) { return invoke(CIEL_SYS_YIELD, 0, 0, 0); }

_Noreturn void pthread_exit(void *result)
{
    invoke(CIEL_SYS_THREAD_EXIT, (uintptr_t)result, 0, 0);
    __builtin_unreachable();
}

static _Noreturn void run(void *(*start)(void *), void *arg)
{
    pthread_exit(start(arg));
}

int pthread_create(pthread_t *thread, const pthread_attr_t *attr,
                   void *(*start)(void *), void *arg)
{
    if (attr)
        return ENOTSUP;
    if (!start || !thread)
        return EINVAL;
    uintptr_t stack = invoke(CIEL_SYS_MAP, STACK_BYTES + PAGE_BYTES,
                             CIEL_MAP_PRIVATE_WRITE | CIEL_MAP_STACK_GUARD, 0);
    if (!stack)
        return EAGAIN;
    uintptr_t tls = stack + TCB_OFFSET;
    *(uintptr_t *)tls = tls;
    ((uintptr_t *)tls)[CIEL_TLS_RUNTIME_WORD] = __tcb()[CIEL_TLS_RUNTIME_WORD];
    /* i386 cdecl entry: ESP+4 is 16-byte aligned. No return into the creator. */
    uintptr_t *sp = (uintptr_t *)(stack + STACK_BYTES) - 5;
    sp[0] = 0;
    sp[1] = (uintptr_t)start;
    sp[2] = (uintptr_t)arg;
    int result = invoke(CIEL_SYS_THREAD_CREATE, (uintptr_t)run, (uintptr_t)sp, tls);
    if (result) {
        munmap((void *)stack, STACK_BYTES + PAGE_BYTES);
        return result == CIEL_ERR_UNSUPPORTED ? ENOTSUP : EAGAIN;
    }
    *thread = tls;
    return 0;
}

int pthread_join(pthread_t thread, void **result)
{
    if (thread == pthread_self())
        return EDEADLK;
    int rc = invoke(CIEL_SYS_THREAD_JOIN, thread, (uintptr_t)result, 0);
    if (rc)
        return rc == CIEL_ERR_NOT_FOUND ? ESRCH : EINVAL;
    munmap((void *)(thread - TCB_OFFSET), STACK_BYTES + PAGE_BYTES);
    return 0;
}

static int wait_word(unsigned *word, unsigned expected)
{
    int rc = invoke(CIEL_SYS_WAIT_WORD, (uintptr_t)word, expected, 0);
    return !rc || rc == CIEL_AGAIN ? 0 : rc == CIEL_ERR_NO_MEMORY ? ENOMEM : EINVAL;
}

static void notify(unsigned *word, int one)
{
    invoke(CIEL_SYS_WAKE_WORD, (uintptr_t)word, one, 0);
}

int pthread_mutex_init(pthread_mutex_t *m, const pthread_mutexattr_t *attr)
{
    if (attr)
        return ENOTSUP;
    m->state = 0;
    return 0;
}

int pthread_mutex_destroy(pthread_mutex_t *m)
{
    return __atomic_load_n(&m->state, __ATOMIC_RELAXED) ? EBUSY : 0;
}

int pthread_mutex_trylock(pthread_mutex_t *m)
{
    unsigned expected = 0;
    return __atomic_compare_exchange_n(&m->state, &expected, 1, 0,
                                        __ATOMIC_ACQUIRE, __ATOMIC_RELAXED) ? 0 : EBUSY;
}

int pthread_mutex_lock(pthread_mutex_t *m)
{
    if (!pthread_mutex_trylock(m))
        return 0;
    /* State 2 carries the wake obligation across handoffs. The kernel
     * compares and parks in the same BSP turn, so unlock cannot be lost. */
    while (__atomic_exchange_n(&m->state, 2, __ATOMIC_ACQUIRE)) {
        int rc = wait_word(&m->state, 2);
        if (rc)
            return rc;
    }
    return 0;
}

int pthread_mutex_unlock(pthread_mutex_t *m)
{
    if (__atomic_exchange_n(&m->state, 0, __ATOMIC_RELEASE) == 2)
        notify(&m->state, 1);
    return 0;
}

int pthread_cond_init(pthread_cond_t *cond, const pthread_condattr_t *attr)
{
    if (attr)
        return ENOTSUP;
    cond->sequence = 0;
    return 0;
}

int pthread_cond_destroy(pthread_cond_t *cond) { (void)cond; return 0; }

int pthread_cond_wait(pthread_cond_t *cond, pthread_mutex_t *m)
{
    unsigned seq = __atomic_load_n(&cond->sequence, __ATOMIC_ACQUIRE);
    pthread_mutex_unlock(m);
    int rc = wait_word(&cond->sequence, seq);
    int lock = pthread_mutex_lock(m);
    return lock ? lock : rc;
}

int pthread_cond_timedwait(pthread_cond_t *cond, pthread_mutex_t *m, const struct timespec *until)
{
    if ((unsigned long)until->tv_nsec >= 1000000000)
        return EINVAL;
    unsigned seq = __atomic_load_n(&cond->sequence, __ATOMIC_ACQUIRE);
    struct timespec now;
    if (clock_gettime(CLOCK_REALTIME, &now))
        return EINVAL;
    uint64_t ms = 0;
    if (until->tv_sec > now.tv_sec ||
        (until->tv_sec == now.tv_sec && until->tv_nsec > now.tv_nsec)) {
        uint64_t delta = (uint64_t)until->tv_sec - now.tv_sec;
        int64_t ns = until->tv_nsec - now.tv_nsec;
        ms = delta >= UINT64_MAX / 1000 ? UINT64_MAX : delta * 1000 +
             (ns >= 0 ? (ns + 999999) / 1000000 : ns / 1000000);
    }
    pthread_mutex_unlock(m);
    int rc = CIEL_ERR_TIMEOUT;
    while (ms && rc == CIEL_ERR_TIMEOUT) {
        unsigned part = ms > UINT_MAX ? UINT_MAX : (unsigned)ms;
        rc = invoke(CIEL_SYS_WAIT_WORD, (uintptr_t)&cond->sequence, seq, part);
        ms -= part;
    }
    int lock = pthread_mutex_lock(m);
    if (lock)
        return lock;
    if (rc == CIEL_ERR_TIMEOUT)
        return ETIMEDOUT;
    return !rc || rc == CIEL_AGAIN ? 0 : rc == CIEL_ERR_NO_MEMORY ? ENOMEM : EINVAL;
}

static int signal_cond(pthread_cond_t *cond, int one)
{
    __atomic_fetch_add(&cond->sequence, 1, __ATOMIC_RELEASE);
    notify(&cond->sequence, one);
    return 0;
}

int pthread_cond_signal(pthread_cond_t *cond) { return signal_cond(cond, 1); }
int pthread_cond_broadcast(pthread_cond_t *cond) { return signal_cond(cond, 0); }

int sem_init(sem_t *sem, int shared, unsigned value)
{
    if (shared || value > INT_MAX) {
        errno = shared ? ENOTSUP : EINVAL;
        return -1;
    }
    sem->value = value;
    return 0;
}

int sem_destroy(sem_t *sem) { (void)sem; return 0; }

static int take(sem_t *sem, int block)
{
    for (;;) {
        unsigned n = __atomic_load_n(&sem->value, __ATOMIC_RELAXED);
        if (n) {
            if (__atomic_compare_exchange_n(&sem->value, &n, n - 1, 0,
                                            __ATOMIC_ACQUIRE, __ATOMIC_RELAXED))
                return 0;
        } else {
            int rc = block ? wait_word(&sem->value, 0) : EAGAIN;
            if (rc) {
                errno = rc;
                return -1;
            }
        }
    }
}

int sem_wait(sem_t *sem) { return take(sem, 1); }
int sem_trywait(sem_t *sem) { return take(sem, 0); }

int sem_post(sem_t *sem)
{
    unsigned n = __atomic_load_n(&sem->value, __ATOMIC_RELAXED);
    do {
        if (n == INT_MAX) {
            errno = EOVERFLOW;
            return -1;
        }
    } while (!__atomic_compare_exchange_n(&sem->value, &n, n + 1, 0,
                                           __ATOMIC_RELEASE, __ATOMIC_RELAXED));
    notify(&sem->value, 1);
    return 0;
}

int sem_getvalue(sem_t *sem, int *value)
{
    *value = __atomic_load_n(&sem->value, __ATOMIC_RELAXED);
    return 0;
}
