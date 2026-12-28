#include <ciel/http.h>
#include <ciel/string.h>

static int consume(void *ctx, const void *data, unsigned bytes)
{
    unsigned *at = ctx;
    const char expected[] = "One\nTwo\n";
    if (!ctx || bytes > sizeof(expected) - 1 - *at || memcmp(data, expected + *at, bytes))
        return -1;
    *at += bytes;
    return 0;
}

int main(int argc, char **argv)
{
    if (argc != 2 && argc != 3)
        return 1;
    const char *error = NULL;
    ciel_http_options_t options = {.url = argv[1], .body = consume};
    if (argc == 3) {
        unsigned bytes = 0;
        options.context = &bytes;
        const char *paths[] = {"/two"};
        int result = !strcmp(argv[2], "batch") ?
            ciel_http_batch(&options, paths, 1, &error) : ciel_http_download(&options, 64, &error);
        if (!strcmp(argv[2], "changed"))
            return result < 0 && error && bytes == 4 ? 76 : 8;
        return result == 200 && !error && bytes == 8 ? 76 : 7;
    }
    if (ciel_http_fetch(&options, &error) >= 0 || !error)
        return 2;
    unsigned count = 0;
    options.context = &count;
    if (ciel_http_fetch(&options, &error) != 200 || error || count != 8)
        return 3;
    const ciel_http_range_t parts[] = {{4, 7}, {0, 3}};
    count = 0;
    if (ciel_http_ranges(&options, parts, 2, &error) != 206 || error || count != 8)
        return 4;
    count = 0;
    if (ciel_http_ranges(&options, parts, 2, &error) != -1 || !error || count != 4)
        return 5;
    return 76;
}
