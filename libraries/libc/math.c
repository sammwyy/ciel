#include <math.h>

long lrint(double x)
{
    long result;
    __asm__ volatile("fistpl %0" : "=m"(result) : "t"(x) : "st");
    return result;
}

double acosh(double x)
{
    if (x < 1)
        return NAN;
    if (x > 0x1p28)
        return log(x) + M_LN2;
    return log1p((x - 1) + sqrt((x - 1) * (x + 1)));
}

double asinh(double x)
{
    double a = fabs(x);
    if (a < 0x1p-28)
        return x;
    double r = a > 0x1p28 ? log(a) + M_LN2 :
               log1p(a + a * a / (1 + sqrt(1 + a * a)));
    return copysign(r, x);
}

double atanh(double x)
{
    double a = fabs(x);
    if (a > 1)
        return NAN;
    if (a == 1)
        return copysign(INFINITY, x);
    return a < 0x1p-28 ? x : copysign(0.5 * log1p(2 * a / (1 - a)), x);
}

double fabs(double x)
{
    return __builtin_fabs(x);
}

double sqrt(double x)
{
    double root;
    __asm__("fsqrt" : "=t"(root) : "0"(x));
    return root;
}
