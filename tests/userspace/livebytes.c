#include <ciel/api.h>

int main(int argc, char **argv)
{
    (void)argv;
    int fd = ciel_open("/system/optional.bin");
    if (argc == 1)
        return fd >= 0;
    if (fd < 0)
        return 2;
    uint8_t buf[1024];
    for (unsigned offset = 0; offset < 16 * 1024 * 1024; offset += sizeof(buf)) {
        if (ciel_read(fd, buf, sizeof(buf)) != sizeof(buf))
            return 3;
        for (unsigned i = 0; i < sizeof(buf); i++)
            if (buf[i] != (uint8_t)(i + offset / sizeof(buf)))
                return 4;
    }
    return ciel_read(fd, buf, 1) != 0 || ciel_close(fd);
}
