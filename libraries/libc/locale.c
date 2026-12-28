#include <limits.h>
#include <locale.h>
#include <string.h>

struct lconv *localeconv(void)
{
    static struct lconv locale = {
        ".", "", "", "", "", "", "", "", "", "",
        CHAR_MAX, CHAR_MAX, CHAR_MAX, CHAR_MAX, CHAR_MAX, CHAR_MAX, CHAR_MAX,
        CHAR_MAX, CHAR_MAX, CHAR_MAX, CHAR_MAX, CHAR_MAX, CHAR_MAX, CHAR_MAX
    };
    return &locale;
}

char *setlocale(int category, const char *name)
{
    if (category < LC_ALL || category > LC_TIME ||
        (name && *name && strcmp(name, "C") && strcmp(name, "POSIX")))
        return NULL;
    return "C";
}

int strcoll(const char *a, const char *b)
{
    return strcmp(a, b);
}
