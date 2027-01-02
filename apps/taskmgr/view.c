#include "taskmgr.h"
#include <ciel/string.h>

static void append(char *out, size_t size, const char *text)
{
    size_t used = strlen(out);
    if (used < size)
        ciel_strlcpy(out + used, text, size - used);
}

static void append_u32(char *out, size_t size, uint32_t value)
{
    char number[11];
    ciel_u32(number, value);
    append(out, size, number);
}

const int *tab_edges(int width)
{
    static const int normal[] = {5, 105, 188, 286, 358, 428, 504};
    static const int compact[] = {5, 60, 138, 186, 250, 312, 380};
    return width < 515 ? compact : normal;
}

static const char *const tabs[] = {"Applications", "Processes", "Performance", "Memory", "Devices", "Graphics"};
static const char *const small_tabs[] = {"Apps", "Processes", "CPU", "Memory", "Devices", "Graphics"};
static const char *const labels[] = {"Name", "PID", "User", "CPU", "Memory", "Threads"};

static void number(char text[32], unsigned n, const char *suffix)
{
    ciel_u32(text, n);
    append(text, 32, suffix);
}

static void duration(char text[32], unsigned seconds)
{
    text[0] = 0;
    for (unsigned unit = 3600; unit; unit /= 60) {
        if (unit != 3600)
            append(text, 32, ":");
        if (seconds / unit < 10)
            append(text, 32, "0");
        append_u32(text, 32, seconds / unit);
        seconds %= unit;
    }
}

static void right(ciel_canvas_t *c, int x, int y, int width, const char *text, uint32_t ink)
{
    int dx = width - (int)font_measure(c->font, text, 128);
    ciel_canvas_text(c, x + (dx > 0 ? dx : 0), y, width, text, ink);
}

static void triangle(ciel_canvas_t *c, int x, int y, bool down)
{
    for (int i = 0; i < 5; i++)
        ciel_canvas_fill(c, x - 4 + i, y + (down ? i : 4 - i), 9 - 2 * i, 1, c->theme->foreground);
}

static void graph(ciel_canvas_t *c, int x, int y, int w, int h, const uint8_t *data)
{
    if (w < 8 || h < 8 || c->tx >= x + w || c->ty >= y + h ||
        c->tx + c->width <= x || c->ty + c->height <= y)
        return;
    ciel_canvas_fill(c, x, y, w, h, c->theme->surface);
    uint32_t grid = ciel_color_midpoint(c->theme->border, c->theme->panel);
    int step = h < 50 ? 9 : 16;
    for (int dx = w - 3; dx > 1; dx -= step)
        ciel_canvas_fill(c, x + dx, y + 2, 1, h - 4, grid);
    for (int dy = h - 3; dy > 1; dy -= step)
        ciel_canvas_fill(c, x + 2, y + dy, w - 4, 1, grid);
    ciel_canvas_frame(c, x, y, w, h, c->theme->border);
    /* Anchor the newest sample to the right. Draw connected segments even
     * when adjacent samples land in the same column of a small graph. */
    int last_x = 0, last_y = 0;
    for (int i = 0; i < tm.samples; i++) {
        int px = x + w - 3 - (tm.samples - 1 - i) * (w - 5) / (HISTORY - 1);
        int py = y + h - 4 - data[i] * (h - 6) / 100;
        if (!i) {
            last_x = px;
            last_y = py;
        }
        if (px >= c->tx && last_x < c->tx + c->width) {
            int prev = last_y;
            for (int col = last_x; col <= px; col++) {
                int next = col == px ? py :
                    last_y + (py - last_y) * (col - last_x) / (px - last_x);
                int top = prev < next ? prev : next;
                ciel_canvas_fill(c, col, top, 1, prev + next - 2 * top + 2, c->theme->accent);
                prev = next;
            }
        }
        last_x = px;
        last_y = py;
    }
}

