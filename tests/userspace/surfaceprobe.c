#include <ciel/api.h>
#include <ciel/file_dialog.h>
#include <ciel/string.h>
#include <ciel/text.h>
#include <ciel/widgets.h>

static ciel_widget_view_t ui;
static unsigned paints, prepares, action;
static unsigned model_calls, last_row;

static const char *item(unsigned index, void *context)
{
    (void)context;
    model_calls++;
    last_row = index;
    return "Virtual row";
}

static void prepare(ciel_widget_view_t *view, void *context)
{
    (void)view;
    (void)context;
    prepares++;
}

static void paint(ciel_widget_view_t *view, ciel_canvas_t *canvas, void *context)
{
    (void)view;
    (void)canvas;
    (void)context;
    paints++;
}

static void changed(ciel_widget_view_t *view, unsigned id, void *context)
{
    (void)view;
    (void)context;
    action = id;
}

static int input(void)
{
    char text[12] = "abcdef";
    ciel_input_edit_t edit;
    ciel_input_begin(&edit, text, false);
    ciel_box_t box = {0, 0, 112, 24};
    ciel_gui_event_t events[] = {
        {.type = CIEL_GUI_MOUSE, .code = CIEL_GUI_MOUSE_LEFT, .x = 14, .y = 12},
        {.type = CIEL_GUI_MOUSE, .mods = CIEL_GUI_MOUSE_LEFT, .x = 38, .y = 12},
        {.type = CIEL_GUI_MOUSE, .mods = CIEL_GUI_MOUSE_LEFT << 8, .x = 38, .y = 12},
        {.type = CIEL_GUI_KEY, .mods = CIEL_MOD_CTRL, .ch = 'x'},
        {.type = CIEL_GUI_KEY, .code = CIEL_KEY_END},
        {.type = CIEL_GUI_KEY, .mods = CIEL_MOD_CTRL, .ch = 'v'},
        {.type = CIEL_GUI_KEY, .mods = CIEL_MOD_SHIFT, .code = CIEL_KEY_LEFT},
        {.type = CIEL_GUI_KEY, .ch = '!'}
    };
    for (unsigned i = 0; i < sizeof(events) / sizeof(events[0]); i++)
        if (!ciel_input_event(&edit, box, text, sizeof(text), &events[i]))
            return 0;
    return !strcmp(text, "aefbc!");
}

