/* Desktop environment entry point. */
#ifndef CIEL_DESKTOP_H
#define CIEL_DESKTOP_H

#include <ciel/kernel.h>
#include <ciel/types.h>

void desktop_start(void);
bool desktop_step(void *context);

/* Paints a farewell screen and then resets or powers off the machine. */
NORETURN void desktop_shutdown(bool reboot);

#endif /* CIEL_DESKTOP_H */
