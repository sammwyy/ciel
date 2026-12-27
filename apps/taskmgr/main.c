/* Task Manager: live CPU and memory graphs, the process table and
 * "End task". Statistics are sampled once a second. */
#include <ciel/string.h>
#include <ciel/widgets.h>

#define HISTORY 60
#define MAX_ROWS 16
#define ROW_H 20
#define GRAPH_H 64
#define HEADER_H 44
#define BUTTON_W 96

typedef struct {
    ciel_process_info_t info;
    ciel_memory_info_t memory;
    char name[CIEL_NAME_MAX];
    char icon[CIEL_ICON_KEY_MAX];
    unsigned cpu_percent;
} row_t;

static ciel_widget_view_t ui;
static row_t rows[MAX_ROWS];
static unsigned row_count;
static int selected = -1;
static uint32_t selected_pid;
static uint8_t cpu_history[HISTORY];
static uint8_t mem_history[HISTORY];
static unsigned history_count;
static ciel_load_info_t load, last_load;
static char status_line[64];

static struct {
    uint32_t pid, cpu_ms;
} previous[MAX_ROWS];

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

static void format_kib(char *out, size_t size, uint32_t kib)
{
    out[0] = '\0';
    if (kib >= 10240) {
        append_u32(out, size, kib / 1024);
        append(out, size, " MiB");
    } else {
        append_u32(out, size, kib);
        append(out, size, " KiB");
    }
}

static void describe(row_t *row)
{
    ciel_app_info_t app;
    if (row->info.app_id[0] && ciel_app_info(row->info.app_id, &app) == 0) {
        ciel_strlcpy(row->name, app.name, sizeof(row->name));
        ciel_strlcpy(row->icon, app.icon, sizeof(row->icon));
    } else {
        ciel_strlcpy(row->name, row->info.executable, sizeof(row->name));
        ciel_strlcpy(row->icon, "app", sizeof(row->icon));
    }
}

static void sample(void)
{
    last_load = load;
    if (ciel_loadinfo(&load) < 0)
        return;
    uint32_t elapsed = load.uptime_ms - last_load.uptime_ms;

    unsigned cpu = 0;
    if (last_load.uptime_ms && elapsed) {
        uint32_t idle = load.idle_ms - last_load.idle_ms;
        cpu = idle >= elapsed ? 0 : (elapsed - idle) * 100 / elapsed;
    }
    unsigned mem = load.memory_total_kib ?
        (load.memory_total_kib - load.memory_free_kib) * 100 /
        load.memory_total_kib : 0;
    if (history_count == HISTORY) {
        memmove(cpu_history, cpu_history + 1, HISTORY - 1);
        memmove(mem_history, mem_history + 1, HISTORY - 1);
        history_count--;
    }
    cpu_history[history_count] = (uint8_t)cpu;
    mem_history[history_count] = (uint8_t)mem;
    history_count++;

    row_count = 0;
    ciel_process_info_t info;
    for (unsigned i = 0; row_count < MAX_ROWS &&
                         ciel_proclist(i, &info) == 1; i++) {
        if (info.state == CIEL_PROC_EXITED)
            continue;
        row_t *row = &rows[row_count++];
        row->info = info;
        if (ciel_process_memory(info.pid, &row->memory))
            row->memory = (ciel_memory_info_t){ .private_kib = info.pages * 4 };
        row->cpu_percent = 0;
        describe(row);
        for (unsigned p = 0; p < MAX_ROWS; p++)
            if (previous[p].pid == info.pid) {
                uint32_t used = info.cpu_ms - previous[p].cpu_ms;
                if (elapsed)
                    row->cpu_percent = used >= elapsed ? 100 :
                                       used * 100 / elapsed;
                break;
            }
    }
    for (unsigned p = 0; p < MAX_ROWS; p++) {
        previous[p].pid = p < row_count ? rows[p].info.pid : 0;
        previous[p].cpu_ms = p < row_count ? rows[p].info.cpu_ms : 0;
    }

    selected = -1;
    for (unsigned i = 0; i < row_count; i++)
        if (rows[i].info.pid == selected_pid)
            selected = (int)i;
    ui.dirty = true;
}

