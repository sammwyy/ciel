#include <ciel/api.h>

int main(void)
{
    char name[] = "libtiny0.so.1";
    int handle[14];
    for (unsigned i = 0; i < 14; i++) {
        name[7] = "0123456789abcd"[i];
        handle[i] = ciel_dlopen(name);
        unsigned (*next)(void) = ciel_dlsym(handle[i], "ciel_state_next");
        if (!next || next() != 8)
            return 1;
    }
    int tls = ciel_dlopen("libcieltls.so");
    unsigned (*next)(void) = ciel_dlsym(tls, "ciel_tls_next");
    if (!next || next() != 6 || ciel_dlopen("libtiny0.so.2") != -1)
        return 2;
    for (unsigned i = 0; i < 14; i++)
        if (ciel_dlclose(handle[i]))
            return 3;
    return ciel_dlclose(tls);
}
