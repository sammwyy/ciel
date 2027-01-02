#include "taskmgr.h"
#include <ciel/string.h>
#include <stdlib.h>

manager_t tm;

typedef struct {
    uint32_t pid, cpu_ms;
} cpu_sample_t;

static cpu_sample_t *previous;
static unsigned capacity;
static uint32_t collapsed_pids[32];
static int collapsed_count;

static bool is_collapsed(uint32_t pid)
{
    for (int i = 0; i < collapsed_count; i++)
        if (collapsed_pids[i] == pid)
            return true;
    return false;
}

void toggle_collapse(uint32_t pid)
{
    for (int i = 0; i < collapsed_count; i++) {
        if (collapsed_pids[i] == pid) {
            collapsed_pids[i] = collapsed_pids[--collapsed_count];
            sort_rows();
            return;
        }
    }
    if (collapsed_count < (int)(sizeof(collapsed_pids) / sizeof(collapsed_pids[0])))
        collapsed_pids[collapsed_count++] = pid;
    sort_rows();
}

static void prune_collapsed(void)
{
    int out = 0;
    for (int i = 0; i < collapsed_count; i++) {
        bool alive = false;
        for (int j = 0; j < tm.total_count; j++) {
            if (tm.all_rows[j].info.pid == collapsed_pids[i]) {
                alive = true;
                break;
            }
        }
        if (alive)
            collapsed_pids[out++] = collapsed_pids[i];
    }
    collapsed_count = out;
}

const row_t *find_process(uint32_t pid)
{
    if (!pid)
        return NULL;
    for (int i = 0; i < tm.total_count; i++)
        if (tm.all_rows[i].info.pid == pid)
            return &tm.all_rows[i];
    return NULL;
}

static bool reserve_rows(unsigned count)
{
    unsigned need = count + 4;
    if (need <= capacity)
        return true;
    unsigned next = capacity ? capacity * 2 : 16;
    if (next < need)
        next = need;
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
    row_t *all = realloc(tm.all_rows, next * sizeof(*all));
    if (!all)
        return false;
    tm.all_rows = all;
    capacity = next;
    return true;
}

static bool is_known_system_exec(const char *exec)
{
    return !strcmp(exec, "svcmgr.elf") || !strcmp(exec, "desktop.elf") ||
           !strcmp(exec, "service.elf") || !strcmp(exec, "init.elf");
}

