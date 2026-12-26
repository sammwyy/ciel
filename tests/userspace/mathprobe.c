#include <dlfcn.h>
#include <math.h>

int main(void)
{
    void *h = dlopen("libmath.so.1", RTLD_NOW);
    double (*root)(double) = dlsym(h, "sqrt");
    if (!root || root(81) != 9 || dlclose(h))
        return 1;
    return sqrt(fabs(-25)) != 5;
}
