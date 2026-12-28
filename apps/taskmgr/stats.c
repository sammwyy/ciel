#include "taskmgr.h"
#include <ciel/string.h>
#include <stdlib.h>

manager_t tm;

typedef struct {
    uint32_t pid, cpu_ms;
} cpu_sample_t;

static cpu_sample_t *previous;
static unsigned capacity;

static bool reserve_rows(unsigned count)
{
    if (count <= capacity)
        return true;
    unsigned next = capacity ? capacity * 2 : 8;
    if (next < count)
        next = count;
    if (next > SIZE_MAX / sizeof(row_t))
        return false;
    cpu_sample_t *history = realloc(previous, next * sizeof(*history));
    if (!history)
        return false;
    previous = history;
    row_t *rows = realloc(tm.rows, next * sizeof(*rows));
    if (!rows)
        return false;
    tm.rows = rows;
    capacity = next;
    return true;
}

static void describe(row_t *row)
{
    ciel_app_info_t app;
    if (row->task.tool[0]) {
        ciel_strlcpy(row->name, row->task.tool, sizeof(row->name));
        ciel_strlcpy(row->icon, row->task.icon, sizeof(row->icon));
    } else if (row->info.app_id[0] && ciel_app_info(row->info.app_id, &app) == 0) {
        ciel_strlcpy(row->name, app.name, sizeof(row->name));
        ciel_strlcpy(row->icon, app.icon, sizeof(row->icon));
    } else if (!strcmp(row->info.executable, "shell.elf")) {
        ciel_strlcpy(row->name, "Shell", sizeof(row->name));
        ciel_strlcpy(row->icon, "terminal", sizeof(row->icon));
    } else {
        ciel_strlcpy(row->name, row->info.executable, sizeof(row->name));
        ciel_strlcpy(row->icon, "app", sizeof(row->icon));
    }
}

unsigned usage(const row_t *row)
{
    const ciel_memory_info_t *m = &row->task.memory;
    return m->private_kib + (tm.private_only ? 0 : m->graphics_kib + m->cache_kib);
}

static int compare(const row_t *a, const row_t *b)
{
    unsigned x, y;
    switch (tm.sort) {
    case NAME: return strcmp(a->name, b->name);
    case USER: return strcmp(a->task.username, b->task.username);
    case CPU: x = a->cpu_percent; y = b->cpu_percent; break;
    case RAM: x = usage(a); y = usage(b); break;
    case THREADS: x = a->task.threads; y = b->task.threads; break;
    default: x = a->info.pid; y = b->info.pid; break;
    }
    return (x > y) - (x < y);
}

void sort_rows(void)
{
    unsigned pid = tm.selected >= 0 ? tm.rows[tm.selected].info.pid : 0;
    for (int i = 1; i < tm.count; i++) {
        row_t row = tm.rows[i];
        int j = i;
        while (j > 0) {
            row_t *prev = &tm.rows[j - 1];
            int order = compare(prev, &row);
            if (tm.descending)
                order = -order;
            if (order < 0 || (!order && prev->info.pid <= row.info.pid))
                break;
            tm.rows[j] = *prev;
            j--;
        }
        tm.rows[j] = row;
    }
    for (int i = 0; i < tm.count; i++)
        if (tm.rows[i].info.pid == pid)
            tm.selected = i;
}

void sample_devices(void)
{
    tm.bound = tm.device_count = 0;
    while (tm.device_count < MAX_DEVICES &&
           ciel_pci_info(tm.device_count, &tm.devices[tm.device_count]) == 1) {
        tm.bound += tm.devices[tm.device_count].driver[0] != 0;
        tm.device_count++;
    }
}