static int file_dialog(void)
{
    static ciel_file_dialog_t d;
    ui.width = 380;
    ui.height = 260;
    ciel_gui_event_t enter = {.type = CIEL_GUI_KEY, .code = CIEL_KEY_ENTER};
    ciel_gui_event_t space = {.type = CIEL_GUI_KEY, .ch = ' '};
    ciel_gui_event_t down = {.type = CIEL_GUI_KEY, .code = CIEL_KEY_DOWN};
    char a[CIEL_PATH_MAX], b[CIEL_PATH_MAX];
    if (ciel_file_begin(&d, CIEL_FILE_OPEN, "/apps/image_viewer.app/assets", "bmp", NULL) ||
        ciel_file_event(&d, &ui, &enter) != CIEL_DIALOG_ACCEPT || d.picked != 1 ||
        ciel_file_result(&d, 0, a, sizeof(a)) || strcmp(a, "/apps/image_viewer.app/assets/demo.bmp"))
        return 0;
    ciel_gui_event_t folder = {.type = CIEL_GUI_KEY, .code = CIEL_KEY_ENTER, .mods = CIEL_MOD_CTRL};
    if (ciel_file_begin(&d, CIEL_FILE_FOLDER, "/tests", NULL, NULL) ||
        ciel_file_event(&d, &ui, &folder) != CIEL_DIALOG_ACCEPT ||
        ciel_file_result(&d, 0, a, sizeof(a)) || strcmp(a, "/tests"))
        return 0;
    if (ciel_file_begin(&d, CIEL_FILE_MULTI, "/tests", "MP3,flac", NULL))
        return 0;
    for (unsigned i = 0; i < d.count; i++) {
        if (d.entries[i].type == CIEL_DIRENT_FILE)
            ciel_file_event(&d, &ui, &space);
        if (i + 1 < d.count)
            ciel_file_event(&d, &ui, &down);
    }
    if (ciel_file_event(&d, &ui, &enter) != CIEL_DIALOG_ACCEPT || d.picked != 2 ||
        ciel_file_result(&d, 0, a, sizeof(a)) || ciel_file_result(&d, 1, b, sizeof(b)) ||
        !strcmp(a, b) || ciel_file_result(&d, 2, b, sizeof(b)) == 0)
        return 0;
    if (ciel_file_begin(&d, CIEL_FILE_SAVE, "/tmp", "txt", "a/b.txt") ||
        ciel_file_event(&d, &ui, &enter) != CIEL_DIALOG_WAIT)
        return 0;
    if (ciel_file_begin(&d, CIEL_FILE_SAVE, "/", NULL, "tests") ||
        ciel_file_event(&d, &ui, &enter) != CIEL_DIALOG_WAIT)
        return 0;
    if (ciel_file_beside(&d, CIEL_FILE_SAVE, "/tmp/input.txt", CIEL_PATH_DOCUMENTS, "txt") ||
        ciel_clipboard_set("doc.txt", 7, CIEL_CLIPBOARD_TEXT))
        return 0;
    /* The field menu must consume Enter without accepting the save dialog. */
    ciel_gui_event_t right = {.type = CIEL_GUI_MOUSE, .code = CIEL_GUI_MOUSE_RIGHT,
                              .x = 114, .y = 162};
    ciel_gui_event_t up = {.type = CIEL_GUI_KEY, .code = CIEL_KEY_UP};
    ciel_file_event(&d, &ui, &right);
    ciel_file_event(&d, &ui, &up);
    ciel_file_event(&d, &ui, &up);
    return ciel_file_event(&d, &ui, &enter) == CIEL_DIALOG_WAIT &&
           ciel_file_event(&d, &ui, &enter) == CIEL_DIALOG_ACCEPT &&
           !ciel_file_result(&d, 0, a, sizeof(a)) && !strcmp(a, "/tmp/doc.txt");
}

static int outlines(void)
{
    /* Single rectangular outline, short loca offsets and a format-12 cmap. */
    static const uint8_t ttf[246] = {
        [1] = 1, [5] = 6,
        [12] = 'h','e','a','d', [23] = 108, [27] = 54,
        [28] = 'h','h','e','a', [39] = 162, [43] = 8,
        [44] = 'm','a','x','p', [55] = 170, [59] = 6,
        [60] = 'c','m','a','p', [71] = 176, [75] = 40,
        [76] = 'l','o','c','a', [87] = 216, [91] = 6,
        [92] = 'g','l','y','f', [103] = 222, [107] = 24,
        [167] = 16, [175] = 2,
        [179] = 1, [181] = 3, [183] = 10, [187] = 12,
        [189] = 12, [195] = 28, [203] = 1, [207] = 'A', [211] = 'A', [215] = 1,
        [221] = 12, [223] = 1, [229] = 7, [231] = 16, [233] = 3,
        [236] = 49, 51, 53, 35, 7, 7, 16
    };
    const char *path = "/tmp/outline.ttf";
    truetype_t face;
    glyph_cache_t cache[1];
    font_t font;
    if (ciel_replace_file(path, -1, ttf, sizeof(ttf)))
        return 0;
    int fd = ciel_open(path);
    if (fd < 0 || font_truetype(&font, &face, fd, cache, 1))
        return 0;
    const uint8_t *rows = font_glyph(&font, 'A');
    if (rows != cache->rows || rows[0] != 0xfe || rows[15] != 0xfe ||
        ciel_seek(fd, 0) || font_glyph(&font, 'A') != rows)
        return 0;
    uint8_t first[2];
    return ciel_read(fd, first, 2) == 2 && first[0] == 0 && first[1] == 1 &&
           font_glyph(&font, 'B') == font_glyph(NULL, 'B') &&
           font_glyph(&font, 'A') == rows &&
           !ciel_replace_file(path, fd, ttf, sizeof(ttf)-1) &&
           font_truetype(&font, &face, fd, cache, 1) == CIEL_ERR_INVALID &&
           !ciel_close(fd) && !ciel_unlink(path);
}

