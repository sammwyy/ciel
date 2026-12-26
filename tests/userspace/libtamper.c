#include <stdint.h>
#include <ciel/api.h>

int main(void)
{
    int handle = ciel_dlopen("libcielbmp.so.1");
    uint8_t *code = ciel_dlsym(handle, "ciel_bmp_decode");
    if (handle <= 0 || !code)
        return 1;
    *(volatile uint8_t *)code = 0xc3;
    return 2;
}
