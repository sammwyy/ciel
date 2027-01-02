#include "taskmgr.h"
#include <ciel/string.h>

enum {
    CAT_DISPLAY,
    CAT_APPS,
    CAT_SERVICES,
    CAT_SHLIBS,
    CAT_KERNEL,
    CAT_HEAP,
    CAT_CACHES,
    CAT_VM_IPC,
    CAT_COUNT
};

typedef struct {
    const char *label;
    uint32_t color;
    uint32_t kib;
    char sub[48];
    char detail[120];
} mem_cat_t;

typedef struct {
    int pad, y_hdr, y_bar, bar_h, y_info, info_h;
    int y_grid, card_w, card_h, card_gap_x, card_gap_y;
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
    int bottom = h - FOOTER - 4;
    int avail = bottom - top;
    L.roomy = avail >= 320;
    L.pad = 14;
    int inner = w - 2 * L.pad;

    L.y_hdr = top + (L.roomy ? 2 : 0);
    L.y_bar = L.y_hdr + (L.roomy ? 18 : 15);
    L.bar_h = L.roomy ? 22 : 16;
    L.y_info = L.y_bar + L.bar_h + (L.roomy ? 5 : 3);
    L.info_h = L.roomy ? 21 : 17;
    L.y_grid = L.y_info + L.info_h + (L.roomy ? 6 : 3);

    L.card_gap_x = 8;
    L.card_gap_y = L.roomy ? 5 : 2;
    L.card_w = (inner - L.card_gap_x) / 2;
    L.card_h = L.roomy ? 40 : 21;

    int grid_h = 4 * L.card_h + 3 * L.card_gap_y;
    L.y_bot = L.y_grid + grid_h + (L.roomy ? 8 : 4);
    L.bot_h = bottom - L.y_bot;
    if (L.bot_h < 0)
        L.bot_h = 0;

    int split_gap = 10;
    L.left_w = (inner - split_gap) * 52 / 100;
    L.right_x = L.pad + L.left_w + split_gap;
    L.right_w = inner - L.left_w - split_gap;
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
        "Display / FB",
        "User Apps",
        "System Services",
        "Shared Libs (.so)",
        "Kernel & Drivers",
        "Kernel Heap",
        "RAMFS & Caches",
        "IPC, VM & Reserved"
    };
    static const uint32_t colors[CAT_COUNT] = {
        0x9333eau, /* Display / FB: purple */
        0x2563ebu, /* User Apps: blue */
        0x0284c7u, /* System Services: sky cyan */
        0x0d9488u, /* Shared Libs: teal */
        0xdc2626u, /* Kernel & Drivers: crimson */
        0xd97706u, /* Kernel Heap: amber */
        0x16a34au, /* RAMFS & Caches: emerald */
        0xdb2777u  /* IPC, VM & Reserved: rose */
    };
    uint32_t vals[CAT_COUNT] = { fb, apps_priv, sys_priv, shlibs, kern, heap, caches, vm_ipc };

    for (int i = 0; i < CAT_COUNT; i++) {
        cats[i].label = names[i];
        cats[i].color = colors[i];
        cats[i].kib = vals[i];
        cats[i].sub[0] = 0;
        cats[i].detail[0] = 0;
    }

    /* Subtitles (shown inside roomy cards) and full detail lines (inspector bar). */
    ciel_strlcpy(cats[CAT_DISPLAY].sub, "Kernel backbuffer (32bpp)", sizeof(cats[CAT_DISPLAY].sub));
    ciel_strlcpy(cats[CAT_DISPLAY].detail, "Display backbuffer: ", sizeof(cats[CAT_DISPLAY].detail));
    append_kib(cats[CAT_DISPLAY].detail, sizeof(cats[CAT_DISPLAY].detail), fb);
    append(cats[CAT_DISPLAY].detail, sizeof(cats[CAT_DISPLAY].detail), " contiguous RAM for WxHx32 scanout");

    append_u32(cats[CAT_APPS].sub, sizeof(cats[CAT_APPS].sub), app_procs);
    append(cats[CAT_APPS].sub, sizeof(cats[CAT_APPS].sub), app_procs == 1 ? " process (private)" : " processes (private)");
    ciel_strlcpy(cats[CAT_APPS].detail, "User applications & shells: ", sizeof(cats[CAT_APPS].detail));
    append_u32(cats[CAT_APPS].detail, sizeof(cats[CAT_APPS].detail), app_procs);
    append(cats[CAT_APPS].detail, sizeof(cats[CAT_APPS].detail), " procs, ");
    append_kib(cats[CAT_APPS].detail, sizeof(cats[CAT_APPS].detail), apps_priv);
    append(cats[CAT_APPS].detail, sizeof(cats[CAT_APPS].detail), " private pages");

    append_u32(cats[CAT_SERVICES].sub, sizeof(cats[CAT_SERVICES].sub), sys_procs);
    append(cats[CAT_SERVICES].sub, sizeof(cats[CAT_SERVICES].sub), " services (desktop, svcmgr)");
    ciel_strlcpy(cats[CAT_SERVICES].detail, "System services (Desktop Server, Service Manager): ",
                 sizeof(cats[CAT_SERVICES].detail));
    append_kib(cats[CAT_SERVICES].detail, sizeof(cats[CAT_SERVICES].detail), sys_priv);
    append(cats[CAT_SERVICES].detail, sizeof(cats[CAT_SERVICES].detail), " private");

    append_u32(cats[CAT_SHLIBS].sub, sizeof(cats[CAT_SHLIBS].sub), tm.has_memmap ? m->shared_libs_count : 0);
    append(cats[CAT_SHLIBS].sub, sizeof(cats[CAT_SHLIBS].sub), " loaded, saved ");
    append_kib(cats[CAT_SHLIBS].sub, sizeof(cats[CAT_SHLIBS].sub), saved);
    ciel_strlcpy(cats[CAT_SHLIBS].detail, "Shared .so.1: ", sizeof(cats[CAT_SHLIBS].detail));
    append_u32(cats[CAT_SHLIBS].detail, sizeof(cats[CAT_SHLIBS].detail), tm.has_memmap ? m->shared_libs_count : 0);
    append(cats[CAT_SHLIBS].detail, sizeof(cats[CAT_SHLIBS].detail), " libs (");
    append_kib(cats[CAT_SHLIBS].detail, sizeof(cats[CAT_SHLIBS].detail), m->shared_libs_kib);
    append(cats[CAT_SHLIBS].detail, sizeof(cats[CAT_SHLIBS].detail), " active, ");
    append_kib(cats[CAT_SHLIBS].detail, sizeof(cats[CAT_SHLIBS].detail), m->shared_libs_cached_kib);
    append(cats[CAT_SHLIBS].detail, sizeof(cats[CAT_SHLIBS].detail), " warm) -> ");
    append_kib(cats[CAT_SHLIBS].detail, sizeof(cats[CAT_SHLIBS].detail), saved);
    append(cats[CAT_SHLIBS].detail, sizeof(cats[CAT_SHLIBS].detail), " saved");

    ciel_strlcpy(cats[CAT_KERNEL].sub, "Image ", sizeof(cats[CAT_KERNEL].sub));
    append_kib(cats[CAT_KERNEL].sub, sizeof(cats[CAT_KERNEL].sub), m->kernel_kib);
    append(cats[CAT_KERNEL].sub, sizeof(cats[CAT_KERNEL].sub), " + .ko + DMA");
    ciel_strlcpy(cats[CAT_KERNEL].detail, "Kernel image: ", sizeof(cats[CAT_KERNEL].detail));
    append_kib(cats[CAT_KERNEL].detail, sizeof(cats[CAT_KERNEL].detail), m->kernel_kib);
    append(cats[CAT_KERNEL].detail, sizeof(cats[CAT_KERNEL].detail), " | Drivers (.ko): ");
    append_kib(cats[CAT_KERNEL].detail, sizeof(cats[CAT_KERNEL].detail), m->drivers_kib);
    append(cats[CAT_KERNEL].detail, sizeof(cats[CAT_KERNEL].detail), " | DMA: ");
    append_kib(cats[CAT_KERNEL].detail, sizeof(cats[CAT_KERNEL].detail), m->dma_kib);

    ciel_strlcpy(cats[CAT_HEAP].sub, "Live ", sizeof(cats[CAT_HEAP].sub));
    append_kib(cats[CAT_HEAP].sub, sizeof(cats[CAT_HEAP].sub), m->heap_used_kib);
    append(cats[CAT_HEAP].sub, sizeof(cats[CAT_HEAP].sub), " / Slack ");
    append_kib(cats[CAT_HEAP].sub, sizeof(cats[CAT_HEAP].sub), m->heap_free_kib);
    ciel_strlcpy(cats[CAT_HEAP].detail, "Kernel heap arenas: ", sizeof(cats[CAT_HEAP].detail));
    append_kib(cats[CAT_HEAP].detail, sizeof(cats[CAT_HEAP].detail), heap);
    append(cats[CAT_HEAP].detail, sizeof(cats[CAT_HEAP].detail), " (kmalloc used: ");
    append_kib(cats[CAT_HEAP].detail, sizeof(cats[CAT_HEAP].detail), m->heap_used_kib);
    append(cats[CAT_HEAP].detail, sizeof(cats[CAT_HEAP].detail), ", free slack: ");
    append_kib(cats[CAT_HEAP].detail, sizeof(cats[CAT_HEAP].detail), m->heap_free_kib);
    append(cats[CAT_HEAP].detail, sizeof(cats[CAT_HEAP].detail), ")");

    ciel_strlcpy(cats[CAT_CACHES].sub, "RAMFS ", sizeof(cats[CAT_CACHES].sub));
    append_kib(cats[CAT_CACHES].sub, sizeof(cats[CAT_CACHES].sub), m->ramfs_total_kib);
    append(cats[CAT_CACHES].sub, sizeof(cats[CAT_CACHES].sub), " | Blk ");
    append_kib(cats[CAT_CACHES].sub, sizeof(cats[CAT_CACHES].sub), m->block_cache_kib);
    ciel_strlcpy(cats[CAT_CACHES].detail, "RAMFS pages: ", sizeof(cats[CAT_CACHES].detail));
    append_kib(cats[CAT_CACHES].detail, sizeof(cats[CAT_CACHES].detail), m->ramfs_pages_kib);
    append(cats[CAT_CACHES].detail, sizeof(cats[CAT_CACHES].detail), " (total ");
    append_kib(cats[CAT_CACHES].detail, sizeof(cats[CAT_CACHES].detail), m->ramfs_total_kib);
    append(cats[CAT_CACHES].detail, sizeof(cats[CAT_CACHES].detail), ") | Page: ");
    append_kib(cats[CAT_CACHES].detail, sizeof(cats[CAT_CACHES].detail), m->page_cache_kib);
    append(cats[CAT_CACHES].detail, sizeof(cats[CAT_CACHES].detail), " | Blk: ");
    append_kib(cats[CAT_CACHES].detail, sizeof(cats[CAT_CACHES].detail), m->block_cache_kib);
    if (m->compressed_kib) {
        append(cats[CAT_CACHES].detail, sizeof(cats[CAT_CACHES].detail), " | ZRAM: ");
        append_kib(cats[CAT_CACHES].detail, sizeof(cats[CAT_CACHES].detail), m->compressed_kib);
    }

    ciel_strlcpy(cats[CAT_VM_IPC].sub, "IPC ", sizeof(cats[CAT_VM_IPC].sub));
    append_kib(cats[CAT_VM_IPC].sub, sizeof(cats[CAT_VM_IPC].sub), m->shmem_kib);
    append(cats[CAT_VM_IPC].sub, sizeof(cats[CAT_VM_IPC].sub), " | PT ");
    append_kib(cats[CAT_VM_IPC].sub, sizeof(cats[CAT_VM_IPC].sub), m->pagetables_kib);
    ciel_strlcpy(cats[CAT_VM_IPC].detail, "IPC/Shmem: ", sizeof(cats[CAT_VM_IPC].detail));
    append_kib(cats[CAT_VM_IPC].detail, sizeof(cats[CAT_VM_IPC].detail), m->shmem_kib);
    append(cats[CAT_VM_IPC].detail, sizeof(cats[CAT_VM_IPC].detail), " | Page tables/kstack: ");
    append_kib(cats[CAT_VM_IPC].detail, sizeof(cats[CAT_VM_IPC].detail), m->pagetables_kib);
    append(cats[CAT_VM_IPC].detail, sizeof(cats[CAT_VM_IPC].detail), " | Boot <1M: ");
    append_kib(cats[CAT_VM_IPC].detail, sizeof(cats[CAT_VM_IPC].detail), m->reserved_kib);
    if (other) {
        append(cats[CAT_VM_IPC].detail, sizeof(cats[CAT_VM_IPC].detail), " | Other: ");
        append_kib(cats[CAT_VM_IPC].detail, sizeof(cats[CAT_VM_IPC].detail), other);
    }
}

