#include <ciel/chooser.h>
#include <ciel/string.h>
#include <ciel/widgets.h>

static ciel_widget_view_t ui;
static ciel_system_info_t info;
static int category, page = -1, keyboard_layout;
static ciel_net_settings_t network;
static ciel_audio_settings_t audio;
static int wallpaper, active_field = -1;
static bool field_select_all;
static char fields[4][16], message[96];
enum { DEFAULTS = 4 };
static const struct { const char *role, *label; } roles[] = {
    { "text_editor", "Text" }, { "image_viewer", "Images" },
    { "media_player", "Audio" }, { "terminal", "Terminal" },
    { "file_manager", "Files" }
};
static char effective[sizeof(roles) / sizeof(roles[0])][CIEL_NAME_MAX];
static ciel_handler_t association;
static unsigned association_index;
static bool choosing, has_association, has_next;
static ciel_chooser_t chooser;

static void ip_text(uint32_t address, char out[16])
{
    out[0] = '\0';
    for (int i = 3; i >= 0; i--) {
        char digits[11];
        ciel_u32(digits, (address >> (i * 8)) & 255u);
        ciel_strlcpy(out + strlen(out), digits, 16 - strlen(out));
        if (i)
            ciel_strlcpy(out + strlen(out), ".", 16 - strlen(out));
    }
}

static bool parse_ip(const char *text, uint32_t *address)
{
    uint32_t result = 0;
    for (unsigned part = 0; part < 4; part++) {
        if (*text < '0' || *text > '9')
            return false;
        unsigned value = 0, digits = 0;
        while (*text >= '0' && *text <= '9') {
            if (++digits > 3)
                return false;
            value = value * 10 + (unsigned)(*text++ - '0');
        }
        if (value > 255 || (part != 3 && *text++ != '.'))
            return false;
        result = result << 8 | value;
    }
    if (*text)
        return false;
    *address = result;
    return true;
}

static void load_network_fields(void)
{
    ip_text(network.address, fields[0]);
    ip_text(network.netmask, fields[1]);
    ip_text(network.gateway, fields[2]);
    ip_text(network.dns, fields[3]);
    ui.dirty = true;
}

static void status(const char *text)
{
    ciel_strlcpy(message, text, sizeof(message));
    ui.dirty = true;
}

typedef struct {
    const char *name, *summary, *icon;
} panel_page_t;

static const panel_page_t network_pages[] = {
    { "Status", "Current address and adapter state", "network" },
    { "IP Configuration", "DHCP or a manual address", "settings" },
    { "Connectivity", "DNS resolution and ping", "search" },
};
static const panel_page_t display[] = {
    { "Resolution", "Screen mode and text scale", "display" },
    { "Appearance", "Desktop colours and wallpaper", "wallpaper" },
};
static const panel_page_t sound[] = {
    { "Output", "Audio device and playback settings", "volume" },
};
static const panel_page_t keyboard[] = {
    { "Layout", "Keyboard language and keymap", "keyboard" },
};
static const struct {
    const char *name, *summary, *icon;
    const panel_page_t *pages;
    unsigned count;
} categories[] = {
    { "Network", "Connections, IP and diagnostics", "network", network_pages, 3 },
    { "Display", "Resolution and desktop presentation", "display", display, 2 },
    { "Sound", "Audio output and volume", "volume", sound, 1 },
    { "Keyboard", "Layout and input behaviour", "keyboard", keyboard, 1 },
    { "Defaults", "Choose an app or reset your choice", "app", NULL, 0 },
};

static int sidebar_width(void)
{
    return ui.width >= 620 ? 210 : 140;
}

static int category_step(void) { return ui.height < 380 ? 24 : 32; }
static int page_step(void) { return ui.height < 380 ? 18 : 24; }

static int category_y(unsigned index)
{
    int y = ui.height < 380 ? 32 : 40;
    for (unsigned i = 0; i < index; i++)
        y += category_step() + (int)categories[i].count * page_step();
    return y;
}

static void value_row(ciel_canvas_t *canvas, int x, int y, int width,
                      const char *label, const char *value,
                      const ciel_gui_theme_t *theme)
{
    ciel_canvas_text(canvas, x, y, 100, label, theme->muted);
    ciel_canvas_text(canvas, x + 104, y, width - 104, value,
                      theme->foreground);
}

