/* Glue between the portable filesystem code and the architecture timer. */

#include <arch/platform.h>
#include <ciel/fs/vfs.h>

uint32_t fs_clock_ms(void)
{
    return (uint32_t)timer_ticks();
}
