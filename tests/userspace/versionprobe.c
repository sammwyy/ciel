#include <ciel/libc.h>

extern unsigned version_one(void);
extern unsigned version_two(void);
__asm__(".symver version_one,ciel_versioned@CIEL_1");
__asm__(".symver version_two,ciel_versioned@CIEL_2");

int main(void)
{
    if (version_one() != 101 || version_two() != 202)
        return 1;
    int handle = ciel_dlopen("libcielversioned.so");
    unsigned (*default_version)(void) =
        ciel_dlsym(handle, "ciel_versioned");
    unsigned (*old_version)(void) =
        ciel_dlvsym(handle, "ciel_versioned", "CIEL_1");
    unsigned (*new_version)(void) =
        ciel_dlvsym(handle, "ciel_versioned", "CIEL_2");
    if (handle < 1 || !default_version || default_version() != 202 ||
        !old_version || old_version() != 101 ||
        !new_version || new_version() != 202 ||
        ciel_dlvsym(handle, "ciel_versioned", "CIEL_3") ||
        ciel_dlclose(handle) != 0)
        return 2;
    const char message[] = "ring3: versioned ELF imports resolve correctly\n";
    ciel_write(1, message, sizeof(message) - 1);
    return 0;
}
