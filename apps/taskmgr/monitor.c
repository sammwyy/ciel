#include "taskmgr.h"
#include <ciel/string.h>

static void append(char *out, size_t cap, const char *s)
{
    size_t n = strlen(out);
    if (n < cap)
        ciel_strlcpy(out + n, s, cap - n);
}

static void append_u32(char *out, size_t cap, uint32_t v)
{
    char buf[12];
    ciel_u32(buf, v);
    append(out, cap, buf);
}

static void append_hex32(char *out, size_t cap, uint32_t v)
{
    static const char hex[] = "0123456789abcdef";
    char buf[11];
    buf[0] = '0';
    buf[1] = 'x';
    for (int i = 0; i < 8; i++)
        buf[2 + i] = hex[(v >> (28 - i * 4)) & 15u];
    buf[10] = 0;
    append(out, cap, buf);
}

static void fmt_bytes(char *out, size_t cap, uint64_t bytes)
{
    out[0] = 0;
    if (bytes >= 1024ULL * 1024ULL * 1024ULL) {
        uint32_t tenths = (uint32_t)((bytes * 10ULL + (512ULL * 1024ULL * 1024ULL)) /
                                     (1024ULL * 1024ULL * 1024ULL));
        append_u32(out, cap, tenths / 10u);
        append(out, cap, ".");
        append_u32(out, cap, tenths % 10u);
        append(out, cap, " GiB");
    } else if (bytes >= 1024ULL * 1024ULL) {
        uint32_t tenths = (uint32_t)((bytes * 10ULL + (512ULL * 1024ULL)) / (1024ULL * 1024ULL));
        append_u32(out, cap, tenths / 10u);
        append(out, cap, ".");
        append_u32(out, cap, tenths % 10u);
        append(out, cap, " MiB");
    } else if (bytes >= 1024ULL) {
        append_u32(out, cap, (uint32_t)((bytes + 512ULL) / 1024ULL));
        append(out, cap, " KiB");
    } else {
        append_u32(out, cap, (uint32_t)bytes);
        append(out, cap, " B");
    }
}

static void fmt_kib(char *out, size_t cap, uint32_t kib)
{
    fmt_bytes(out, cap, (uint64_t)kib * 1024ULL);
}

static void fmt_rate_kibs(char *out, size_t cap, uint32_t kibs)
{
    out[0] = 0;
    if (kibs >= 1024u) {
        uint32_t tenths = (kibs * 10u + 512u) / 1024u;
        append_u32(out, cap, tenths / 10u);
        append(out, cap, ".");
        append_u32(out, cap, tenths % 10u);
        append(out, cap, " MiB/s");
    } else {
        append_u32(out, cap, kibs);
        append(out, cap, " KiB/s");
    }
}

static void right_text(ciel_canvas_t *c, int x, int y, int w, const char *s, uint32_t ink)
{
    int tw = (int)font_measure(c->font, s, 128);
    int dx = w - tw;
    ciel_canvas_text(c, x + (dx > 0 ? dx : 0), y, w, s, ink);
}

static bool intersects(const ciel_canvas_t *c, int x, int y, int w, int h)
{
    return w > 0 && h > 0 &&
           c->tx < x + w && c->tx + c->width > x &&
           c->ty < y + h && c->ty + c->height > y;
}

static void paint_header_bar(ciel_canvas_t *c, int x, int y, int w, int h)
{
    const ciel_gui_theme_t *t = c->theme;
    ciel_canvas_gradient(c, x, y, w, h - 1, t->panel_light, t->panel);
    ciel_canvas_fill(c, x, y + h - 1, w, 1, t->border);
}

static void paint_recessed_border(ciel_canvas_t *c, int x, int y, int w, int h)
{
    const ciel_gui_theme_t *t = c->theme;
    ciel_canvas_fill(c, x, y, w, 1, t->border);
    ciel_canvas_fill(c, x, y, 1, h, t->border);
    ciel_canvas_fill(c, x, y + h - 1, w, 1, t->panel_light);
    ciel_canvas_fill(c, x + w - 1, y, 1, h, t->panel_light);
}

static void paint_pct_graph(ciel_canvas_t *c, int x, int y, int w, int h,
                            const uint8_t *data, uint32_t line_col, bool fill_area)
{
    if (!intersects(c, x, y, w, h) || w < 12 || h < 12)
        return;
    const ciel_gui_theme_t *t = c->theme;
    ciel_canvas_fill(c, x, y, w, h, t->surface);
    uint32_t grid = ciel_color_midpoint(t->border, t->panel);
    int step = h < 54 ? 11 : 16;
    for (int dx = w - 3; dx > 1; dx -= step)
        ciel_canvas_fill(c, x + dx, y + 2, 1, h - 4, grid);
    for (int dy = h - 3; dy > 1; dy -= step)
        ciel_canvas_fill(c, x + 2, y + dy, w - 4, 1, grid);

    uint32_t fill_col = ciel_color_midpoint(t->surface, line_col);
    int base_y = y + h - 2;
    int last_x = 0, last_y = 0;
    for (int i = 0; i < tm.samples; i++) {
        int px = x + w - 3 - (tm.samples - 1 - i) * (w - 5) / (HISTORY - 1);
        int val = data[i] > 100 ? 100 : data[i];
        int py = y + h - 4 - val * (h - 6) / 100;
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
                if (fill_area && base_y > top + 2)
                    ciel_canvas_fill(c, col, top + 2, 1, base_y - (top + 2), fill_col);
                ciel_canvas_fill(c, col, top, 1, prev + next - 2 * top + 2, line_col);
                prev = next;
            }
        }
        last_x = px;
        last_y = py;
    }
    ciel_canvas_frame(c, x, y, w, h, t->border);
}

