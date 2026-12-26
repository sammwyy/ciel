#include <ciel/libc.h>

int main(void)
{
    int handle = ciel_dlopen("libcielversionconsumer.so");
    unsigned (*consume)(void) = ciel_dlsym(handle, "ciel_version_consume");
    if (handle < 1 || !consume || consume() != 101 ||
        ciel_dlclose(handle) != 0)
        return 1;
    const char message[] = "ring3: versioned library dependency works\n";
    ciel_write(1, message, sizeof(message) - 1);
    return 0;
}