static int file_choice(unsigned index, ciel_handler_t *out)
{
    int result;
    for (unsigned i = 0; (result = ciel_preference(i, out)) == 1; i++)
        if (out->kind != CIEL_ROLE && !index--)
            return 1;
    return result;
}

static void load_defaults(void)
{
    ciel_handler_t item;
    for (unsigned i = 0; i < sizeof(roles) / sizeof(roles[0]); i++) {
        int result = ciel_handler(CIEL_ROLE, roles[i].role, CIEL_DEFAULT_HANDLER, &item);
        ciel_strlcpy(effective[i], result == 1 ? item.app.name :
                     result == CIEL_APP_AMBIGUOUS ? "Choose..." : "No app", sizeof(effective[i]));
    }
    int result = file_choice(association_index, &association);
    if (!result && association_index) {
        association_index = 0;
        result = file_choice(0, &association);
    }
    if (result < 0)
        status(ciel_launch_message(result));
    has_association = result == 1;
    has_next = has_association && file_choice(association_index + 1, &item) == 1;
    if (has_association) {
        result = ciel_handler(association.kind, association.key, CIEL_DEFAULT_HANDLER, &item);
        ciel_strlcpy(association.app.name, result == 1 ? item.app.name : "Unavailable",
                     sizeof(association.app.name));
    }
}

static void paint_defaults(ciel_canvas_t *canvas, int x, int w)
{
    const ciel_gui_theme_t *t = &ui.theme;
    for (unsigned i = 0; i < sizeof(roles) / sizeof(roles[0]); i++) {
        int y = 62 + i * 28;
        ciel_canvas_text(canvas, x, y + 5, 72, roles[i].label, t->foreground);
        ciel_canvas_button(canvas, x + 74, y, w - 142, 25, effective[i], false);
        ciel_canvas_button(canvas, x + w - 62, y, 62, 25, "Reset", false);
    }
    ciel_canvas_fill(canvas, x, 207, w, 1, t->border);
    if (!has_association) {
        ciel_canvas_text(canvas, x, 220, w, "No personal file associations", t->muted);
        ciel_canvas_text(canvas, x, 242, w, "Use Open with... in Files", t->muted);
        return;
    }
    ciel_canvas_text(canvas, x, 218, 88, association.kind == CIEL_MIME ? "MIME:" : "Extension:", t->muted);
    ciel_canvas_text(canvas, x + 90, 218, w - 160, association.key, t->foreground);
    if (association_index)
        ciel_canvas_button(canvas, x + w - 62, 214, 28, 23, "<", false);
    if (has_next)
        ciel_canvas_button(canvas, x + w - 28, 214, 28, 23, ">", false);
    ciel_canvas_button(canvas, x, 242, w - 68, 26, association.app.name, false);
    ciel_canvas_button(canvas, x + w - 62, 242, 62, 26, "Reset", false);
}

static void defaults_click(int x, int y, int w)
{
    if (x < 0 || x >= w)
        return;
    unsigned kind;
    const char *key;
    if (y >= 62 && y < 202 && x >= 74) {
        kind = CIEL_ROLE;
        key = roles[(y - 62) / 28].role;
    } else if (has_association && y >= 242 && y < 268) {
        kind = association.kind;
        key = association.key;
    } else {
        if (has_association && y >= 214 && y < 237) {
            if (x >= w - 62 && x < w - 34 && association_index)
                association_index--;
            else if (x >= w - 28 && has_next)
                association_index++;
        }
        return;
    }
    if (x >= w - 62) {
        int result = ciel_set_default(kind, key, NULL);
        status(result ? ciel_launch_message(result) : "Personal choice reset");
    } else if (x < w - 68) {
        int result = ciel_chooser_begin(&chooser, kind, key);
        choosing = !result;
        status(result ? ciel_launch_message(result) : "");
    }
}

