#include <ciel/api.h>
#include <dlfcn.h>

void *dlopen(const char *name, int mode)
{
    int h = name && mode == RTLD_NOW ? ciel_dlopen(name) : -1;
    return h > 0 ? (void *)h : 0;
}

void *dlsym(void *handle, const char *symbol)
{
    return symbol ? ciel_dlsym((int)handle, symbol) : 0;
}

int dlclose(void *handle)
{
    return ciel_dlclose((int)handle);
}
