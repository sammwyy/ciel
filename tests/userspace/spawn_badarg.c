#include <ciel/api.h>

int main(void)
{
    static const char path[] = "/tests/hello.elf";
    const char *args[] = { path };
    const char *invalid[] = { (const char *)0x100000 };
    if (ciel_spawn("/system/docs/README.txt", 1, args) != -1 ||
        ciel_spawn(path, 1, (const char *const *)0x100000) != -1 ||
        ciel_spawn(path, 1, invalid) != -1 ||
        ciel_spawn(path, 17, args) != -1 ||
        ciel_wait(42, (int *)0) != -1)
        return 1;

    static const char message[] = "ring3: invalid spawn arguments rejected\n";
    ciel_write(1, message, sizeof(message) - 1);
    return 0;
}
