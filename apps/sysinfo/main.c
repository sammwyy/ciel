#include <ciel/api.h>
#include <ciel/string.h>
#include <ciel/version.h>
#include <ciel/widgets.h>

static ciel_widget_view_t ui;
static ciel_system_info_t info;
static ciel_cpu_stats_t cpu_st;
static ciel_gpu_info_t gpu_st;
static ciel_io_stats_t io_st;
static ciel_display_opts_t disp_opts;
static unsigned proc_count, thread_count;
static int copied_ticks;

static void app_s(char *out, size_t cap, const char *s)
{
    size_t n = strlen(out);
    if (n < cap)
        ciel_strlcpy(out + n, s, cap - n);
}

static void app_u(char *out, size_t cap, uint32_t v)
{
    char b[12];
    ciel_u32(b, v);
    app_s(out, cap, b);
}

static void fmt_mem(char *buf, size_t n, uint32_t kib)
{
    buf[0] = 0;
    if (kib >= 1024u) {
        uint32_t mib10 = (kib * 10u + 512u) / 1024u;
        app_u(buf, n, mib10 / 10u);
        app_s(buf, n, ".");
        app_u(buf, n, mib10 % 10u);
        app_s(buf, n, " MiB");
    } else {
        app_u(buf, n, kib);
        app_s(buf, n, " KiB");
    }
}

static void fmt_uptime(char *buf, size_t n, uint32_t ms)
{
    buf[0] = 0;
    uint32_t s = ms / 1000u;
    uint32_t h = s / 3600u;
    uint32_t m = (s / 60u) % 60u;
    s %= 60u;
    if (h) {
        app_u(buf, n, h);
        app_s(buf, n, "h ");
    }
    if (h || m) {
        app_u(buf, n, m);
        app_s(buf, n, "m ");
    }
    app_u(buf, n, s);
    app_s(buf, n, "s");
}

static void fmt_ip(char *buf, size_t n, uint32_t ip)
{
    buf[0] = 0;
    app_u(buf, n, (ip >> 24) & 255u);
    app_s(buf, n, ".");
    app_u(buf, n, (ip >> 16) & 255u);
    app_s(buf, n, ".");
    app_u(buf, n, (ip >> 8) & 255u);
    app_s(buf, n, ".");
    app_u(buf, n, ip & 255u);
}

static void refresh_data(void)
{
    ciel_sysinfo(&info);
    memset(&cpu_st, 0, sizeof(cpu_st));
    memset(&gpu_st, 0, sizeof(gpu_st));
    memset(&io_st, 0, sizeof(io_st));
    memset(&disp_opts, 0, sizeof(disp_opts));
    ciel_ioctl(0, CIEL_IOCTL_CPU_STATS, (unsigned)(uintptr_t)&cpu_st);
    ciel_ioctl(0, CIEL_IOCTL_GPU_INFO, (unsigned)(uintptr_t)&gpu_st);
    ciel_ioctl(0, CIEL_IOCTL_IO_STATS, (unsigned)(uintptr_t)&io_st);
    ciel_ioctl(0, CIEL_IOCTL_DISPLAY_OPTS_GET, (unsigned)(uintptr_t)&disp_opts);
    proc_count = 0;
    thread_count = cpu_st.kernel_threads;
    ciel_process_info_t pi;
    for (unsigned i = 0; i < 64 && ciel_proclist(i, &pi) > 0; i++) {
        proc_count++;
        ciel_task_info_t ti;
        if (ciel_task_info(pi.pid, &ti) == 0 && ti.threads)
            thread_count += ti.threads;
        else
            thread_count++;
    }
}

typedef struct {
    const char *key;
    char val[84];
} info_row_t;

