#include "taskmgr.h"
#include <ciel/string.h>

enum {
    CAT_DISPLAY,
    CAT_KERNEL,
    CAT_VM_IPC,
    CAT_SERVICES,
    CAT_HEAP,
    CAT_APPS,
    CAT_SHLIBS,
    CAT_CACHES,
    CAT_COUNT
};

typedef struct {
    const char *label;
    uint32_t color;
    uint32_t kib;
    char detail[96];
} mem_cat_t;

typedef struct {
    int pad, inner;
    int y_hdr, y_bar, bar_h;
    int y_tbl, tbl_h, hdr_h, row_h;
    int y_note;
    int y_bot, bot_h, left_w, right_x, right_w;
    bool roomy;
} mem_layout_t;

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

static void fmt_kib(char *out, size_t cap, uint32_t kib)
{
    out[0] = 0;
    if (kib >= 1024u) {
        uint32_t tenths = (kib * 10u + 512u) / 1024u;
        append_u32(out, cap, tenths / 10u);
        append(out, cap, ".");
        append_u32(out, cap, tenths % 10u);
        append(out, cap, " MiB");
    } else {
        append_u32(out, cap, kib);
        append(out, cap, " KiB");
    }
}

static void append_kib(char *out, size_t cap, uint32_t kib)
{
    char buf[24];
    fmt_kib(buf, sizeof(buf), kib);
    append(out, cap, buf);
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

static mem_layout_t compute_layout(int w, int h)
{
    mem_layout_t L;
    int top = TABLE + 4;
    int bottom = h - FOOTER - 6;
    int avail = bottom - top;
    L.roomy = avail >= 310;
    L.pad = 12;
    L.inner = w - 2 * L.pad;

    L.y_hdr = top;
    L.y_bar = L.y_hdr + 18;
    L.bar_h = L.roomy ? 20 : 16;
    L.y_tbl = L.y_bar + L.bar_h + (L.roomy ? 9 : 6);

    if (L.roomy) {
        L.hdr_h = 20;
        L.row_h = 20;
        L.tbl_h = L.hdr_h + CAT_COUNT * L.row_h + 2;
        L.y_note = 0;
        L.y_bot = L.y_tbl + L.tbl_h + 10;
    } else {
        L.hdr_h = 18;
        L.row_h = 18;
        L.tbl_h = L.hdr_h + 4 * L.row_h + 2;
        L.y_note = L.y_tbl + L.tbl_h + 4;
        L.y_bot = L.y_note + 17;
    }
    L.bot_h = bottom - L.y_bot;
    if (L.bot_h < 0)
        L.bot_h = 0;

    int gap = 10;
    L.left_w = (L.inner - gap) * 52 / 100;
    L.right_x = L.pad + L.left_w + gap;
    L.right_w = L.inner - L.left_w - gap;
    return L;
}

static void build_categories(mem_cat_t cats[CAT_COUNT], uint32_t *total_out,
                             uint32_t *used_out, uint32_t *free_out,
                             uint32_t *peak_out, uint32_t *saved_out)
{
    const ciel_memory_map_t *m = &tm.memmap;
    uint32_t total = tm.has_memmap && m->managed_kib ? m->managed_kib : tm.load.memory_total_kib;
    uint32_t free_k = tm.has_memmap ? m->free_kib : tm.load.memory_free_kib;
    uint32_t used = tm.has_memmap ? m->used_kib : (total > free_k ? total - free_k : 0);
    if (!total)
        total = used + free_k;
    *total_out = total;
    *used_out = used;
    *free_out = free_k;
    *peak_out = tm.has_memmap ? m->peak_kib : used;

    uint32_t apps_priv = 0, sys_priv = 0;
    unsigned app_procs = 0, sys_procs = 0;
    for (int i = 0; i < tm.total_count; i++) {
        const row_t *r = &tm.all_rows[i];
        if (r->is_system) {
            sys_priv += r->task.memory.private_kib;
            sys_procs++;
        } else {
            apps_priv += r->task.memory.private_kib;
            app_procs++;
        }
    }
    if (tm.has_memmap) {
        if (sys_priv > m->user_private_kib)
            sys_priv = m->user_private_kib;
        apps_priv = m->user_private_kib - sys_priv;
    }

    uint32_t shlibs = tm.has_memmap ? m->shared_libs_kib + m->shared_libs_cached_kib : 0;
    uint32_t saved = (tm.has_memmap && m->shared_libs_mapped_kib > m->shared_libs_kib)
                         ? m->shared_libs_mapped_kib - m->shared_libs_kib : 0;
    *saved_out = saved;

    uint32_t fb = tm.has_memmap ? m->framebuffer_kib : 0;
    uint32_t kern = tm.has_memmap ? m->kernel_kib + m->drivers_kib + m->dma_kib : 0;
    uint32_t heap = tm.has_memmap ? m->heap_arenas_kib : tm.load.heap_total_kib;
    uint32_t caches = tm.has_memmap
                          ? m->ramfs_pages_kib + m->page_cache_kib + m->block_cache_kib +
                                m->preview_cache_kib + m->compressed_kib
                          : 0;
    uint32_t vm_ipc = tm.has_memmap ? m->shmem_kib + m->pagetables_kib + m->reserved_kib : 0;
    uint32_t known = fb + apps_priv + sys_priv + shlibs + kern + heap + caches + vm_ipc;
    uint32_t other = used > known ? used - known : 0;
    vm_ipc += other;

    static const char *const names[CAT_COUNT] = {
        "Display buffer",
        "Kernel & drivers",
        "IPC, VM & boot",
        "System services",
        "Kernel heap",
        "User apps",
        "Shared libs (.so)",
        "RAMFS & caches"
    };
    /* Classic desktop-harmonious palette (steel, muted crimson, plum, teal, ochre, sage). */
    static const uint32_t colors[CAT_COUNT] = {
        0x7a68a6u, /* Display buffer: muted violet */
        0xc4564eu, /* Kernel & drivers: warm crimson */
        0xb36a92u, /* IPC, VM & boot: dusty rose */
        0x4c8ab8u, /* System services: steel sky */
        0xc98a38u, /* Kernel heap: warm ochre */
        0x3b6ec2u, /* User apps: classic cobalt */
        0x3a9488u, /* Shared libs: classic teal */
        0x5b9e56u  /* RAMFS & caches: sage green */
    };
    uint32_t vals[CAT_COUNT] = { fb, kern, vm_ipc, sys_priv, heap, apps_priv, shlibs, caches };

    for (int i = 0; i < CAT_COUNT; i++) {
        cats[i].label = names[i];
        cats[i].color = colors[i];
        cats[i].kib = vals[i];
        cats[i].detail[0] = 0;
    }

    ciel_strlcpy(cats[CAT_DISPLAY].detail, "32bpp kernel scanout backbuffer",
                 sizeof(cats[CAT_DISPLAY].detail));

    ciel_strlcpy(cats[CAT_KERNEL].detail, "Image ", sizeof(cats[CAT_KERNEL].detail));
    append_kib(cats[CAT_KERNEL].detail, sizeof(cats[CAT_KERNEL].detail), m->kernel_kib);
    append(cats[CAT_KERNEL].detail, sizeof(cats[CAT_KERNEL].detail), ", .ko ");
    append_kib(cats[CAT_KERNEL].detail, sizeof(cats[CAT_KERNEL].detail), m->drivers_kib);
    append(cats[CAT_KERNEL].detail, sizeof(cats[CAT_KERNEL].detail), ", DMA ");
    append_kib(cats[CAT_KERNEL].detail, sizeof(cats[CAT_KERNEL].detail), m->dma_kib);

    ciel_strlcpy(cats[CAT_VM_IPC].detail, "IPC ", sizeof(cats[CAT_VM_IPC].detail));
    append_kib(cats[CAT_VM_IPC].detail, sizeof(cats[CAT_VM_IPC].detail), m->shmem_kib);
    append(cats[CAT_VM_IPC].detail, sizeof(cats[CAT_VM_IPC].detail), ", PT/kstack ");
    append_kib(cats[CAT_VM_IPC].detail, sizeof(cats[CAT_VM_IPC].detail), m->pagetables_kib);
    append(cats[CAT_VM_IPC].detail, sizeof(cats[CAT_VM_IPC].detail), ", <1M ");
    append_kib(cats[CAT_VM_IPC].detail, sizeof(cats[CAT_VM_IPC].detail), m->reserved_kib);
    if (other) {
        append(cats[CAT_VM_IPC].detail, sizeof(cats[CAT_VM_IPC].detail), ", other ");
        append_kib(cats[CAT_VM_IPC].detail, sizeof(cats[CAT_VM_IPC].detail), other);
    }

    append_u32(cats[CAT_SERVICES].detail, sizeof(cats[CAT_SERVICES].detail), sys_procs);
    append(cats[CAT_SERVICES].detail, sizeof(cats[CAT_SERVICES].detail),
           sys_procs == 1 ? " service (private)" : " services (desktop, svcmgr)");

    ciel_strlcpy(cats[CAT_HEAP].detail, "Used ", sizeof(cats[CAT_HEAP].detail));
    append_kib(cats[CAT_HEAP].detail, sizeof(cats[CAT_HEAP].detail), m->heap_used_kib);
    append(cats[CAT_HEAP].detail, sizeof(cats[CAT_HEAP].detail), ", free slack ");
    append_kib(cats[CAT_HEAP].detail, sizeof(cats[CAT_HEAP].detail), m->heap_free_kib);

    append_u32(cats[CAT_APPS].detail, sizeof(cats[CAT_APPS].detail), app_procs);
    append(cats[CAT_APPS].detail, sizeof(cats[CAT_APPS].detail),
           app_procs == 1 ? " process (private pages)" : " processes (private pages)");

    append_u32(cats[CAT_SHLIBS].detail, sizeof(cats[CAT_SHLIBS].detail),
               tm.has_memmap ? m->shared_libs_count : 0);
    append(cats[CAT_SHLIBS].detail, sizeof(cats[CAT_SHLIBS].detail), " loaded, saved ");
    append_kib(cats[CAT_SHLIBS].detail, sizeof(cats[CAT_SHLIBS].detail), saved);

    ciel_strlcpy(cats[CAT_CACHES].detail, "RAMFS ", sizeof(cats[CAT_CACHES].detail));
    append_kib(cats[CAT_CACHES].detail, sizeof(cats[CAT_CACHES].detail), m->ramfs_total_kib);
    append(cats[CAT_CACHES].detail, sizeof(cats[CAT_CACHES].detail), ", page ");
    append_kib(cats[CAT_CACHES].detail, sizeof(cats[CAT_CACHES].detail), m->page_cache_kib);
    append(cats[CAT_CACHES].detail, sizeof(cats[CAT_CACHES].detail), ", block ");
    append_kib(cats[CAT_CACHES].detail, sizeof(cats[CAT_CACHES].detail), m->block_cache_kib);
}

static void compute_bar_spans(const mem_cat_t cats[CAT_COUNT], uint32_t total,
                              int bar_x, int bar_w, int seg_x[CAT_COUNT], int seg_w[CAT_COUNT])
{
    int inner_x = bar_x + 1;
    int inner_w = bar_w - 2;
    if (inner_w < 1 || !total) {
        for (int i = 0; i < CAT_COUNT; i++) {
            seg_x[i] = inner_x;
            seg_w[i] = 0;
        }
        return;
    }
    int cur = inner_x;
    int limit = inner_x + inner_w;
    for (int i = 0; i < CAT_COUNT; i++) {
        seg_x[i] = cur;
        if (!cats[i].kib || cur >= limit) {
            seg_w[i] = 0;
            continue;
        }
        int sw = (int)((uint64_t)cats[i].kib * (uint64_t)inner_w / total);
        if (sw < 2)
            sw = 2;
        if (cur + sw > limit)
            sw = limit - cur;
        seg_w[i] = sw;
        cur += sw;
    }
}

static void paint_header_bar(ciel_canvas_t *c, int x, int y, int w, int h)
{
    const ciel_gui_theme_t *t = c->theme;
    ciel_canvas_gradient(c, x, y, w, h - 1, t->panel_light, t->panel);
    ciel_canvas_fill(c, x, y + h - 1, w, 1, t->border);
}

static void paint_area_graph(ciel_canvas_t *c, int x, int y, int w, int h, const uint8_t *data)
{
    if (!intersects(c, x, y, w, h) || w < 12 || h < 12)
        return;
    const ciel_gui_theme_t *t = c->theme;
    ciel_canvas_fill(c, x, y, w, h, t->surface);
    uint32_t grid = ciel_color_midpoint(t->border, t->panel);
    int step = h < 64 ? 12 : 18;
    for (int dx = w - 3; dx > 1; dx -= step)
        ciel_canvas_fill(c, x + dx, y + 2, 1, h - 4, grid);
    for (int dy = h - 3; dy > 1; dy -= step)
        ciel_canvas_fill(c, x + 2, y + dy, w - 4, 1, grid);

    uint32_t fill_col = ciel_color_midpoint(t->surface, t->accent);
    int base_y = y + h - 2;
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
                if (base_y > top + 2)
                    ciel_canvas_fill(c, col, top + 2, 1, base_y - (top + 2), fill_col);
                ciel_canvas_fill(c, col, top, 1, prev + next - 2 * top + 2, t->accent);
                prev = next;
            }
        }
        last_x = px;
        last_y = py;
    }
    ciel_canvas_frame(c, x, y, w, h, t->border);
}

