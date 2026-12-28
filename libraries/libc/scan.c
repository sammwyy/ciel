#include <ctype.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>

/* String fields and integers, including suppression and bounded widths. */
int vsscanf(const char *s, const char *format, va_list args)
{
    const char *start = s;
    int assigned = 0, matched = 0;
    while (*format) {
        char c = *format++;
        if (isspace(c)) {
            while (isspace(*s))
                s++;
            continue;
        }
        if (c != '%' || *format == '%') {
            if (!*s)
                goto exhausted;
            if (*s++ != c)
                break;
            if (c == '%')
                format++;
            continue;
        }
        int skip = *format == '*';
        format += skip;
        unsigned width = 0;
        while (isdigit(*format)) {
            unsigned digit = *format++ - '0';
            if (width > (UINT_MAX - digit) / 10)
                return assigned;
            width = width * 10 + digit;
        }
        int length = 0;
        if (*format == 'h' || *format == 'l') {
            char mod = *format++;
            length = mod == 'h' ? -1 : 1;
            if (*format == mod) {
                format++;
                length *= 2;
            }
        } else if (*format == 'z') {
            format++;
            length = 1;
        }
        c = *format++;
        if (!c)
            break;
        if (c != 'c' && c != 'n')
            while (isspace(*s))
                s++;
        if (!*s && c != 'n')
            goto exhausted;
        if (!width)
            width = c == 'c' ? 1 : UINT_MAX;
        if (c == 'c' || c == 's') {
            if (length)
                break;
            const char *field = s;
            while (width && *s && (c == 'c' || !isspace(*s))) {
                s++;
                width--;
            }
            if (c == 'c' && width)
                goto exhausted;
            if (!skip) {
                char *out = va_arg(args, char *);
                memcpy(out, field, s - field);
                if (c == 's')
                    out[s - field] = 0;
                assigned++;
            }
            matched++;
            continue;
        }
        unsigned long long v = 0;
        if (c == 'n')
            v = s - start;
        else {
            if (!strchr("diuoxX", c))
                break;
            int negative = *s == '-';
            if (negative || *s == '+') {
                s++;
                width--;
            }
            unsigned base = c == 'o' ? 8 : c == 'x' || c == 'X' ? 16 : 10;
            if (c == 'i' && width && *s == '0')
                base = 8;
            if ((base == 16 || c == 'i') && width >= 3 && s[0] == '0' &&
                tolower(s[1]) == 'x' && isxdigit(s[2])) {
                s += 2;
                width -= 2;
                base = 16;
            }
            const char *digits = s;
            while (width && isxdigit(*s)) {
                unsigned d = isdigit(*s) ? *s - '0' : tolower(*s) - 'a' + 10;
                if (d >= base)
                    break;
                v = v * base + d;
                width--;
                s++;
            }
            if (digits == s)
                break;
            if (negative)
                v = -v;
        }
        matched++;
        if (skip)
            continue;
        int sign = c == 'd' || c == 'i' || c == 'n';
#define STORE(type) do { if (sign) *va_arg(args, signed type *) = v; \
                         else *va_arg(args, unsigned type *) = v; } while (0)
        switch (length) {
        case -2: STORE(char); break;
        case -1: STORE(short); break;
        case 1: STORE(long); break;
        case 2: STORE(long long); break;
        default: STORE(int); break;
        }
#undef STORE
        if (c != 'n')
            assigned++;
    }
    return assigned;
exhausted:
    return matched ? assigned : EOF;
}

int sscanf(const char *s, const char *format, ...)
{
    va_list args;
    va_start(args, format);
    int n = vsscanf(s, format, args);
    va_end(args);
    return n;
}