int visible_rows(int height)
{
    int n = (height - TABLE - HEADER - FOOTER - 4) / ROW;
    return n > 0 ? n : 1;
}

int column_x(int w, int index)
{
    int end = w - SCROLL - 6;
    int threads = w >= 560 ? 82 : w >= 480 ? 68 : 0;
    int ram = w >= 560 ? 102 : 86;
    int cpu = w >= 560 ? 71 : 55;
    int user = w >= 560 ? 88 : w >= 408 ? 68 : 0;
    int pid = w >= 560 ? 62 : w >= 345 ? 44 : 0;
    switch (index) {
    case NAME: return 7;
    case PID: return end - threads - ram - cpu - user - pid;
    case USER: return end - threads - ram - cpu - user;
    case CPU: return end - threads - ram - cpu;
    case RAM: return end - threads - ram;
    case THREADS: return end - threads;
    default: return end;
    }
}

static void header(ciel_canvas_t *c, int x, int w, const char *label, bool sorted)
{
    if (w < 1)
        return;
    const ciel_gui_theme_t *t = c->theme;
    ciel_canvas_gradient(c, x, TABLE + 1, w, HEADER - 1, t->panel_light, t->panel);
    ciel_canvas_fill(c, x, TABLE + 1, 1, HEADER - 1, t->surface);
    ciel_canvas_fill(c, x + w - 1, TABLE + 1, 1, HEADER - 1, t->border);
    ciel_canvas_fill(c, x, TABLE + HEADER, w, 1, t->border);
    int pad = w <= 68 ? 4 : 9;
    ciel_canvas_text(c, x + pad, TABLE + 5, w - pad, label, t->foreground);
    if (sorted)
        triangle(c, x + w - 12, TABLE + 10, tm.descending);
}

static void disclosure(ciel_canvas_t *c, int x, int y, bool expanded, uint32_t ink)
{
    if (expanded) {
        for (int i = 0; i < 4; i++)
            ciel_canvas_fill(c, x + i, y + 1 + i, 7 - 2 * i, 1, ink);
    } else {
        for (int i = 0; i < 4; i++)
            ciel_canvas_fill(c, x + 2 + i, y + i, 1, 7 - 2 * i, ink);
    }
}

