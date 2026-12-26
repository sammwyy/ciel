/* Bochs/QEMU DISPI VGA mode setting. */
#ifndef CIEL_BOCHS_DISPI_H
#define CIEL_BOCHS_DISPI_H

#include <ciel/types.h>

typedef struct {
    uint16_t dispi_id;
    uint32_t lfb_phys;
    uint16_t vendor_id;
    uint16_t device_id;
} bochs_dispi_mode_t;

bool bochs_dispi_probe(bochs_dispi_mode_t *out);
bool bochs_dispi_set_mode(uint16_t width, uint16_t height, uint16_t bpp);
void bochs_dispi_disable(void);

#endif /* CIEL_BOCHS_DISPI_H */
