#include "box.h"

int cmd_cat(int argc, char **argv)
{
    for (int i = 1; i < argc || i == 1; i++) {
        int fd = i == argc || eq(argv[i], "-") ? 0 : ciel_open(argv[i]);
        if (fd < 0)
            return error("cat: cannot open", argv[i]);
        char buffer[1024];
        int count;
        while ((count = ciel_read(fd, buffer, sizeof(buffer))) > 0) {
            if (!write_all(1, buffer, count))
                return 1;
        }
        if (fd)
            ciel_close(fd);
        if (count < 0)
            return error("cat", "read failed");
    }
    return 0;
}
