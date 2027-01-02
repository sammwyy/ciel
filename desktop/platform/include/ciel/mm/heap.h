#ifndef CIEL_R3_HEAP_H
#define CIEL_R3_HEAP_H

#include <stdlib.h>

#define kmalloc(n)      malloc(n)
#define kcalloc(c, s)   calloc((c), (s))
#define krealloc(p, n)  realloc((p), (n))
#define kfree(p)        free(p)

#endif