static void paint(ciel_widget_view_t *view, ciel_canvas_t *canvas,
                  void *context)
{
    (void)context;
    const ciel_gui_theme_t *theme = &view->theme;
    int w = (int)view->width, h = (int)view->height;
    int sidebar = sidebar_width(), content = w - sidebar;
    ciel_canvas_fill(canvas, 0, 0, w, h, theme->background);
    ciel_canvas_fill(canvas, 0, 0, sidebar, h, 0xe1e0e7u);
    ciel_canvas_fill(canvas, sidebar, 0, 1, h, theme->border);
    ciel_canvas_text(canvas, 16, 10, sidebar - 28,
                      "Control Panel", theme->foreground);

    for (unsigned i = 0; i < sizeof(categories) / sizeof(categories[0]); i++) {
        int y = category_y(i);
        if (y + category_step() > h)
            break;
        if ((int)i == category)
            ciel_canvas_fill(canvas, 8, y, sidebar - 16, category_step(),
                              theme->selection);
        ciel_canvas_icon(canvas, categories[i].icon, 16, y + 5, 18);
        ciel_canvas_text(canvas, 42, y + 6, sidebar - 50,
                          categories[i].name,
                          (int)i == category ? 0xffffffu :
                                               theme->foreground);
        for (unsigned j = 0; j < categories[i].count; j++) {
            int sy = y + category_step() + (int)j * page_step();
            if (sy + page_step() - 2 > h)
                break;
            if ((int)i == category && (int)j == page)
                ciel_canvas_fill(canvas, 24, sy, sidebar - 32,
                                  page_step() - 2,
                                  theme->accent);
            ciel_canvas_icon(canvas, categories[i].pages[j].icon,
                              28, sy + 3, 16);
            ciel_canvas_text(canvas, 49, sy + 3, sidebar - 54,
                              categories[i].pages[j].name,
                              (int)i == category && (int)j == page ?
                              0xffffffu : theme->muted);
        }
    }

    const char *title = page < 0 ? categories[category].name :
                        categories[category].pages[page].name;
    const char *summary = page < 0 ? categories[category].summary :
                          categories[category].pages[page].summary;
    int x = sidebar + 22;
    ciel_canvas_text(canvas, x, 16, content - 44, title, theme->foreground);
    ciel_canvas_text(canvas, x, 36, content - 44, summary, theme->muted);
    ciel_canvas_fill(canvas, sidebar + 18, 54, content - 36, 1,
                      theme->border);
    if (category == DEFAULTS) {
        paint_defaults(canvas, x, content - 44);
    } else if (page < 0) {
        unsigned cards = categories[category].count;
        int cols = content >= 500 ? 2 : 1;
        int cw = cols == 2 ? (content - 62) / 2 : content - 48;
        int ch = content >= 500 ? 76 : 65;
        for (unsigned i = 0; i < cards; i++) {
            int cx = sidebar + 24 + (i % cols) * (cw + 14);
            int cy = 76 + (i / cols) * (ch + 12);
            if (cy + ch > h)
                break;
            ciel_canvas_fill(canvas, cx, cy, cw, ch, theme->panel_light);
            ciel_canvas_frame(canvas, cx, cy, cw, ch, theme->border);
            ciel_canvas_icon(canvas, categories[category].pages[i].icon,
                              cx + 14, cy + 16, 32);
            ciel_canvas_text(canvas, cx + 56, cy + 14, cw - 62,
                              categories[category].pages[i].name,
                              theme->foreground);
            ciel_canvas_text(canvas, cx + 56, cy + 34, cw - 62,
                              categories[category].pages[i].summary,
                              theme->muted);
        }
    } else if (category == 3) {
        ciel_canvas_icon(canvas, "keyboard", x, 78, 32);
        ciel_canvas_text(canvas, x + 44, 83, content - 72,
                          "Keyboard layout", theme->foreground);
        ciel_canvas_text(canvas, x, 130, content - 44,
                          keyboard_layout == CIEL_KBD_ES ?
                          "Spanish (ES)" : "English (US)", theme->foreground);
        ciel_canvas_button(canvas, x, 162, 116, 30, "English", false);
        ciel_canvas_button(canvas, x + 126, 162, 116, 30, "Spanish", false);
        ciel_canvas_text(canvas, x, 211, content - 44,
                          "Press 1 for US or 2 for ES", theme->muted);
    } else if (category == 0 && page == 0) {
        ciel_canvas_text(canvas, x, 84, content - 44,
                          network.available ? "Adapter available" :
                                              "Adapter unavailable",
                          network.available ? theme->foreground :
                                              theme->danger);
        char address[16];
        ip_text(network.address, address);
        value_row(canvas, x, 120, content - 44, "address",
                  network.configured ? address : "not configured", theme);
        ip_text(network.netmask, address);
        value_row(canvas, x, 144, content - 44, "netmask", address, theme);
        ip_text(network.gateway, address);
        value_row(canvas, x, 168, content - 44, "gateway", address, theme);
        ip_text(network.dns, address);
        value_row(canvas, x, 192, content - 44, "DNS", address, theme);
        value_row(canvas, x, 216, content - 44, "mode",
                  network.configured ? "configured" : "offline", theme);
    } else if (category == 0 && page == 1) {
        bool compact = h < 320;
        ciel_canvas_button(canvas, x, compact ? 58 : 72, 115,
                            compact ? 24 : 30, "DHCP", false);
        ciel_canvas_button(canvas, x + 125, compact ? 58 : 72, 115,
                            compact ? 24 : 30, "Manual", false);
        static const char *const labels[4] = {
            "IP address", "Netmask", "Gateway", "DNS",
        };
        static const char *const short_labels[4] = {
            "IP", "Mask", "Gateway", "DNS",
        };
        int gap = compact ? 24 : h < 380 ? 34 : 42;
        for (int i = 0; i < 4; i++) {
            int y = (compact ? 86 : 112) + i * gap;
            int input_x = x + (compact ? 68 : 102);
            ciel_canvas_text(canvas, x, y + 6, compact ? 60 : 96,
                              compact ? short_labels[i] : labels[i],
                              theme->muted);
            ciel_canvas_fill(canvas, input_x, y,
                              content - (compact ? 84 : 152),
                              compact ? 22 : 30,
                              0xf4f3f6u);
            ciel_canvas_frame(canvas, input_x, y,
                               content - (compact ? 84 : 152),
                               compact ? 22 : 30,
                               active_field == i ? theme->accent :
                                                   theme->border);
            ciel_canvas_text(canvas, input_x + 4,
                              y + (compact ? 3 : 6),
                              content - (compact ? 92 : 164),
                              fields[i], theme->foreground);
        }
        int buttons_y = (compact ? 86 : 112) + gap * 4 + 4;
        ciel_canvas_button(canvas, x, buttons_y, 108,
                            compact ? 24 : 28, "Apply", false);
        ciel_canvas_button(canvas, x + 118, buttons_y, 108,
                            compact ? 24 : 28,
                            "Auto DHCP", false);
    } else if (category == 0 && page == 2) {
        ciel_canvas_text(canvas, x, 90, content - 44,
                          "DNS example.com and ping gateway", theme->foreground);
        ciel_canvas_button(canvas, x, 124, 150, 32,
                            "Run diagnostics", false);
    } else if (category == 1 && page == 0) {
        char number[11];
        ciel_u32(number, info.screen_width);
        ciel_canvas_text(canvas, x, 90, content - 44,
                          "Screen resolution", theme->foreground);
        ciel_canvas_text(canvas, x, 118, content - 44, number,
                          theme->foreground);
        ciel_u32(number, info.screen_height);
        ciel_canvas_text(canvas, x + 52, 118, content - 96, "x",
                          theme->muted);
        ciel_canvas_text(canvas, x + 72, 118, content - 116, number,
                          theme->foreground);
        ciel_canvas_button(canvas, x, 170, 110, 32, "1024 x 768", false);
        ciel_canvas_button(canvas, x + 120, 170, 110, 32,
                            "800 x 600", false);
    } else if (category == 1 && page == 1) {
        ciel_canvas_text(canvas, x, 90, content - 44,
                          "Desktop wallpaper", theme->foreground);
        ciel_canvas_button(canvas, x, 130, 96, 32, "Default",
                            wallpaper == CIEL_WALLPAPER_DEFAULT);
        ciel_canvas_button(canvas, x + 106, 130, 86, 32, "Solid",
                            wallpaper == CIEL_WALLPAPER_SOLID);
        ciel_canvas_button(canvas, x + 202, 130, 96, 32, "Gradient",
                            wallpaper == CIEL_WALLPAPER_GRADIENT);
    } else if (category == 2 && page == 0) {
        char level[11];
        ciel_u32(level, audio.volume);
        ciel_canvas_text(canvas, x, 90, content - 44,
                          "Output volume", theme->foreground);
        ciel_canvas_text(canvas, x + 142, 90, 80, level,
                          theme->foreground);
        ciel_canvas_button(canvas, x, 146, 64, 32, "-", false);
        ciel_canvas_button(canvas, x + 74, 146, 64, 32, "+", false);
        ciel_canvas_button(canvas, x + 148, 146, 92, 32,
                            audio.muted ? "Unmute" : "Mute", false);
        ciel_canvas_fill(canvas, x, 198, content - 64, 14, theme->border);
        ciel_canvas_fill(canvas, x + 2, 200,
                          (content - 68) * (int)audio.volume / 100,
                          10, theme->accent_light);
        ciel_canvas_frame(canvas, x, 198, content - 64, 14, theme->border);
    } else {
        ciel_canvas_text(canvas, x, 92, content - 44,
                          "Select an action on the left.", theme->muted);
    }
    if (message[0])
        ciel_canvas_text(canvas, x,
                          category == 0 && page == 1 && h < 320 ?
                          h - 18 : h - 25, content - 44,
                          message, theme->muted);
    if (choosing)
        ciel_chooser_paint(&chooser, view, canvas);
}

