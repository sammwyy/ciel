#include <stdlib.h>
#include "math_port/scan_port.h"

static long double parse(const char *s, char **end, int precision)
{
    scan_t scan = {s, s};
    long double result = __floatscan(&scan, precision, 1);
    if (end)
        *end = (char *)scan.cursor;
    return result;
}

float strtof(const char *s, char **end) { return parse(s, end, 0); }
double strtod(const char *s, char **end) { return parse(s, end, 1); }
long double strtold(const char *s, char **end) { return parse(s, end, 2); }
double atof(const char *s) { return strtod(s, NULL); }
