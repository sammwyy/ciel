/* Desktop environment entry point. */
#ifndef CIEL_DESKTOP_H
#define CIEL_DESKTOP_H

#include <ciel/kernel.h>
#include <ciel/types.h>
#ifdef CIEL_RING3_DESKTOP
#include <uapi/ciel/desktop.h>
#endif

struct fs_node;
struct account_setup;
void desktop_setup(struct account_setup *form);
int desktop_login(struct fs_node *auth);
void desktop_start(void);
void desktop_idle_reset(void);
void desktop_idle_preview(unsigned mode);
bool desktop_idle_input(void);
bool desktop_idle_frame(uint64_t now);
uint64_t desktop_idle_deadline(void);
bool desktop_step(void *context);
void desktop_present_now(void);
uint64_t desktop_next_wakeup(void);

/* Paints a farewell screen and then resets or powers off the machine. */
NORETURN void desktop_shutdown(bool reboot);

#endif /* CIEL_DESKTOP_H */