static void paint_top_consumers(ciel_canvas_t *c, int x, int y, int w, int h, uint32_t saved_kib)
{
    if (!intersects(c, x, y, w, h) || w < 40 || h < 28)
        return;
    const ciel_gui_theme_t *t = c->theme;
    ciel_canvas_fill(c, x, y, w, h, t->surface);
    ciel_canvas_frame(c, x, y, w, h, t->border);

    int hdr_h = 20;
    paint_header_bar(c, x + 1, y + 1, w - 2, hdr_h);
    ciel_canvas_text(c, x + 7, y + 3, w - 90, "Top processes", t->foreground);
    if (saved_kib > 0) {
        char sv[32] = ".so saved ";
        append_kib(sv, sizeof(sv), saved_kib);
        right_text(c, x + 7, y + 3, w - 14, sv, t->muted);
    }

    int top_idx[6];
    int top_n = 0;
    for (int i = 0; i < tm.total_count; i++) {
        uint32_t pk = tm.all_rows[i].task.memory.private_kib;
        int pos = top_n;
        while (pos > 0 && pk > tm.all_rows[top_idx[pos - 1]].task.memory.private_kib) {
            if (pos < 6)
                top_idx[pos] = top_idx[pos - 1];
            pos--;
        }
        if (pos < 6) {
            top_idx[pos] = i;
            if (top_n < 6)
                top_n++;
        }
    }

    int body_y = y + hdr_h + 2;
    int body_h = h - hdr_h - 4;
    int row_h = body_h >= 100 ? 20 : 18;
    int max_rows = body_h / row_h;
    if (max_rows > top_n)
        max_rows = top_n;
    uint32_t row_alt = ciel_color_midpoint(t->surface, t->panel);

    for (int i = 0; i < max_rows; i++) {
        const row_t *r = &tm.all_rows[top_idx[i]];
        int ry = body_y + i * row_h;
        if (i & 1)
            ciel_canvas_fill(c, x + 1, ry, w - 2, row_h, row_alt);
        uint32_t dot = r->is_system ? 0x4c8ab8u : 0x3b6ec2u;
        ciel_canvas_fill(c, x + 7, ry + (row_h - 8) / 2, 8, 8, dot);
        char sz[24];
        fmt_kib(sz, sizeof(sz), r->task.memory.private_kib);
        ciel_canvas_text(c, x + 20, ry + (row_h - 14) / 2, w - 88, r->name, t->foreground);
        right_text(c, x + 7, ry + (row_h - 14) / 2, w - 14, sz, t->foreground);
    }
}

