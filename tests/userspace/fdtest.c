#include <ciel/api.h>

int main(int argc, char **argv)
{
    const char *path = argc > 1 ? argv[1] : "/system/docs/README.txt";
    int first = ciel_open(path);
    int second = ciel_open(path);
    char a[8], b[8];
    int ok = first >= 3 && second > first &&
             ciel_read(first, a, sizeof(a)) == (int)sizeof(a) &&
             ciel_read(second, b, sizeof(b)) == (int)sizeof(b);
    for (unsigned i = 0; i < sizeof(a); i++)
        if (a[i] != b[i])
            ok = 0;
    char rest[512];
    ok = ok && ciel_read(first, rest, sizeof(rest)) > 0 &&
         ciel_read(first, rest, sizeof(rest)) == 0 &&
         ciel_write(first, "x", 1) == -1;
    ok = ok && ciel_close(first) == 0 &&
         ciel_read(first, rest, sizeof(rest)) == -1 &&
         ciel_close(second) == 0 &&
         ciel_open("/not-found") == -1;

    if (!ok)
        return 1;
    static const char message[] = "ring3: independent file descriptors\n";
    ciel_write(1, message, sizeof(message) - 1);
    return 0;
}