static void process_cell(ciel_canvas_t *c, ciel_cell_t cell, const void *context)
{
    const row_t *row = &((const row_t *)context)[cell.row];
    if (row->is_header) {
        const ciel_gui_theme_t *t = c->theme;
        ciel_canvas_fill(c, cell.x, cell.y, cell.width, ROW, t->panel);
        if (cell.row > 0)
            ciel_canvas_fill(c, cell.x, cell.y, cell.width, 1, t->border);
        ciel_canvas_fill(c, cell.x, cell.y + ROW - 1, cell.width, 1, t->border);
        if (cell.column == NAME) {
            ciel_canvas_fill(c, cell.x + 8, cell.y + 5, 3, ROW - 10, t->accent);
            ciel_canvas_text(c, cell.x + 17, cell.y + 4, cell.width - 20, row->name, t->foreground);
        }
        return;
    }
    uint32_t ink = cell.selected ? c->theme->accent_text : c->theme->foreground;
    uint32_t guide = cell.selected ? c->theme->accent_text : c->theme->border;
    int x = cell.x, y = cell.y + 4, w = cell.width;
    char text[64];
    switch (cell.column) {
    case NAME:
        if (tm.tab == PROCESSES && tm.tree_view) {
            const int step = 16;
            int base = x + 6;
            int mid = cell.y + ROW / 2;
            for (int d = 0; d < (int)row->depth; d++) {
                int gx = base + d * step + 5;
                if (d + 1 < (int)row->depth) {
                    if (row->ancestor_mask & (1u << d))
                        ciel_canvas_fill(c, gx, cell.y, 1, ROW, guide);
                } else {
                    int vh = row->is_last ? (mid - cell.y + 1) : ROW;
                    int hw = row->has_children ? 9 : 18;
                    ciel_canvas_fill(c, gx, cell.y, 1, vh, guide);
                    ciel_canvas_fill(c, gx, mid, hw, 1, guide);
                }
            }
            int ix = base + (int)row->depth * step;
            if (row->has_children)
                disclosure(c, ix + 1, cell.y + 8, !row->collapsed, ink);
            int icon_x = ix + 13;
            int text_x = icon_x + 21;
            int avail = x + w - text_x - 3;
            if (icon_x + 16 < x + w)
                ciel_canvas_icon(c, row->icon, icon_x, y - 1, 16);
            if (avail > 8) {
                if (row->collapsed && row->child_count > 0) {
                    ciel_strlcpy(text, row->name, sizeof(text));
                    append(text, sizeof(text), " (");
                    append_u32(text, sizeof(text), row->child_count);
                    append(text, sizeof(text), ")");
                    ciel_canvas_text(c, text_x, y, avail, text, ink);
                } else {
                    ciel_canvas_text(c, text_x, y, avail, row->name, ink);
                }
            }
        } else {
            ciel_canvas_icon(c, row->icon, x + 8, y - 1, 16);
            ciel_canvas_text(c, x + 32, y, w - 35, row->name, ink);
        }
        return;
    case USER:
        ciel_canvas_text(c, x + 6, y, w - 8, row->task.username, ink);
        return;
    case CPU: number(text, row->collapsed ? row->group_cpu : row->cpu_percent, "%"); break;
    case RAM: number(text, row->collapsed ? row->group_ram : usage(row), " KiB"); break;
    case THREADS: ciel_u32(text, row->collapsed ? row->group_threads : row->task.threads); break;
    default: ciel_u32(text, row->info.pid); break;
    }
    right(c, x, y, w - 8, text, ink);
}

static void process_table(ciel_canvas_t *c, int w, int visible)
{
    int col[COLUMNS + 1];
    for (int j = 0; j <= COLUMNS; j++)
        col[j] = column_x(w, j);
    if (c->ty < TABLE + HEADER + 1) {
        for (int j = 0; j < COLUMNS; j++) {
            int width = col[j + 1] - col[j];
            const char *label = j == RAM && tm.private_only ? "Private" : labels[j];
            if (j == THREADS && width < 76 && tm.sort == j)
                label = "Thr.";
            header(c, col[j], width, label, tm.sort == j);
        }
    }
    ciel_rows_t rows = {TABLE + HEADER + 2, ROW, tm.scroll, visible, tm.count};
    ciel_canvas_grid(c, (ciel_grid_t){rows, col, COLUMNS, tm.selected}, process_cell, tm.rows);
}

static const char *device_name(const ciel_pci_info_t *d)
{
    switch (d->class_code) {
    case 1: return d->subclass == 1 ? "IDE controller" : "Storage";
    case 2: return "Network";
    case 3: return "Display";
    case 4: return d->subclass == 1 || d->subclass == 3 ? "Audio" : "Multimedia";
    case 6: return d->subclass == 0 ? "Host bridge" : d->subclass == 1 ? "ISA bridge" : "Bridge";
    case 12: return d->subclass == 3 ? "USB controller" : "Serial bus";
    default: return "PCI device";
    }
}

