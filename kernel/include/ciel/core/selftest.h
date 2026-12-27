/* In-kernel self tests, run when the kernel command line contains
 * "selftest".  Results are printed to the serial log. */
#ifndef CIEL_SELFTEST_H
#define CIEL_SELFTEST_H

#include <ciel/types.h>

/* Returns the number of failed checks (0 on success). */
int selftest_run(unsigned cpus);
void selftest_fault(unsigned fault);

#endif /* CIEL_SELFTEST_H */
