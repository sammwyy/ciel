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
    if (argc != 2)
        return 1;
    const char *error = NULL;
    ciel_http_options_t options = {.url = argv[1], .body = consume};
    if (ciel_http_fetch(&options, &error) >= 0 || !error)
        return 2;
    unsigned count = 0;
    options.context = &count;
    if (ciel_http_fetch(&options, &error) != 200 || error || count != 8)
        return 3;
    return 76;
}