static void describe(row_t *row)
{
    ciel_app_info_t app;
    row->is_system = is_known_system_exec(row->info.executable);
    if (!strcmp(row->info.executable, "svcmgr.elf")) {
        ciel_strlcpy(row->name, "Service Manager", sizeof(row->name));
        ciel_strlcpy(row->icon, "settings", sizeof(row->icon));
    } else if (!strcmp(row->info.executable, "desktop.elf")) {
        ciel_strlcpy(row->name, "Desktop Server", sizeof(row->name));
        ciel_strlcpy(row->icon, "display", sizeof(row->icon));
    } else if (!strcmp(row->info.executable, "service.elf")) {
        ciel_strlcpy(row->name, "Service Control", sizeof(row->name));
        ciel_strlcpy(row->icon, "settings", sizeof(row->icon));
    } else if (row->task.tool[0]) {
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
    row->is_app = !row->is_system && (row->info.app_id[0] != '\0' || row->task.tool[0] != '\0');
}

static void classify_all(void)
{
    uint32_t svcmgr_pid = 0;
    for (int i = 0; i < tm.total_count; i++) {
        if (!strcmp(tm.all_rows[i].info.executable, "svcmgr.elf")) {
            svcmgr_pid = tm.all_rows[i].info.pid;
            break;
        }
    }
    tm.app_count = tm.user_count = tm.system_count = 0;
    for (int i = 0; i < tm.total_count; i++) {
        row_t *r = &tm.all_rows[i];
        /* Any daemon spawned directly by svcmgr without an app bundle is a system service. */
        if (!r->is_system && svcmgr_pid && r->info.parent_pid == svcmgr_pid &&
            !r->info.app_id[0] && !r->task.tool[0] && strcmp(r->info.executable, "shell.elf")) {
            r->is_system = true;
            r->is_app = false;
        }
        if (r->is_system)
            tm.system_count++;
        else {
            tm.user_count++;
            if (r->is_app)
                tm.app_count++;
        }
    }
}

unsigned usage(const row_t *row)
{
    const ciel_memory_info_t *m = &row->task.memory;
    return m->private_kib + (tm.private_only ? 0 : m->graphics_kib + m->cache_kib);
}

static int compare_rows(const row_t *a, const row_t *b, bool use_group)
{
    unsigned x, y;
    switch (tm.sort) {
    case NAME: return strcmp(a->name, b->name);
    case USER: return strcmp(a->task.username, b->task.username);
    case CPU:
        x = use_group ? a->group_cpu : a->cpu_percent;
        y = use_group ? b->group_cpu : b->cpu_percent;
        break;
    case RAM:
        x = use_group ? a->group_ram : usage(a);
        y = use_group ? b->group_ram : usage(b);
        break;
    case THREADS:
        x = use_group ? a->group_threads : a->task.threads;
        y = use_group ? b->group_threads : b->task.threads;
        break;
    default:
        x = a->info.pid;
        y = b->info.pid;
        break;
    }
    return (x > y) - (x < y);
}

static int find_parent_index(int child_idx)
{
    uint32_t ppid = tm.all_rows[child_idx].info.parent_pid;
    if (!ppid || ppid == tm.all_rows[child_idx].info.pid)
        return -1;
    for (int i = 0; i < tm.total_count; i++)
        if (tm.all_rows[i].info.pid == ppid)
            return i;
    return -1;
}

static void aggregate_node(int idx, const int *parent_idx, uint8_t *done, int guard)
{
    if (done[idx] || guard > 12)
        return;
    done[idx] = 1;
    row_t *r = &tm.all_rows[idx];
    r->child_count = 0;
    r->has_children = false;
    r->group_cpu = r->cpu_percent;
    r->group_ram = usage(r);
    r->group_threads = r->task.threads;
    for (int i = 0; i < tm.total_count; i++) {
        if (parent_idx[i] != idx)
            continue;
        r->has_children = true;
        aggregate_node(i, parent_idx, done, guard + 1);
        unsigned sum = (unsigned)r->child_count + 1u + tm.all_rows[i].child_count;
        r->child_count = sum > 255u ? 255u : (uint8_t)sum;
        r->group_cpu += tm.all_rows[i].group_cpu;
        if (r->group_cpu > 100)
            r->group_cpu = 100;
        r->group_ram += tm.all_rows[i].group_ram;
        r->group_threads += tm.all_rows[i].group_threads;
    }
    r->collapsed = r->has_children && is_collapsed(r->info.pid);
}

static void mark_hidden(int parent, const int *parent_idx, uint8_t *visited, int guard)
{
    if (guard > 12)
        return;
    for (int i = 0; i < tm.total_count; i++) {
        if (parent_idx[i] == parent && !visited[i]) {
            visited[i] = 1;
            mark_hidden(i, parent_idx, visited, guard + 1);
        }
    }
}

static void emit_children(int parent, const int *parent_idx, int depth, uint16_t mask,
                          int *siblings, uint8_t *visited)
{
    if (depth > 10)
        return;
    /* Collect direct children of `parent` into a local slice of `siblings`. */
    int count = 0;
    for (int i = 0; i < tm.total_count; i++) {
        if (parent_idx[i] == parent && !visited[i])
            siblings[count++] = i;
    }
    if (!count)
        return;
    /* Insertion-sort this sibling level according to active sort column. */
    for (int i = 1; i < count; i++) {
        int cur = siblings[i];
        int j = i;
        while (j > 0) {
            const row_t *prev = &tm.all_rows[siblings[j - 1]];
            const row_t *row = &tm.all_rows[cur];
            int order = compare_rows(prev, row, true);
            if (tm.descending)
                order = -order;
            if (order < 0 || (!order && prev->info.pid <= row->info.pid))
                break;
            siblings[j] = siblings[j - 1];
            j--;
        }
        siblings[j] = cur;
    }
    /* Copy sorted sibling indices to stack-safe slice before recursing. */
    int *next_buf = siblings + count;
    for (int k = 0; k < count; k++) {
        int idx = siblings[k];
        if (visited[idx])
            continue;
        visited[idx] = 1;
        row_t out = tm.all_rows[idx];
        out.depth = (uint8_t)depth;
        out.is_last = (k + 1 == count);
        out.ancestor_mask = mask;
        tm.rows[tm.count++] = out;
        if (out.collapsed) {
            mark_hidden(idx, parent_idx, visited, 0);
        } else {
            uint16_t child_mask = mask;
            if (!out.is_last && depth < 16)
                child_mask |= (uint16_t)(1u << depth);
            emit_children(idx, parent_idx, depth + 1, child_mask, next_buf, visited);
        }
    }
}

static void emit_section_header(const char *label, int count)
{
    row_t hdr;
    memset(&hdr, 0, sizeof(hdr));
    hdr.is_header = true;
    ciel_strlcpy(hdr.name, label, sizeof(hdr.name));
    size_t n = strlen(hdr.name);
    if (n + 16 < sizeof(hdr.name)) {
        char num[12];
        ciel_u32(num, (uint32_t)count);
        ciel_strlcpy(hdr.name + n, " (", sizeof(hdr.name) - n);
        n = strlen(hdr.name);
        ciel_strlcpy(hdr.name + n, num, sizeof(hdr.name) - n);
        n = strlen(hdr.name);
        ciel_strlcpy(hdr.name + n, ")", sizeof(hdr.name) - n);
    }
    tm.rows[tm.count++] = hdr;
}

static void emit_group_flat(bool system_group)
{
    int start = tm.count;
    for (int i = 0; i < tm.total_count; i++) {
        if (tm.all_rows[i].is_system != system_group)
            continue;
        row_t r = tm.all_rows[i];
        r.depth = 0;
        r.has_children = false;
        r.collapsed = false;
        r.is_last = false;
        r.ancestor_mask = 0;
        r.child_count = 0;
        r.group_cpu = r.cpu_percent;
        r.group_ram = usage(&r);
        r.group_threads = r.task.threads;
        tm.rows[tm.count++] = r;
    }
    for (int i = start + 1; i < tm.count; i++) {
        row_t row = tm.rows[i];
        int j = i;
        while (j > start) {
            row_t *prev = &tm.rows[j - 1];
            int order = compare_rows(prev, &row, false);
            if (tm.descending)
                order = -order;
            if (order < 0 || (!order && prev->info.pid <= row.info.pid))
                break;
            tm.rows[j] = *prev;
            j--;
        }
        tm.rows[j] = row;
    }
}

static void emit_group_tree(bool system_group, const int *parent_idx,
                            int *siblings, uint8_t *visited)
{
    int n = tm.total_count;
    /* Temporarily mark the other group as visited so emit_children only traverses this group. */
    for (int i = 0; i < n; i++)
        visited[i] = tm.all_rows[i].is_system != system_group ? 1 : 0;
    emit_children(-1, parent_idx, 0, 0, siblings, visited);
    for (int i = 0; i < n; i++) {
        if (!visited[i]) {
            row_t out = tm.all_rows[i];
            out.depth = 0;
            out.is_last = true;
            out.ancestor_mask = 0;
            tm.rows[tm.count++] = out;
        }
    }
}

void sort_rows(void)
{
    uint32_t selected_pid = (tm.selected >= 0 && tm.selected < tm.count && !tm.rows[tm.selected].is_header)
                                ? tm.rows[tm.selected].info.pid : 0;
    if (!tm.total_count) {
        tm.count = 0;
        tm.selected = -1;
        return;
    }

    int n = tm.total_count;
    int *parent_idx = malloc((size_t)n * sizeof(int));
    int *siblings = malloc((size_t)n * sizeof(int));
    uint8_t *done = calloc((size_t)n, 1);
    uint8_t *visited = calloc((size_t)n, 1);
    if (!parent_idx || !siblings || !done || !visited) {
        free(parent_idx); free(siblings); free(done); free(visited);
        tm.count = 0;
        tm.selected = -1;
        return;
    }
    for (int i = 0; i < n; i++) {
        int p = find_parent_index(i);
        /* Keep user apps/processes rooted in User Processes, not under Desktop Server / svcmgr. */
        if (p >= 0 && tm.all_rows[p].is_system != tm.all_rows[i].is_system)
            p = -1;
        parent_idx[i] = p;
    }
    for (int i = 0; i < n; i++) {
        int cur = parent_idx[i], steps = 0;
        while (cur >= 0 && steps++ < n) {
            if (cur == i) { parent_idx[i] = -1; break; }
            cur = parent_idx[cur];
        }
    }
    for (int i = 0; i < n; i++)
        aggregate_node(i, parent_idx, done, 0);

    tm.count = 0;
    if (tm.tab == APPS) {
        for (int i = 0; i < n; i++) {
            if (!tm.all_rows[i].is_app)
                continue;
            row_t r = tm.all_rows[i];
            r.depth = 0;
            r.has_children = false;
            r.collapsed = true;
            r.is_last = false;
            r.ancestor_mask = 0;
            tm.rows[tm.count++] = r;
        }
        for (int i = 1; i < tm.count; i++) {
            row_t row = tm.rows[i];
            int j = i;
            while (j > 0) {
                row_t *prev = &tm.rows[j - 1];
                int order = compare_rows(prev, &row, true);
                if (tm.descending)
                    order = -order;
                if (order < 0 || (!order && prev->info.pid <= row.info.pid))
                    break;
                tm.rows[j] = *prev;
                j--;
            }
            tm.rows[j] = row;
        }
    } else {
        if (tm.user_count > 0) {
            emit_section_header("User processes", tm.user_count);
            if (tm.tree_view)
                emit_group_tree(false, parent_idx, siblings, visited);
            else
                emit_group_flat(false);
        }
        if (tm.system_count > 0) {
            emit_section_header("System processes", tm.system_count);
            if (tm.tree_view)
                emit_group_tree(true, parent_idx, siblings, visited);
            else
                emit_group_flat(true);
        }
    }
    free(parent_idx);
    free(siblings);
    free(done);
    free(visited);

    tm.selected = -1;
    if (selected_pid) {
        for (int i = 0; i < tm.count; i++) {
            if (!tm.rows[i].is_header && tm.rows[i].info.pid == selected_pid) {
                tm.selected = i;
                break;
            }
        }
        if (tm.selected < 0) {
            const row_t *cur = find_process(selected_pid);
            int guard = 0;
            while (cur && cur->info.parent_pid && guard++ < 12) {
                uint32_t ppid = cur->info.parent_pid;
                for (int i = 0; i < tm.count; i++) {
                    if (!tm.rows[i].is_header && tm.rows[i].info.pid == ppid) {
                        tm.selected = i;
                        return;
                    }
                }
                cur = find_process(ppid);
            }
        }
    }
}

static int kill_subtree_rec(uint32_t pid, int depth)
{
    if (depth > 12)
        return 0;
    int err = 0;
    for (int i = 0; i < tm.total_count; i++) {
        if (tm.all_rows[i].info.parent_pid == pid && tm.all_rows[i].info.pid != tm.self)
            err |= kill_subtree_rec(tm.all_rows[i].info.pid, depth + 1);
    }
    if (pid != tm.self && ciel_terminate(pid) < 0)
        err = -1;
    return err;
}

int terminate_tree(uint32_t pid)
{
    return kill_subtree_rec(pid, 0);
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
    static ciel_gpu_info_t previous_gpu;
    static bool have_prev_gpu;
    ciel_scanout_stats_t device;
    ciel_frame_stats_t now;
    ciel_gpu_info_t gpu;
    tm.interval = 0;
    tm.fps[tm.samples] = 0;
    tm.gpu_util[tm.samples] = 0;
    tm.gpu3d_util[tm.samples] = 0;
    if (!ciel_ioctl(0, CIEL_IOCTL_GPU_INFO, (uintptr_t)&gpu)) {
        tm.gpu = gpu;
        tm.has_gpu = true;
        uint32_t dt_ms = have_prev_gpu ? (gpu.uptime_ms - previous_gpu.uptime_ms) : elapsed;
        if (!dt_ms)
            dt_ms = elapsed;
        if (have_prev_gpu && dt_ms) {
            uint32_t dpix = gpu.present_pixels - previous_gpu.present_pixels;
            uint32_t dpre = gpu.present_count - previous_gpu.present_count;
            uint32_t drec = gpu.present_rects - previous_gpu.present_rects;
            uint32_t bytes_per_pixel = gpu.bpp >= 24 ? 4u : 2u;
            tm.gpu_upload_kibs = (uint32_t)(((uint64_t)dpix * bytes_per_pixel * 1000u) /
                                            ((uint64_t)dt_ms * 1024u));
            tm.gpu_presents_sec = (dpre * 1000u + dt_ms / 2u) / dt_ms;
            tm.gpu_rects_sec = (drec * 1000u + dt_ms / 2u) / dt_ms;

            uint64_t dt_us = (uint64_t)dt_ms * 1000ULL;
            uint64_t dbusy = gpu.gpu_busy_us >= previous_gpu.gpu_busy_us
                                 ? (gpu.gpu_busy_us - previous_gpu.gpu_busy_us) : 0;
            uint64_t d3d = gpu.gpu3d_busy_us >= previous_gpu.gpu3d_busy_us
                               ? (gpu.gpu3d_busy_us - previous_gpu.gpu3d_busy_us) : 0;
            unsigned gpct = (unsigned)((dbusy * 100ULL + dt_us / 2ULL) / dt_us);
            unsigned d3pct = (unsigned)((d3d * 100ULL + dt_us / 2ULL) / dt_us);
            if (gpct > 100u) gpct = 100u;
            if (d3pct > 100u) d3pct = 100u;
            if (d3pct > gpct) gpct = d3pct;
            tm.gpu_util[tm.samples] = (uint8_t)gpct;
            tm.gpu3d_util[tm.samples] = (uint8_t)d3pct;

            uint32_t ddraws = gpu.gpu3d_draws - previous_gpu.gpu3d_draws;
            uint32_t dtris = gpu.gpu3d_triangles - previous_gpu.gpu3d_triangles;
            tm.gpu3d_draws_sec = (ddraws * 1000u + dt_ms / 2u) / dt_ms;
            tm.gpu3d_tris_sec = (dtris * 1000u + dt_ms / 2u) / dt_ms;
        }
        previous_gpu = gpu;
        have_prev_gpu = true;
    }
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

static void sample_cpu_and_io(unsigned idx, unsigned elapsed)
{
    static ciel_cpu_stats_t prev_cpu;
    static bool have_prev_cpu;
    static ciel_io_stats_t prev_io;
    static bool have_prev_io;

    ciel_cpu_stats_t cs;
    if (!ciel_ioctl(0, CIEL_IOCTL_CPU_STATS, (uintptr_t)&cs)) {
        tm.cpu_stats = cs;
        tm.has_cpu_stats = true;
        uint32_t dt = have_prev_cpu ? cs.uptime_ms - prev_cpu.uptime_ms : elapsed;
        if (have_prev_cpu && dt) {
            uint32_t n = cs.cpu_count;
            if (n < 1) n = 1;
            if (n > CIEL_MAX_STATS_CPUS) n = CIEL_MAX_STATS_CPUS;
            uint32_t sum = 0;
            for (uint32_t i = 0; i < n; i++) {
                uint32_t idle = cs.core_idle_ms[i] - prev_cpu.core_idle_ms[i];
                unsigned pct = idle >= dt ? 0 : (dt - idle) * 100u / dt;
                if (pct > 100u) pct = 100u;
                tm.core_cpu[i][idx] = (uint8_t)pct;
                sum += pct;
            }
            tm.cpu[idx] = (uint8_t)(sum / n);
            uint32_t duser = cs.user_ms - prev_cpu.user_ms;
            uint32_t total_dt = dt * n;
            tm.user_cpu_pct = duser >= total_dt ? 100u : (duser * 100u) / total_dt;
            if (tm.user_cpu_pct > tm.cpu[idx])
                tm.user_cpu_pct = tm.cpu[idx];
            tm.ctx_per_sec = ((cs.context_switches - prev_cpu.context_switches) * 1000u) / dt;
            tm.irq_per_sec = ((cs.interrupts - prev_cpu.interrupts) * 1000u) / dt;
        } else {
            for (uint32_t i = 0; i < CIEL_MAX_STATS_CPUS; i++)
                tm.core_cpu[i][idx] = 0;
        }
        prev_cpu = cs;
        have_prev_cpu = true;
    }

    ciel_io_stats_t io;
    if (!ciel_ioctl(0, CIEL_IOCTL_IO_STATS, (uintptr_t)&io)) {
        tm.io_stats = io;
        tm.has_io_stats = true;
        uint32_t dt = have_prev_io ? io.uptime_ms - prev_io.uptime_ms : elapsed;
        if (have_prev_io && dt) {
            uint64_t dr = io.disk_read_bytes - prev_io.disk_read_bytes;
            uint64_t dw = io.disk_write_bytes - prev_io.disk_write_bytes;
            uint64_t nr = io.net_rx_bytes - prev_io.net_rx_bytes;
            uint64_t nt = io.net_tx_bytes - prev_io.net_tx_bytes;
            tm.disk_read_kibs[idx] = (uint32_t)((dr * 1000u + (uint64_t)dt * 512u) / ((uint64_t)dt * 1024u));
            tm.disk_write_kibs[idx] = (uint32_t)((dw * 1000u + (uint64_t)dt * 512u) / ((uint64_t)dt * 1024u));
            tm.net_rx_kibs[idx] = (uint32_t)((nr * 1000u + (uint64_t)dt * 512u) / ((uint64_t)dt * 1024u));
            tm.net_tx_kibs[idx] = (uint32_t)((nt * 1000u + (uint64_t)dt * 512u) / ((uint64_t)dt * 1024u));
            tm.disk_r_ops_sec = ((io.disk_read_ops - prev_io.disk_read_ops) * 1000u + dt / 2u) / dt;
            tm.disk_w_ops_sec = ((io.disk_write_ops - prev_io.disk_write_ops) * 1000u + dt / 2u) / dt;
            tm.net_rx_pkts_sec = ((io.net_rx_packets - prev_io.net_rx_packets) * 1000u + dt / 2u) / dt;
            tm.net_tx_pkts_sec = ((io.net_tx_packets - prev_io.net_tx_packets) * 1000u + dt / 2u) / dt;
        } else {
            tm.disk_read_kibs[idx] = tm.disk_write_kibs[idx] = 0;
            tm.net_rx_kibs[idx] = tm.net_tx_kibs[idx] = 0;
        }
        prev_io = io;
        have_prev_io = true;
    }
}

void sample(void)
{
    ciel_load_info_t last_load = tm.load, load;
    if (ciel_loadinfo(&load) < 0)
        return;
    tm.load = load;
    ciel_memory_map_t map;
    if (!ciel_ioctl(0, CIEL_IOCTL_MEMORY_MAP, (uintptr_t)&map)) {
        tm.memmap = map;
        tm.has_memmap = true;
    }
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
        memmove(tm.gpu_util, tm.gpu_util + 1, HISTORY - 1);
        memmove(tm.gpu3d_util, tm.gpu3d_util + 1, HISTORY - 1);
        for (unsigned i = 0; i < CIEL_MAX_STATS_CPUS; i++)
            memmove(tm.core_cpu[i], tm.core_cpu[i] + 1, HISTORY - 1);
        memmove(tm.disk_read_kibs, tm.disk_read_kibs + 1, (HISTORY - 1) * sizeof(uint32_t));
        memmove(tm.disk_write_kibs, tm.disk_write_kibs + 1, (HISTORY - 1) * sizeof(uint32_t));
        memmove(tm.net_rx_kibs, tm.net_rx_kibs + 1, (HISTORY - 1) * sizeof(uint32_t));
        memmove(tm.net_tx_kibs, tm.net_tx_kibs + 1, (HISTORY - 1) * sizeof(uint32_t));
        tm.samples--;
    }
    unsigned idx = (unsigned)tm.samples;
    sample_graphics(elapsed);
    tm.cpu[idx] = (uint8_t)cpu;
    sample_cpu_and_io(idx, elapsed);
    tm.mem[idx] = (uint8_t)mem;
    tm.samples++;

    unsigned selected_pid = (tm.selected >= 0 && tm.selected < tm.count)
                                ? tm.rows[tm.selected].info.pid : 0;
    if (!last_load.uptime_ms)
        selected_pid = ciel_getpid();
    int old_count = tm.total_count;
    tm.total_count = 0;
    tm.threads = 0;
    ciel_process_info_t info;
    for (unsigned i = 0; ciel_proclist(i, &info) == 1; i++) {
        if (info.state == CIEL_PROC_EXITED)
            continue;
        if (!reserve_rows((unsigned)tm.total_count + 1)) {
            tm.message = "Not enough memory to list all processes";
            break;
        }
        row_t *row = &tm.all_rows[tm.total_count];
        memset(row, 0, sizeof(*row));
        if (ciel_task_info(info.pid, &row->task))
            continue;
        tm.threads += row->task.threads;
        tm.total_count++;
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
    for (int p = 0; p < tm.total_count; p++) {
        previous[p].pid = tm.all_rows[p].info.pid;
        previous[p].cpu_ms = tm.all_rows[p].info.cpu_ms;
    }
    classify_all();
    prune_collapsed();

    /* Preserve selection through sort_rows() by seeding a dummy row when needed. */
    if (selected_pid && tm.total_count) {
        memset(&tm.rows[0], 0, sizeof(tm.rows[0]));
        tm.rows[0].info.pid = selected_pid;
        tm.count = 1;
        tm.selected = 0;
    } else {
        tm.count = 0;
        tm.selected = -1;
    }
    sort_rows();
    if (tm.selected < 0 && tm.modal == PROPERTIES) {
        tm.modal = NONE;
        tm.message = "Process exited";
    }
    if (tm.tab == DEVICES)
        sample_devices();
}
