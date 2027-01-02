#include <ciel/chooser.h>
#include <ciel/string.h>
#include <ciel/widgets.h>
#include "background.h"
#include "display.h"
#include "panel.h"
#include "power.h"

static ciel_widget_view_t ui;
static enum section current;
static const char *heading, *symbol;
static int value, saved;
static int ux_flags, saved_ux;
static const struct { const char *label; unsigned bit; } indicators[] = {
    {"Network", CIEL_HIDE_NETWORK}, {"Volume", CIEL_HIDE_VOLUME},
    {"Keyboard layout", CIEL_HIDE_LAYOUT}, {"Memory", CIEL_HIDE_MEMORY},
    {"Removable drives", CIEL_HIDE_DRIVES}, {"Clock", CIEL_HIDE_CLOCK},
    {"Application icons", CIEL_HIDE_TRAY_APPS}, {"Battery", CIEL_HIDE_BATTERY}
};
static const struct {
    const char *title, *labels[2], *detail;
    unsigned bits[2];
} shell_pages[] = {
    {"Desktop icons", {"Hide desktop icons", "Open with a single click"},
     "Hiding icons keeps the files in ~/desktop.", {CIEL_HIDE_ICONS, CIEL_SINGLE_CLICK}},
    {"Taskbar and clock", {"Hide Quick Launch", "Show seconds in the clock"},
     "Hiding launchers leaves more space for windows.", {CIEL_HIDE_QUICK, CIEL_CLOCK_SECONDS}},
    {"Notifications", {"Keep notices visible for 6.5 seconds", "Turn off desktop hover tips"},
     "The standard notice duration is 2.6 seconds.", {CIEL_LONG_NOTICES, CIEL_NO_TOOLTIPS}},
    {"Recent documents", {"Stop recording recently opened files", "Hide recent files in Start"},
     "Existing history is kept. Clear it from Start.", {CIEL_NO_HISTORY, CIEL_HIDE_RECENT}}
};

static unsigned shell_bit(int index)
{
    return shell_pages[current - SHORTCUTS].bits[index];
}
static int palette, saved_palette;
static ciel_gui_theme_t samples[2][CIEL_THEME_COUNT];
static ciel_audio_settings_t original_audio;
static ciel_system_info_t system_info;
static ciel_user_t user;
static unsigned user_index;
static bool more_users;
static char tip_path[CIEL_PATH_MAX], tip[CIEL_LOGIN_TIP_MAX + 1], saved_tip[sizeof(tip)];
static int tip_fd = -1;
static bool tip_selected;
static int page, active_field = -1;
static ciel_net_settings_t network;
static unsigned network_request;
static ciel_audio_settings_t audio;
static bool field_select_all;
static char fields[4][16], message[96];
static const struct { const char *role, *label; } roles[] = {
    { "text_editor", "Text" }, { "image_viewer", "Images" },
    { "media_player", "Audio" }, { "terminal", "Terminal" },
    { "file_manager", "Files" }, { "web_browser", "Browser" }
};
enum { ROLE_END = 62 + 28 * (sizeof(roles) / sizeof(roles[0])) };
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
    int top = ROLE_END + 5;
    ciel_canvas_fill(canvas, x, top, w, 1, t->border);
    if (!has_association) {
        ciel_canvas_text(canvas, x, top + 13, w, "No personal file associations", t->muted);
        ciel_canvas_text(canvas, x, top + 35, w, "Use Open with... in Files", t->muted);
        return;
    }
    ciel_canvas_text(canvas, x, top + 11, 88, association.kind == CIEL_MIME ? "MIME:" : "Extension:", t->muted);
    ciel_canvas_text(canvas, x + 90, top + 11, w - 160, association.key, t->foreground);
    if (association_index)
        ciel_canvas_button(canvas, x + w - 62, top + 7, 28, 23, "<", false);
    if (has_next)
        ciel_canvas_button(canvas, x + w - 28, top + 7, 28, 23, ">", false);
    ciel_canvas_button(canvas, x, top + 35, w - 68, 26, association.app.name, false);
    ciel_canvas_button(canvas, x + w - 62, top + 35, 62, 26, "Reset", false);
}