static uint32_t pick_scale(const uint32_t *a, const uint32_t *b, int n)
{
    uint32_t peak = 0;
    for (int i = 0; i < n; i++) {
        if (a[i] > peak) peak = a[i];
        if (b && b[i] > peak) peak = b[i];
    }
    static const uint32_t steps[] = { 16, 64, 256, 1024, 4096, 16384, 65536, 262144 };
    for (unsigned i = 0; i < sizeof(steps) / sizeof(steps[0]); i++)
        if (peak <= steps[i])
            return steps[i];
    return peak ? peak : 16;
}

static void paint_dual_rate_graph(ciel_canvas_t *c, int x, int y, int w, int h,
                                  const uint32_t *s1, uint32_t col1,
                                  const uint32_t *s2, uint32_t col2,
                                  uint32_t scale)
{
    if (!intersects(c, x, y, w, h) || w < 12 || h < 12)
        return;
    const ciel_gui_theme_t *t = c->theme;
    ciel_canvas_fill(c, x, y, w, h, t->surface);
    uint32_t grid = ciel_color_midpoint(t->border, t->panel);
    int step = h < 54 ? 11 : 16;
    for (int dx = w - 3; dx > 1; dx -= step)
        ciel_canvas_fill(c, x + dx, y + 2, 1, h - 4, grid);
    for (int dy = h - 3; dy > 1; dy -= step)
        ciel_canvas_fill(c, x + 2, y + dy, w - 4, 1, grid);

    const uint32_t *series[2] = { s1, s2 };
    uint32_t cols[2] = { col1, col2 };
    int base_y = y + h - 2;

    for (int k = 0; k < 2; k++) {
        if (!series[k])
            continue;
        uint32_t fill_col = ciel_color_midpoint(t->surface, cols[k]);
        int last_x = 0, last_y = 0;
        for (int i = 0; i < tm.samples; i++) {
            int px = x + w - 3 - (tm.samples - 1 - i) * (w - 5) / (HISTORY - 1);
            uint32_t v = series[k][i];
            if (v > scale) v = scale;
            int py = y + h - 4 - (int)((uint64_t)v * (uint64_t)(h - 6) / scale);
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
                    if (k == 0 && base_y > top + 2)
                        ciel_canvas_fill(c, col, top + 2, 1, base_y - (top + 2), fill_col);
                    ciel_canvas_fill(c, col, top, 1, prev + next - 2 * top + 2, cols[k]);
                    prev = next;
                }
            }
            last_x = px;
            last_y = py;
        }
    }
    ciel_canvas_frame(c, x, y, w, h, t->border);
}

static void kv_row(ciel_canvas_t *c, int x, int y, int w, const char *k, const char *v)
{
    const ciel_gui_theme_t *t = c->theme;
    ciel_canvas_text(c, x, y, w / 2 + 20, k, t->muted);
    right_text(c, x, y, w, v, t->foreground);
}

/* =========================================================================
 *  PERFORMANCE (CPU overall + per-core graphs + caches + threads/scheduler)
 * ========================================================================= */
