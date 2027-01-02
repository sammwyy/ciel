#ifndef CIEL_KERNEL_LOCK_H
#define CIEL_KERNEL_LOCK_H

#include <ciel/types.h>

void kernel_lock_acquire(void);
void kernel_lock_release(void);
bool kernel_lock_trylock(void);
bool kernel_lock_held(void);

#endif /* CIEL_KERNEL_LOCK_H */