static void paint_roomy_table(ciel_canvas_t *c, const mem_layout_t *L,
                              const mem_cat_t cats[CAT_COUNT], uint32_t total)
{
    int x = L->pad, y = L->y_tbl, w = L->inner, h = L->tbl_h;
    if (!intersects(c, x, y, w, h))
        return;
    const ciel_gui_theme_t *t = c->theme;
    ciel_canvas_fill(c, x, y, w, h, t->surface);

    int col_pct = x + w - 46;
    int col_size = col_pct - 72;
    int col_detail = x + 150;

    paint_header_bar(c, x + 1, y + 1, w - 2, L->hdr_h);
    ciel_canvas_fill(c, col_detail, y + 1, 1, L->hdr_h - 1, t->border);
    ciel_canvas_fill(c, col_size, y + 1, 1, L->hdr_h - 1, t->border);
    ciel_canvas_fill(c, col_pct, y + 1, 1, L->hdr_h - 1, t->border);
    ciel_canvas_text(c, x + 8, y + 3, col_detail - x - 12, "Category", t->foreground);
    ciel_canvas_text(c, col_detail + 7, y + 3, col_size - col_detail - 10, "Breakdown", t->foreground);
    right_text(c, col_size, y + 3, col_pct - col_size - 7, "Size", t->foreground);
    right_text(c, col_pct, y + 3, x + w - col_pct - 7, "Share", t->foreground);

    uint32_t row_alt = ciel_color_midpoint(t->surface, t->panel);
    int ry = y + 1 + L->hdr_h;
    for (int i = 0; i < CAT_COUNT; i++, ry += L->row_h) {
        if (!intersects(c, x, ry, w, L->row_h))
            continue;
        bool sel = (i == tm.mem_selected);
        if (sel)
            ciel_canvas_fill(c, x + 1, ry, w - 2, L->row_h, t->accent);
        else if (i & 1)
            ciel_canvas_fill(c, x + 1, ry, w - 2, L->row_h, row_alt);

        uint32_t ink = sel ? t->accent_text : t->foreground;
        uint32_t sub_ink = sel ? t->accent_text : t->muted;

        int sw_y = ry + (L->row_h - 10) / 2;
        uint32_t hi = ciel_color_midpoint(cats[i].color, 0xffffffu);
        ciel_canvas_gradient(c, x + 8, sw_y, 10, 10, hi, cats[i].color);
        ciel_canvas_frame(c, x + 8, sw_y, 10, 10, sel ? t->accent_text : t->border);

        int ty = ry + (L->row_h - 14) / 2;
        ciel_canvas_text(c, x + 24, ty, col_detail - x - 28, cats[i].label, ink);
        ciel_canvas_text(c, col_detail + 7, ty, col_size - col_detail - 12, cats[i].detail, sub_ink);

        char sz[24];
        fmt_kib(sz, sizeof(sz), cats[i].kib);
        right_text(c, col_size, ty, col_pct - col_size - 7, sz, cats[i].kib || sel ? ink : sub_ink);

        char pct[12];
        ciel_u32(pct, total ? (cats[i].kib * 100u + total / 2u) / total : 0);
        append(pct, sizeof(pct), "%");
        right_text(c, col_pct, ty, x + w - col_pct - 7, pct, sub_ink);
    }
    ciel_canvas_frame(c, x, y, w, h, t->border);
}

