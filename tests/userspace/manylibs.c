#include <ciel/api.h>
#include <ciel/string.h>

static unsigned report(const char *stage)
{
    ciel_system_info_t info;
    char number[11];
    if (ciel_sysinfo(&info) < 0)
        return 0;
    ciel_u32(number, info.memory_free_kib);
    ciel_write(1, stage, strlen(stage));
    ciel_write(1, number, strlen(number));
    ciel_write(1, " KiB free\n", 10);
    return info.memory_free_kib;
}

int main(void)
{
    char name[] = "libtiny0.so.1";
    int handle[14];
    unsigned before = report("before: ");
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
    unsigned during = report("mapped: ");
    for (unsigned i = 0; i < 14; i++)
        if (ciel_dlclose(handle[i]))
            return 3;
    if (ciel_dlclose(tls))
        return 4;
    unsigned after = report("closed: ");
    int fresh = ciel_dlopen("libtiny0.so.1");
    if (fresh < 1 || ciel_dlsym(handle[0], "ciel_state_next") || ciel_dlclose(fresh))
        return 5;
    return before <= during || after <= during;
}