static int fonts(void)
{
    ciel_utf8_stream_t s = {0};
    uint32_t out[2];
    if (ciel_utf8_feed(&s, 0xc3, out) || ciel_utf8_feed(&s, 0xb1, out) != 1 || out[0] != 0xf1 ||
        ciel_utf8_feed(&s, 0xe2, out) || ciel_utf8_feed(&s, '\n', out) != 2 ||
        out[0] != 0xfffd || out[1] != '\n')
        return 0;
    static const uint8_t psf[] = {
        0x72, 0xb5, 0x4a, 0x86, [8] = 32, [12] = 1, [16] = 2, [20] = 16, [24] = 16, [28] = 8,
        [32] = 0x80, [48] = 0x40, [64] = 'A', 0xff, 0xce, 0xa9, 0xfe, 'a', 'b', 0xff
    };
    font_t font;
    glyph_map_t map[4];
    if (font_psf2(&font, psf, sizeof(psf)-1, map, 4) != CIEL_ERR_INVALID ||
        font_psf2(&font, psf, sizeof(psf), map, 1) != CIEL_ERR_NO_MEMORY ||
        font_psf2(&font, psf, sizeof(psf), map, 4) ||
        font_glyph(&font, 'a') != font_glyph(NULL, 'a') ||
        font_glyph(&font, 0x2603) != font_glyph(NULL, '?'))
        return 0;
    uint32_t tile[16] = {0};
    ciel_canvas_t c = {.tile = tile, .width = 16, .height = 1, .surface_width = 16, .font = &font};
    ciel_canvas_text(&c, 0, 0, 16, "A\xce\xa9", 1);
    return tile[0] == 1 && tile[8] == 0 && tile[9] == 1;
}

static int views(void)
{
    ciel_split_t split = {0};
    ciel_split_layout_t l = {{10, 20, 500, 160}, 140, 100, 220, false};
    ciel_gui_event_t e = {.type = CIEL_GUI_MOUSE, .code = CIEL_GUI_MOUSE_LEFT, .x = 148, .y = 32};
    if (!ciel_split_event(&split, l, &e))
        return 0;
    e.code = 0;
    e.mods = CIEL_GUI_MOUSE_LEFT << 8;
    e.x = 600;
    if (!ciel_split_event(&split, l, &e) || split.dragging || ciel_split_extent(&split, l) != 280)
        return 0;
    l.bounds.width = 300;
    if (ciel_split_extent(&split, l))
        return 0;
    l.bounds.width = 500;
    int edges[] = {10, 50, 50, 110};
    ciel_grid_t grid = {{20, 16, 998, 5, 1000}, edges, 3, 999};
    ciel_cell_t cell;
    return ciel_split_extent(&split, l) == 280 &&
           ciel_grid_hit(grid, 50, 36, &cell) && cell.column == 2 && cell.row == 999 &&
           cell.selected && cell.width == 60 && !ciel_grid_hit(grid, 110, 36, &cell) &&
           !ciel_grid_hit(grid, 10, 52, &cell);
}

static int controls(void)
{
    if (!fonts() || !outlines() || !views() || !input() || !file_dialog())
        return 0;
    ciel_box_t thumb = ciel_slider_thumb(10, 30, 210, 2000000000u, 4000000000u, 10);
    if (thumb.x != 110 || thumb.y != 23 || thumb.width != 10 ||
        ciel_slider_thumb(10, 30, 210, 101, 100, 10).x != 210 ||
        ciel_slider_thumb(10, 30, 210, 0, 0, 10).width)
        return 0;
    ciel_combo_t combo;
    ciel_combo_layout_t layout = {{10, 140, 130, 25}, 50, 4};
    ciel_combo_open(&combo, layout, 16);
    ciel_gui_event_t end = {.type = CIEL_GUI_KEY, .code = CIEL_KEY_END};
    ciel_gui_event_t enter = {.type = CIEL_GUI_KEY, .code = CIEL_KEY_ENTER};
    if (ciel_combo_event(&combo, layout, &end) || combo.first != 46 ||
        !ciel_combo_event(&combo, layout, &enter) || combo.expanded || combo.highlight != 49)
        return 0;
    ciel_dialog_t confirm = {{0, 0, 300, 120}, "Confirm", "Accept", "Cancel"};
    if (ciel_dialog_event(confirm, &enter) != CIEL_DIALOG_CANCEL)
        return 0;
    ciel_draw_command_t command;
    ciel_display_list_t list = {&command, 0, 1};
    const ciel_tool_t tools[] = {{"Save", "save"}, {"New", "new"}};
    return ciel_toolbar_layout(&list, tools, 2, 250, false) < 0 && list.count == 1 &&
           ciel_toolbar_at(&list, 10, 8) == 0 && ciel_toolbar_at(&list, 150, 8) == -1;
}

