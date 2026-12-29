#ifndef CIEL_APM_H
#define CIEL_APM_H

#include <ciel/boot_info.h>

typedef struct {
    uint16_t ax, bx, cx;
} apm_result_t;

typedef struct {
    bool (*call)(unsigned function, unsigned device, unsigned value, apm_result_t *result);
    void (*events)(void);
} apm_interface_t;

void apm_publish(const boot_info_t *info);
void apm_finish(void);
void apm_poll(uint64_t now);
void gdt_apm(const boot_apm_t *bios);

#endif
