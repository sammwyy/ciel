#ifndef CIEL_NATIVE_SHIM_H
#define CIEL_NATIVE_SHIM_H

#include <ciel/abi.h>

/* Must be the first thing app_main() does: every other wrapper in shim.c
 * forwards through the table stashed here. */
void ciel_abi_install(const ciel_abi_t *table);

#endif /* CIEL_NATIVE_SHIM_H */
