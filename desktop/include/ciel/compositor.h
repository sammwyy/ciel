#ifndef CIEL_COMPOSITOR_H
#define CIEL_COMPOSITOR_H

#include <ciel/types.h>

/* Present the cursor and optionally repaint damaged windows or the full scene. */
void compositor_present(bool repaint, bool full);

#endif