static void show_settings(void)
{
    if (category == DEFAULTS && !choosing)
        load_defaults();
    ciel_sysinfo(&info);
    keyboard_layout = ciel_ioctl(0, CIEL_IOCTL_KBD_GET_LAYOUT, 0);
    ciel_ioctl(0, CIEL_IOCTL_NET_GET, (unsigned)(uintptr_t)&network);
    ciel_ioctl(0, CIEL_IOCTL_AUDIO_GET, (unsigned)(uintptr_t)&audio);
    wallpaper = ciel_ioctl(0, CIEL_IOCTL_WALLPAPER_GET, 0);
    ui.dirty = true;
    ciel_widget_flush(&ui);
}

static void apply_manual(void)
{
    ciel_net_settings_t settings = network;
    uint32_t *values[] = {
        &settings.address, &settings.netmask,
        &settings.gateway, &settings.dns,
    };
    for (unsigned i = 0; i < 4; i++)
        if (!parse_ip(fields[i], values[i])) {
            status("Invalid IPv4 address");
            return;
        }
    if (ciel_ioctl(0, CIEL_IOCTL_NET_MANUAL,
                    (unsigned)(uintptr_t)&settings) < 0)
        status("Network unavailable or invalid netmask");
    else {
        status("Manual network configuration applied");
        show_settings();
    }
}

