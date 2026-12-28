#include <dlfcn.h>
#include <math.h>

int main(void)
{
    void *h = dlopen("libmath.so.1", RTLD_NOW);
    double (*root)(double) = dlsym(h, "sqrt");
    if (!root || root(81) != 9 || dlclose(h))
        return 1;
    int exponent;
    double integer;
    if (sqrt(fabs(-25)) != 5 || !isnan(sqrt(-1)) || !isinf(log(0)) ||
        fabs(sin(1e20) + 0.6452512852657808) > 1e-14 ||
        fabs(cos(M_PI) + 1) > 1e-14 || fabs(pow(2, -4) - 0.0625) > 1e-14 ||
        fabs(log(exp(3.5)) - 3.5) > 1e-14 || hypot(3, 4) != 5 ||
        floor(-1.25) != -2 || fmod(-13, 5) != -3 ||
        modf(-1.5, &integer) != -0.5 || integer != -1 ||
        frexp(16, &exponent) != 0.5 || exponent != 5)
        return 2;
    return 0;
}