static void device_table(ciel_canvas_t *c, int w, int visible)
{
    int end = w - SCROLL - 6, address = end * 34 / 100;
    int id = end * 56 / 100, driver = end * 76 / 100;
    header(c, 7, address - 7, "Device", false);
    header(c, address, id - address, "Address", false);
    header(c, id, driver - id, "PCI ID", false);
    header(c, driver, end - driver, "Driver", false);
    ciel_rows_t rows = {TABLE + HEADER + 6, ROW, tm.scroll, visible, tm.device_count};
    ciel_range_t range = ciel_canvas_rows(c, rows);
    for (int i = range.begin; i < range.end; i++) {
        const ciel_pci_info_t *d = &tm.devices[i];
        int y = rows.top + (i - rows.first) * ROW;
        const char *icon = d->class_code == 1 ? "drive" : d->class_code == 2 ? "network" :
                           d->class_code == 3 ? "display" : d->class_code == 4 ? "volume" : "chip";
        char code[] = "0000:0000";
        for (int j = 0; j < 4; j++) {
            code[3 - j] = "0123456789abcdef"[(d->vendor_id >> (j * 4)) & 15];
            code[8 - j] = "0123456789abcdef"[(d->device_id >> (j * 4)) & 15];
        }
        uint32_t ink = c->theme->foreground;
        ciel_canvas_icon(c, icon, 15, y, 16);
        ciel_canvas_text(c, 39, y, address - 42, device_name(d), ink);
        ciel_canvas_text(c, address + 6, y, id - address - 8,
                         !strncmp(d->address, "pci:", 4) ? d->address + 4 : d->address, ink);
        ciel_canvas_text(c, id + 6, y, driver - id - 7, code, ink);
        ciel_canvas_text(c, driver + 6, y, end - driver - 8, *d->driver ? d->driver : "Unbound",
                         *d->driver ? ink : c->theme->muted);
    }
}

ciel_scrollbar_t table_scrollbar(int w, int h)
{
    return (ciel_scrollbar_t){w - SCROLL - 6, TABLE, SCROLL, h - FOOTER - TABLE,
                              tm.scroll, visible_rows(h), tm.tab == DEVICES ? tm.device_count : tm.count};
}

static void table(ciel_canvas_t *c, int w, int h)
{
    int bottom = h - FOOTER, visible = visible_rows(h);
    const ciel_gui_theme_t *t = c->theme;
    ciel_canvas_fill(c, 6, TABLE, w - 12, bottom - TABLE, t->surface);
    ciel_canvas_frame(c, 6, TABLE, w - 12, bottom - TABLE, t->border);
    if (tm.tab == DEVICES)
        device_table(c, w, visible);
    else
        process_table(c, w, visible);
    ciel_canvas_scrollbar(c, table_scrollbar(w, h));
}

static void metric(ciel_canvas_t *c, int x, int y, int width, const char *label,
                   unsigned value, const char *suffix)
{
    char text[32];
    number(text, value, suffix);
    ciel_canvas_text(c, x, y, width, label, c->theme->muted);
    right(c, x, y, width, text, c->theme->foreground);
}

static void graphics(ciel_canvas_t *c, int w, int h)
{
    int x = 14, width = w - 28, y = TABLE + 5;
    if (!tm.interval) {
        ciel_canvas_text(c, x, y, width, "Waiting for the next sample...", c->theme->muted);
        return;
    }
    const ciel_frame_stats_t *s = &tm.graphics;
    int room = h - FOOTER - y;
    bool detail = room >= 170 && tm.scanout.renderer[0];
    int step = detail && room < 210 ? room / 10 : room < 150 ? 17 : 21;
    int chart = room - (detail ? 10 : 6) * step;
    metric(c, x, y, width, "Desktop presentations", tm.fps[tm.samples - 1], " fps");
    y += step;
    if (chart > 30) {
        graph(c, x, y, width, chart - 6, tm.fps);
        y += chart;
    }
    int col = (width - 18) / 2, right_x = x + col + 18;
    metric(c, x, y, col, "Compose", s->compose_ms, " ms");
    metric(c, right_x, y, col, "Present", s->present_ms, " ms");
    metric(c, x, y + step, col, "App paint", s->paint_ms, " ms");
    metric(c, right_x, y + step, col, "Commits", s->commits, "");
    metric(c, x, y + 2 * step, col, "Tiles sent", s->uploaded, "");
    metric(c, right_x, y + 2 * step, col, "Changed", s->changed, "");
    metric(c, x, y + 3 * step, col, "Upload", s->upload_bytes / 1024, " KiB");
    metric(c, right_x, y + 3 * step, col, "Over 16 ms", s->slow_frames, "");
    metric(c, x, y + 4 * step, col, "Cancelled", s->cancelled, "");
    metric(c, right_x, y + 4 * step, col, "Moves merged", s->merged_moves, "");
    if (detail) {
        const ciel_scanout_stats_t *d = &tm.scanout;
        metric(c, x, y + 5 * step, col, "DMA", d->dma_pixels / 256, " KiB");
        metric(c, right_x, y + 5 * step, col, "GPU copies", d->copies, "");
        metric(c, x, y + 6 * step, col, "Queue kicks", d->kicks, "");
        metric(c, right_x, y + 6 * step, col, "Timer IRQs", d->timer_irqs, "");
        metric(c, x, y + 7 * step, col, "Commands", d->commands, "");
        metric(c, right_x, y + 7 * step, col, "GPU fills", d->fills, "");
        ciel_canvas_text(c, x, y + 8 * step, col, d->renderer, c->theme->foreground);
        right(c, right_x, y + 8 * step, col, d->hardware_cursor ? "Hardware cursor" :
              "Software cursor", c->theme->foreground);
    }
}