static unsigned build_rows(info_row_t *rows, unsigned max_rows)
{
    unsigned n = 0;
    const char *user = ciel_get_user();
    const char *home = ciel_get_home();
    if (!user || !*user) user = "user";
    if (!home || !*home) home = "/";

    rows[n].key = "OS";
    rows[n].val[0] = 0;
    app_s(rows[n].val, sizeof(rows[n].val), "Ciel ");
    app_s(rows[n].val, sizeof(rows[n].val), CIEL_VERSION);
    n++;

    rows[n].key = "Platform";
    ciel_strlcpy(rows[n].val, info.platform[0] ? info.platform : "PC", sizeof(rows[n].val));
    n++;

    rows[n].key = "User";
    rows[n].val[0] = 0;
    app_s(rows[n].val, sizeof(rows[n].val), user);
    app_s(rows[n].val, sizeof(rows[n].val), " (");
    app_s(rows[n].val, sizeof(rows[n].val), home);
    app_s(rows[n].val, sizeof(rows[n].val), ")");
    n++;

    rows[n].key = "Uptime";
    fmt_uptime(rows[n].val, sizeof(rows[n].val), info.uptime_ms);
    n++;

    rows[n].key = "CPU";
    const char *brand = cpu_st.brand[0] ? cpu_st.brand : info.cpu;
    unsigned cores = cpu_st.cpu_count ? cpu_st.cpu_count : 1u;
    rows[n].val[0] = 0;
    app_s(rows[n].val, sizeof(rows[n].val), brand[0] ? brand : "Unknown");
    app_s(rows[n].val, sizeof(rows[n].val), " (");
    app_u(rows[n].val, sizeof(rows[n].val), cores);
    app_s(rows[n].val, sizeof(rows[n].val), cores == 1 ? " core)" : " cores)");
    n++;

    if (cpu_st.l1d_kib || cpu_st.l2_kib || cpu_st.l3_kib || cpu_st.fpu[0]) {
        rows[n].key = "Cache / FPU";
        rows[n].val[0] = 0;
        int wrote = 0;
        if (cpu_st.l1d_kib || cpu_st.l1i_kib) {
            app_s(rows[n].val, sizeof(rows[n].val), "L1 ");
            app_u(rows[n].val, sizeof(rows[n].val), cpu_st.l1d_kib + cpu_st.l1i_kib);
            app_s(rows[n].val, sizeof(rows[n].val), "K");
            wrote = 1;
        }
        if (cpu_st.l2_kib) {
            if (wrote) app_s(rows[n].val, sizeof(rows[n].val), " / ");
            app_s(rows[n].val, sizeof(rows[n].val), "L2 ");
            app_u(rows[n].val, sizeof(rows[n].val), cpu_st.l2_kib);
            app_s(rows[n].val, sizeof(rows[n].val), "K");
            wrote = 1;
        }
        if (cpu_st.l3_kib) {
            if (wrote) app_s(rows[n].val, sizeof(rows[n].val), " / ");
            app_s(rows[n].val, sizeof(rows[n].val), "L3 ");
            app_u(rows[n].val, sizeof(rows[n].val), cpu_st.l3_kib);
            app_s(rows[n].val, sizeof(rows[n].val), "K");
            wrote = 1;
        }
        if (cpu_st.fpu[0]) {
            if (wrote) app_s(rows[n].val, sizeof(rows[n].val), " | ");
            app_s(rows[n].val, sizeof(rows[n].val), cpu_st.fpu);
        }
        n++;
    }

    rows[n].key = "GPU";
    rows[n].val[0] = 0;
    if (gpu_st.adapter[0]) {
        char vram[24];
        fmt_mem(vram, sizeof(vram), gpu_st.vram_total_kib);
        app_s(rows[n].val, sizeof(rows[n].val), gpu_st.adapter);
        app_s(rows[n].val, sizeof(rows[n].val), " (");
        app_s(rows[n].val, sizeof(rows[n].val), vram);
        app_s(rows[n].val, sizeof(rows[n].val), " VRAM)");
    } else {
        app_s(rows[n].val, sizeof(rows[n].val), "Linear Framebuffer");
    }
    n++;

    rows[n].key = "Display";
    rows[n].val[0] = 0;
    app_u(rows[n].val, sizeof(rows[n].val), info.screen_width);
    app_s(rows[n].val, sizeof(rows[n].val), "x");
    app_u(rows[n].val, sizeof(rows[n].val), info.screen_height);
    app_s(rows[n].val, sizeof(rows[n].val), " @ ");
    app_u(rows[n].val, sizeof(rows[n].val), gpu_st.bpp ? gpu_st.bpp : 32u);
    app_s(rows[n].val, sizeof(rows[n].val), "-bit (");
    app_s(rows[n].val, sizeof(rows[n].val), disp_opts.band_active ? "Band " : "Full ");
    app_u(rows[n].val, sizeof(rows[n].val), disp_opts.buf16_active ? 16u : 32u);
    app_s(rows[n].val, sizeof(rows[n].val), "b, ");
    app_u(rows[n].val, sizeof(rows[n].val),
          disp_opts.back_kib ? disp_opts.back_kib : gpu_st.backbuffer_kib);
    app_s(rows[n].val, sizeof(rows[n].val), " KiB)");
    n++;

    uint32_t used = info.memory_total_kib > info.memory_free_kib
                        ? info.memory_total_kib - info.memory_free_kib : 0u;
    uint32_t pct = info.memory_total_kib ? (used * 100u) / info.memory_total_kib : 0u;
    char u_s[24], t_s[24];
    fmt_mem(u_s, sizeof(u_s), used);
    fmt_mem(t_s, sizeof(t_s), info.memory_total_kib);
    rows[n].key = "Memory";
    rows[n].val[0] = 0;
    app_s(rows[n].val, sizeof(rows[n].val), u_s);
    app_s(rows[n].val, sizeof(rows[n].val), " / ");
    app_s(rows[n].val, sizeof(rows[n].val), t_s);
    app_s(rows[n].val, sizeof(rows[n].val), " (");
    app_u(rows[n].val, sizeof(rows[n].val), pct);
    app_s(rows[n].val, sizeof(rows[n].val), "%)");
    n++;

    uint32_t total_mib = 0;
    for (unsigned i = 0; i < io_st.disk_count && i < CIEL_MAX_STATS_DISKS; i++)
        total_mib += io_st.disks[i].size_mib;
    rows[n].key = "Storage";
    rows[n].val[0] = 0;
    app_u(rows[n].val, sizeof(rows[n].val), io_st.disk_count);
    app_s(rows[n].val, sizeof(rows[n].val), io_st.disk_count == 1 ? " disk (" : " disks (");
    app_u(rows[n].val, sizeof(rows[n].val), total_mib);
    app_s(rows[n].val, sizeof(rows[n].val), " MiB) | ");
    app_u(rows[n].val, sizeof(rows[n].val), info.fs_nodes);
    app_s(rows[n].val, sizeof(rows[n].val), " VFS nodes");
    n++;

    rows[n].key = "Network";
    rows[n].val[0] = 0;
    if (io_st.net_configured && io_st.net_ipv4) {
        char ip[24];
        fmt_ip(ip, sizeof(ip), io_st.net_ipv4);
        app_s(rows[n].val, sizeof(rows[n].val), ip);
        app_s(rows[n].val, sizeof(rows[n].val), " (connected)");
    } else if (io_st.net_available) {
        app_s(rows[n].val, sizeof(rows[n].val), "Link ready (no IP)");
    } else {
        app_s(rows[n].val, sizeof(rows[n].val), "Offline");
    }
    n++;

    rows[n].key = "Processes";
    rows[n].val[0] = 0;
    app_u(rows[n].val, sizeof(rows[n].val), proc_count);
    app_s(rows[n].val, sizeof(rows[n].val), " active | ");
    app_u(rows[n].val, sizeof(rows[n].val), thread_count);
    app_s(rows[n].val, sizeof(rows[n].val), " threads");
    n++;

    if (n < max_rows) {
        rows[n].key = "Clock";
        ciel_strlcpy(rows[n].val, info.clock, sizeof(rows[n].val));
        n++;
    }
    return n;
}

