#ifndef CIEL_R3_PLATFORM_H
#define CIEL_R3_PLATFORM_H

#include <ciel/types.h>
#include <ciel/kernel.h>

#define TIMER_HZ 1000u

typedef struct {
    uint16_t year;
    uint8_t  month, day, hour, minute, second;
    bool     valid;
} rtc_time_t;

uint64_t timer_ticks(void);
uint32_t timer_monotonic_us(void);
void     timer_sleep(uint32_t ms);
void     rtc_read(rtc_time_t *out);
NORETURN void arch_reboot(void);
NORETURN void arch_shutdown(void);
NORETURN void arch_halt(void);

#endif
