#ifndef CIEL_R3_CONSOLE_H
#define CIEL_R3_CONSOLE_H

#include <ciel/types.h>
static inline bool console_active(void) { return false; }
static inline void console_printf(const char *fmt, ...) { (void)fmt; }

#endif