static void copy_summary(void)
{
    info_row_t rows[16];
    unsigned n = build_rows(rows, 16);
    const char *user = ciel_get_user();
    char text[1024];
    text[0] = 0;
    app_s(text, sizeof(text), user && *user ? user : "user");
    app_s(text, sizeof(text), "@ciel\n------------\n");
    for (unsigned i = 0; i < n; i++) {
        app_s(text, sizeof(text), rows[i].key);
        app_s(text, sizeof(text), ": ");
        app_s(text, sizeof(text), rows[i].val);
        app_s(text, sizeof(text), "\n");
    }
    ciel_clipboard_set(text, (unsigned)strlen(text), CIEL_CLIPBOARD_TEXT);
    copied_ticks = 3;
    ui.dirty = true;
}

static void paint(ciel_widget_view_t *view, ciel_canvas_t *c, void *context)
{
    (void)context;
    const ciel_gui_theme_t *t = &view->theme;
    int w = (int)view->width, h = (int)view->height;
    bool compact = w < 560 || h < 340;
    ciel_canvas_fill(c, 0, 0, w, h, t->background);

    int card_x = 12, card_y = 12;
    int card_w = compact ? 132 : 156;
    int card_h = h - 42;
    ciel_canvas_fill(c, card_x, card_y, card_w, card_h, t->surface);
    ciel_canvas_gradient(c, card_x + 1, card_y + 1, card_w - 2, 74, t->accent_light, t->surface);
    ciel_canvas_frame(c, card_x, card_y, card_w, card_h, t->border);

    int logo_x = card_x + (card_w - 48) / 2;
    int logo_y = card_y + 16;
    ciel_canvas_icon(c, "ciel", logo_x, logo_y, 48);

    const char *brand = "Ciel OS";
    int bw = (int)strlen(brand) * 7;
    ciel_canvas_text(c, card_x + (card_w - bw) / 2, logo_y + 56, card_w - 12, brand, t->foreground);
    char ver[24] = "v";
    app_s(ver, sizeof(ver), CIEL_VERSION);
    int vw = (int)strlen(ver) * 7;
    ciel_canvas_text(c, card_x + (card_w - vw) / 2, logo_y + 74, card_w - 12, ver, t->muted);

    ciel_canvas_fill(c, card_x + 14, logo_y + 96, card_w - 28, 1, t->border);

    uint32_t used = info.memory_total_kib > info.memory_free_kib
                        ? info.memory_total_kib - info.memory_free_kib : 0u;
    uint32_t pct = info.memory_total_kib ? (used * 100u) / info.memory_total_kib : 0u;
    int meter_y = logo_y + 106;
    char mhead[24] = "RAM ";
    app_u(mhead, sizeof(mhead), pct);
    app_s(mhead, sizeof(mhead), "%");
    ciel_canvas_text(c, card_x + 12, meter_y, card_w - 24, mhead, t->muted);
    ciel_canvas_progress(c, card_x + 12, meter_y + 18, card_w - 24, 10, used, info.memory_total_kib);
    char u_s[20], t_s[20], msub[44];
    fmt_mem(u_s, sizeof(u_s), used);
    fmt_mem(t_s, sizeof(t_s), info.memory_total_kib);
    msub[0] = 0;
    app_s(msub, sizeof(msub), u_s);
    app_s(msub, sizeof(msub), " / ");
    app_s(msub, sizeof(msub), t_s);
    ciel_canvas_text(c, card_x + 12, meter_y + 33, card_w - 24, msub, t->muted);

    static const uint32_t pal[16] = {
        0x2e3440, 0xc0392b, 0x27ae60, 0xd49b1a, 0x2b6cb0, 0x8e44ad, 0x168d9e, 0xd8dee9,
        0x4c566a, 0xe74c3c, 0x48c774, 0xf1c40f, 0x4f9cf9, 0xb072d1, 0x3ec6d8, 0xf5f7fa
    };
    int sw_size = compact ? 12 : 14;
    int sw_total = 8 * sw_size;
    int sw_x = card_x + (card_w - sw_total) / 2;
    int sw_y = card_y + card_h - sw_size * 2 - 12;
    if (sw_y > meter_y + 52) {
        ciel_canvas_frame(c, sw_x - 1, sw_y - 1, sw_total + 2, sw_size * 2 + 2, t->border);
        for (int i = 0; i < 16; i++)
            ciel_canvas_fill(c, sw_x + (i % 8) * sw_size, sw_y + (i / 8) * sw_size,
                             sw_size, sw_size, pal[i]);
    }

    int rx = card_x + card_w + 16;
    int rw = w - rx - 14;
    const char *user = ciel_get_user();
    char title[48] = "";
    app_s(title, sizeof(title), user && *user ? user : "user");
    app_s(title, sizeof(title), "@ciel");
    ciel_canvas_text(c, rx, card_y + 2, rw, title, t->accent);
    ciel_canvas_fill(c, rx, card_y + 22, rw, 1, t->accent);
    ciel_canvas_fill(c, rx, card_y + 23, rw, 1, t->border);

    info_row_t rows[16];
    unsigned n = build_rows(rows, 16);
    int key_w = compact ? 74 : 86;
    int row_h = compact ? 18 : 20;
    int y = card_y + 30;
    for (unsigned i = 0; i < n && y + 14 <= card_y + card_h; i++, y += row_h) {
        ciel_canvas_text(c, rx, y, key_w, rows[i].key, t->accent);
        ciel_canvas_text(c, rx + key_w, y, rw - key_w, rows[i].val, t->foreground);
    }

    ciel_canvas_fill(c, 0, h - 24, w, 1, t->border);
    ciel_canvas_fill(c, 0, h - 23, w, 23, t->panel);
    const char *hint = copied_ticks > 0 ? "Summary copied to clipboard."
                                        : "R: Refresh    C: Copy summary    Esc: Close";
    ciel_canvas_text(c, 12, h - 18, w - 96, hint, copied_ticks > 0 ? t->accent : t->muted);
    ciel_canvas_button(c, w - 74, h - 22, 64, 20, "Copy", false);
}