static void compute_bar_spans(const mem_cat_t cats[CAT_COUNT], uint32_t total,
                              int bar_x, int bar_w, int seg_x[CAT_COUNT], int seg_w[CAT_COUNT])
{
    int inner_x = bar_x + 2;
    int inner_w = bar_w - 4;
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

static void paint_area_graph(ciel_canvas_t *c, int x, int y, int w, int h, const uint8_t *data)
{
    if (!intersects(c, x, y, w, h) || w < 12 || h < 12)
        return;
    const ciel_gui_theme_t *t = c->theme;
    ciel_canvas_fill(c, x, y, w, h, t->surface);
    uint32_t grid = ciel_color_midpoint(t->border, t->panel);
    int step = h < 64 ? 12 : 20;
    for (int dx = w - 3; dx > 1; dx -= step)
        ciel_canvas_fill(c, x + dx, y + 2, 1, h - 4, grid);
    for (int dy = h - 3; dy > 1; dy -= step)
        ciel_canvas_fill(c, x + 2, y + dy, w - 4, 1, grid);

    uint32_t fill_col = ciel_color_midpoint(t->surface, t->accent);
    int base_y = y + h - 3;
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

    int hdr_h = 18;
    ciel_canvas_fill(c, x + 1, y + 1, w - 2, hdr_h, t->panel);
    ciel_canvas_fill(c, x + 1, y + hdr_h, w - 2, 1, t->border);
    ciel_canvas_text(c, x + 6, y + 2, w - 80, "Top Processes (Private)", t->foreground);
    if (saved_kib > 0) {
        char sv[32] = ".so -";
        append_kib(sv, sizeof(sv), saved_kib);
        right_text(c, x + 6, y + 2, w - 12, sv, 0x0d9488u);
    }

    int top_idx[5];
    int top_n = 0;
    for (int i = 0; i < tm.total_count; i++) {
        uint32_t pk = tm.all_rows[i].task.memory.private_kib;
        int pos = top_n;
        while (pos > 0 && pk > tm.all_rows[top_idx[pos - 1]].task.memory.private_kib) {
            if (pos < 5)
                top_idx[pos] = top_idx[pos - 1];
            pos--;
        }
        if (pos < 5) {
            top_idx[pos] = i;
            if (top_n < 5)
                top_n++;
        }
    }

    int body_y = y + hdr_h + 3;
    int body_h = h - hdr_h - 5;
    int row_h = body_h >= 96 ? 22 : body_h >= 54 ? 19 : 17;
    int max_rows = body_h / row_h;
    if (max_rows > top_n)
        max_rows = top_n;
    uint32_t max_kib = top_n > 0 ? tm.all_rows[top_idx[0]].task.memory.private_kib : 1;
    if (!max_kib)
        max_kib = 1;

    for (int i = 0; i < max_rows; i++) {
        const row_t *r = &tm.all_rows[top_idx[i]];
        int ry = body_y + i * row_h;
        uint32_t pk = r->task.memory.private_kib;
        uint32_t col = r->is_system ? 0x0284c7u : 0x2563ebu;
        int bar_max = w - 12;
        int bw = (int)((uint64_t)pk * (uint64_t)bar_max / max_kib);
        if (bw < 3 && pk > 0)
            bw = 3;
        int bar_y = ry + row_h - 3;
        ciel_canvas_fill(c, x + 6, bar_y, bar_max, 2, t->panel);
        if (bw > 0)
            ciel_canvas_fill(c, x + 6, bar_y, bw, 2, col);
        char sz[24];
        fmt_kib(sz, sizeof(sz), pk);
        ciel_canvas_text(c, x + 6, ry - 1, w - 72, r->name, t->foreground);
        right_text(c, x + 6, ry - 1, w - 12, sz, t->muted);
    }
}

void memory_paint(ciel_canvas_t *c, int w, int h)
{
    const ciel_gui_theme_t *t = c->theme;
    mem_layout_t L = compute_layout(w, h);
    int inner = w - 2 * L.pad;

    mem_cat_t cats[CAT_COUNT];
    uint32_t total = 0, used = 0, free_k = 0, peak = 0, saved = 0;
    build_categories(cats, &total, &used, &free_k, &peak, &saved);

    if (tm.mem_selected < 0 || tm.mem_selected >= CAT_COUNT)
        tm.mem_selected = 0;

    /* 1. Summary header line. */
    if (intersects(c, L.pad, L.y_hdr, inner, 18)) {
        char hdr[64] = "RAM: ";
        append_kib(hdr, sizeof(hdr), used);
        append(hdr, sizeof(hdr), " / ");
        append_kib(hdr, sizeof(hdr), total);
        append(hdr, sizeof(hdr), " (");
        append_u32(hdr, sizeof(hdr), total ? (used * 100u) / total : 0);
        append(hdr, sizeof(hdr), "%)");
        ciel_canvas_text(c, L.pad, L.y_hdr, inner / 2 + 40, hdr, t->foreground);

        char stats[64] = "Free ";
        append_kib(stats, sizeof(stats), free_k);
        append(stats, sizeof(stats), "  |  Peak ");
        append_kib(stats, sizeof(stats), peak);
        right_text(c, L.pad, L.y_hdr, inner, stats, t->muted);
    }

    /* 2. Multi-segment color memory map bar. */
    int seg_x[CAT_COUNT], seg_w[CAT_COUNT];
    compute_bar_spans(cats, total, L.pad, inner, seg_x, seg_w);
    if (intersects(c, L.pad, L.y_bar, inner, L.bar_h)) {
        ciel_canvas_fill(c, L.pad, L.y_bar, inner, L.bar_h, t->surface);
        for (int i = 0; i < CAT_COUNT; i++) {
            if (seg_w[i] <= 0)
                continue;
            uint32_t top_col = ciel_color_midpoint(cats[i].color, 0xffffffu);
            ciel_canvas_fill(c, seg_x[i], L.y_bar + 2, seg_w[i], L.bar_h - 4, cats[i].color);
            ciel_canvas_fill(c, seg_x[i], L.y_bar + 2, seg_w[i], 2, top_col);
            if (i == tm.mem_selected) {
                ciel_canvas_fill(c, seg_x[i], L.y_bar + 1, seg_w[i], 1, t->foreground);
                ciel_canvas_fill(c, seg_x[i], L.y_bar + L.bar_h - 2, seg_w[i], 1, t->foreground);
            }
        }
        /* Subtle free label inside remaining track if wide enough. */
        int used_end = L.pad + 2;
        for (int i = 0; i < CAT_COUNT; i++)
            if (seg_w[i] > 0)
                used_end = seg_x[i] + seg_w[i];
        int free_px = (L.pad + inner - 2) - used_end;
        if (free_px >= 64) {
            char flbl[32] = "Free ";
            append_kib(flbl, sizeof(flbl), free_k);
            right_text(c, used_end + 4, L.y_bar + (L.bar_h - 14) / 2, free_px - 8, flbl, t->muted);
        }
        ciel_canvas_frame(c, L.pad, L.y_bar, inner, L.bar_h, t->border);
    }

    /* 3. Selected category inspector strip. */
    if (intersects(c, L.pad, L.y_info, inner, L.info_h)) {
        const mem_cat_t *sel = &cats[tm.mem_selected];
        ciel_canvas_fill(c, L.pad, L.y_info, inner, L.info_h, t->surface);
        ciel_canvas_frame(c, L.pad, L.y_info, inner, L.info_h, t->border);
        ciel_canvas_fill(c, L.pad + 5, L.y_info + 4, 8, L.info_h - 8, sel->color);
        ciel_canvas_text(c, L.pad + 18, L.y_info + (L.info_h - 14) / 2,
                         inner - 24, sel->detail, t->foreground);
    }

    /* 4. 2x4 Category breakdown cards. */
    for (int i = 0; i < CAT_COUNT; i++) {
        int col = i & 1;
        int row = i >> 1;
        int cx = L.pad + col * (L.card_w + L.card_gap_x);
        int cy = L.y_grid + row * (L.card_h + L.card_gap_y);
        if (!intersects(c, cx, cy, L.card_w, L.card_h))
            continue;
        bool active = (i == tm.mem_selected);
        ciel_canvas_fill(c, cx, cy, L.card_w, L.card_h, t->surface);
        ciel_canvas_frame(c, cx, cy, L.card_w, L.card_h, active ? t->accent : t->border);
        if (active)
            ciel_canvas_fill(c, cx + 1, cy + 1, 3, L.card_h - 2, cats[i].color);

        int sw_x = cx + (active ? 8 : 6);
        int sw_y = cy + (L.roomy ? 6 : 5);
        ciel_canvas_fill(c, sw_x, sw_y, 9, 9, cats[i].color);
        ciel_canvas_frame(c, sw_x, sw_y, 9, 9, t->border);

        char val[32];
        fmt_kib(val, sizeof(val), cats[i].kib);
        unsigned pct = total ? (cats[i].kib * 100u + total / 2u) / total : 0;
        append(val, sizeof(val), " (");
        append_u32(val, sizeof(val), pct);
        append(val, sizeof(val), "%)");

        int val_w = (int)font_measure(c->font, val, sizeof(val));
        int tx = sw_x + 14;
        int title_w = L.card_w - (tx - cx) - val_w - 8;
        if (title_w < 20)
            title_w = 20;
        ciel_canvas_text(c, tx, cy + (L.roomy ? 3 : 2), title_w, cats[i].label, t->foreground);
        right_text(c, cx + 6, cy + (L.roomy ? 3 : 2), L.card_w - 12, val,
                   cats[i].kib ? t->foreground : t->muted);

        if (L.roomy)
            ciel_canvas_text(c, tx, cy + 18, L.card_w - (tx - cx) - 6, cats[i].sub, t->muted);

        /* Mini share-of-used bar along bottom of card. */
        int bw_max = L.card_w - 8;
        int fill_w = used ? (int)((uint64_t)cats[i].kib * (uint64_t)bw_max / used) : 0;
        if (fill_w < 2 && cats[i].kib > 0)
            fill_w = 2;
        if (fill_w > bw_max)
            fill_w = bw_max;
        int by = cy + L.card_h - 4;
        ciel_canvas_fill(c, cx + 4, by, bw_max, 2, t->panel);
        if (fill_w > 0)
            ciel_canvas_fill(c, cx + 4, by, fill_w, 2, cats[i].color);
    }

    /* 5. Bottom row: Live RAM History (left) + Top Processes (right). */
    if (L.bot_h >= 40) {
        int label_h = 16;
        if (intersects(c, L.pad, L.y_bot, L.left_w, label_h)) {
            ciel_canvas_text(c, L.pad, L.y_bot, L.left_w - 40, "Memory History", t->foreground);
            char pbuf[16];
            ciel_u32(pbuf, tm.samples ? tm.mem[tm.samples - 1] : 0);
            append(pbuf, sizeof(pbuf), "%");
            right_text(c, L.pad, L.y_bot, L.left_w, pbuf, t->accent);
        }
        paint_area_graph(c, L.pad, L.y_bot + label_h, L.left_w, L.bot_h - label_h, tm.mem);
        paint_top_consumers(c, L.right_x, L.y_bot, L.right_w, L.bot_h, saved);
    }
}

void memory_click(int x, int y, int w, int h)
{
    mem_layout_t L = compute_layout(w, h);
    int inner = w - 2 * L.pad;

    /* Click on stacked bar segment. */
    if (y >= L.y_bar && y < L.y_bar + L.bar_h && x >= L.pad && x < L.pad + inner) {
        mem_cat_t cats[CAT_COUNT];
        uint32_t total = 0, used = 0, free_k = 0, peak = 0, saved = 0;
        build_categories(cats, &total, &used, &free_k, &peak, &saved);
        int seg_x[CAT_COUNT], seg_w[CAT_COUNT];
        compute_bar_spans(cats, total, L.pad, inner, seg_x, seg_w);
        for (int i = 0; i < CAT_COUNT; i++) {
            if (seg_w[i] > 0 && x >= seg_x[i] && x < seg_x[i] + seg_w[i]) {
                tm.mem_selected = i;
                return;
            }
        }
    }

    /* Click on one of the 8 category cards. */
    for (int i = 0; i < CAT_COUNT; i++) {
        int col = i & 1;
        int row = i >> 1;
        int cx = L.pad + col * (L.card_w + L.card_gap_x);
        int cy = L.y_grid + row * (L.card_h + L.card_gap_y);
        if (x >= cx && x < cx + L.card_w && y >= cy && y < cy + L.card_h) {
            tm.mem_selected = i;
            return;
        }
    }
}