static void charts(ciel_canvas_t *c, int w, int h)
{
    int x = 20, y = TABLE + 8, width = w - 40, space = h - FOOTER - y;
    const ciel_load_info_t *l = &tm.load;
    if (tm.tab == PERFORMANCE) {
        int half = space / 2;
        for (int i = 0; i < 2; i++, y += half) {
            const uint8_t *data = i ? tm.mem : tm.cpu;
            metric(c, x, y, width, i ? "Physical memory" : "CPU usage", data[tm.samples - 1], "%");
            graph(c, x, y + 21, width, half - 32, data);
        }
    } else {
        metric(c, x, y, width, "Physical memory", l->memory_total_kib, " KiB");
        graph(c, x, y + 22, width, space - 125, tm.mem);
        y += space - 90;
        int col = (width - 32) / 2;
        metric(c, x, y, col, "Used", l->memory_total_kib - l->memory_free_kib, " KiB");
        metric(c, x, y + 26, col, "Free", l->memory_free_kib, " KiB");
        metric(c, x + col + 32, y, col, "Heap used", l->heap_used_kib, " KiB");
        metric(c, x + col + 32, y + 26, col, "Heap size", l->heap_total_kib, " KiB");
        metric(c, x, y + 54, width, "Mapped user pages (including shared)", l->user_kib, " KiB");
    }
}