int main(void)
{
    bool roomy = ciel_widget_roomy();
    if (ciel_widget_open(&ui, "System Information",
                          roomy ? 610 : 520, roomy ? 356 : 316) < 0)
        return 1;
    ui.on_paint = paint;
    refresh_data();
    ciel_gui_timer(ui.handle, 1000);
    ciel_widget_flush(&ui);

    ciel_gui_event_t e;
    while (ciel_widget_read(&ui, &e) == 1) {
        if (e.type == CIEL_GUI_CLOSE ||
            (e.type == CIEL_GUI_KEY && e.code == CIEL_KEY_ESCAPE))
            break;
        if (e.type == CIEL_GUI_TIMER) {
            if (copied_ticks > 0)
                copied_ticks--;
            refresh_data();
            ui.dirty = true;
        } else if (e.type == CIEL_GUI_THEME_CHANGED || e.type == CIEL_GUI_RESIZE) {
            ui.dirty = true;
        } else if (e.type == CIEL_GUI_KEY) {
            if (e.ch == 'r' || e.ch == 'R') {
                refresh_data();
                ui.dirty = true;
            } else if (e.ch == 'c' || e.ch == 'C') {
                copy_summary();
            }
        } else if (e.type == CIEL_GUI_MOUSE && e.code == CIEL_GUI_MOUSE_LEFT) {
            if (e.x >= (int)ui.width - 74 && e.x < (int)ui.width - 10 &&
                e.y >= (int)ui.height - 22 && e.y < (int)ui.height - 2)
                copy_summary();
        }
        if (ui.dirty)
            ciel_widget_flush(&ui);
    }
    ciel_widget_close(&ui);
    return 0;
}
