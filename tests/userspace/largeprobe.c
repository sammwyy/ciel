#include <ciel/libc.h>

typedef unsigned (*next_fn)(void);

int main(void)
{
    int handle = ciel_dlopen("libciellarge.so");
    next_fn next = (next_fn)ciel_dlsym(handle, "ciel_large_next");
    if (handle < 1 || !next || next() != 10 || next() != 11 ||
        ciel_dlclose(handle) != 0)
        return 1;
    handle = ciel_dlopen("libciellarge.so");
    next = (next_fn)ciel_dlsym(handle, "ciel_large_next");
    if (handle < 1 || !next || next() != 10 ||
        ciel_dlclose(handle) != 0)
        return 2;
    const char message[] = "ring3: large library keeps private data\n";
    ciel_write(1, message, sizeof(message) - 1);
    return 0;
}
