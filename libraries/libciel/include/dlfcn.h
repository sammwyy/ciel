#ifndef CIEL_DLFCN_H
#define CIEL_DLFCN_H
#define RTLD_NOW 2
#define RTLD_LOCAL 0
void *dlopen(const char *name, int mode);
void *dlsym(void *handle, const char *symbol);
int dlclose(void *handle);
#endif