static int widgets(void)
{
    if (ciel_widget_open(&ui, "Widget test", 260, 216) < 0)
        return 0;
    ui.on_prepare = prepare;
    ui.on_paint = paint;
    ui.on_action = changed;
    int check = ciel_widget_add(&ui, 0, CIEL_WIDGET_CHECKBOX, 10, "Checkbox", 80, 24, 0);
    int progress = ciel_widget_add(&ui, 0, CIEL_WIDGET_PROGRESS, 11, NULL, 80, 20, 0);
    int slider = ciel_widget_add(&ui, 0, CIEL_WIDGET_SLIDER, 12, NULL, 80, 24, 0);
    if (check < 0 || progress < 0 || slider < 0 || ciel_widget_flush(&ui) ||
        prepares != 1 || paints != 12)
        return 0;
    paints = 0;
    ciel_frame_stats_t before, after;
    if (ciel_ioctl(0, CIEL_IOCTL_FRAME_STATS, (uintptr_t)&before))
        return 0;
    ciel_widget_invalidate(&ui, -5, -5, 6, 6);
    ciel_widget_invalidate(&ui, 12, 12, 4, 4);
    ciel_widget_invalidate(&ui, 255, 191, 99, 99);
    ciel_widget_invalidate(&ui, 301, 200, 10, 10);
    if (ciel_widget_flush(&ui) || ciel_widget_flush(&ui) || prepares != 2 || paints != 2)
        return 0;
    if (ciel_ioctl(0, CIEL_IOCTL_FRAME_STATS, (uintptr_t)&after) ||
        after.commits - before.commits != 1 || after.changed != before.changed ||
        after.uploaded - before.uploaded != 2 || after.upload_bytes - before.upload_bytes != 32768)
        return 0;
    ciel_gui_event_t tab = {.type = CIEL_GUI_KEY, .code = CIEL_KEY_TAB};
    ciel_gui_event_t space = {.type = CIEL_GUI_KEY, .ch = ' '};
    ciel_gui_event_t end = {.type = CIEL_GUI_KEY, .code = CIEL_KEY_END};
    if (!ciel_widget_event(&ui, &tab) || !ciel_widget_event(&ui, &space) ||
        !ui.nodes[check].value || action != 10 || !ciel_widget_event(&ui, &tab) ||
        ui.focused != slider || !ciel_widget_event(&ui, &end) ||
        ui.nodes[slider].value != 100 || action != 12)
        return 0;
    tab.mods = CIEL_MOD_SHIFT;
    ciel_widget_value(&ui, progress, 101, 100);
    int ok = ciel_widget_event(&ui, &tab) && ui.focused == check &&
             ui.nodes[progress].value == 100 && !ciel_widget_flush(&ui);
    if (ciel_gui_timer(ui.handle, 80) || ciel_widget_request_frame(&ui) ||
        ciel_widget_request_frame(&ui))
        return 0;
    unsigned frames = 0;
    ciel_gui_event_t event;
    while (ciel_gui_event(ui.handle, &event) == 1 && event.type != CIEL_GUI_TIMER)
        frames += event.type == CIEL_GUI_FRAME;
    ok &= frames == 1;
    int list = ciel_widget_list(&ui, 0, 13, 70, 1);
    ciel_widget_list_model(&ui, list, item, 1000000, 0);
    ui.focused = list;
    if (list < 0 || !ciel_widget_event(&ui, &end) || ciel_widget_flush(&ui) ||
        last_row != 999999 || model_calls > 40)
        return 0;
    const ciel_tree_item_t items[] = {{.label = "Root"}, {.label = "Child", .indent = 1,
                                                           .divider = true}};
    ciel_tree_t tree = {items, 2, 0, 0, 0, 120, 64, 20, false};
    ok &= ciel_tree_at(tree, 10, 24) == -1 && ciel_tree_at(tree, 10, 38) == 1;
    if (ciel_gui_resize(ui.handle, 4096, 4096) || ciel_widget_flush(&ui))
        return 0;
    ciel_gui_size_t size;
    if (ciel_gui_surface_size(ui.handle, &size) ||
        ui.width != size.width || ui.height != size.height)
        return 0;
    paints = 0;
    ciel_widget_invalidate(&ui, 0, 0, 1, 1);
    ciel_widget_invalidate(&ui, ui.width - 1, ui.height - 1, 1, 1);
    ok &= !ciel_widget_flush(&ui) && paints == 2;
    int previous_y = ui.nodes[list].y;
    ciel_widget_minimum(&ui, check, 80, 31);
    ok &= !ui.dirty && ui.nodes[list].y == previous_y + 7 && !ciel_widget_flush(&ui);
    unsigned scroll = ui.nodes[list].scroll;
    paints = 0;
    ciel_gui_event_t up = {.type = CIEL_GUI_KEY, .code = CIEL_KEY_UP};
    ok &= ciel_widget_event(&ui, &up) && !ciel_widget_flush(&ui) &&
          ui.nodes[list].selected == 999998 && ui.nodes[list].scroll == scroll &&
          paints && paints <= 2 * ((ui.width + 63) / 64);
    ciel_widget_close(&ui);
    return ok;
}