void performance_paint(ciel_canvas_t *c, int w, int h)
{
    const ciel_gui_theme_t *t = c->theme;
    const ciel_cpu_stats_t *cs = &tm.cpu_stats;
    int pad = 12, inner = w - 2 * pad;
    int top = TABLE + 4, bottom = h - FOOTER - 6;
    int avail = bottom - top;
    bool roomy = avail >= 310;

    uint32_t cores = tm.has_cpu_stats && cs->cpu_count ? cs->cpu_count : 1;
    if (cores > CIEL_MAX_STATS_CPUS) cores = CIEL_MAX_STATS_CPUS;
    int cur_idx = tm.samples > 0 ? tm.samples - 1 : 0;

    /* Header: CPU brand + total utilization. */
    if (intersects(c, pad, top, inner, 16)) {
        const char *brand = tm.has_cpu_stats && cs->brand[0] ? cs->brand : "x86 Processor";
        ciel_canvas_text(c, pad, top, inner - 140, brand, t->foreground);
        char rhs[48] = "";
        append_u32(rhs, sizeof(rhs), cores);
        append(rhs, sizeof(rhs), cores == 1 ? " core  |  CPU " : " cores  |  CPU ");
        append_u32(rhs, sizeof(rhs), tm.samples ? tm.cpu[cur_idx] : 0);
        append(rhs, sizeof(rhs), "%");
        right_text(c, pad, top, inner, rhs, t->foreground);
    }

    int y = top + 18;
    int info_h = roomy ? 118 : 96;
    int graphs_h = bottom - y - info_h - 8;
    if (graphs_h < 60) graphs_h = 60;

    /* Overall CPU graph + Per-core strip/grid. */
    int main_h = cores > 1 ? (graphs_h * 48 / 100) : (graphs_h - 22);
    if (main_h < 38) main_h = 38;
    if (intersects(c, pad, y, inner, 15)) {
        ciel_canvas_text(c, pad, y, inner / 2, "Total CPU usage", t->muted);
        char sub[48] = "User ";
        append_u32(sub, sizeof(sub), tm.user_cpu_pct);
        append(sub, sizeof(sub), "%  |  Total ");
        append_u32(sub, sizeof(sub), tm.samples ? tm.cpu[cur_idx] : 0);
        append(sub, sizeof(sub), "%");
        right_text(c, pad, y, inner, sub, t->muted);
    }
    paint_pct_graph(c, pad, y + 15, inner, main_h - 15, tm.cpu, t->accent, true);
    y += main_h + 6;

    /* Per-core view: grid of live graphs when multi-core, or single Core 0 meter when 1 core. */
    int core_h = bottom - info_h - 8 - y;
    if (cores == 1) {
        if (core_h >= 16 && intersects(c, pad, y, inner, 18)) {
            uint8_t c0 = tm.samples ? (tm.has_cpu_stats ? tm.core_cpu[0][cur_idx] : tm.cpu[cur_idx]) : 0;
            char lbl[48] = "CPU 0 (BSP, APIC ";
            append_u32(lbl, sizeof(lbl), tm.has_cpu_stats ? cs->core_apic_id[0] : 0);
            append(lbl, sizeof(lbl), ")");
            ciel_canvas_text(c, pad, y + 1, 160, lbl, t->muted);
            int bx = pad + 164, bw = inner - 164 - 44;
            if (bw > 40) {
                ciel_canvas_fill(c, bx + 1, y + 2, bw - 2, 12, t->surface);
                int fw = (bw - 2) * c0 / 100;
                if (fw > 0) {
                    uint32_t hi = ciel_color_midpoint(t->accent, 0xffffffu);
                    ciel_canvas_gradient(c, bx + 1, y + 2, fw, 12, hi, t->accent);
                }
                paint_recessed_border(c, bx, y + 1, bw, 14);
            }
            char p[12];
            ciel_u32(p, c0);
            append(p, sizeof(p), "%");
            right_text(c, pad, y + 1, inner, p, t->foreground);
        }
    } else if (core_h >= 34) {
        uint32_t show = cores > 8 ? 8 : cores;
        int cols = show <= 2 ? (int)show : show <= 4 ? (roomy ? 4 : 2) : 4;
        int rows = ((int)show + cols - 1) / cols;
        int gap = 6;
        int cw = (inner - (cols - 1) * gap) / cols;
        int ch = (core_h - (rows - 1) * gap) / rows;
        static const uint32_t core_cols[4] = { 0x3b6ec2u, 0x3a9488u, 0x7a68a6u, 0xc98a38u };
        for (uint32_t i = 0; i < show; i++) {
            int col = (int)i % cols, row = (int)i / cols;
            int gx = pad + col * (cw + gap);
            int gy = y + row * (ch + gap);
            uint8_t val = tm.samples ? tm.core_cpu[i][cur_idx] : 0;
            if (intersects(c, gx, gy, cw, 14)) {
                char clbl[24] = "CPU ";
                append_u32(clbl, sizeof(clbl), i);
                if (i == 0) append(clbl, sizeof(clbl), " (BSP)");
                ciel_canvas_text(c, gx, gy, cw - 34, clbl, t->muted);
                char pct[10];
                ciel_u32(pct, val);
                append(pct, sizeof(pct), "%");
                right_text(c, gx, gy, cw, pct, t->foreground);
            }
            paint_pct_graph(c, gx, gy + 14, cw, ch - 14, tm.core_cpu[i],
                            core_cols[i & 3], true);
        }
    }

    /* Bottom unified 2-column recessed details box: Processor & Cache | Scheduler & Threads. */
    int iy = bottom - info_h;
    if (!intersects(c, pad, iy, inner, info_h))
        return;
    ciel_canvas_fill(c, pad, iy, inner, info_h, t->surface);
    int mid = pad + inner / 2;
    int hh = roomy ? 20 : 18;
    paint_header_bar(c, pad + 1, iy + 1, inner - 2, hh);
    ciel_canvas_fill(c, mid, iy + 1, 1, info_h - 2, t->border);
    ciel_canvas_text(c, pad + 8, iy + 3, mid - pad - 14, "Processor & cache", t->foreground);
    ciel_canvas_text(c, mid + 8, iy + 3, pad + inner - mid - 14, "Processes & scheduler", t->foreground);

    int lw = mid - pad - 16, rw = pad + inner - mid - 16;
    int rstep = roomy ? 22 : 18;
    int ry = iy + hh + (roomy ? 6 : 4);

    char v1[48], v2[48], v3[48], v4[48];
    /* Left: Cache & CPU features. */
    v1[0] = 0;
    if (tm.has_cpu_stats && (cs->l1d_kib || cs->l1i_kib)) {
        append_u32(v1, sizeof(v1), cs->l1d_kib);
        append(v1, sizeof(v1), "K data / ");
        append_u32(v1, sizeof(v1), cs->l1i_kib);
        append(v1, sizeof(v1), "K inst");
    } else {
        ciel_strlcpy(v1, "Not reported", sizeof(v1));
    }
    kv_row(c, pad + 8, ry, lw, "L1 cache", v1);

    v2[0] = 0;
    if (tm.has_cpu_stats && cs->l2_kib) {
        fmt_kib(v2, sizeof(v2), cs->l2_kib);
        if (cs->l3_kib) {
            char l3[24];
            fmt_kib(l3, sizeof(l3), cs->l3_kib);
            append(v2, sizeof(v2), " / L3 ");
            append(v2, sizeof(v2), l3);
        }
    } else if (tm.has_cpu_stats && cs->l3_kib) {
        append(v2, sizeof(v2), "L3 ");
        char l3[24];
        fmt_kib(l3, sizeof(l3), cs->l3_kib);
        append(v2, sizeof(v2), l3);
    } else {
        ciel_strlcpy(v2, "Not reported", sizeof(v2));
    }
    kv_row(c, pad + 8, ry + rstep, lw, "L2 / L3 cache", v2);

    v3[0] = 0;
    append_u32(v3, sizeof(v3), tm.has_cpu_stats && cs->cache_line_bytes ? cs->cache_line_bytes : 64);
    append(v3, sizeof(v3), " bytes");
    kv_row(c, pad + 8, ry + 2 * rstep, lw, "Cache line", v3);

    kv_row(c, pad + 8, ry + 3 * rstep, lw, "SIMD / FPU",
           tm.has_cpu_stats && cs->fpu[0] ? cs->fpu : "x87");

    /* Right: Processes, threads, switches, interrupts. */
    v1[0] = 0;
    append_u32(v1, sizeof(v1), (uint32_t)tm.total_count);
    append(v1, sizeof(v1), " (");
    append_u32(v1, sizeof(v1), (uint32_t)tm.user_count);
    append(v1, sizeof(v1), " user, ");
    append_u32(v1, sizeof(v1), (uint32_t)tm.system_count);
    append(v1, sizeof(v1), " sys)");
    kv_row(c, mid + 8, ry, rw, "Processes", v1);

    v2[0] = 0;
    append_u32(v2, sizeof(v2), tm.threads + (tm.has_cpu_stats ? cs->kernel_threads : 0));
    append(v2, sizeof(v2), " (");
    append_u32(v2, sizeof(v2), tm.threads);
    append(v2, sizeof(v2), " user, ");
    append_u32(v2, sizeof(v2), tm.has_cpu_stats ? cs->kernel_threads : 0);
    append(v2, sizeof(v2), " kern)");
    kv_row(c, mid + 8, ry + rstep, rw, "Threads", v2);

    v3[0] = 0;
    append_u32(v3, sizeof(v3), tm.ctx_per_sec);
    append(v3, sizeof(v3), " /s");
    kv_row(c, mid + 8, ry + 2 * rstep, rw, "Context switches", v3);

    v4[0] = 0;
    append_u32(v4, sizeof(v4), tm.irq_per_sec);
    append(v4, sizeof(v4), " /s");
    if (cores > 1 && tm.has_cpu_stats) {
        append(v4, sizeof(v4), "  (AP ");
        append_u32(v4, sizeof(v4), cs->ap_jobs);
        append(v4, sizeof(v4), ")");
    }
    kv_row(c, mid + 8, ry + 3 * rstep, rw, "Interrupts", v4);

    ciel_canvas_frame(c, pad, iy, inner, info_h, t->border);
}

