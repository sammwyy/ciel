#include <fcntl.h>
#include "box.h"

int cmd_cat(int argc, char **argv)
{
    int status = 0;
    for (int i = 1; i < argc || i == 1; i++) {
        int fd = i == argc || eq(argv[i], "-") ? STDIN_FILENO : open(argv[i], O_RDONLY);
        if (fd < 0) {
            status = error("cat: cannot open", argv[i]);
            continue;
        }
        char buffer[1024];
        int count;
        while ((count = read(fd, buffer, sizeof(buffer))) > 0) {
            if (!write_all(1, buffer, count))
                return 1;
        }
        if (fd)
            close(fd);
        if (count < 0)
            return error("cat", "read failed");
    }
    return status;
}
