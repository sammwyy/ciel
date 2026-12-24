#include <ciel/libc.h>

extern unsigned ciel_chain_next(void);
extern unsigned ciel_chain_object_next(void);
extern unsigned ciel_chain_initial_value(void);

typedef unsigned *(*state_pointer_t)(void);

int main(void)
{
    int handle = ciel_dlopen("libcielstate.so");
    state_pointer_t state = (state_pointer_t)ciel_dlsym(
        handle, "ciel_state_pointer");
    unsigned *object = ciel_dlsym(handle, "ciel_state_shared_symbol");
    if (handle <= 0 || !state || ciel_chain_initial_value() != 8 ||
        *state() != 8 || ciel_chain_next() != 9 ||
        *state() != 9 || ciel_chain_next() != 10 || *state() != 10 ||
        !object || *object != 30 ||
        ciel_chain_object_next() != 31 || *object != 31 ||
        ciel_dlclose(handle) != 0 ||
        ciel_dlsym(handle, "ciel_state_pointer") ||
        ciel_chain_next() != 11 || *state() != 11)
        return 1;
    const char message[] = "ring3: chained libraries keep private state\n";
    ciel_write(1, message, sizeof(message) - 1);
    return 0;
}