static void footer(ciel_canvas_t *c, int w, int h)
{
    const ciel_gui_theme_t *t = c->theme;
    int y = h - FOOTER + 10;
    bool processes = tm.tab == APPS || tm.tab == PROCESSES;
    int left = w - 2 * BUTTON - BUTTON_GAP - 10;
    char text[64] = "CPU ";
    if (tm.paused)
        ciel_strlcpy(text, "Paused", sizeof(text));
    else {
        append_u32(text, sizeof(text), tm.cpu[tm.samples - 1]);
        append(text, sizeof(text), "%");
    }
    char ram[40] = "RAM ";
    if (processes && w < 480) {
        append_u32(ram, sizeof(ram), tm.mem[tm.samples - 1]);
        append(ram, sizeof(ram), "%");
    } else {
        append_u32(ram, sizeof(ram), (tm.load.memory_total_kib - tm.load.memory_free_kib + 512) / 1024);
        append(ram, sizeof(ram), "/");
        append_u32(ram, sizeof(ram), (tm.load.memory_total_kib + 512) / 1024);
        append(ram, sizeof(ram), " MiB");
    }
    int ram_width = (int)font_measure(c->font, ram, sizeof(ram));
    bool show_pat = tm.tab == GRAPHICS && w >= 490;
    int available = processes ? left : show_pat ? w - 116 : w;
    int gw = (available - 106 - ram_width) / 2;
    if (gw > 110)
        gw = 110;
    if (gw < 24)
        gw = 0;
    graph(c, 12, y, gw, 36, tm.cpu);
    ciel_canvas_text(c, 18 + gw, y + 10, 68, text, t->foreground);
    graph(c, 91 + gw, y, gw, 36, tm.mem);
    ciel_canvas_text(c, 97 + 2 * gw, y + 10, ram_width, ram, t->foreground);
    if (processes) {
        bool has_sel = tm.selected >= 0 && tm.selected < tm.count && !tm.rows[tm.selected].is_header;
        bool can_end = has_sel && tm.rows[tm.selected].info.pid != tm.self;
        const char *end_lbl = tm.tab == APPS ? "End Task" : "End Process";
        ciel_canvas_button(c, left, y + 4, BUTTON, 28, "Properties", false);
        ciel_canvas_button(c, w - BUTTON - 10, y + 4, BUTTON, 28, can_end ? end_lbl : "", false);
        if (!can_end)
            ciel_canvas_text(c, w - BUTTON - 1, y + 10, 90, end_lbl, t->border);
    } else if (show_pat)
        right(c, w - 154, y + 10, 138, tm.graphics.write_combining ? "PAT: WC" : "PAT: default", t->muted);
    else if (w - 2 * gw - ram_width >= 254)
        right(c, w - 154, y + 10, 138, "Last 60 samples", t->muted);
    ciel_canvas_gradient(c, 0, h - 24, w, 24, t->background, t->panel);
    ciel_canvas_fill(c, 0, h - 24, w, 1, t->border);
    ciel_canvas_fill(c, 0, h - 23, w, 1, t->panel_light);
    if (tm.message)
        ciel_canvas_text(c, 11, h - 19, w - 170, tm.message, t->danger);
    else if (tm.tab == GRAPHICS)
        metric(c, 11, h - 19, 201, "Sample interval", tm.interval, " ms");
    else if (tm.tab == APPS) {
        number(text, (unsigned)tm.app_count, tm.app_count == 1 ? " application" : " applications");
        ciel_canvas_text(c, 11, h - 19, 130, text, t->foreground);
        number(text, (unsigned)tm.total_count, tm.total_count == 1 ? " process" : " processes");
        ciel_canvas_text(c, w / 3, h - 19, 110, text, t->foreground);
    } else {
        bool pci = tm.tab == DEVICES;
        int nproc = tm.total_count ? tm.total_count : tm.count;
        number(text, pci ? tm.device_count : nproc, pci ? " devices" :
               nproc == 1 ? " process" : " processes");
        ciel_canvas_text(c, 11, h - 19, 120, text, t->foreground);
        number(text, pci ? tm.bound : tm.threads, pci ? " bound" :
               tm.threads == 1 ? " thread" : " threads");
        ciel_canvas_text(c, w / 3, h - 19, 100, text, t->foreground);
    }
    char time[32];
    duration(time, tm.load.uptime_ms / 1000);
    ciel_strlcpy(text, "Uptime ", sizeof(text));
    append(text, sizeof(text), time);
    right(c, w - 182, h - 19, 150, text, t->foreground);
}

ciel_dialog_t manager_dialog(int w, int h)
{
    return (ciel_dialog_t){
        .box = {(w - 368) / 2, (h - 258) / 2, 368, 258},
        .title = "Process properties",
        .accept = NULL,
        .cancel = "Close"
    };
}