static void paint_compact_table(ciel_canvas_t *c, const mem_layout_t *L,
                                const mem_cat_t cats[CAT_COUNT], uint32_t total)
{
    int x = L->pad, y = L->y_tbl, w = L->inner, h = L->tbl_h;
    const ciel_gui_theme_t *t = c->theme;
    if (intersects(c, x, y, w, h)) {
        ciel_canvas_fill(c, x, y, w, h, t->surface);
        int mid = x + w / 2;
        paint_header_bar(c, x + 1, y + 1, w - 2, L->hdr_h);
        ciel_canvas_fill(c, mid, y + 1, 1, h - 2, t->border);
        ciel_canvas_text(c, x + 7, y + 2, mid - x - 14, "Memory breakdown", t->foreground);
        right_text(c, x + 7, y + 2, mid - x - 14, "Size", t->muted);
        ciel_canvas_text(c, mid + 7, y + 2, x + w - mid - 14, "Memory breakdown", t->foreground);
        right_text(c, mid + 7, y + 2, x + w - mid - 14, "Size", t->muted);

        uint32_t row_alt = ciel_color_midpoint(t->surface, t->panel);
        for (int i = 0; i < CAT_COUNT; i++) {
            int col = i >= 4 ? 1 : 0;
            int row = i & 3;
            int cx = col ? mid + 1 : x + 1;
            int cw = col ? (x + w - 1 - cx) : (mid - cx);
            int ry = y + 1 + L->hdr_h + row * L->row_h;
            if (!intersects(c, cx, ry, cw, L->row_h))
                continue;
            bool sel = (i == tm.mem_selected);
            if (sel)
                ciel_canvas_fill(c, cx, ry, cw, L->row_h, t->accent);
            else if (row & 1)
                ciel_canvas_fill(c, cx, ry, cw, L->row_h, row_alt);

            uint32_t ink = sel ? t->accent_text : t->foreground;
            uint32_t sub = sel ? t->accent_text : t->muted;
            int sw_y = ry + (L->row_h - 9) / 2;
            uint32_t hi = ciel_color_midpoint(cats[i].color, 0xffffffu);
            ciel_canvas_gradient(c, cx + 6, sw_y, 9, 9, hi, cats[i].color);
            ciel_canvas_frame(c, cx + 6, sw_y, 9, 9, sel ? t->accent_text : t->border);

            char val[28];
            fmt_kib(val, sizeof(val), cats[i].kib);
            append(val, sizeof(val), " (");
            append_u32(val, sizeof(val), total ? (cats[i].kib * 100u + total / 2u) / total : 0);
            append(val, sizeof(val), "%)");
            int ty = ry + (L->row_h - 14) / 2;
            ciel_canvas_text(c, cx + 20, ty, cw - 92, cats[i].label, ink);
            right_text(c, cx + 6, ty, cw - 12, val, cats[i].kib || sel ? ink : sub);
        }
        ciel_canvas_frame(c, x, y, w, h, t->border);
    }

    if (L->y_note && intersects(c, x, L->y_note, w, 16)) {
        char line[128];
        if (tm.mem_selected >= 0 && tm.mem_selected < CAT_COUNT) {
            const mem_cat_t *sel = &cats[tm.mem_selected];
            ciel_strlcpy(line, sel->label, sizeof(line));
            append(line, sizeof(line), ": ");
            append(line, sizeof(line), sel->detail);
        } else {
            ciel_strlcpy(line, "Select a category or bar segment for breakdown details.", sizeof(line));
        }
        ciel_canvas_text(c, x + 2, L->y_note, w - 4, line, t->muted);
    }
}