static int old_palette_is_bounded(void)
{
    struct {
        uint32_t colors[CIEL_GUI_THEME_V1_SIZE / sizeof(uint32_t)];
        uint32_t guard;
    } old = { .guard = 0x13579bdfu };
    int result;
    __asm__ volatile ("int $0x80"
                      : "=a"(result)
                      : "a"(CIEL_SYS_GUI_THEME), "b"((uint32_t)&old),
                        "c"(0u), "d"(0u)
                      : "memory");
    return result == 0 && old.colors[0] == 1 &&
           old.guard == 0x13579bdfu;
}

static int live_theme(void)
{
    if (ciel_widget_open(&ui, "Palette listener", 240, 144) < 0 ||
        ciel_widget_flush(&ui) || ciel_ioctl(0, CIEL_IOCTL_THEME_SET, CIEL_THEME_PINE) >= 0 ||
        ciel_gui_timer(ui.handle, 1000))
        return 31;
    ciel_gui_theme_t original = ui.theme;
    ciel_theme_preview_t preview = {.preset = CIEL_THEME_COUNT};
    if (ciel_ioctl(0, CIEL_IOCTL_THEME_PREVIEW, (uintptr_t)&preview) >= 0)
        return 38;
    preview.preset = CIEL_THEME_PINE;
    if (ciel_ioctl(0, CIEL_IOCTL_THEME_PREVIEW, (uintptr_t)&preview) ||
        preview.colors.accent == original.accent || ciel_ioctl(0, CIEL_IOCTL_THEME_GET, 0) != CIEL_THEME_SKY)
        return 39;
    if (ciel_app_launch("org.ciel.control_panel", "appearance") <= 0)
        return 32;
    ciel_gui_event_t e;
    unsigned seconds = 0;
    while (seconds < 10 && ciel_widget_read(&ui, &e) == 1) {
        if (e.type == CIEL_GUI_TIMER)
            seconds++;
        if (e.type != CIEL_GUI_THEME_CHANGED)
            continue;
        if (ciel_ioctl(0, CIEL_IOCTL_THEME_GET, 0) != CIEL_THEME_PINE ||
            memcmp(&ui.theme, &preview.colors, sizeof(ui.theme)) || ui.theme.terminal_bg == original.terminal_bg ||
            ui.theme.terminal_text == original.terminal_text || !ui.dirty || ciel_widget_flush(&ui))
            return 33;
        ciel_widget_theme(&ui, &original);
        if (!ui.custom_theme || ui.theme.accent != original.accent)
            return 36;
        ciel_widget_theme(&ui, NULL);
        if (ui.custom_theme || ui.theme.accent == original.accent)
            return 37;
        ciel_widget_close(&ui);
        return 34;
    }
    return 35;
}

