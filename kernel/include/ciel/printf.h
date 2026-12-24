/* Minimal printf-style formatting used across the kernel. */
#ifndef CIEL_PRINTF_H
#define CIEL_PRINTF_H

#include <ciel/kernel.h>
#include <ciel/types.h>

int kvsnprintf(char *buf, size_t size, const char *fmt, va_list ap);
int ksnprintf(char *buf, size_t size, const char *fmt, ...) PRINTFLIKE(3, 4);

#endif /* CIEL_PRINTF_H */
