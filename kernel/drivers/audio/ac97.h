#ifndef CIEL_AC97_H
#define CIEL_AC97_H

#include <ciel/types.h>

enum {
    AC97_MIXER_RESET = 0, AC97_MASTER_VOL = 2, AC97_HEADPHONE = 4, AC97_PCM_VOL = 0x18,
    AC97_POWER = 0x26, AC97_EXT_CTRL = 0x2a, AC97_PCM_RATE = 0x2c
};

static inline bool ac97_enable_output(bool (*write)(uint8_t, uint16_t))
{
    return write(AC97_POWER, 0) && write(AC97_MASTER_VOL, 0) &&
           write(AC97_HEADPHONE, 0) && write(AC97_PCM_VOL, 0x0808);
}

#endif
