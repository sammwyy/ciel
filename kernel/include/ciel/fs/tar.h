/* Minimal ustar reader: unpacks an in-memory tar archive into the ramfs. */
#ifndef CIEL_TAR_H
#define CIEL_TAR_H

#include <ciel/types.h>

/* Install new root-relative files. The archive backs their data until reboot. */
size_t tar_extract(const void *image, size_t size);

#endif /* CIEL_TAR_H */