static int multiple_windows(void)
{
    int a = ciel_gui_open("First", 240, 180);
    int b = ciel_gui_open("Second", 300, 220);
    ciel_gui_size_t small, large;
    if (a <= 0 || b <= 0 || a == b || ciel_gui_surface_size(a, &small) ||
        ciel_gui_surface_size(b, &large) || small.width >= large.width ||
        ciel_gui_present(a, "A", 1, 1) || ciel_gui_present(b, "B", 1, 1) ||
        ciel_gui_timer(a, 20) || ciel_gui_timer(b, 100))
        return 0;
    /* A's earlier timer must not complete a blocking read of B's queue. */
    ciel_gui_event_t event;
    do {
        if (ciel_gui_event(b, &event) != 1)
            return 0;
    } while (event.type != CIEL_GUI_TIMER);
    ciel_wait_item_t queued = {CIEL_WAIT_WINDOW, a, CIEL_EVENT, 0};
    return ciel_wait_many(&queued, 1, 0) == 1 && queued.ready == CIEL_EVENT &&
           !ciel_gui_close(a) && ciel_gui_surface_size(a, &small) < 0 &&
           !ciel_gui_surface_size(b, &small) && small.width == large.width &&
           !ciel_gui_close(b);
}

static int window_budget(void)
{
    static uint32_t tile[64 * 64];
    for (unsigned i = 0; i < 64 * 64; i++)
        tile[i] = i;
    int w = ciel_gui_open("Budget", 240, 180);
    ciel_budget_t initial, pending, after;
    if (w < 0 || ciel_gui_surface_config(w, 128, 64) ||
        ciel_memory_budget(0, 0, &initial))
        return 0;
    unsigned limit = ((initial.graphics_kib + 3) & ~3u) + 20;
    if (ciel_memory_budget(0, limit, NULL) || ciel_gui_surface_update(w, CIEL_FRAME_BEGIN) ||
        ciel_gui_surface_tile(w, 0, 0, 64, 64, tile) || ciel_memory_budget(0, 0, &pending) ||
        pending.graphics_kib < initial.graphics_kib + 16 ||
        ciel_gui_surface_tile(w, 64, 0, 64, 64, tile) >= 0 ||
        ciel_gui_blit(w, tile, 64, 64) >= 0 || ciel_gui_surface_update(w, CIEL_FRAME_CANCEL) ||
        ciel_memory_budget(0, 0, &after) || after.graphics_kib != initial.graphics_kib ||
        ciel_gui_surface_tile(w, 64, 0, 64, 64, tile) || ciel_gui_close(w))
        return 0;
    return !ciel_memory_budget(0, 0, &after) && !after.graphics_kib;
}