static void request_dhcp(void)
{
    if (ciel_ioctl(0, CIEL_IOCTL_NET_DHCP, 0) < 0)
        status("DHCP request failed");
    else {
        status("DHCP lease acquired");
        show_settings();
        load_network_fields();
    }
}

static void diagnostics(void)
{
    ciel_dns_probe_t probe = { .host = "example.com" };
    bool dns = ciel_ioctl(0, CIEL_IOCTL_NET_DNS,
                           (unsigned)(uintptr_t)&probe) == 0;
    int ping = network.gateway ?
        ciel_ioctl(0, CIEL_IOCTL_NET_PING, network.gateway) : -1;
    status(dns && ping >= 0 ? "DNS OK, gateway ping OK" :
           dns ? "DNS OK, gateway ping failed" :
           ping >= 0 ? "DNS failed, gateway ping OK" :
                       "DNS and gateway ping failed");
}

static void change_audio(int step, bool toggle_mute)
{
    if (ciel_ioctl(0, CIEL_IOCTL_AUDIO_GET,
                    (unsigned)(uintptr_t)&audio) < 0)
        return;
    int level = (int)audio.volume + step;
    audio.volume = (unsigned)(level < 0 ? 0 : level > 100 ? 100 : level);
    if (toggle_mute)
        audio.muted = !audio.muted;
    if (ciel_ioctl(0, CIEL_IOCTL_AUDIO_SET,
                    (unsigned)(uintptr_t)&audio) < 0)
        status("Audio device unavailable");
    show_settings();
}