static void graph(ciel_canvas_t *canvas, int x, int y, int w, int h,
                  const uint8_t *values, const char *title, unsigned now,
                  uint32_t color, const ciel_gui_theme_t *theme)
{
    ciel_canvas_fill(canvas, x, y, w, h, theme->terminal_bg);
    for (int gy = 1; gy < 4; gy++)
        ciel_canvas_fill(canvas, x + 1, y + gy * h / 4, w - 2, 1, 0x1f2a3au);
    for (int gx = 1; gx < 6; gx++)
        ciel_canvas_fill(canvas, x + gx * w / 6, y + 1, 1, h - 2, 0x1f2a3au);
    int inner = h - 2;
    int step = (w - 2) / (HISTORY - 1);
    if (step < 1)
        step = 1;
    int start = x + w - 1 - (int)(history_count ? history_count - 1 : 0) * step;
    for (unsigned i = 0; i < history_count; i++) {
        int bar = values[i] * inner / 100;
        int px = start + (int)i * step;
        if (px < x + 1)
            continue;
        int width = step;
        if (px + width > x + w - 1)
            width = x + w - 1 - px;
        ciel_canvas_fill(canvas, px, y + 1 + inner - bar, width, bar,
                          (color & 0xfefefeu) >> 1);
        ciel_canvas_fill(canvas, px, y + 1 + inner - bar, width,
                          bar ? 1 : 0, color);
    }
    ciel_canvas_frame(canvas, x, y, w, h, theme->border);
    char label[40] = "";
    append(label, sizeof(label), title);
    append(label, sizeof(label), " ");
    append_u32(label, sizeof(label), now);
    append(label, sizeof(label), "%");
    ciel_canvas_text(canvas, x + 6, y + 4, w - 12, label, theme->terminal_text);
}

static int table_top(void)
{
    return HEADER_H + GRAPH_H + 16;
}

static int footer_top(void)
{
    return (int)ui.height - 34;
}

static int end_button_x(void)
{
    return (int)ui.width - BUTTON_W - 12;
}

static void paint(ciel_widget_view_t *view, ciel_canvas_t *canvas,
                  void *context)
{
    (void)context;
    const ciel_gui_theme_t *theme = &view->theme;
    int w = (int)view->width, h = (int)view->height;
    ciel_canvas_fill(canvas, 0, 0, w, h, theme->background);
    ciel_canvas_icon(canvas, "taskmgr", 12, 6, 32);
    ciel_canvas_text(canvas, 52, 8, w - 64, "Task Manager", theme->foreground);
    char summary[64] = "";
    append_u32(summary, sizeof(summary), load.processes);
    append(summary, sizeof(summary), " of ");
    append_u32(summary, sizeof(summary), load.process_max);
    append(summary, sizeof(summary), " process slots in use");
    ciel_canvas_text(canvas, 52, 24, w - 64, summary, theme->muted);

    int gw = (w - 36) / 2;
    graph(canvas, 12, HEADER_H, gw, GRAPH_H, cpu_history, "CPU",
          history_count ? cpu_history[history_count - 1] : 0, 0x6ee7b7u, theme);
    graph(canvas, 24 + gw, HEADER_H, gw, GRAPH_H, mem_history, "Memory",
          history_count ? mem_history[history_count - 1] : 0, 0x80acf0u, theme);

    /* Process table */
    int top = table_top(), bottom = footer_top() - 8;
    int cname = 70, cstate = w - 250, cmem = w - 170, ccpu = w - 70;
    ciel_canvas_fill(canvas, 12, top, w - 24, bottom - top, theme->border);
    ciel_canvas_fill(canvas, 13, top + 1, w - 26, bottom - top - 2,
                      theme->surface);
    ciel_canvas_fill(canvas, 13, top + 1, w - 26, ROW_H, theme->panel);
    ciel_canvas_text(canvas, 20, top + 3, 48, "PID", theme->foreground);
    ciel_canvas_text(canvas, cname, top + 3, cstate - cname, "Name",
                      theme->foreground);
    ciel_canvas_text(canvas, cstate, top + 3, 72, "State", theme->foreground);
    ciel_canvas_text(canvas, cmem, top + 3, 96, "Private", theme->foreground);
    ciel_canvas_text(canvas, ccpu, top + 3, 56, "CPU", theme->foreground);
    ciel_canvas_fill(canvas, 13, top + ROW_H + 1, w - 26, 1, theme->border);

    int y = top + ROW_H + 3;
    for (unsigned i = 0; i < row_count && y + ROW_H <= bottom; i++, y += ROW_H) {
        const row_t *row = &rows[i];
        bool chosen = (int)i == selected;
        uint32_t ink = chosen ? theme->accent_text : theme->foreground;
        if (chosen)
            ciel_canvas_fill(canvas, 14, y, w - 28, ROW_H, theme->selection);
        char text[24];
        ciel_u32(text, row->info.pid);
        ciel_canvas_text(canvas, 20, y + 2, 48, text, ink);
        ciel_canvas_icon(canvas, row->icon, cname - 20, y + 2, 16);
        ciel_canvas_text(canvas, cname, y + 2, cstate - cname - 8, row->name,
                          ink);
        const char *state = row->info.state == CIEL_PROC_RUNNING ? "running" :
                            row->info.state == CIEL_PROC_BLOCKED ? "waiting" :
                                                                    "ready";
        ciel_canvas_text(canvas, cstate, y + 2, 72, state,
                          chosen ? ink : theme->muted);
        format_kib(text, sizeof(text), row->memory.private_kib);
        ciel_canvas_text(canvas, cmem, y + 2, 96, text, ink);
        text[0] = '\0';
        append_u32(text, sizeof(text), row->cpu_percent);
        append(text, sizeof(text), "%");
        ciel_canvas_text(canvas, ccpu, y + 2, 56, text, ink);
    }
    if (!row_count)
        ciel_canvas_text(canvas, 20, y + 2, w - 40, "No user processes",
                          theme->muted);

    /* Footer: memory summary and End task. */
    int fy = footer_top();
    char used[24], total[24], heap[24];
    format_kib(used, sizeof(used),
               load.memory_total_kib - load.memory_free_kib);
    format_kib(total, sizeof(total), load.memory_total_kib);
    format_kib(heap, sizeof(heap), load.heap_used_kib);
    char line[96] = "RAM ";
    append(line, sizeof(line), used);
    append(line, sizeof(line), " / ");
    append(line, sizeof(line), total);
    append(line, sizeof(line), "  heap ");
    append(line, sizeof(line), heap);
    if (selected >= 0) {
        const ciel_memory_info_t *m = &rows[selected].memory;
        ciel_strlcpy(line, "Shared ", sizeof(line));
        append_u32(line, sizeof(line), m->shared_kib);
        append(line, sizeof(line), "  Gfx ");
        append_u32(line, sizeof(line), m->graphics_kib);
        append(line, sizeof(line), "  Cache ");
        append_u32(line, sizeof(line), m->cache_kib);
        append(line, sizeof(line), " KiB");
    }
    ciel_canvas_text(canvas, 14, fy + 6, end_button_x() - 24,
                      status_line[0] ? status_line : line,
                      status_line[0] ? theme->danger : theme->muted);
    ciel_canvas_button(canvas, end_button_x(), fy, BUTTON_W, 26, "End task",
                        selected >= 0);
}

