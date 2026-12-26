#include <math.h>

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