int main(void)
{
    bool roomy = ciel_widget_roomy();
    if (ciel_widget_open(&ui, "Control Panel",
                          roomy ? 720 : 480, roomy ? 470 : 350) < 0)
        return 1;
    ui.on_paint = paint;
    show_settings();
    load_network_fields();
    ui.dirty = true;
    ciel_widget_flush(&ui);
    ciel_gui_event_t event;
    while (ciel_gui_event(ui.handle, &event) == 1) {
        if (event.type == CIEL_GUI_HANDLERS_CHANGED && category == DEFAULTS) {
            if (choosing)
                status("Applications changed. Choose again.");
            choosing = false;
            show_settings();
            continue;
        }
        if (choosing && event.type != CIEL_GUI_CLOSE) {
            int action = ciel_chooser_event(&chooser, &ui, &event);
            if (action != CIEL_CHOOSING) {
                choosing = false;
                if (action == CIEL_REMEMBER) {
                    const char *id = chooser.items[chooser.selected].app.id;
                    int result = ciel_set_default(chooser.kind, chooser.key, id);
                    status(result ? ciel_launch_message(result) : "Default saved");
                } else if (action < 0)
                    status(ciel_launch_message(action));
                show_settings();
            } else
                ciel_widget_flush(&ui);
            continue;
        }
        if (event.type == CIEL_GUI_CLOSE ||
            (event.type == CIEL_GUI_KEY &&
             event.code == CIEL_KEY_ESCAPE && active_field < 0))
            break;
        if (event.type == CIEL_GUI_RESIZE)
            show_settings();
        if (event.type == CIEL_GUI_KEY && (event.mods & CIEL_MOD_CTRL) &&
            (event.ch == 'd' || event.ch == 'D')) {
            category = DEFAULTS;
            page = active_field = -1;
            message[0] = 0;
            show_settings();
            continue;
        }
        if (event.type == CIEL_GUI_MOUSE && event.code == 1) {
            int sidebar = sidebar_width();
            if (event.x < sidebar) {
                for (unsigned i = 0; i < sizeof(categories) / sizeof(categories[0]); i++) {
                    int y = category_y(i);
                    if (event.y >= y && event.y < y + category_step()) {
                        category = (int)i;
                        page = -1;
                        active_field = -1;
                        message[0] = '\0';
                        show_settings();
                        break;
                    }
                    if (event.y >= y + category_step() &&
                        event.y < y + category_step() +
                                  (int)categories[i].count * page_step()) {
                        category = (int)i;
                        page = (event.y - y - category_step()) / page_step();
                        active_field = -1;
                        message[0] = '\0';
                        show_settings();
                        if (category == 0 && page == 1)
                            load_network_fields();
                        ui.dirty = true;
                        break;
                    }
                }
            } else if (category == DEFAULTS) {
                defaults_click(event.x - sidebar - 22, event.y, ui.width - sidebar - 44);
                show_settings();
            } else if (page < 0 && event.y >= 76) {
                int content = ui.width - sidebar;
                int cols = content >= 500 ? 2 : 1;
                int cw = cols == 2 ? (content - 62) / 2 : content - 48;
                int ch = content >= 500 ? 76 : 65;
                int col = cols == 2 && event.x >= sidebar + 24 + cw + 14;
                int row = (event.y - 76) / (ch + 12);
                int item = row * cols + col;
                if (item >= 0 && item < (int)categories[category].count) {
                    page = item;
                    active_field = -1;
                    message[0] = '\0';
                    show_settings();
                    if (category == 0 && page == 1)
                        load_network_fields();
                    ui.dirty = true;
                }
            } else if (category == 0 && page == 1) {
                bool compact = ui.height < 320;
                int x = sidebar + 22, gap = compact ? 24 :
                                          ui.height < 380 ? 34 : 42;
                if (event.y >= (compact ? 58 : 72) &&
                    event.y < (compact ? 82 : 102)) {
                    if (event.x >= x && event.x < x + 115)
                        request_dhcp();
                    else if (event.x >= x + 125 && event.x < x + 240)
                        status("Enter IPv4 values, then Apply");
                }
                for (int i = 0; i < 4; i++)
                    if (event.x >= x + (compact ? 68 : 102) &&
                        event.x < (int)ui.width - 12 &&
                        event.y >= (compact ? 86 : 112) + i * gap &&
                        event.y < (compact ? 108 : 142) + i * gap) {
                        active_field = i;
                        field_select_all = true;
                    }
                int buttons_y = (compact ? 86 : 112) + gap * 4 + 4;
                if (event.y >= buttons_y &&
                    event.y < buttons_y + (compact ? 24 : 28)) {
                    if (event.x >= x && event.x < x + 108)
                        apply_manual();
                    else if (event.x >= x + 118 && event.x < x + 226)
                        request_dhcp();
                }
                show_settings();
            } else if (category == 0 && page == 2 &&
                       event.x >= sidebar + 22 &&
                       event.x < sidebar + 172 &&
                       event.y >= 124 && event.y < 156) {
                diagnostics();
                show_settings();
            } else if (category == 1 && page == 0 &&
                       event.y >= 170 && event.y < 202) {
                unsigned mode = event.x >= sidebar + 22 + 120 ?
                                (800u << 16 | 600u) :
                                (1024u << 16 | 768u);
                if (ciel_ioctl(0, CIEL_IOCTL_DISPLAY_MODE, mode) < 0)
                    status("Display mode unavailable");
                else
                    status("Display mode changed");
                show_settings();
            } else if (category == 1 && page == 1 &&
                       event.y >= 130 && event.y < 162) {
                unsigned mode = event.x >= sidebar + 22 + 202 ?
                    CIEL_WALLPAPER_GRADIENT :
                    event.x >= sidebar + 22 + 106 ?
                    CIEL_WALLPAPER_SOLID : CIEL_WALLPAPER_DEFAULT;
                if (ciel_ioctl(0, CIEL_IOCTL_WALLPAPER, mode) < 0)
                    status("Wallpaper unavailable");
                else
                    status("Wallpaper applied");
                show_settings();
            } else if (category == 2 && page == 0) {
                int x = sidebar + 22;
                if (event.y >= 146 && event.y < 178) {
                    if (event.x >= x && event.x < x + 64)
                        change_audio(-10, false);
                    else if (event.x >= x + 74 && event.x < x + 138)
                        change_audio(10, false);
                    else if (event.x >= x + 148 && event.x < x + 240)
                        change_audio(0, true);
                } else if (event.y >= 198 && event.y < 212 &&
                           event.x >= x && event.x < (int)ui.width - 42) {
                    if (ciel_ioctl(0, CIEL_IOCTL_AUDIO_GET,
                                    (unsigned)(uintptr_t)&audio) == 0) {
                        audio.volume = (event.x - x) * 100 /
                                       (ui.width - sidebar - 64);
                        ciel_ioctl(0, CIEL_IOCTL_AUDIO_SET,
                                    (unsigned)(uintptr_t)&audio);
                        show_settings();
                    }
                }
            } else if (category == 3 && page == 0 &&
                       event.y >= 162 && event.y < 192) {
                int key = event.x >= sidebar + 22 + 126 ?
                          CIEL_KBD_ES : CIEL_KBD_US;
                ciel_ioctl(0, CIEL_IOCTL_KBD_SET_LAYOUT, key);
                show_settings();
            }
        }
        if (event.type == CIEL_GUI_KEY && active_field >= 0) {
            if (event.code == CIEL_KEY_ESCAPE)
                active_field = -1;
            else if (event.code == CIEL_KEY_TAB) {
                active_field = (active_field + 1) % 4;
                field_select_all = true;
            } else if ((event.mods & CIEL_MOD_CTRL) &&
                       (event.ch == 'a' || event.ch == 'A')) {
                field_select_all = true;
            } else if (event.code == CIEL_KEY_ENTER)
                apply_manual();
            else if (event.code == CIEL_KEY_BACKSPACE) {
                size_t len = strlen(fields[active_field]);
                if (field_select_all)
                    fields[active_field][0] = '\0';
                else if (len)
                    fields[active_field][len - 1] = '\0';
                field_select_all = false;
            } else if ((event.ch >= '0' && event.ch <= '9') ||
                       event.ch == '.') {
                if (field_select_all)
                    fields[active_field][0] = '\0';
                field_select_all = false;
                size_t len = strlen(fields[active_field]);
                if (len + 1 < sizeof(fields[0])) {
                    fields[active_field][len] = event.ch;
                    fields[active_field][len + 1] = '\0';
                }
            }
            show_settings();
            continue;
        }
        if (event.type == CIEL_GUI_KEY && category == 2 && page == 0) {
            if (event.ch == '+')
                change_audio(10, false);
            else if (event.ch == '-')
                change_audio(-10, false);
            else if (event.ch == 'm' || event.ch == 'M')
                change_audio(0, true);
        }
        if (event.type == CIEL_GUI_KEY &&
            (event.ch == '1' || event.ch == '2')) {
            ciel_ioctl(0, CIEL_IOCTL_KBD_SET_LAYOUT,
                        event.ch == '1' ? CIEL_KBD_US : CIEL_KBD_ES);
            category = 3;
            page = 0;
            show_settings();
        }
    }
    ciel_widget_close(&ui);
    return 0;
}
