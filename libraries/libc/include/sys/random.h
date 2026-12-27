#pragma once
#include <stddef.h>

#define GRND_NONBLOCK 1u
typedef int ssize_t;
/* Short reads are permitted. Errors use negative Ciel status codes. */
ssize_t getrandom(void *buffer, size_t length, unsigned flags);
