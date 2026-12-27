#include <ciel/api.h>
#include <ciel/media.h>
#include <ciel/string.h>

static const char *local_path(char *s, int pls)
{
    if (!strncmp(s, "\xef\xbb\xbf", 3))
        s += 3;
    if (pls) {
        const char *prefix = "file";
        while (*prefix)
            if ((*s++ | 32) != *prefix++)
                return NULL;
        if (*s < '0' || *s > '9')
            return NULL;
        while (*s >= '0' && *s <= '9')
            s++;
        if (*s++ != '=')
            return NULL;
    }
    return *s && *s != '#' && !strstr(s, "://") ? s : NULL;
}

int ciel_playlist_read(int fd, const char *directory, int pls, ciel_playlist_fn entry, void *ctx)
{
    if (!directory || *directory != '/' || !entry)
        return -1;
    char data[512], line[CIEL_PATH_MAX + 24], path[CIEL_PATH_MAX];
    unsigned used = 0, bytes = 0;
    int count = 0;
    for (;;) {
        int n = ciel_read(fd, data, sizeof(data));
        if (n < 0 || (bytes += n) > 1024 * 1024)
            return -1;
        for (int i = 0; i < (n ? n : 1); i++) {
            char ch = n ? data[i] : '\n';
            if (ch != '\n' && ch != '\r') {
                if (!ch)
                    used = sizeof(line);
                else if (used < sizeof(line))
                    line[used++] = ch;
                continue;
            }
            if (used && used < sizeof(line)) {
                line[used] = 0;
                const char *name = local_path(line, pls);
                if (name && !ciel_path_join(directory, name, path, sizeof(path))) {
                    count++;
                    if (entry(ctx, path))
                        return count;
                }
            }
            used = 0;
        }
        if (!n)
            return count;
    }
}