/* =========================================================================
 *  I/O (Real-time Disk storage + Network activity in one clean tab)
 * ========================================================================= */
void io_paint(ciel_canvas_t *c, int w, int h)
{
    const ciel_gui_theme_t *t = c->theme;
    const ciel_io_stats_t *io = &tm.io_stats;
    int pad = 12, inner = w - 2 * pad;
    int top = TABLE + 4, bottom = h - FOOTER - 6;
    int avail = bottom - top;
    bool roomy = avail >= 310;
    int cur = tm.samples > 0 ? tm.samples - 1 : 0;

    static const uint32_t col_disk_r = 0x3b6ec2u;
    static const uint32_t col_disk_w = 0xc98a38u;
    static const uint32_t col_net_rx = 0x3a9488u;
    static const uint32_t col_net_tx = 0x7a68a6u;

    /* ---- Top section: Disk I/O ---- */
    int y = top;
    uint32_t d_scale = pick_scale(tm.disk_read_kibs, tm.disk_write_kibs, tm.samples);
    if (intersects(c, pad, y, inner, 16)) {
        char lhs[48] = "Disk I/O  (";
        append_u32(lhs, sizeof(lhs), tm.disk_r_ops_sec + tm.disk_w_ops_sec);
        append(lhs, sizeof(lhs), " ops/s)");
        ciel_canvas_text(c, pad, y, 180, lhs, t->foreground);

        char rhs[80] = "Read ";
        char rbuf[20], wbuf[20], sbuf[20];
        fmt_rate_kibs(rbuf, sizeof(rbuf), tm.samples ? tm.disk_read_kibs[cur] : 0);
        fmt_rate_kibs(wbuf, sizeof(wbuf), tm.samples ? tm.disk_write_kibs[cur] : 0);
        fmt_rate_kibs(sbuf, sizeof(sbuf), d_scale);
        append(rhs, sizeof(rhs), rbuf);
        append(rhs, sizeof(rhs), "  |  Write ");
        append(rhs, sizeof(rhs), wbuf);
        if (roomy) {
            append(rhs, sizeof(rhs), "  [max ");
            append(rhs, sizeof(rhs), sbuf);
            append(rhs, sizeof(rhs), "]");
        }
        right_text(c, pad, y, inner, rhs, t->muted);
    }
    y += 17;

    int dgraph_h = roomy ? 84 : 46;
    paint_dual_rate_graph(c, pad, y, inner, dgraph_h,
                          tm.disk_read_kibs, col_disk_r,
                          tm.disk_write_kibs, col_disk_w, d_scale);
    y += dgraph_h + 6;

    /* Disk devices + cache table. */
    int n_disks = tm.has_io_stats ? (int)io->disk_count : 0;
    if (n_disks > (int)CIEL_MAX_STATS_DISKS) n_disks = (int)CIEL_MAX_STATS_DISKS;
    int show_disks = roomy ? (n_disks > 0 ? n_disks : 1) : (n_disks > 2 ? 2 : (n_disks > 0 ? n_disks : 1));
    int hh = roomy ? 19 : 17;
    int rh = roomy ? 19 : 17;
    int dtbl_h = hh + show_disks * rh + (roomy ? 20 : 18) + 2;

    if (intersects(c, pad, y, inner, dtbl_h)) {
        ciel_canvas_fill(c, pad, y, inner, dtbl_h, t->surface);
        int c_ops = pad + inner - 66;
        int c_wr = c_ops - 78;
        int c_rd = c_wr - 78;
        int c_sz = c_rd - 66;
        paint_header_bar(c, pad + 1, y + 1, inner - 2, hh);
        ciel_canvas_fill(c, c_sz, y + 1, 1, hh - 1, t->border);
        ciel_canvas_fill(c, c_rd, y + 1, 1, hh - 1, t->border);
        ciel_canvas_fill(c, c_wr, y + 1, 1, hh - 1, t->border);
        ciel_canvas_fill(c, c_ops, y + 1, 1, hh - 1, t->border);
        ciel_canvas_text(c, pad + 8, y + 2, c_sz - pad - 10, "Storage device", t->foreground);
        right_text(c, c_sz, y + 2, c_rd - c_sz - 6, "Size", t->foreground);
        right_text(c, c_rd, y + 2, c_wr - c_rd - 6, "Read", t->foreground);
        right_text(c, c_wr, y + 2, c_ops - c_wr - 6, "Written", t->foreground);
        right_text(c, c_ops, y + 2, pad + inner - c_ops - 6, "Ops", t->foreground);

        int ry = y + 1 + hh;
        uint32_t alt = ciel_color_midpoint(t->surface, t->panel);
        if (n_disks == 0) {
            ciel_canvas_text(c, pad + 8, ry + 2, inner - 16, "No block devices registered", t->muted);
            ry += rh;
        } else {
            for (int i = 0; i < show_disks; i++, ry += rh) {
                const ciel_disk_stat_t *d = &io->disks[i];
                if (i & 1)
                    ciel_canvas_fill(c, pad + 1, ry, inner - 2, rh, alt);
                char name[40];
                ciel_strlcpy(name, d->name, sizeof(name));
                if (d->flags & 2u) append(name, sizeof(name), " (ISO)");
                else if (d->flags & 1u) append(name, sizeof(name), " (RO)");
                ciel_canvas_text(c, pad + 8, ry + 2, c_sz - pad - 12, name, t->foreground);

                char sz[20], rd[20], wr[20], ops[16];
                sz[0] = 0;
                append_u32(sz, sizeof(sz), d->size_mib);
                append(sz, sizeof(sz), " MiB");
                fmt_bytes(rd, sizeof(rd), d->read_bytes);
                fmt_bytes(wr, sizeof(wr), d->write_bytes);
                ciel_u32(ops, d->read_ops + d->write_ops);
                right_text(c, c_sz, ry + 2, c_rd - c_sz - 6, sz, t->muted);
                right_text(c, c_rd, ry + 2, c_wr - c_rd - 6, rd, t->foreground);
                right_text(c, c_wr, ry + 2, c_ops - c_wr - 6, wr, t->foreground);
                right_text(c, c_ops, ry + 2, pad + inner - c_ops - 6, ops, t->muted);
            }
        }
        /* Footer row inside storage box: block cache hit rate & dirty pages. */
        ciel_canvas_fill(c, pad + 1, ry, inner - 2, 1, t->border);
        ciel_canvas_fill(c, pad + 1, ry + 1, inner - 2, y + dtbl_h - ry - 2, t->panel);
        uint32_t total_lookups = tm.has_io_stats ? io->disk_cache_hits + io->disk_cache_misses : 0;
        uint32_t hit_pct = total_lookups ? (io->disk_cache_hits * 100u) / total_lookups : 0;
        char cstr[80] = "Block cache: ";
        append_u32(cstr, sizeof(cstr), hit_pct);
        append(cstr, sizeof(cstr), "% hit (");
        append_u32(cstr, sizeof(cstr), tm.has_io_stats ? io->disk_cache_slots : 0);
        append(cstr, sizeof(cstr), " slots, ");
        append_u32(cstr, sizeof(cstr), tm.has_io_stats ? io->disk_dirty_pages : 0);
        append(cstr, sizeof(cstr), " dirty)");
        ciel_canvas_text(c, pad + 8, ry + 3, inner - 160, cstr, t->muted);

        char ttot[48] = "Total R ";
        char tr[16], tw[16];
        fmt_bytes(tr, sizeof(tr), tm.has_io_stats ? io->disk_read_bytes : 0);
        fmt_bytes(tw, sizeof(tw), tm.has_io_stats ? io->disk_write_bytes : 0);
        append(ttot, sizeof(ttot), tr);
        append(ttot, sizeof(ttot), " / W ");
        append(ttot, sizeof(ttot), tw);
        right_text(c, pad + 8, ry + 3, inner - 16, ttot, t->foreground);
        ciel_canvas_frame(c, pad, y, inner, dtbl_h, t->border);
    }
    y += dtbl_h + (roomy ? 10 : 6);

    /* ---- Bottom section: Network I/O ---- */
    if (bottom - y < 56)
        return;
    uint32_t n_scale = pick_scale(tm.net_rx_kibs, tm.net_tx_kibs, tm.samples);
    if (intersects(c, pad, y, inner, 16)) {
        const char *st = (tm.has_io_stats && io->net_available)
                             ? (io->net_configured ? "Network I/O  (Connected)" : "Network I/O  (Link up)")
                             : "Network I/O  (No adapter)";
        ciel_canvas_text(c, pad, y, 220, st, t->foreground);
        char rhs[80] = "RX ";
        char rbuf[20], tbuf[20];
        fmt_rate_kibs(rbuf, sizeof(rbuf), tm.samples ? tm.net_rx_kibs[cur] : 0);
        fmt_rate_kibs(tbuf, sizeof(tbuf), tm.samples ? tm.net_tx_kibs[cur] : 0);
        append(rhs, sizeof(rhs), rbuf);
        append(rhs, sizeof(rhs), "  |  TX ");
        append(rhs, sizeof(rhs), tbuf);
        right_text(c, pad, y, inner, rhs, t->muted);
    }
    y += 17;

    int nfoot_h = roomy ? 24 : 20;
    int ngraph_h = bottom - y - nfoot_h - 4;
    if (ngraph_h < 28) ngraph_h = 28;
    paint_dual_rate_graph(c, pad, y, inner, ngraph_h,
                          tm.net_rx_kibs, col_net_rx,
                          tm.net_tx_kibs, col_net_tx, n_scale);
    y += ngraph_h + 4;

    if (intersects(c, pad, y, inner, nfoot_h)) {
        ciel_canvas_fill(c, pad, y, inner, nfoot_h, t->surface);
        char nl[80] = "RX ";
        char rb[16], tb[16];
        fmt_bytes(rb, sizeof(rb), tm.has_io_stats ? io->net_rx_bytes : 0);
        fmt_bytes(tb, sizeof(tb), tm.has_io_stats ? io->net_tx_bytes : 0);
        append(nl, sizeof(nl), rb);
        append(nl, sizeof(nl), " (");
        append_u32(nl, sizeof(nl), tm.has_io_stats ? io->net_rx_packets : 0);
        append(nl, sizeof(nl), " pkts)   TX ");
        append(nl, sizeof(nl), tb);
        append(nl, sizeof(nl), " (");
        append_u32(nl, sizeof(nl), tm.has_io_stats ? io->net_tx_packets : 0);
        append(nl, sizeof(nl), " pkts)");
        ciel_canvas_text(c, pad + 8, y + (nfoot_h - 14) / 2, inner - 140, nl, t->foreground);

        char nr[48] = "Offline";
        if (tm.has_io_stats && io->net_configured && io->net_ipv4) {
            uint32_t ip = io->net_ipv4;
            nr[0] = 0;
            append_u32(nr, sizeof(nr), (ip >> 24) & 255u);
            append(nr, sizeof(nr), ".");
            append_u32(nr, sizeof(nr), (ip >> 16) & 255u);
            append(nr, sizeof(nr), ".");
            append_u32(nr, sizeof(nr), (ip >> 8) & 255u);
            append(nr, sizeof(nr), ".");
            append_u32(nr, sizeof(nr), ip & 255u);
        } else if (tm.has_io_stats && io->net_available) {
            ciel_strlcpy(nr, "No IPv4", sizeof(nr));
        }
        right_text(c, pad + 8, y + (nfoot_h - 14) / 2, inner - 16, nr, t->muted);
        ciel_canvas_frame(c, pad, y, inner, nfoot_h, t->border);
    }
}