int main(int argc, char **argv)
{
    if (argc == 2 && !strcmp(argv[1], "theme"))
        return live_theme();
    int handle = ciel_gui_open("Surface test", 240, 180);
    if (handle < 0)
        return 1;
    ciel_gui_size_t size;
    ciel_gui_theme_t theme;
    ciel_task_info_t task;
    ciel_pci_info_t pci;
    int found_audio = 0, result;
    unsigned i = 0;
    while ((result = ciel_pci_info(i++, &pci)) == 1) {
        if (pci.class_code == 4 && !strcmp(pci.driver, "ac97-audio"))
            found_audio = 1;
    }
    ciel_memory_info_t before, after;
    uint32_t pixel = 0x00335577;
    int ok = ciel_gui_surface_size(handle, &size) == 0 &&
             result == 0 && found_audio &&
             ciel_gui_resize(handle + 1, 320, 200) < 0 &&
             ciel_gui_resize(handle, 0xffffffffu, 200) < 0 &&
             ciel_gui_resize(handle, 320, 200) == 0 &&
             ciel_gui_surface_size(handle, &size) == 0 && size.width > 240 &&
             ciel_pci_info(0, NULL) < 0 &&
             ciel_gui_hover(handle + 1, 24) < 0 &&
             ciel_gui_hover(handle, CIEL_GUI_SURFACE_MAX_HEIGHT + 1) < 0 &&
             ciel_gui_hover(handle, 24) == 0 && ciel_gui_hover(handle, 0) == 0 &&
             size.width > 32 && size.height > 32 &&
             ciel_gui_theme(&theme) == 0 && theme.revision == 2 &&
             old_palette_is_bounded() &&
             ciel_gui_surface_size(handle,
                    (ciel_gui_size_t *)0x00100000u) == -1 &&
             ciel_gui_surface_config(handle, 0, 32) == -1 &&
             ciel_gui_surface_config(handle, size.width + 1, 32) == -1 &&
             ciel_process_memory(ciel_getpid(), &before) == 0 &&
             ciel_gui_surface_config(handle, 32, 32) == 0 &&
             ciel_process_memory(ciel_getpid(), &after) == 0 &&
             after.graphics_kib <= before.graphics_kib + 1 && !after.cache_kib &&
             ciel_task_info(0, &task) < 0 && ciel_task_info(ciel_getpid(), NULL) < 0 &&
             ciel_task_info(ciel_getpid(), &task) == 0 &&
             task.memory.graphics_kib == after.graphics_kib && task.threads == 1 &&
             !strcmp(task.username, ciel_get_user()) &&
             ciel_gui_blit(handle, (const uint32_t *)0x00100000u, 2, 2) == -1 &&
             ciel_gui_blit(handle, &pixel, CIEL_GUI_IMAGE_WIDTH + 1, 1) == -1 &&
             ciel_gui_surface_update(handle + 1, 0) == -1 &&
             ciel_gui_surface_update(handle, 3) == -1 &&
             ciel_gui_surface_update(handle, CIEL_FRAME_CANCEL) == -1 &&
             ciel_gui_surface_update(handle, 1) == -1 &&
             ciel_gui_surface_update(handle, 0) == 0 &&
             ciel_gui_surface_update(handle, 0) == -1 &&
             ciel_gui_surface_tile(handle, 1, 3, 1, 1, &pixel) == 0 &&
             ciel_gui_surface_update(handle, CIEL_FRAME_CANCEL) == 0 &&
             ciel_gui_surface_update(handle, 0) == 0 &&
             ciel_gui_resize(handle, 400, 300) < 0 &&
             ciel_gui_surface_tile(handle, 0, 0, 1, 1,
                                   (const uint32_t *)0x00100000u) == -1 &&
             ciel_gui_surface_tile(handle, 32, 0, 1, 1, &pixel) == -1 &&
             ciel_gui_surface_tile(handle, 0xffffffffu, 0, 1, 1,
                                   &pixel) == -1 &&
             ciel_gui_surface_tile(handle, 0, 0, 65, 1, &pixel) == -1 &&
             ciel_gui_surface_tile(handle + 1, 0, 0, 1, 1, &pixel) == -1 &&
             ciel_gui_surface_tile(handle, 0, 0, 1, 1, &pixel) == 0 &&
             ciel_gui_surface_update(handle, 1) == 0 &&
             ciel_gui_surface_update(handle, 1) == -1 &&
             ciel_gui_close(handle) == 0 &&
             ciel_process_memory(ciel_getpid(), &after) == 0 &&
             !after.graphics_kib && !after.cache_kib &&
             ciel_gui_surface_update(handle, 0) == -1 &&
             ciel_gui_surface_tile(handle, 0, 0, 1, 1, &pixel) == -1 &&
             controls() && widgets() && multiple_windows() && window_budget();
    if (!ok)
        ciel_gui_close(handle);
    const char *message = ok ? "ring3: surface bounds and theme isolated\n" :
                               "ring3: surface isolation FAILED\n";
    ciel_write(1, message, strlen(message));
    return ok ? 0 : 1;
}