void memory_paint(ciel_canvas_t *c, int w, int h)
{
    const ciel_gui_theme_t *t = c->theme;
    mem_layout_t L = compute_layout(w, h);

    mem_cat_t cats[CAT_COUNT];
    uint32_t total = 0, used = 0, free_k = 0, peak = 0, saved = 0;
    build_categories(cats, &total, &used, &free_k, &peak, &saved);

    if (tm.mem_selected >= CAT_COUNT)
        tm.mem_selected = -1;

    /* 1. Summary header line. */
    if (intersects(c, L.pad, L.y_hdr, L.inner, 16)) {
        char hdr[64] = "Physical memory: ";
        append_kib(hdr, sizeof(hdr), used);
        append(hdr, sizeof(hdr), " / ");
        append_kib(hdr, sizeof(hdr), total);
        append(hdr, sizeof(hdr), " (");
        append_u32(hdr, sizeof(hdr), total ? (used * 100u) / total : 0);
        append(hdr, sizeof(hdr), "%)");
        ciel_canvas_text(c, L.pad, L.y_hdr, L.inner / 2 + 60, hdr, t->foreground);

        char stats[64] = "Free ";
        append_kib(stats, sizeof(stats), free_k);
        append(stats, sizeof(stats), "  |  Peak ");
        append_kib(stats, sizeof(stats), peak);
        right_text(c, L.pad, L.y_hdr, L.inner, stats, t->muted);
    }

    /* 2. Classic edge-to-edge beveled composition bar (zero inner gap). */
    int seg_x[CAT_COUNT], seg_w[CAT_COUNT];
    compute_bar_spans(cats, total, L.pad, L.inner, seg_x, seg_w);
    if (intersects(c, L.pad, L.y_bar, L.inner, L.bar_h)) {
        ciel_canvas_fill(c, L.pad + 1, L.y_bar + 1, L.inner - 2, L.bar_h - 2, t->surface);
        int fill_h = L.bar_h - 2;
        int used_end = L.pad + 1;
        for (int i = 0; i < CAT_COUNT; i++) {
            if (seg_w[i] <= 0)
                continue;
            uint32_t hi = ciel_color_midpoint(cats[i].color, 0xffffffu);
            uint32_t lo = ciel_color_midpoint(cats[i].color, 0x000000u);
            ciel_canvas_gradient(c, seg_x[i], L.y_bar + 1, seg_w[i], fill_h, hi, cats[i].color);
            if (seg_w[i] > 2 && i + 1 < CAT_COUNT)
                ciel_canvas_fill(c, seg_x[i] + seg_w[i] - 1, L.y_bar + 1, 1, fill_h, lo);
            used_end = seg_x[i] + seg_w[i];
        }
        int free_px = (L.pad + L.inner - 1) - used_end;
        if (free_px >= 64) {
            char flbl[32] = "Free ";
            append_kib(flbl, sizeof(flbl), free_k);
            right_text(c, used_end + 4, L.y_bar + (L.bar_h - 14) / 2, free_px - 8, flbl, t->muted);
        }
        /* Recessed classic 3D border: dark top/left, light bottom/right. */
        ciel_canvas_fill(c, L.pad, L.y_bar, L.inner, 1, t->border);
        ciel_canvas_fill(c, L.pad, L.y_bar, 1, L.bar_h, t->border);
        ciel_canvas_fill(c, L.pad, L.y_bar + L.bar_h - 1, L.inner, 1, t->panel_light);
        ciel_canvas_fill(c, L.pad + L.inner - 1, L.y_bar, 1, L.bar_h, t->panel_light);
    }

    /* 3. Unified native breakdown table. */
    if (L.roomy)
        paint_roomy_table(c, &L, cats, total);
    else
        paint_compact_table(c, &L, cats, total);

    /* 4. Bottom row: Memory History (left) + Top Processes (right). */
    if (L.bot_h >= 40) {
        int label_h = 16;
        if (intersects(c, L.pad, L.y_bot, L.left_w, label_h)) {
            ciel_canvas_text(c, L.pad, L.y_bot, L.left_w - 40, "Memory history", t->foreground);
            char pbuf[16];
            ciel_u32(pbuf, tm.samples ? tm.mem[tm.samples - 1] : 0);
            append(pbuf, sizeof(pbuf), "%");
            right_text(c, L.pad, L.y_bot, L.left_w, pbuf, t->muted);
        }
        paint_area_graph(c, L.pad, L.y_bot + label_h, L.left_w, L.bot_h - label_h, tm.mem);
        paint_top_consumers(c, L.right_x, L.y_bot, L.right_w, L.bot_h, saved);
    }
}