/* =========================================================================
 *  GRAPHICS (VRAM bar, video adapter/capabilities, live FPS & pipeline)
 * ========================================================================= */
void graphics_paint(ciel_canvas_t *c, int w, int h)
{
    const ciel_gui_theme_t *t = c->theme;
    const ciel_gpu_info_t *g = &tm.gpu;
    const ciel_frame_stats_t *s = &tm.graphics;
    const ciel_scanout_stats_t *d = &tm.scanout;
    int pad = 12, inner = w - 2 * pad;
    int top = TABLE + 4, bottom = h - FOOTER - 6;
    int avail = bottom - top;
    bool roomy = avail >= 310;
    int cur = tm.samples > 0 ? tm.samples - 1 : 0;

    /* 1. Header: adapter + mode + VRAM summary. */
    uint32_t vram_tot = tm.has_gpu ? g->vram_total_kib : 0;
    uint32_t vram_use = tm.has_gpu ? g->vram_used_kib : 0;
    uint32_t vram_pct = vram_tot ? (vram_use * 100u) / vram_tot : 0;

    if (intersects(c, pad, top, inner, 16)) {
        char lhs[64] = "VRAM: ";
        char vu[20], vt[20];
        fmt_kib(vu, sizeof(vu), vram_use);
        fmt_kib(vt, sizeof(vt), vram_tot);
        append(lhs, sizeof(lhs), vu);
        append(lhs, sizeof(lhs), " / ");
        append(lhs, sizeof(lhs), vt);
        append(lhs, sizeof(lhs), " (");
        append_u32(lhs, sizeof(lhs), vram_pct);
        append(lhs, sizeof(lhs), "%)");
        ciel_canvas_text(c, pad, top, inner / 2 + 40, lhs, t->foreground);

        char rhs[64] = "Backbuffer ";
        char bb[20];
        fmt_kib(bb, sizeof(bb), tm.has_gpu ? g->backbuffer_kib : 0);
        append(rhs, sizeof(rhs), bb);
        if (tm.has_gpu && g->width && g->height) {
            append(rhs, sizeof(rhs), "  |  ");
            append_u32(rhs, sizeof(rhs), g->width);
            append(rhs, sizeof(rhs), "x");
            append_u32(rhs, sizeof(rhs), g->height);
            append(rhs, sizeof(rhs), "x");
            append_u32(rhs, sizeof(rhs), g->bpp);
        }
        right_text(c, pad, top, inner, rhs, t->muted);
    }

    /* 2. Edge-to-edge beveled VRAM usage bar (matching Memory tab). */
    int y = top + 18;
    int bar_h = roomy ? 18 : 15;
    if (intersects(c, pad, y, inner, bar_h)) {
        ciel_canvas_fill(c, pad + 1, y + 1, inner - 2, bar_h - 2, t->surface);
        int fill_w = vram_tot ? (int)((uint64_t)vram_use * (uint64_t)(inner - 2) / vram_tot) : 0;
        if (vram_use && fill_w < 3) fill_w = 3;
        if (fill_w > inner - 2) fill_w = inner - 2;
        if (fill_w > 0) {
            uint32_t col = 0x7a68a6u;
            uint32_t hi = ciel_color_midpoint(col, 0xffffffu);
            ciel_canvas_gradient(c, pad + 1, y + 1, fill_w, bar_h - 2, hi, col);
        }
        int free_px = (inner - 2) - fill_w;
        if (free_px >= 72 && vram_tot >= vram_use) {
            char fl[32] = "Free ";
            char fk[20];
            fmt_kib(fk, sizeof(fk), vram_tot - vram_use);
            append(fl, sizeof(fl), fk);
            right_text(c, pad + 1 + fill_w + 4, y + (bar_h - 14) / 2, free_px - 8, fl, t->muted);
        }
        paint_recessed_border(c, pad, y, inner, bar_h);
    }
    y += bar_h + (roomy ? 9 : 6);

    /* 3. GPU Engine % utilization & Presentation FPS live graphs. */
    int info_h = roomy ? 156 : 114;
    int chart_h = bottom - y - info_h - 8;
    if (chart_h < 42) chart_h = 42;
    uint32_t fl = tm.has_gpu ? g->flags : 0;
    bool has_3d = (fl & CIEL_GPU_FLAG_ACCEL_3D) != 0;
    uint8_t cur_gpu = tm.samples ? tm.gpu_util[cur] : 0;
    uint8_t cur_3d = tm.samples ? tm.gpu3d_util[cur] : 0;
    uint8_t cur_fps = tm.samples ? tm.fps[cur] : 0;

    if (inner >= 380) {
        int gap = 8;
        int gw = (inner - gap) / 2;
        int rx = pad + gw + gap;
        int rw_g = inner - gw - gap;

        /* Left chart: GPU Engine % */
        if (intersects(c, pad, y, gw, 15)) {
            char gl[48] = "GPU engine: ";
            append_u32(gl, sizeof(gl), cur_gpu);
            append(gl, sizeof(gl), "%");
            ciel_canvas_text(c, pad, y, gw - 64, gl, t->foreground);
            char gr[32] = "";
            if (has_3d) {
                append(gr, sizeof(gr), "3D ");
                append_u32(gr, sizeof(gr), cur_3d);
                append(gr, sizeof(gr), "%");
            } else if (fl & (CIEL_GPU_FLAG_ACCEL_2D | CIEL_GPU_FLAG_DMA)) {
                append(gr, sizeof(gr), "2D/DMA");
            } else {
                append(gr, sizeof(gr), "SW/FB");
            }
            right_text(c, pad, y, gw, gr, t->muted);
        }
        paint_pct_graph(c, pad, y + 16, gw, chart_h - 16, tm.gpu_util, 0x3a9488u, true);

        /* Right chart: Presentations / Upload */
        if (intersects(c, rx, y, rw_g, 15)) {
            char pl[48] = "Presents: ";
            append_u32(pl, sizeof(pl), cur_fps);
            append(pl, sizeof(pl), " fps");
            ciel_canvas_text(c, rx, y, rw_g - 74, pl, t->foreground);
            char ub[24];
            fmt_rate_kibs(ub, sizeof(ub), tm.gpu_upload_kibs);
            right_text(c, rx, y, rw_g, ub, t->muted);
        }
        paint_pct_graph(c, rx, y + 16, rw_g, chart_h - 16, tm.fps, 0x7a68a6u, true);
    } else {
        if (intersects(c, pad, y, inner, 15)) {
            char gl[64] = "GPU engine: ";
            append_u32(gl, sizeof(gl), cur_gpu);
            append(gl, sizeof(gl), "%");
            if (has_3d) {
                append(gl, sizeof(gl), " (3D ");
                append_u32(gl, sizeof(gl), cur_3d);
                append(gl, sizeof(gl), "%)");
            }
            ciel_canvas_text(c, pad, y, inner / 2 + 20, gl, t->foreground);
            char gr[48] = "";
            append_u32(gr, sizeof(gr), cur_fps);
            append(gr, sizeof(gr), " fps | ");
            char ub[20];
            fmt_rate_kibs(ub, sizeof(ub), tm.gpu_upload_kibs);
            append(gr, sizeof(gr), ub);
            right_text(c, pad, y, inner, gr, t->muted);
        }
        paint_pct_graph(c, pad, y + 16, inner, chart_h - 16, tm.gpu_util, 0x3a9488u, true);
    }

    /* 4. Bottom unified 2-column Video Device & Render Pipeline panel. */
    int iy = bottom - info_h;
    if (!intersects(c, pad, iy, inner, info_h))
        return;
    ciel_canvas_fill(c, pad, iy, inner, info_h, t->surface);
    int mid = pad + inner / 2;
    int hh = roomy ? 20 : 18;
    paint_header_bar(c, pad + 1, iy + 1, inner - 2, hh);
    ciel_canvas_fill(c, mid, iy + 1, 1, info_h - 2, t->border);
    ciel_canvas_text(c, pad + 8, iy + 3, mid - pad - 14, "Video device", t->foreground);
    ciel_canvas_text(c, mid + 8, iy + 3, pad + inner - mid - 14, "Render pipeline", t->foreground);

    int lw = mid - pad - 16, rw = pad + inner - mid - 16;
    int rstep = roomy ? 21 : 18;
    int ry = iy + hh + (roomy ? 6 : 4);
    int rows = roomy ? 6 : 5;

    char buf[64];
    /* Left column: Video device & acceleration capabilities. */
    kv_row(c, pad + 8, ry, lw, "Adapter",
           tm.has_gpu && g->adapter[0] ? g->adapter : "VBE Firmware");

    kv_row(c, pad + 8, ry + rstep, lw, "2D / Scanout",
           tm.has_gpu && g->renderer[0] ? g->renderer : (d->renderer[0] ? d->renderer : "VBE"));

    kv_row(c, pad + 8, ry + 2 * rstep, lw, "3D engine",
           (tm.has_gpu && g->renderer_3d[0]) ? g->renderer_3d : "Software (CPU)");

    buf[0] = 0;
    append(buf, sizeof(buf), (fl & CIEL_GPU_FLAG_HW_CURSOR) ? "HW cur" : "SW cur");
    if (fl & CIEL_GPU_FLAG_WC) append(buf, sizeof(buf), ", WC");
    if (fl & CIEL_GPU_FLAG_ACCEL_2D) append(buf, sizeof(buf), ", 2D");
    if (fl & CIEL_GPU_FLAG_DMA) append(buf, sizeof(buf), ", DMA");
    if (fl & CIEL_GPU_FLAG_ACCEL_3D) append(buf, sizeof(buf), ", 3D");
    kv_row(c, pad + 8, ry + 3 * rstep, lw, "Features", buf);

    buf[0] = 0;
    append_hex32(buf, sizeof(buf), tm.has_gpu ? g->fb_phys : 0);
    append(buf, sizeof(buf), " (");
    append_u32(buf, sizeof(buf), tm.has_gpu ? g->pitch : 0);
    append(buf, sizeof(buf), " B)");
    kv_row(c, pad + 8, ry + 4 * rstep, lw, "FB / Stride", buf);

    if (rows >= 6) {
        buf[0] = 0;
        append_u32(buf, sizeof(buf), tm.has_gpu ? g->present_count : 0);
        append(buf, sizeof(buf), " frames");
        kv_row(c, pad + 8, ry + 5 * rstep, lw, "Total presents", buf);
    }

    /* Right column: Live GPU engine, 3D throughput & compositor pipeline. */
    buf[0] = 0;
    append_u32(buf, sizeof(buf), cur_gpu);
    append(buf, sizeof(buf), "% total");
    if (has_3d) {
        append(buf, sizeof(buf), " / ");
        append_u32(buf, sizeof(buf), cur_3d);
        append(buf, sizeof(buf), "% 3D");
    } else {
        append(buf, sizeof(buf), " (SW 3D)");
    }
    kv_row(c, mid + 8, ry, rw, "GPU activity", buf);

    buf[0] = 0;
    if (has_3d) {
        append_u32(buf, sizeof(buf), tm.gpu3d_draws_sec);
        append(buf, sizeof(buf), " draw/s (");
        append_u32(buf, sizeof(buf), tm.gpu3d_tris_sec);
        append(buf, sizeof(buf), " tri/s)");
    } else {
        append(buf, sizeof(buf), "Software (CPU)");
    }
    kv_row(c, mid + 8, ry + rstep, rw, "3D throughput", buf);

    buf[0] = 0;
    append_u32(buf, sizeof(buf), s->compose_ms);
    append(buf, sizeof(buf), " / ");
    append_u32(buf, sizeof(buf), s->present_ms);
    append(buf, sizeof(buf), " ms");
    kv_row(c, mid + 8, ry + 2 * rstep, rw, "Compose / present", buf);

    buf[0] = 0;
    append_u32(buf, sizeof(buf), s->paint_ms);
    append(buf, sizeof(buf), " ms (");
    append_u32(buf, sizeof(buf), s->commits);
    append(buf, sizeof(buf), " commits)");
    kv_row(c, mid + 8, ry + 3 * rstep, rw, "App paint", buf);

    buf[0] = 0;
    append_u32(buf, sizeof(buf), s->uploaded);
    append(buf, sizeof(buf), " (");
    append_u32(buf, sizeof(buf), s->upload_bytes / 1024u);
    append(buf, sizeof(buf), "K), ");
    append_u32(buf, sizeof(buf), s->cancelled);
    append(buf, sizeof(buf), " drop");
    kv_row(c, mid + 8, ry + 4 * rstep, rw, "Tiles / drops", buf);

    if (rows >= 6) {
        buf[0] = 0;
        append_u32(buf, sizeof(buf), d->copies);
        append(buf, sizeof(buf), " cp / ");
        append_u32(buf, sizeof(buf), d->fills);
        append(buf, sizeof(buf), " fl, ");
        append_u32(buf, sizeof(buf), d->dma_pixels / 256u);
        append(buf, sizeof(buf), "K DMA");
        kv_row(c, mid + 8, ry + 5 * rstep, rw, "GPU blits / DMA", buf);
    }

    ciel_canvas_frame(c, pad, iy, inner, info_h, t->border);
}
