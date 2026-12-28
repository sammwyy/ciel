#include <signal.h>
#include <stdlib.h>
#include <unistd.h>
#include "internal.h"

typedef void (*callback_t)(void);

/* The initial stack lives until process teardown, even after pthread_exit.
 * Static code, DSOs and workers share this record without a new data page. */
typedef struct {
    callback_t const *first, *last;
    unsigned count, lock;
    callback_t handlers[32];
} runtime_t;

static runtime_t *runtime(void)
{
    return (runtime_t *)__tcb()[CIEL_TLS_RUNTIME_WORD];
}

static void lock(runtime_t *rt)
{
    while (__atomic_exchange_n(&rt->lock, 1, __ATOMIC_ACQUIRE))
        invoke(CIEL_SYS_YIELD, 0, 0, 0);
}

int atexit(callback_t callback)
{
    runtime_t *rt = runtime();
    if (!rt || !callback)
        return -1;
    lock(rt);
    int full = rt->count == sizeof(rt->handlers) / sizeof(rt->handlers[0]);
    if (!full)
        rt->handlers[rt->count++] = callback;
    __atomic_store_n(&rt->lock, 0, __ATOMIC_RELEASE);
    return full ? -1 : 0;
}

_Noreturn void _exit(int status)
{
    invoke(CIEL_SYS_EXIT, status, 0, 0);
    __builtin_unreachable();
}

_Noreturn void _Exit(int status) { _exit(status); }
_Noreturn void abort(void)
{
    raise(SIGABRT);
    _exit(134);
}

_Noreturn void exit(int status)
{
    runtime_t *rt = runtime();
    if (rt) {
        for (;;) {
            lock(rt);
            callback_t callback = rt->count ? rt->handlers[--rt->count] : NULL;
            __atomic_store_n(&rt->lock, 0, __ATOMIC_RELEASE);
            if (!callback)
                break;
            callback();
        }
        while (rt->last != rt->first)
            (*--rt->last)();
    }
    int callback;
    while ((callback = invoke(CIEL_SYS_DL_FINI_NEXT, 0, 0, 0)) > 0)
        ((callback_t)callback)();
    _exit(status);
}

#ifndef __PIC__
extern int main(int argc, char **argv);
extern callback_t const __init_array_start[], __init_array_end[];
extern callback_t const __fini_array_start[], __fini_array_end[];

_Noreturn void __libc_start(int argc, char **argv)
{
    runtime_t rt = {.first = __fini_array_start, .last = __fini_array_end};
    __tcb()[CIEL_TLS_RUNTIME_WORD] = (uintptr_t)&rt;
    int callback;
    while ((callback = invoke(CIEL_SYS_DL_INIT_NEXT, 0, 0, 0)) > 0)
        ((callback_t)callback)();
    for (callback_t const *p = __init_array_start; p != __init_array_end; p++)
        (*p)();
    exit(main(argc, argv));
}
#endif
