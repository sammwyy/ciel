#ifndef CIEL_TTY_H
#define CIEL_TTY_H

#include <ciel/types.h>

void tty_start(const char *warning, bool allow_desktop);
/* Returns true when the shell requests the graphical desktop. */
bool tty_step(void *context);

#endif /* CIEL_TTY_H */