static void dialog(ciel_canvas_t *c, int w, int h)
{
    ciel_dialog_t d = manager_dialog(w, h);
    int x = d.box.x, y = d.box.y;
    if (c->tx >= x + d.box.width + 3 || c->tx + c->width <= x ||
        c->ty >= y + d.box.height + 3 || c->ty + c->height <= y)
        return;
    const ciel_gui_theme_t *t = c->theme;
    ciel_canvas_dialog(c, d);
    if (tm.selected >= 0 && tm.selected < tm.count && !tm.rows[tm.selected].is_header) {
        const row_t *r = &tm.rows[tm.selected];
        ciel_canvas_icon(c, r->icon, x + 14, y + 35, 16);
        ciel_canvas_text(c, x + 38, y + 35, 218, r->name, t->foreground);
        metric(c, x + 258, y + 35, 94, "PID", r->info.pid, "");
        const ciel_memory_info_t *m = &r->task.memory;
        const char *kind = r->is_system ? "System" : r->is_app ? "Application" : "User";
        const char *state = r->info.state == CIEL_PROC_RUNNING ? "Running" :
                            r->info.state == CIEL_PROC_BLOCKED ? "Waiting" : "Ready";
        char sub[64];
        ciel_strlcpy(sub, kind, sizeof(sub));
        append(sub, sizeof(sub), " · ");
        append(sub, sizeof(sub), *r->info.app_id ? r->info.app_id : r->info.executable);
        ciel_canvas_text(c, x + 14, y + 60, 242, sub, t->muted);
        right(c, x + 254, y + 60, 98, state, t->foreground);
        const row_t *par = find_process(r->info.parent_pid);
        char ptext[64] = "None";
        if (par) {
            ciel_strlcpy(ptext, par->name, sizeof(ptext));
            append(ptext, sizeof(ptext), " (PID ");
            append_u32(ptext, sizeof(ptext), par->info.pid);
            append(ptext, sizeof(ptext), ")");
        } else if (r->info.parent_pid) {
            ciel_strlcpy(ptext, "PID ", sizeof(ptext));
            append_u32(ptext, sizeof(ptext), r->info.parent_pid);
        }
        ciel_canvas_text(c, x + 14, y + 84, 120, "Parent", t->muted);
        right(c, x + 14, y + 84, 338, ptext, t->foreground);
        metric(c, x + 14, y + 105, 338, "CPU time", r->info.cpu_ms, " ms");
        metric(c, x + 14, y + 126, 338, "Private", m->private_kib, " KiB");
        metric(c, x + 14, y + 147, 338, "Shared", m->shared_kib, " KiB");
        metric(c, x + 14, y + 168, 338, "Graphics", m->graphics_kib, " KiB");
        metric(c, x + 14, y + 189, 338, "Compositor cache", m->cache_kib, " KiB");
    }
}

void paint(ciel_widget_view_t *v, ciel_canvas_t *c, void *context)
{
    (void)context;
    int w = v->width, h = v->height;
    const ciel_gui_theme_t *t = c->theme;
    ciel_canvas_fill(c, 0, CIEL_MENU_HEIGHT, w, h - CIEL_MENU_HEIGHT, t->panel);
    if (w < 390 || h < 260) {
        ciel_canvas_text(c, 10, 42, w - 16, "Enlarge this window", t->foreground);
        return;
    }
    if (c->ty <= TABLE) {
        ciel_canvas_fill(c, 0, TABLE - 6, w, 1, t->border);
        ciel_canvas_fill(c, 0, TABLE - 5, w, 1, t->panel_light);
        ciel_canvas_tabs(c, tab_edges(w), 31, 26, w < 515 ? small_tabs : tabs, TABS, tm.tab);
    }
    if (c->ty + c->height > TABLE && c->ty < h - FOOTER) {
        if (tm.tab == APPS || tm.tab == PROCESSES || tm.tab == DEVICES)
            table(c, w, h);
        else if (tm.tab == GRAPHICS)
            graphics(c, w, h);
        else
            charts(c, w, h);
    }
    if (c->ty + c->height > h - FOOTER)
        footer(c, w, h);
    if (tm.modal)
        dialog(c, w, h);
}