static void defaults_click(int x, int y, int w)
{
    if (x < 0 || x >= w)
        return;
    unsigned kind;
    const char *key;
    int top = ROLE_END + 5;
    if (y >= 62 && y < ROLE_END && x >= 74) {
        kind = CIEL_ROLE;
        key = roles[(y - 62) / 28].role;
    } else if (has_association && y >= top + 35 && y < top + 61) {
        kind = association.kind;
        key = association.key;
    } else {
        if (has_association && y >= top + 7 && y < top + 30) {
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

static void paint_network(ciel_canvas_t *canvas, int x, int content, int h)
{
    const ciel_gui_theme_t *theme = &ui.theme;
    if (page == 0) {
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
    } else if (page == 1) {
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
                              theme->surface);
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
    } else if (page == 2) {
        ciel_canvas_text(canvas, x, 90, content - 44,
                          "DNS example.com and ping gateway", theme->foreground);
        ciel_canvas_button(canvas, x, 124, 150, 32,
                            "Run diagnostics", false);
    }
}

static void refresh_network(void)
{
    ciel_ioctl(0, CIEL_IOCTL_NET_GET, (unsigned)(uintptr_t)&network);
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
        refresh_network();
    }
}

static void start_network(unsigned request)
{
    if (network_request)
        return;
    if (ciel_gui_timer(ui.handle, 100) < 0 || ciel_ioctl(0, CIEL_IOCTL_NET_START, request) < 0) {
        ciel_gui_timer(ui.handle, 0);
        status("Network unavailable");
        return;
    }
    network_request = request;
    status(request == CIEL_IOCTL_NET_DHCP ? "Requesting DHCP lease..." : "Checking DNS and gateway...");
}

static void poll_network(void)
{
    int result = ciel_ioctl(0, CIEL_IOCTL_NET_POLL, 0);
    if (result == CIEL_AGAIN)
        return;
    ciel_gui_timer(ui.handle, 0);
    unsigned request = network_request;
    network_request = 0;
    if (request == CIEL_IOCTL_NET_DNS)
        status(result == 3 ? "DNS OK, gateway ping OK" :
               result == 1 ? "DNS OK, gateway ping failed" :
               result == 2 ? "DNS failed, gateway ping OK" : "DNS and gateway ping failed");
    else if (result < 0)
        status("DHCP request failed");
    else {
        status("DHCP lease acquired");
        refresh_network();
        load_network_fields();
    }
}

static void network_click(ciel_gui_event_t event, int x)
{
    bool compact = ui.height < 320;
    int gap = compact ? 24 :
                              ui.height < 380 ? 34 : 42;
    if (event.y >= (compact ? 58 : 72) &&
        event.y < (compact ? 82 : 102)) {
        if (event.x >= x && event.x < x + 115)
            start_network(CIEL_IOCTL_NET_DHCP);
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
            start_network(CIEL_IOCTL_NET_DHCP);
    }
}

static void edit_address(ciel_gui_event_t event)
{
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
}

static bool screen(void) { return current == DISPLAY || current == APPEARANCE; }

static void load_tip(void)
{
    if (ciel_path(CIEL_PATH_USER_CONFIG, CIEL_LOGIN_TIP_FILE, tip_path, sizeof(tip_path)))
        return;
    tip_fd = ciel_open(tip_path);
    if (tip_fd == CIEL_ERR_NOT_FOUND)
        tip_fd = -1;
    if (tip_fd >= 0) {
        int n = ciel_read(tip_fd, tip, sizeof(tip));
        if (n < 0 || n > CIEL_LOGIN_TIP_MAX)
            n = 0;
        for (int i = 0; i < n; i++)
            if (tip[i] < 32 || tip[i] > 126)
                n = 0;
        tip[n] = 0;
        ciel_strlcpy(saved_tip, tip, sizeof(saved_tip));
    }
}

static void edit_tip(ciel_gui_event_t e)
{
    if (e.mods & CIEL_MOD_CTRL) {
        if (e.ch == 'a' || e.ch == 'A')
            tip_selected = true;
        return;
    }
    if (e.code != CIEL_KEY_BACKSPACE && (e.ch < 32 || e.ch > 126))
        return;
    size_t n = tip_selected ? 0 : strlen(tip);
    tip_selected = false;
    if (e.code == CIEL_KEY_BACKSPACE) {
        if (n)
            n--;
    } else if (n < CIEL_LOGIN_TIP_MAX)
        tip[n++] = e.ch;
    tip[n] = 0;
    status("");
}

static bool editable(void)
{
    return screen() || current >= SHORTCUTS || current == SOUNDS || current == KEYBOARD ||
           current == MOUSE || current == DATETIME || (current == USERS && *tip_path);
}

static bool changed(void)
{
    if (current == USERS)
        return strcmp(tip, saved_tip) != 0;
    if (current == SOUNDS)
        return audio.volume != original_audio.volume || audio.muted != original_audio.muted;
    return value != saved || ux_flags != saved_ux ||
           (screen() && (display_changed() || power_changed() || palette != saved_palette ||
                         background_changed(value)));
}

static bool apply(void)
{
    if (!changed())
        return true;
    if (current >= SHORTCUTS) {
        unsigned mask = shell_bit(0) | shell_bit(1);
        if (current == TASKBAR)
            mask |= CIEL_TRAY_MASK;
        mask &= value ^ saved;
        if (mask && ciel_ioctl(0, CIEL_IOCTL_SHELL_SET, (mask << 16) | (value & mask))) {
            status("Could not apply settings");
            return false;
        }
        saved = value;
        if (ux_flags != saved_ux) {
            unsigned umask = (unsigned)(ux_flags ^ saved_ux) & CIEL_UX_MASK;
            if (umask && ciel_ioctl(0, CIEL_IOCTL_UX_SET, (umask << 16) | ((unsigned)ux_flags & umask)) < 0) {
                status("Could not apply settings");
                return false;
            }
            saved_ux = ux_flags;
        }
        status("");
        return true;
    }
    if (screen() && !display_apply())
        return false;
    if (screen() && !power_apply()) {
        status("Could not apply power settings");
        return false;
    }
    if (screen() && palette != saved_palette) {
        if (ciel_ioctl(0, CIEL_IOCTL_THEME_SET, palette) < 0) {
            status("Could not apply theme");
            return false;
        }
        saved_palette = palette;
    }
    if (current == USERS) {
        if (ciel_replace_file(tip_path, tip_fd, tip, strlen(tip))) {
            status("Cannot save tip. Reopen Users and try again.");
            return false;
        }
        if (tip_fd < 0)
            tip_fd = ciel_open(tip_path);
        ciel_strlcpy(saved_tip, tip, sizeof(saved_tip));
        status(*tip ? "Password tip saved" : "Password tip removed");
        return true;
    }
    if (current == SOUNDS) {
        if (ciel_ioctl(0, CIEL_IOCTL_AUDIO_SET, (unsigned)(uintptr_t)&audio) < 0) {
            status("Audio device unavailable");
            return false;
        }
        original_audio = audio;
    } else if (value != saved || (screen() && background_changed(value))) {
        unsigned request = current == MOUSE ? CIEL_IOCTL_MOUSE_SPEED_SET : CIEL_IOCTL_KBD_SET_LAYOUT;
        if ((screen() ? background_apply(value) : ciel_ioctl(0, request, value)) < 0) {
            status("Could not apply settings");
            return false;
        }
        saved = value;
    }
    if (ux_flags != saved_ux) {
        unsigned umask = (unsigned)(ux_flags ^ saved_ux) & CIEL_UX_MASK;
        if (umask && ciel_ioctl(0, CIEL_IOCTL_UX_SET, (umask << 16) | ((unsigned)ux_flags & umask)) < 0) {
            status("Could not apply settings");
            return false;
        }
        saved_ux = ux_flags;
    }
    status("");
    return true;
}

static void read_user(unsigned index)
{
    ciel_user_t account;
    if (ciel_account(index, &account) != 1)
        return;
    user = account;
    user_index = index;
    more_users = ciel_account(index + 1, &account) == 1;
}

static const int tab_edges[] = {9, 115, 221, 327, 433};

static int tab_count(void)
{
    return screen() ? 4 : current == NETWORK ? 3 : current == USERS && *tip_path ? 2 : 1;
}

static void draw_tabs(ciel_canvas_t *c, int w, int h)
{
    static const char *const network_tabs[] = {"Status", "IP settings", "Diagnostics"};
    static const char *const screen_tabs[] = {"Screen", "Background", "Theme", "Power"};
    const ciel_gui_theme_t *t = c->theme;
    ciel_canvas_fill(c, 0, 0, w, h, t->panel);
    ciel_canvas_frame(c, 6, 34, w - 12, h - 77, t->border);
    ciel_canvas_frame(c, 7, 35, w - 14, h - 79, t->panel_light);
    const char *other[] = {heading, "My tip"};
    ciel_canvas_tabs(c, tab_edges, 8, 27, screen() ? screen_tabs :
                     current == NETWORK ? network_tabs : other, tab_count(), page);
    if (editable()) {
        ciel_canvas_button(c, w - 256, h - 34, 76, 28, "OK", false);
        ciel_canvas_button(c, w - 172, h - 34, 76, 28, "Cancel", false);
        ciel_canvas_button(c, w - 88, h - 34, 76, 28, changed() ? "Apply" : "", changed());
        if (!changed())
            ciel_canvas_text(c, w - 70, h - 28, 42, "Apply", t->border);
    } else
        ciel_canvas_button(c, w - 88, h - 34, 76, 28, "Close", false);
}

static void load_palettes(void)
{
    for (unsigned mode = 0; mode < 2; mode++) {
        unsigned flag = mode ? CIEL_THEME_DARK_BIT : CIEL_THEME_LIGHT_BIT;
        for (unsigned i = 0; i < CIEL_THEME_COUNT; i++) {
            ciel_theme_preview_t sample = {.preset = flag | i};
            if (!ciel_ioctl(0, CIEL_IOCTL_THEME_PREVIEW, (uintptr_t)&sample))
                samples[mode][i] = sample.colors;
        }
    }
}

static void preview_palette(ciel_canvas_t *c, int width, int height)
{
    static const char *const names[CIEL_THEME_COUNT] = {
        "Sky", "Pine", "Sunflare", "Lavanda", "Rose", "Dune", "Scarlet", "Plate"
    };
    unsigned dark = (ux_flags & CIEL_UX_DARK_MODE) ? 1u : 0u;
    const ciel_gui_theme_t *t = &samples[dark][palette];
    int w = width - 44, h = height - 270, y = 46;
    if (h > 40 && c->ty < y + h && c->ty + c->height > y) {
        ciel_canvas_gradient(c, 22, y, w, h, dark ? t->panel : t->border,
                             dark ? t->surface : t->panel_light);
        ciel_canvas_frame(c, 22, y, w, h, t->border);
        int x = 22 + (w - 348) / 2, top = y + (h - 134) / 2;
        ciel_canvas_fill(c, x, top, 206, 102, t->terminal_bg);
        ciel_canvas_gradient(c, x, top, 206, 22, t->panel_light, t->panel);
        ciel_canvas_frame(c, x, top, 206, 102, t->border);
        ciel_canvas_icon(c, "terminal", x + 5, top + 3, 16);
        ciel_canvas_text(c, x + 27, top + 3, 165, "Terminal", t->foreground);
        ciel_canvas_text(c, x + 10, top + 30, 112, "Ciel shell", t->terminal_text);
        ciel_canvas_text(c, x + 10, top + 52, 48, "~ $", t->terminal_text);
        ciel_canvas_fill(c, x + 42, top + 52, 7, 15, t->terminal_text);
        x += 123;
        top += 31;
        ciel_canvas_fill(c, x + 3, top + 3, 225, 103, t->panel);
        ciel_canvas_fill(c, x, top, 225, 103, t->background);
        ciel_canvas_gradient(c, x, top, 225, 23, t->accent_light, t->accent);
        ciel_canvas_frame(c, x, top, 225, 103, t->accent);
        ciel_canvas_icon(c, "folder", x + 6, top + 4, 16);
        ciel_canvas_text(c, x + 29, top + 4, 170, "Files", t->accent_text);
        ciel_canvas_fill(c, x + 8, top + 30, 209, 65, t->surface);
        ciel_canvas_frame(c, x + 8, top + 30, 209, 65, t->border);
        ciel_canvas_gradient(c, x + 10, top + 53, 205, 20, t->accent_light, t->selection);
        static const char *const folders[] = {"Documents", "Pictures", "Music"};
        for (int i = 0; i < 3; i++) {
            ciel_canvas_icon(c, "folder", x + 15, top + 34 + i * 20, 16);
            ciel_canvas_text(c, x + 39, top + 34 + i * 20, 160, folders[i],
                             i == 1 ? t->accent_text : t->foreground);
        }
    }

    /* Independent Light / Dark appearance switch + UI scale + Fonts manager shortcut */
    int ay = height - 214;
    unsigned ui_scale = ((unsigned)ux_flags & CIEL_UX_UI_SCALE_MASK) >> CIEL_UX_UI_SCALE_SHIFT;
    static const char *const scale_labels[3] = {"S", "M", "L"};
    ciel_canvas_text(c, 22, ay + 5, 52, "Scale:", c->theme->foreground);
    for (int s = 0; s < 3; s++)
        ciel_canvas_button(c, 76 + s * 30, ay, 26, 26, scale_labels[s], ui_scale == (unsigned)s);
    int seg_x = 22 + w - 184;
    ciel_canvas_button(c, seg_x - 86, ay, 78, 26, "Fonts...", false);
    ciel_canvas_button(c, seg_x, ay, 88, 26, "Light", !dark);
    ciel_canvas_button(c, seg_x + 96, ay, 88, 26, "Dark", dark != 0);

    int cols = 4, step = (w + 8) / cols, box = step - 8;
    int gy = height - 180, row_h = 54, gap_y = 6;
    for (int i = 0; i < CIEL_THEME_COUNT; i++) {
        int col = i % cols, row = i / cols;
        int x = 22 + col * step, cy = gy + row * (row_h + gap_y);
        int text = (int)font_measure(c->font, names[i], 32);
        t = &samples[dark][i];
        bool sel = (i == palette);
        ciel_canvas_fill(c, x, cy, box, row_h, sel ? t->accent : t->surface);
        ciel_canvas_frame(c, x, cy, box, row_h, sel ? t->accent_light : c->theme->border);
        if (sel)
            ciel_canvas_frame(c, x + 1, cy + 1, box - 2, row_h - 2, t->accent);
        uint32_t colors[] = {t->background, t->accent, t->accent_light, t->folder, t->panel};
        for (int j = 0; j < 5; j++)
            ciel_canvas_fill(c, x + 5 + (box - 10) * j / 5, cy + 5,
                             (box - 10) * (j + 1) / 5 - (box - 10) * j / 5, 25, colors[j]);
        ciel_canvas_text(c, x + (box - text) / 2, cy + 33, box, names[i],
                         sel ? t->accent_text : t->foreground);
    }
}

static void preview(ciel_canvas_t *c, int w, int h)
{
    int size = h >= 380 ? 110 : 78, cx = w / 2;
    int y = 43 + (h - 260 - size) / 2;
    if (y < 38)
        return;
    /* Scale the atlas artwork only for tiles containing the preview. */
    if (c->tx < cx + size / 2 && c->tx + c->width > cx - size / 2 &&
        c->ty < y + size && c->ty + c->height > y) {
        static uint32_t pixels[48 * 48];
        static bool ready;
        if (!ready)
            ready = ciel_icon("monitor", 48, pixels) == 0;
        if (ready)
            ciel_canvas_image(c, cx - size / 2, y, size, size, pixels, 48, 48);
    }
    ciel_canvas_text(c, cx - 60, y + size + 3, 124, "Default Monitor", c->theme->foreground);
}

static const ciel_radios_t layouts = {{22, 123, 276, 29}, 2, 12};

static void paint(ciel_widget_view_t *v, ciel_canvas_t *c, void *context)
{
    (void)context;
    int w = v->width, h = v->height, x = 22;
    const ciel_gui_theme_t *t = c->theme;
    draw_tabs(c, w, h);
    if (screen()) {
        if (page == 3)
            power_paint(c, x, w - 44);
        else if (page == 2)
            preview_palette(c, w, h);
        else if (page == 1)
            background_paint(c, w, h, value, ux_flags);
        else {
            preview(c, w, h);
            display_paint(c, x, w - 44, h);
        }
    } else if (current == TASKBAR) {
        ciel_canvas_checkbox(c, x, 50, w - 44, "Hide pinned Quick Launch apps", value & CIEL_HIDE_QUICK, false);
        ciel_canvas_checkbox(c, x, 76, w - 44, "Show seconds in the clock", value & CIEL_CLOCK_SECONDS, false);
        ciel_canvas_checkbox(c, x, 102, w - 44, "Show icons only for open windows",
                             (ux_flags & CIEL_UX_TASKBAR_ICONS_ONLY) != 0, false);
        ciel_canvas_checkbox(c, x, 128, w - 44, "Auto-hide taskbar",
                             (ux_flags & CIEL_UX_TASKBAR_AUTOHIDE) != 0, false);
        ciel_canvas_text(c, x, 162, w - 44, "Show in the notification area", t->foreground);
        ciel_canvas_fill(c, x, 182, w - 44, 1, t->border);
        int col = (w - 44) / 2;
        for (unsigned i = 0; i < sizeof(indicators)/sizeof(*indicators); i++)
            ciel_canvas_checkbox(c, x + (i%2)*col, 190 + 26*(i/2), col,
                                 indicators[i].label, !(value & indicators[i].bit), false);
        ciel_canvas_text(c, x, 300, w - 44, "3-9, 0: toggle icons   I: icons-only   A: auto-hide", t->muted);
    } else if (current >= SHORTCUTS) {
        int i = current - SHORTCUTS;
        ciel_canvas_icon(c, symbol, x, 52, 32);
        ciel_canvas_text(c, x + 46, 60, w - 96, shell_pages[i].title, t->foreground);
        for (int j = 0; j < 2; j++)
            ciel_canvas_checkbox(c, x, 106 + 36 * j, w - 44, shell_pages[i].labels[j],
                                 value & shell_bit(j), false);
        ciel_canvas_text(c, x, 186, w - 44, shell_pages[i].detail, t->muted);
        ciel_canvas_text(c, x, 208, w - 44, "1 / 2: toggle    Enter: save    Esc: cancel", t->muted);
    } else if (current == NETWORK)
        paint_network(c, x, w, h);
    else if (current == DEFAULTS)
        paint_defaults(c, x, w - 44);
    else if (current == USERS && page) {
        ciel_canvas_icon(c, "lock", x, 56, 32);
        ciel_canvas_text(c, x + 42, 55, w - 90, "Password tip", t->foreground);
        ciel_canvas_text(c, x + 42, 74, w - 90, ciel_get_user(), t->muted);
        ciel_canvas_text(c, x, 111, w - 44, "Anyone who fails to log in can see this tip.", t->foreground);
        ciel_canvas_text(c, x, 131, w - 44, "Never include your password.", t->foreground);
        ciel_canvas_fill(c, x, 166, w - 44, 28, t->surface);
        ciel_canvas_frame(c, x, 166, w - 44, 28, t->border);
        int n = (int)font_measure(c->font, tip, 128);
        if (tip_selected)
            ciel_canvas_fill(c, x + 6, 171, n, 18, t->selection);
        else
            ciel_canvas_fill(c, x + 6 + n, 171, 1, 18, t->foreground);
        ciel_canvas_text(c, x + 6, 172, w - 56, tip, tip_selected ? t->accent_text : t->foreground);
        ciel_canvas_text(c, x, 204, w - 44, "Up to 48 characters. Leave blank to remove.", t->muted);
    } else {
        ciel_canvas_icon(c, symbol, x, 51, 48);
        const char *title = current == SOUNDS ? "Output volume" :
                            current == MOUSE ? "Pointer speed" :
                            current == KEYBOARD ? "Keyboard layout" :
                            current == USERS ? "Local accounts" : "System clock";
        ciel_canvas_text(c, x + 64, 67, w - 104, title, t->foreground);
        if (current == KEYBOARD) {
            static const char *const names[] = {"English (US)", "Spanish (ES)"};
            ciel_canvas_radios(c, layouts, names, value);
            ciel_canvas_fill(c, x, 174, w - 44, 1, t->border);
            ciel_canvas_fill(c, x, 175, w - 44, 1, t->panel_light);
            ciel_canvas_checkbox(c, x, 188, w - 44, "Fast key repeat (250 ms, 30/s)",
                                 (ux_flags & CIEL_UX_FAST_REPEAT) != 0, false);
            ciel_canvas_text(c, x, 222, w - 44, "Tip: press Super+? for desktop shortcuts.", t->muted);
        } else if (current == MOUSE) {
            static const char *const speeds[] = {"0.5x", "1x", "1.5x", "2x"};
            for (int i = 0; i < 4; i++)
                ciel_canvas_button(c, x + i * 74, 123, 68, 29, speeds[i], value == i + 1);
            ciel_canvas_text(c, x, 158, w - 44, "1x is the default pointer speed.", t->muted);
            ciel_canvas_fill(c, x, 182, w - 44, 1, t->border);
            ciel_canvas_fill(c, x, 183, w - 44, 1, t->panel_light);
            ciel_canvas_checkbox(c, x, 194, w - 44, "Natural scrolling (reverse wheel)",
                                 (ux_flags & CIEL_UX_NATURAL_SCROLL) != 0, false);
        } else if (current == SOUNDS) {
            char level[12];
            ciel_u32(level, audio.volume);
            ciel_strlcpy(level + strlen(level), "%", 2);
            ciel_canvas_text(c, w - 70, 67, 48, level, t->foreground);
            ciel_canvas_slider(c, x, 123, w - 44, audio.volume, 100, 16);
            ciel_canvas_button(c, x, 149, 54, 28, "-", false);
            ciel_canvas_button(c, x + 60, 149, 54, 28, "+", false);
            ciel_canvas_button(c, x + 120, 149, 92, 28, audio.muted ? "Unmute" : "Mute", audio.muted);
            ciel_canvas_button(c, x + 218, 149, 98, 28, "Test chime", false);
            ciel_canvas_fill(c, x, 188, w - 44, 1, t->border);
            ciel_canvas_fill(c, x, 189, w - 44, 1, t->panel_light);
            ciel_canvas_checkbox(c, x, 198, w - 44, "Play dialog & alert chimes",
                                 (ux_flags & CIEL_UX_NO_CHIMES) == 0, false);
            ciel_canvas_checkbox(c, x, 226, w - 44, "Play notification & startup sounds",
                                 (ux_flags & CIEL_UX_NO_NOTIFY_SFX) == 0, false);
        } else if (current == USERS) {
            value_row(c, x, 112, w - 44, "Name", user.display_name, t);
            value_row(c, x, 136, w - 44, "User", user.username, t);
            value_row(c, x, 160, w - 44, "Group", user.gid == CIEL_GROUP_ADMINS ? "Admins" : "Users", t);
            if (user_index)
                ciel_canvas_button(c, x, 190, 96, 26, "Previous", false);
            if (more_users)
                ciel_canvas_button(c, x + 106, 190, 96, 26, "Next", false);
            if (user.flags & CIEL_ACCOUNT_DEMO)
                ciel_canvas_text(c, x, 192, w - 44, "Live session - public demo account", t->muted);
        } else if (current == DATETIME) {
            char seconds[11];
            ciel_u32(seconds, system_info.uptime_ms / 1000);
            value_row(c, x, 117, w - 44, "Local time", system_info.clock, t);
            value_row(c, x, 144, w - 44, "Uptime (s)", seconds, t);
            ciel_canvas_fill(c, x, 170, w - 44, 1, t->border);
            ciel_canvas_fill(c, x, 171, w - 44, 1, t->panel_light);
            ciel_canvas_checkbox(c, x, 182, w - 44, "Use 12-hour clock (AM/PM)",
                                 (ux_flags & CIEL_UX_CLOCK_12H) != 0, false);
        }
    }
    if (*message)
        ciel_canvas_text(c, x, h - 66, w - 44, message, t->muted);
    if (choosing)
        ciel_chooser_paint(&chooser, v, c);
}

static void volume(int level)
{
    audio.volume = level < 0 ? 0 : level > 100 ? 100 : level;
}

static void click(ciel_gui_event_t e)
{
    int x = e.x - 22, y = e.y, w = (int)ui.width - 44, h = ui.height;
    if (x < 0 || x >= w)
        return;
    if (current == TASKBAR) {
        if (y >= 46 && y < 98)
            value ^= shell_bit((y - 46)/26);
        else if (y >= 98 && y < 124)
            ux_flags ^= CIEL_UX_TASKBAR_ICONS_ONLY;
        else if (y >= 124 && y < 152)
            ux_flags ^= CIEL_UX_TASKBAR_AUTOHIDE;
        if (y >= 186 && y < 294) {
            unsigned i = (y - 186)/26 * 2 + (x >= w/2);
            if (i < sizeof(indicators)/sizeof(*indicators))
                value ^= indicators[i].bit;
        }
    } else if (current >= SHORTCUTS) {
        if (y >= 101 && y < 173 && (y - 101) % 36 < 28)
            value ^= shell_bit((y - 101) / 36);
    } else if (current == DEFAULTS) {
        defaults_click(x, y, w);
        if (!choosing)
            load_defaults();
    } else if (current == NETWORK) {
        if (page == 1)
            network_click(e, 22);
        if (page == 2 && y >= 124 && y < 156 && x < 150)
            start_network(CIEL_IOCTL_NET_DNS);
    } else if (screen() && page == 3)
        power_event(e, w);
    else if (screen() && page == 2) {
        int ay = h - 214, seg_x = w - 184;
        int gy = h - 180, row_h = 54, gap_y = 6;
        if (y >= ay && y < ay + 26) {
            if (x >= 54 && x < 144 && (x - 54) % 30 < 26) {
                int s = (x - 54) / 30;
                if (s >= 0 && s < 3)
                    ux_flags = (ux_flags & ~CIEL_UX_UI_SCALE_MASK) | (s << CIEL_UX_UI_SCALE_SHIFT);
            } else if (x >= seg_x - 86 && x < seg_x - 8)
                ciel_app_launch("org.ciel.font_viewer", NULL);
            else if (x >= seg_x && x < seg_x + 88)
                ux_flags &= ~CIEL_UX_DARK_MODE;
            else if (x >= seg_x + 96 && x < seg_x + 184)
                ux_flags |= CIEL_UX_DARK_MODE;
        } else if (y >= gy && y < gy + 2 * row_h + gap_y) {
            int dy = y - gy;
            int row = dy / (row_h + gap_y);
            int step = (w + 8) / 4;
            int col = x / step;
            if (dy % (row_h + gap_y) < row_h && x % step < step - 8 && col < 4) {
                int idx = row * 4 + col;
                if (idx >= 0 && idx < CIEL_THEME_COUNT)
                    palette = idx;
            }
        }
    } else if (current == MOUSE) {
        if (y >= 123 && y < 152 && x < 296 && x % 74 < 68)
            value = x / 74 + 1;
        else if (y >= 190 && y < 218)
            ux_flags ^= CIEL_UX_NATURAL_SCROLL;
    } else if (current == KEYBOARD) {
        int selection = ciel_radio_at(layouts, e.x, e.y);
        if (selection >= 0)
            value = selection;
        else if (y >= 184 && y < 212)
            ux_flags ^= CIEL_UX_FAST_REPEAT;
    } else if (current == DATETIME) {
        if (y >= 178 && y < 206)
            ux_flags ^= CIEL_UX_CLOCK_12H;
    } else if (current == SOUNDS) {
        if (y >= 115 && y < 131)
            volume(x * 100 / (w - 1));
        if (y >= 149 && y < 177) {
            if (x < 54) volume((int)audio.volume - 10);
            if (x >= 60 && x < 114) volume(audio.volume + 10);
            if (x >= 120 && x < 212) audio.muted = !audio.muted;
            if (x >= 218 && x < 316)
                ciel_msgbox("Sound Test", "System chime preview.", CIEL_MB_OK, CIEL_MB_ICON_SUCCESS);
        }
        if (y >= 194 && y < 222)
            ux_flags ^= CIEL_UX_NO_CHIMES;
        else if (y >= 222 && y < 250)
            ux_flags ^= CIEL_UX_NO_NOTIFY_SFX;
    } else if (current == USERS && !page && y >= 190 && y < 216) {
        if (x < 96 && user_index) read_user(user_index - 1);
        if (x >= 106 && x < 202 && more_users) read_user(user_index + 1);
    }
}

static bool handle(ciel_gui_event_t e)
{
    if (e.type == CIEL_GUI_CLOSE)
        return false;
    if (screen() && page == 1 && background_event(e, ui.width, ui.height, &value, &ux_flags))
        return true;
    if (screen() && e.type == CIEL_GUI_THEME_CHANGED) {
        bool pending = palette != saved_palette;
        bool ux_pending = ux_flags != saved_ux;
        saved_palette = ciel_ioctl(0, CIEL_IOCTL_THEME_GET, 0);
        int raw_ux = ciel_ioctl(0, CIEL_IOCTL_UX_GET, 0);
        if (raw_ux >= 0)
            saved_ux = raw_ux;
        if (!pending)
            palette = saved_palette;
        if (!ux_pending)
            ux_flags = saved_ux;
        return true;
    }
    if (screen() && e.type == CIEL_GUI_KEY && e.code == CIEL_KEY_TAB && (e.mods & CIEL_MOD_CTRL)) {
        display_collapse();
        page = (page + ((e.mods & CIEL_MOD_SHIFT) ? 3 : 1)) % 4;
        if (page == 3)
            power_refresh();
        return true;
    }
    if (e.type == CIEL_GUI_HANDLERS_CHANGED && current == DEFAULTS) {
        if (choosing)
            status("Applications changed. Choose again.");
        choosing = false;
        load_defaults();
    } else if (choosing) {
        int action = ciel_chooser_event(&chooser, &ui, &e);
        if (action != CIEL_CHOOSING) {
            choosing = false;
            if (action == CIEL_REMEMBER) {
                const char *id = chooser.items[chooser.selected].app.id;
                int result = ciel_set_default(chooser.kind, chooser.key, id);
                status(result ? ciel_launch_message(result) : "Default saved");
            } else if (action < 0)
                status(ciel_launch_message(action));
            load_defaults();
        }
        return true;
    } else if (e.type == CIEL_GUI_TIMER && current == DATETIME)
        ciel_sysinfo(&system_info);
    else if (e.type == CIEL_GUI_TIMER && network_request)
        poll_network();
    else if (e.type == CIEL_GUI_MOUSE && e.code == CIEL_GUI_MOUSE_LEFT) {
        int x = e.x, y = e.y, w = ui.width, h = ui.height;
        int tab = ciel_tab_at(tab_edges, tab_count(), x);
        if (y >= 8 && y < 35 && tab >= 0) {
            page = tab;
            if (screen() && page == 3)
                power_refresh();
            active_field = -1;
            display_collapse();
            status("");
            if (current == NETWORK && !page)
                refresh_network();
        } else if (y >= h - 34 && y < h - 6) {
            if (x >= w - 88 && x < w - 12) {
                if (!editable())
                    return false;
                display_collapse();
                apply();
            } else if (editable() && x >= w - 172 && x < w - 96)
                return false;
            else if (editable() && x >= w - 256 && x < w - 180)
                return !apply();
        } else if (screen() && !page)
            display_event(&e, 22, w - 44, h);
        else
            click(e);
    } else if (screen() && !page) {
        enum display_action action = display_event(&e, 22, (int)ui.width - 44, ui.height);
        if (action == DISPLAY_APPLY)
            apply();
        if (action != DISPLAY_PASS)
            return true;
    }
    if (e.type == CIEL_GUI_KEY) {
        if (active_field >= 0)
            edit_address(e);
        else if (e.code == CIEL_KEY_ESCAPE)
            return false;
        else if (e.code == CIEL_KEY_ENTER)
            return editable() && !apply();
        else if (current >= SHORTCUTS && (e.ch == '1' || e.ch == '2'))
            value ^= shell_bit(e.ch - '1');
        else if (current == TASKBAR && e.ch >= '3' && e.ch <= '9')
            value ^= indicators[e.ch - '3'].bit;
        else if (current == TASKBAR && (e.ch == 'i' || e.ch == 'I'))
            ux_flags ^= CIEL_UX_TASKBAR_ICONS_ONLY;
        else if (current == TASKBAR && (e.ch == 'a' || e.ch == 'A'))
            ux_flags ^= CIEL_UX_TASKBAR_AUTOHIDE;
        else if (current == TASKBAR && e.ch == '0')
            value ^= CIEL_HIDE_BATTERY;
        else if (screen() && page == 3)
            power_event(e, ui.width - 44);
        else if (screen() && page == 2 && (e.code == CIEL_KEY_LEFT || e.code == CIEL_KEY_RIGHT))
            palette = (palette + (e.code == CIEL_KEY_RIGHT ? 1 : CIEL_THEME_COUNT - 1)) % CIEL_THEME_COUNT;
        else if (screen() && page == 2 && (e.code == CIEL_KEY_UP || e.code == CIEL_KEY_DOWN))
            palette = (palette + 4) % CIEL_THEME_COUNT;
        else if (screen() && page == 2 && (e.ch == 'd' || e.ch == 'D'))
            ux_flags ^= CIEL_UX_DARK_MODE;
        else if (current == USERS && *tip_path) {
            if (e.code == CIEL_KEY_TAB)
                page = !page;
            else if (page)
                edit_tip(e);
        }
        else if (current == KEYBOARD && (e.ch == '1' || e.ch == '2'))
            value = e.ch == '1' ? CIEL_KBD_US : CIEL_KBD_ES;
        else if (current == SOUNDS) {
            if (e.ch == '+') volume(audio.volume + 10);
            if (e.ch == '-') volume((int)audio.volume - 10);
            if (e.ch == 'm' || e.ch == 'M') audio.muted = !audio.muted;
        }
    }
    return true;
}

int settings_dialog(enum section section, const char *title, const char *icon)
{
    current = section == POWER ? DISPLAY : section;
    heading = title;
    symbol = icon;
    int w = 368, h = 286;
    if (current >= SHORTCUTS) {
        w = 430;
        h = current == TASKBAR ? 416 : 338;
        value = ciel_ioctl(0, CIEL_IOCTL_SHELL_GET, 0);
    } else if (screen()) {
        w = 456;
        h = ciel_widget_roomy() ? 474 : 424;
        page = section == POWER ? 3 : current == APPEARANCE;
        power_refresh();
        value = ciel_ioctl(0, CIEL_IOCTL_WALLPAPER_GET, 0);
        background_load();
        saved_palette = ciel_ioctl(0, CIEL_IOCTL_THEME_GET, 0);
        palette = saved_palette;
        load_palettes();
        display_load();
    } else if (current == DEFAULTS) {
        w = 436;
        h = 372;
    } else if (current == NETWORK) {
        w = 406;
        h = 392;
        refresh_network();
        load_network_fields();
    } else if (current == MOUSE) {
        h = 312;
        value = ciel_ioctl(0, CIEL_IOCTL_MOUSE_SPEED_GET, 0);
    } else if (current == KEYBOARD) {
        h = 324;
        value = ciel_ioctl(0, CIEL_IOCTL_KBD_GET_LAYOUT, 0);
    } else if (current == DATETIME) {
        h = 304;
    } else if (current == SOUNDS) {
        ciel_ioctl(0, CIEL_IOCTL_AUDIO_GET, (unsigned)(uintptr_t)&audio);
        original_audio = audio;
    } else if (current == USERS) {
        h = 324;
        read_user(0);
        if (!(user.flags & CIEL_ACCOUNT_DEMO)) {
            w = 454;
            load_tip();
        }
    }
    saved = value;
    int raw_ux = ciel_ioctl(0, CIEL_IOCTL_UX_GET, 0);
    ux_flags = saved_ux = raw_ux >= 0 ? raw_ux : 0;
    if (ciel_widget_open(&ui, title, w, h) < 0)
        return 1;
    ciel_ioctl(0, CIEL_IOCTL_WINDOW_DIALOG, (unsigned)(uintptr_t)icon);
    if (current == DEFAULTS)
        load_defaults();
    if (current == DATETIME) {
        ciel_sysinfo(&system_info);
        ciel_gui_timer(ui.handle, 1000);
    }
    if (screen())
        ciel_gui_timer(ui.handle, 1000);
    ui.on_paint = paint;
    ciel_gui_event_t e;
    bool sliding = false;
    while (ciel_widget_pump(&ui, &e) == 1) {
        if (screen() && e.type == CIEL_GUI_TIMER) {
            if (display_refresh())
                ui.dirty = true;
            if (page == 3) {
                power_refresh();
                ui.dirty = true;
            }
            continue;
        }
        if (e.type == CIEL_GUI_MOUSE && current == SOUNDS) {
            if (e.code & CIEL_GUI_MOUSE_LEFT)
                sliding = e.y >= 115 && e.y < 131 && e.x >= 22 && e.x < (int)ui.width - 22;
            if (!(e.mods & CIEL_GUI_MOUSE_LEFT))
                sliding = false;
            if (sliding) {
                volume((e.x - 30) * 100 / ((int)ui.width - 60));
                ciel_widget_invalidate(&ui, 20, 64, ui.width - 40, 70);
                ui.dirty_footer = 40;
                continue;
            }
        }
        if (e.type == CIEL_GUI_MOUSE && !e.code && !e.ch)
            continue;
        if (!handle(e))
            break;
        ui.dirty = true;
    }
    if (tip_fd >= 0)
        ciel_close(tip_fd);
    background_close();
    ciel_widget_close(&ui);
    return 0;
}
