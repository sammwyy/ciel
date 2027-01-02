#pragma once
#include <ciel/types.h>

/* A page-aligned pool frame and two bits of slot number. */
uintptr_t compressed_store(void *frame);
void compressed_load(uintptr_t token, void *frame);
void compressed_drop(uintptr_t token);
uint32_t compressed_memory_kib(void);
