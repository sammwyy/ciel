#include <ciel/libc.h>

typedef unsigned (*next_fn)(void);

int main(void)
{
    int chain = ciel_dlopen("libcielchain.so");
    int second = ciel_dlopen("libcielchain.so");
    int state = ciel_dlopen("libcielstate.so");
    next_fn next = (next_fn)ciel_dlsym(chain, "ciel_chain_next");
    unsigned *object = ciel_dlsym(state, "ciel_state_shared_symbol");
    ciel_system_info_t before, after;
    if (ciel_sysinfo(&before) < 0)
        return 1;
    if (chain <= 0 || second != chain || state <= 0 || !next || !object ||
        next() != 9 || ciel_dlclose(chain) != 0 ||
        next() != 10 || ciel_dlclose(second) != 0 ||
        *object != 33 || ciel_dlclose(state) != 0 ||
        ciel_dlsym(state, "ciel_state_pointer") ||
        ciel_dlsym(chain, "ciel_chain_next") ||
        ciel_dlclose(chain) != -1)
        return 1;
    if (ciel_sysinfo(&after) < 0 ||
        after.memory_free_kib < before.memory_free_kib + 8)
        return 1;

    chain = ciel_dlopen("libcielchain.so");
    next = (next_fn)ciel_dlsym(chain, "ciel_chain_next");
    if (chain <= 0 || !next || next() != 9 ||
        ciel_dlclose(chain) != 0)
        return 2;
    const char message[] = "ring3: dlclose released private library state\n";
    ciel_write(1, message, sizeof(message) - 1);
    return 0;
}