static void select_row(int index)
{
    if (index < 0 || index >= (int)row_count)
        return;
    selected = index;
    selected_pid = rows[index].info.pid;
    status_line[0] = '\0';
    ui.dirty = true;
}

static void end_task(void)
{
    if (selected < 0)
        return;
    int pid = (int)rows[selected].info.pid;
    if (pid == ciel_getpid()) {
        ciel_strlcpy(status_line, "Close Task Manager to end it",
                      sizeof(status_line));
    } else if (ciel_terminate(pid) < 0) {
        ciel_strlcpy(status_line, "Could not end that task",
                      sizeof(status_line));
    } else {
        status_line[0] = '\0';
        selected_pid = 0;
    }
    sample();
}

int main(void)
{
    bool roomy = ciel_widget_roomy();
    if (ciel_widget_open(&ui, "Task Manager", roomy ? 520 : 440,
                          roomy ? 400 : 330) < 0)
        return 1;
    ui.on_paint = paint;
    ciel_gui_timer(ui.handle, 1000);
    selected_pid = (uint32_t)ciel_getpid();
    sample();
    ciel_widget_flush(&ui);
    ciel_gui_event_t event;
    while (ciel_gui_event(ui.handle, &event) == 1) {
        if (event.type == CIEL_GUI_CLOSE ||
            (event.type == CIEL_GUI_KEY && event.code == CIEL_KEY_ESCAPE))
            break;
        if (event.type == CIEL_GUI_TIMER) {
            sample();
        } else if (event.type == CIEL_GUI_RESIZE) {
            ui.dirty = true;
        } else if (event.type == CIEL_GUI_KEY) {
            if (event.code == CIEL_KEY_UP)
                select_row(selected <= 0 ? 0 : selected - 1);
            else if (event.code == CIEL_KEY_DOWN)
                select_row(selected + 1);
            else if (event.code == CIEL_KEY_DELETE)
                end_task();
            else if (event.ch == 'r' || event.ch == 'R' ||
                     event.code == CIEL_KEY_F5)
                sample();
        } else if (event.type == CIEL_GUI_MOUSE &&
                   (event.code & CIEL_GUI_MOUSE_LEFT)) {
            int first = table_top() + ROW_H + 3;
            if (event.y >= first && event.y < footer_top() - 8 &&
                event.x >= 12 && event.x < (int)ui.width - 12)
                select_row((event.y - first) / ROW_H);
            else if (event.y >= footer_top() && event.y < footer_top() + 26 &&
                     event.x >= end_button_x() &&
                     event.x < end_button_x() + BUTTON_W)
                end_task();
        }
        if (ciel_widget_flush(&ui) < 0)
            break;
    }
    ciel_widget_close(&ui);
    return 0;
}