static void sample_graphics(unsigned elapsed)
{
    static ciel_frame_stats_t previous_frame;
    static ciel_scanout_stats_t previous;
    ciel_scanout_stats_t device;
    ciel_frame_stats_t now;
    tm.interval = 0;
    tm.fps[tm.samples] = 0;
    if (ciel_ioctl(0, CIEL_IOCTL_FRAME_STATS, (uintptr_t)&now))
        return;
    if (!ciel_ioctl(0, CIEL_IOCTL_SCANOUT_STATS, (uintptr_t)&device)) {
        tm.scanout = device;
        tm.scanout.commands -= previous.commands;
        tm.scanout.kicks -= previous.kicks;
        tm.scanout.dma_pixels -= previous.dma_pixels;
        tm.scanout.copies -= previous.copies;
        tm.scanout.fills -= previous.fills;
        tm.scanout.timer_irqs -= previous.timer_irqs;
        tm.scanout.fallbacks -= previous.fallbacks;
        previous = device;
    }
    if (tm.samples && elapsed) {
        tm.interval = elapsed;
#define DELTA(field) tm.graphics.field = now.field - previous_frame.field
        DELTA(frames);
        DELTA(slow_frames);
        DELTA(compose_ms);
        DELTA(present_ms);
        DELTA(paint_ms);
        DELTA(commits);
        DELTA(uploaded);
        DELTA(changed);
        DELTA(cancelled);
        DELTA(upload_bytes);
        DELTA(merged_moves);
#undef DELTA
        tm.graphics.write_combining = now.write_combining;
        unsigned fps = (tm.graphics.frames * 1000 + elapsed / 2) / elapsed;
        tm.fps[tm.samples] = fps > 100 ? 100 : fps;
    }
    previous_frame = now;
}

void sample(void)
{
    ciel_load_info_t last_load = tm.load, load;
    if (ciel_loadinfo(&load) < 0)
        return;
    tm.load = load;
    uint32_t elapsed = load.uptime_ms - last_load.uptime_ms;

    unsigned cpu = 0;
    if (last_load.uptime_ms && elapsed) {
        uint32_t idle = load.idle_ms - last_load.idle_ms;
        cpu = idle >= elapsed ? 0 : (elapsed - idle) * 100 / elapsed;
    }
    unsigned mem = load.memory_total_kib ?
        (load.memory_total_kib - load.memory_free_kib) * 100 /
        load.memory_total_kib : 0;
    if (tm.samples == HISTORY) {
        memmove(tm.cpu, tm.cpu + 1, HISTORY - 1);
        memmove(tm.mem, tm.mem + 1, HISTORY - 1);
        memmove(tm.fps, tm.fps + 1, HISTORY - 1);
        tm.samples--;
    }
    sample_graphics(elapsed);
    tm.cpu[tm.samples] = (uint8_t)cpu;
    tm.mem[tm.samples++] = (uint8_t)mem;

    unsigned selected_pid = tm.selected < 0 ? 0 : tm.rows[tm.selected].info.pid;
    if (!last_load.uptime_ms)
        selected_pid = ciel_getpid();
    int old_count = tm.count;
    tm.count = 0;
    tm.threads = 0;
    tm.selected = -1;
    ciel_process_info_t info;
    for (unsigned i = 0; ciel_proclist(i, &info) == 1; i++) {
        if (info.state == CIEL_PROC_EXITED)
            continue;
        if (!reserve_rows(tm.count + 1)) {
            tm.message = "Not enough memory to list all processes";
            break;
        }
        row_t *row = &tm.rows[tm.count];
        if (ciel_task_info(info.pid, &row->task))
            continue;
        if (selected_pid == info.pid)
            tm.selected = tm.count;
        tm.threads += row->task.threads;
        tm.count++;
        row->info = info;
        row->cpu_percent = 0;
        describe(row);
        for (int p = 0; p < old_count; p++)
            if (previous[p].pid == info.pid) {
                uint32_t used = info.cpu_ms - previous[p].cpu_ms;
                if (elapsed)
                    row->cpu_percent = used >= elapsed ? 100 :
                                       used * 100 / elapsed;
                break;
            }
    }
    for (int p = 0; p < tm.count; p++) {
        previous[p].pid = tm.rows[p].info.pid;
        previous[p].cpu_ms = tm.rows[p].info.cpu_ms;
    }
    if (tm.selected < 0 && (tm.modal == CONFIRM || tm.modal == PROPERTIES)) {
        tm.modal = NONE;
        tm.message = "Process exited";
    }
    sort_rows();
    if (tm.tab == DEVICES)
        sample_devices();
}
