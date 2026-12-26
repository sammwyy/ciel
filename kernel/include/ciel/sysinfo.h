#pragma once
#include <ciel/types.h>

/* System information provider (kernel and host test shim) */

typedef struct {
    uint32_t uptime_ms;
    char     datetime[40];
    char     cpu[64];
    char     platform[48];
    uint64_t mem_total;
    uint64_t mem_free;
    size_t   heap_total;
    size_t   heap_used;
    int      screen_width;
    int      screen_height;
} sys_info_t;

void sys_info_get(sys_info_t *out);
