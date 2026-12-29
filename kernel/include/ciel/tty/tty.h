#ifndef CIEL_TTY_H
#define CIEL_TTY_H

#include <ciel/types.h>
struct fs_node;
struct account_setup;
void tty_setup(struct account_setup *form);
int tty_login(struct fs_node *auth);
void tty_locked_recovery(void);

void tty_start(const char *warning, bool allow_desktop);
int tty_action(unsigned op, unsigned value);
void tty_test_hook(void (*hook)(unsigned));
/* Returns true when the shell requests the graphical desktop. */
bool tty_step(void *context);

#endif /* CIEL_TTY_H */
