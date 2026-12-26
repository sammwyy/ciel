#include <ciel/libc.h>

int main(void)
{
    static const char message[] = "ring3: spinner started\n";
    ciel_write(1, message, sizeof(message) - 1);
    for (;;)
        __asm__ volatile("pause" : : : "memory");
}
