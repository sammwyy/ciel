#ifndef CIEL_R3_MEMORY_H
#define CIEL_R3_MEMORY_H

#include <ciel/types.h>

#define PAGE_SIZE 4096u

uint64_t pmm_free_bytes(void);
uint64_t pmm_total_bytes(void);
uint64_t pmm_used_bytes(void);
uint32_t pmm_peak_kib(void);

#endif
