#include "internal.h"
#include <arch/platform.h>
#include <ciel/core/digest.h>
#include <ciel/core/sysinfo.h>
#include <ciel/device/driver.h>
#include <ciel/device/entropy.h>
#include <ciel/device/tpm.h>
#include <ciel/mm/memory.h>
#include <ciel/mm/heap.h>
#include <ciel/sched/runloop.h>

void sys_tpm_key(regs_t *frame)
{
    bool seal = frame->eax == CIEL_SYS_TPM_SEAL || frame->eax == CIEL_SYS_TPM_SEAL_PCR;
    bool policy = frame->eax == CIEL_SYS_TPM_SEAL_PCR || frame->eax == CIEL_SYS_TPM_UNSEAL_PCR;
    if (policy && (!frame->esi || frame->esi > 0xffffff)) {
        frame->eax = CIEL_ERR_INVALID;
        return;
    }
    uint8_t auth[32], key[32];
    ciel_sealed_key_t blob;
    unsigned length = seal ? sizeof(blob) : sizeof(key);
    int status = CIEL_ERR_INVALID;
    if (process_user_buffer(frame->edx, length, true) &&
        copy_from_user(auth, frame->ebx, sizeof(auth)) &&
        copy_from_user(seal ? (void *)key : (void *)&blob, frame->ecx,
                       seal ? sizeof(key) : sizeof(blob))) {
        status = tpm_protect(seal, auth, key, &blob, policy ? frame->esi : 0);
        if (!status && !copy_to_user(frame->edx, seal ? (void *)&blob : (void *)key, length))
            status = CIEL_ERR_INVALID;
    }
    secret_clear(key, sizeof(key));
    secret_clear(auth, sizeof(auth));
    secret_clear(&blob, sizeof(blob));
    frame->eax = status;
}

void sys_getrandom(regs_t *frame)
{
    uint8_t bytes[256];
    unsigned n = MIN(frame->ecx, sizeof(bytes));
    if (n && !process_user_buffer(frame->ebx, n, true)) {
        frame->eax = CIEL_ERR_INVALID;
        return;
    }
    int result = kernel_random(bytes, n);
    if (result > 0 && !copy_to_user(frame->ebx, bytes, n))
        result = CIEL_ERR_INVALID;
    secret_clear(bytes, n);
    frame->eax = result;
}

void sys_device_entropy(regs_t *frame)
{
    uint8_t seed[32];
    int result = device_entropy(seed);
    if (!result && !copy_to_user(frame->ebx, seed, sizeof(seed)))
        result = CIEL_ERR_INVALID;
    secret_clear(seed, sizeof(seed));
    frame->eax = result;
}

void sys_clock_ms(regs_t *frame)
{
    uint64_t ticks = timer_ticks();
    frame->eax = copy_to_user(frame->ebx, &ticks, sizeof(ticks)) ? 0 : CIEL_ERR_INVALID;
}

void sys_wall_time(regs_t *frame)
{
    rtc_time_t now;
    rtc_read(&now);
    frame->eax = CIEL_ERR_IO;
    int days = now.valid ? fs_days_since_epoch(now.year, now.month, now.day) : -1;
    if (days < 0)
        return;
    uint64_t seconds = days * 86400ULL +
                       now.hour * 3600 + now.minute * 60 + now.second;
    frame->eax = copy_to_user(frame->ebx, &seconds, sizeof(seconds)) ? 0 : CIEL_ERR_INVALID;
}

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

void sys_pci_info(regs_t *frame)
{
    unsigned index = frame->ebx;
    for (size_t i = 0; i < device_count(); i++) {
        const kernel_device_t *device = device_at(i);
        if (device->bus != DEVICE_BUS_PCI || !device->bus_data)
            continue;
        if (index) {
            index--;
            continue;
        }
        const pci_device_t *pci = device->bus_data;
        ciel_pci_info_t info = {
            .vendor_id = pci->vendor_id, .device_id = pci->device_id,
            .class_code = pci->class_code, .subclass = pci->subclass,
        };
        strlcpy(info.address, device->name, sizeof(info.address));
        if (device->bound && device->driver)
            strlcpy(info.driver, device->driver->name, sizeof(info.driver));
        frame->eax = copy_to_user(frame->ecx, &info, sizeof(info)) ? 1 : -1;
        return;
    }
    frame->eax = 0;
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
