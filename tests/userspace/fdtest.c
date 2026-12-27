#include <ciel/api.h>

int main(int argc, char **argv)
{
    const char *path = argc > 1 ? argv[1] : "/system/docs/README.txt";
    int first = ciel_open(path);
    int second = ciel_open(path);
    ciel_dirent_t info;
    char a[8], b[8];
    if (first < 3 || second <= first || ciel_stat(path, &info) != 1 ||
        ciel_read(first, a, sizeof(a)) != (int)sizeof(a))
        return 1;
    char rest[512];
    uint64_t total = sizeof(a);
    int n;
    while ((n = ciel_read(first, rest, sizeof(rest))) > 0)
        total += n;
    if (n < 0 || total != info.size || ciel_read(second, b, sizeof(b)) != (int)sizeof(b))
        return 2;
    for (unsigned i = 0; i < sizeof(a); i++)
        if (a[i] != b[i])
            return 3;
    int ok = ciel_read(first, rest, sizeof(rest)) == 0 &&
             ciel_write(first, "x", 1) == CIEL_ERR_ACCESS;
    ok = ok && ciel_close(first) == 0 &&
         ciel_read(first, rest, sizeof(rest)) == CIEL_ERR_BAD_DESCRIPTOR &&
         ciel_close(second) == 0 &&
         ciel_open("/not-found") == CIEL_ERR_NOT_FOUND;

    if (!ok)
        return 1;
    static const char message[] = "ring3: independent file descriptors\n";
    ciel_write(1, message, sizeof(message) - 1);
    return 0;
}
