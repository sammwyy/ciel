#pragma once
#include <stddef.h>
/* GCC's x86 intrinsics declare unused inline allocation wrappers. */
void *malloc(size_t);
void free(void *);
