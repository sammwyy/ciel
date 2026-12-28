#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <stdlib.h>

static unsigned long number(const char *s, char **end, int base, int sign)
{
    if (end)
        *end = (char *)s;
    if (base && (base < 2 || base > 36)) {
        errno = EINVAL;
        return 0;
    }
    while (isspace(*s))
        s++;
    int negative = *s == '-';
    if (negative || *s == '+')
        s++;
    if ((!base || base == 16) && s[0] == '0' && tolower(s[1]) == 'x' && isxdigit(s[2])) {
        s += 2;
        base = 16;
    }
    if (!base)
        base = *s == '0' ? 8 : 10;
    unsigned long limit = sign ? (unsigned long)LONG_MAX + negative : ULONG_MAX;
    unsigned long value = 0;
    int overflow = 0;
    while (isalnum(*s)) {
        int digit = isdigit(*s) ? *s - '0' : tolower(*s) - 'a' + 10;
        if (digit >= base)
            break;
        if (value > (limit - digit) / base)
            overflow = 1;
        value = value * base + digit;
        s++;
        if (end)
            *end = (char *)s;
    }
    if (overflow) {
        errno = ERANGE;
        return sign && negative ? -limit : limit;
    }
    return negative ? -value : value;
}

long strtol(const char *s, char **end, int base) { return number(s, end, base, 1); }
unsigned long strtoul(const char *s, char **end, int base) { return number(s, end, base, 0); }
int atoi(const char *s) { return strtol(s, NULL, 10); }
long atol(const char *s) { return strtol(s, NULL, 10); }
int abs(int n) { return n < 0 ? -n : n; }
long labs(long n) { return n < 0 ? -n : n; }
