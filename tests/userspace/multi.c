#include <ciel/api.h>

int main(void)
{
    static const char path[] = "/tests/hello.elf";
    const char *args[] = { path };
    if (ciel_chdir("/tests"))
        return 1;
    int first = ciel_spawn("./hello", 1, args);
    int second = ciel_spawn("../tests/hello.elf", 1, args);
    if (first <= 0 || second <= first)
        return 1;

    int second_status, first_status;
    if (ciel_wait(second, &second_status) != second ||
        ciel_wait(first, &first_status) != first ||
        first_status != 17 || second_status != 17)
        return 1;
    static const char message[] = "ring3: both children collected\n";
    ciel_write(1, message, sizeof(message) - 1);
    return 0;
}