void memory_click(int x, int y, int w, int h)
{
    mem_layout_t L = compute_layout(w, h);

    if (y >= L.y_bar && y < L.y_bar + L.bar_h && x >= L.pad && x < L.pad + L.inner) {
        mem_cat_t cats[CAT_COUNT];
        uint32_t total = 0, used = 0, free_k = 0, peak = 0, saved = 0;
        build_categories(cats, &total, &used, &free_k, &peak, &saved);
        int seg_x[CAT_COUNT], seg_w[CAT_COUNT];
        compute_bar_spans(cats, total, L.pad, L.inner, seg_x, seg_w);
        for (int i = 0; i < CAT_COUNT; i++) {
            if (seg_w[i] > 0 && x >= seg_x[i] && x < seg_x[i] + seg_w[i]) {
                tm.mem_selected = i;
                return;
            }
        }
    }

    int body_y = L.y_tbl + 1 + L.hdr_h;
    if (x >= L.pad + 1 && x < L.pad + L.inner - 1 && y >= body_y && y < L.y_tbl + L.tbl_h - 1) {
        int row = (y - body_y) / L.row_h;
        if (L.roomy) {
            if (row >= 0 && row < CAT_COUNT)
                tm.mem_selected = row;
        } else {
            int col = x >= L.pad + L.inner / 2 ? 1 : 0;
            int idx = col * 4 + row;
            if (row >= 0 && row < 4 && idx < CAT_COUNT)
                tm.mem_selected = idx;
        }
    }
}
