#include "internal.h"
#include <ciel/core/sysinfo.h>
#include <ciel/mm/memory.h>
#include <ciel/mm/heap.h>
#include <ciel/sched/runloop.h>

void sys_sysinfo(regs_t *frame)
{
    sys_info_t current;
    sys_info_get(&current);
    ciel_system_info_t info = {
        .uptime_ms = current.uptime_ms,
        .memory_total_kib = (uint32_t)(current.mem_total / 1024),
        .memory_free_kib = (uint32_t)(current.mem_free / 1024),
        .screen_width = current.screen_width,
        .screen_height = current.screen_height,
        .fs_nodes = fs_node_count(),
    };
    strlcpy(info.cpu, current.cpu, sizeof(info.cpu));
    strlcpy(info.platform, current.platform, sizeof(info.platform));
    strlcpy(info.clock, current.datetime, sizeof(info.clock));
    frame->eax = copy_to_user(frame->ebx, &info, sizeof(info)) ? 0 : -1;
}

void sys_loadinfo(regs_t *frame)
{
    process_info_t list[PROCESS_MAX];
    size_t count = process_list(list, PROCESS_MAX);
    uint32_t user_ticks = 0, user_pages = 0, live = 0;
    for (size_t i = 0; i < count; i++) {
        user_ticks += list[i].cpu_ticks;
        user_pages += list[i].pages;
        live += list[i].state != PROCESS_EXITED;
    }
    heap_stats_t heap;
    heap_get_stats(&heap);
    ciel_load_info_t info = {
        .uptime_ms = (uint32_t)timer_ticks(),
        .idle_ms = kernel_loop_idle_ticks() * (1000u / TIMER_HZ),
        .user_ms = user_ticks * (1000u / TIMER_HZ) + process_retired_ms(),
        .memory_total_kib = (uint32_t)(pmm_total_bytes() / 1024),
        .memory_free_kib = (uint32_t)(pmm_free_bytes() / 1024),
        .heap_total_kib = (uint32_t)(heap.heap_total / 1024),
        .heap_used_kib = (uint32_t)(heap.heap_used / 1024),
        .user_kib = user_pages * 4,
        .processes = live, .process_max = PROCESS_MAX,
    };
    frame->eax = copy_to_user(frame->ebx, &info, sizeof(info)) ? 0 : -1;
}
