/* Small, transient controls sharing the shell's overlay and input capture. */
#include "internal.h"
#include <ciel/audio/audio.h>
#include <ciel/fs/path.h>
#include <ciel/fs/storage.h>
#include <ciel/lib/printf.h>
#include <ciel/net/net.h>
#include <ciel/net/wifi.h>

enum action {
    PLAN, POWER_SETTINGS, SETTINGS, SOUND, LAYOUT, NETWORK, DATE, TASKS, DISKS,
    VOLUME, MUTE, LANGUAGE, MORE, SCAN, LEAVE, JOIN, OPEN, UNMOUNT, PREV, NEXT
};
typedef struct { rect_t r; enum action action; unsigned arg; } hit_t;
static hit_t hits[18];
static int n_hits, hot = -1, page;
static bool sliding;
static wifi_ap_t rows[4];
static struct {
    unsigned registration;
    char name[64];
} volumes[3];

void shell_indicator_reset(void)
{
    n_hits = page = 0;
    hot = -1;
    sliding = false;
}

rect_t shell_indicator_size(tray_item_t item)
{
    shell_indicator_reset();
    switch (item) {
    case TRAY_BATTERY: return rect_make(0, 0, 288, 154);
    case TRAY_VOLUME: return rect_make(0, 0, 222, 105);
    case TRAY_LAYOUT: return rect_make(0, 0, 222, 99);
    case TRAY_MEMORY: return rect_make(0, 0, 242, 125);
    case TRAY_CLOCK: return rect_make(0, 0, 220, 242);
    case TRAY_DRIVES: return rect_make(0, 0, 288, 154);
    case TRAY_NETWORK:
        if (wifi_present() && !wifi_result(0, &rows[0]))
            wifi_scan();
        return rect_make(0, 0, 300, wifi_present() ? 221 : 104);
    default: {
        unsigned count = 0;
        for (unsigned i = TRAY_APP; i < TRAY_COUNT; i++)
            count += shell_tray_exists(i) && !shell_tray_item_rect(i).w;
        return rect_make(0, 0, 212, 99 + 32 * (count ? (count-1)/7 : 0));
    }
    }
}

static bool hit(rect_t r, enum action action, unsigned arg)
{
    if (n_hits >= (int)ARRAY_SIZE(hits))
        return false;
    hits[n_hits] = (hit_t){r, action, arg};
    return n_hits++ == hot;
}

static void divider(rect_t r, int y)
{
    gfx_hline(r.x+6, y, r.w-12, COLOR_BORDER);
    gfx_hline(r.x+6, y+1, r.w-12, COLOR_PANEL_LIGHT);
}

static void button(rect_t r, const char *label, enum action action, unsigned arg)
{
    bool focus = hit(r, action, arg);
    shell_draw_glossy_pill(r, COLOR_PANEL_LIGHT, focus ? desktop_colors->bar_middle : COLOR_PANEL,
                           desktop_colors->gloss, focus ? COLOR_ACCENT_DARK : desktop_colors->frame);
    widget_text_centered(r, label, COLOR_TEXT);
}

static color_t row(rect_t r, enum action action, unsigned arg)
{
    if (!hit(r, action, arg))
        return COLOR_TEXT;
    gfx_gradient_v(r.x, r.y, r.w, r.h, COLOR_SELECTION, COLOR_ACCENT_DARK);
    return COLOR_ACCENT_TEXT;
}

static void footer(rect_t r, const char *icon, const char *label, enum action action)
{
    divider(r, r.y+r.h-35);
    rect_t line = rect_make(r.x+5, r.y+r.h-30, r.w-10, 25);
    color_t ink = row(line, action, 0);
    widget_icon_name(line.x+7, line.y+4, 16, icon);
    gfx_text(line.x+32, line.y+5, label, ink);
}

static void title(rect_t r, icon_t icon, const char *label)
{
    widget_icon(r.x+12, r.y+9, 16, icon);
    gfx_text(r.x+36, r.y+9, label, COLOR_TEXT);
}

static void right(rect_t r, int y, const char *s, color_t color)
{
    gfx_text(r.x+r.w-12-gfx_text_width(s), r.y+y, s, color);
}

static void sound(rect_t r)
{
    bool active = audio_available();
    bool mute = audio_is_muted();
    title(r, mute || !active ? ICON_VOLUME_MUTE : ICON_VOLUME, active ? "Speakers" : "No sound device");
    if (active) {
        int v = audio_get_volume();
        char text[8];
        ksnprintf(text, sizeof(text), "%d%%", v);
        right(r, 9, text, COLOR_TEXT);
        rect_t track = rect_make(r.x+11, r.y+32, r.w-22, 23);
        bool focus = hit(track, VOLUME, 0);
        int len = track.w-12, pos = len*v/100;
        gfx_fill_rect(track.x+5, track.y+8, len+2, 7, desktop_colors->recess);
        gfx_fill_rect(track.x+6, track.y+9, pos, 5, mute ? COLOR_TEXT_DIM : COLOR_ACCENT_DARK);
        gfx_rect(track.x+5, track.y+8, len+2, 7, COLOR_BORDER);
        shell_draw_glossy_pill(rect_make(track.x+pos, track.y+1, 12, 21),
                              COLOR_PANEL_LIGHT, desktop_colors->button, desktop_colors->gloss,
                              focus ? COLOR_ACCENT_DARK : COLOR_BORDER);
        rect_t check = rect_make(r.x+7, r.y+69, 83, 27);
        color_t ink = row(check, MUTE, 0);
        widget_panel(rect_make(check.x+5, check.y+6, 15, 15), COLOR_PANEL_LIGHT, COLOR_BORDER);
        if (mute)
            for (int i = 0; i < 10; i++)
                gfx_vline(check.x+8+i, check.y+(i < 3 ? 12+i : 18-i), 2, COLOR_ACCENT_DARK);
        gfx_text(check.x+27, check.y+6, "Mute", ink);
    } else
        gfx_text(r.x+12, r.y+35, "Output unavailable", COLOR_TEXT_DIM);
    divider(r, r.y+61);
    button(rect_make(r.x+r.w-108, r.y+70, 98, 25), "Sounds...", SOUND, 0);
}

static void language(rect_t r)
{
    static const char *const labels[] = {"EN   English (US)", "ES   Spanish (ES)"};
    for (unsigned i = 0; i < 2; i++) {
        rect_t line = rect_make(r.x+5, r.y+5+i*27, r.w-10, 27);
        color_t ink = row(line, LANGUAGE, i);
        if (i == keyboard_get_layout())
            for (int j = 0; j < 11; j++)
                gfx_vline(line.x+8+j, line.y+(j < 4 ? 12+j : 20-j), 2, ink);
        gfx_text(line.x+32, line.y+6, labels[i], ink);
    }
    footer(r, "settings", "Keyboard settings...", LAYOUT);
}

static void battery(rect_t r)
{
    static const char *const plans[] = {"Power saver", "Balanced", "Performance"};
    char label[40];
    shell_battery_text(label, sizeof(label));
    shell_tray_icon(TRAY_BATTERY, rect_make(r.x+11, r.y+9, 16, 16));
    gfx_text(r.x+36, r.y+9, label, COLOR_TEXT);
    divider(r, r.y+31);
    for (unsigned i = 0; i < CIEL_POWER_COUNT; i++) {
        rect_t line = rect_make(r.x+5, r.y+36+i*26, r.w-10, 26);
        color_t ink = row(line, PLAN, i);
        gfx_rect(line.x+10, line.y+7, 11, 11, ink);
        if (i == preferences_power())
            gfx_fill_rect(line.x+13, line.y+10, 5, 5, ink);
        gfx_text(line.x+31, line.y+5, plans[i], ink);
    }
    footer(r, "power", "Power settings...", POWER_SETTINGS);
}

static void memory(rect_t r)
{
    unsigned used, total;
    shell_memory_usage(&used, &total);
    unsigned percent = total ? used*100/total : 0;
    char text[42];
    title(r, ICON_MEMORY, "Memory");
    ksnprintf(text, sizeof(text), "%u%% used", percent);
    right(r, 9, text, COLOR_TEXT);
    widget_panel(rect_make(r.x+12, r.y+35, r.w-24, 18), COLOR_PANEL_LIGHT, COLOR_BORDER);
    for (int i = 0; i < 16; i++) {
        int step = (r.w-28)*i/16;
        color_t color = i*100 < (int)percent*16 ? (percent >= 90 ? COLOR_DANGER : COLOR_OK) :
                        desktop_colors->recess;
        gfx_fill_rect(r.x+15+step, r.y+38, 11, 12, color);
    }
    ksnprintf(text, sizeof(text), "%u / %u KiB free", total-used, total);
    gfx_text(r.x+12, r.y+63, text, COLOR_TEXT);
    footer(r, "taskmgr", "Task Manager...", TASKS);
}

static void arrow(rect_t r, bool more)
{
    if (page)
        button(rect_make(r.x+r.w-63, r.y+5, 25, 22), "<", PREV, 0);
    if (more)
        button(rect_make(r.x+r.w-34, r.y+5, 25, 22), ">", NEXT, 0);
}

#ifdef CIEL_RING3_DESKTOP
#include <ciel/api.h>
#include <uapi/ciel/disk.h>

static ciel_disk_info_t removable_disks[3];

static bool is_removable_disk(const ciel_disk_info_t *d)
{
    if (!d->mount[0] || (d->flags & CIEL_DISK_PROTECTED))
        return false;
    return !strncmp(d->name, "usb", 3) || !strncmp(d->name, "sd", 2);
}

static void drives(rect_t r)
{
    widget_icon_name(r.x+12, r.y+9, 16, "usb");
    gfx_text(r.x+36, r.y+9, "Removable drives", COLOR_TEXT);
    divider(r, r.y+31);
    int count = 0;
    for (unsigned idx = 0; idx < 64; idx++) {
        ciel_disk_info_t info = { .index = idx };
        if (ciel_ioctl(0, CIEL_IOCTL_DISK_LIST, (unsigned)(uintptr_t)&info) != 1)
            break;
        if (!is_removable_disk(&info))
            continue;
        int i = count++ - page * 3;
        if (i < 0 || i >= 3)
            continue;
        removable_disks[i] = info;
        volumes[i].registration = info.device;
        strlcpy(volumes[i].name, info.mount, sizeof(volumes[i].name));
        rect_t line = rect_make(r.x+6, r.y+36+i*27, r.w-100, 25);
        color_t ink = row(line, OPEN, i);
        widget_icon(line.x+5, line.y+4, 16, ICON_DRIVE);
        gfx_text_n(line.x+28, line.y+5, info.mount, 19, ink);
        button(rect_make(r.x+r.w-91, line.y, 82, 24), "Unmount", UNMOUNT, i);
    }
    if (!count)
        gfx_text(r.x+14, r.y+65, "No USB or SD volumes mounted", COLOR_TEXT_DIM);
    arrow(r, count > (page+1)*3);
    footer(r, "drive", "Disk Manager...", DISKS);
}

static void drive_action(unsigned i, bool unmount)
{
    for (unsigned idx = 0; idx < 64; idx++) {
        ciel_disk_info_t info = { .index = idx };
        if (ciel_ioctl(0, CIEL_IOCTL_DISK_LIST, (unsigned)(uintptr_t)&info) != 1)
            break;
        if (!is_removable_disk(&info) || strcmp(info.mount, volumes[i].name) ||
            info.device != volumes[i].registration)
            continue;
        if (unmount) {
            ciel_disk_request_t req;
            memset(&req, 0, sizeof(req));
            req.target = info;
            req.action = CIEL_DISK_UNMOUNT;
            int res = ciel_ioctl(0, CIEL_IOCTL_DISK_APPLY, (unsigned)(uintptr_t)&req);
            desktop_notify("%s", res ? "Unmount failed" : "Volume unmounted");
        } else {
            char path[FS_PATH_MAX];
            path_join("/volumes", info.mount, path, sizeof(path));
            shell_open_path(path);
        }
        return;
    }
    desktop_notify("Volume no longer available");
}
#else
/* Resolve mounts again on click. An unplugged drive must not leave a stale
 * vnode or turn an unmount into an action on a replacement device. */
static mount_t *removable(fs_node_t *node)
{
    mount_t *m = node->vnode.mount;
    if (!m || !m->device || m->private_profile)
        return NULL;
    block_device_t *d = m->device->parent ?: m->device;
    if (d->protected_disk || d->removed || (strncmp(d->name, "usb", 3) && strncmp(d->name, "sd", 2)))
        return NULL;
    return m;
}

static void drives(rect_t r)
{
    widget_icon_name(r.x+12, r.y+9, 16, "usb");
    gfx_text(r.x+36, r.y+9, "Removable drives", COLOR_TEXT);
    divider(r, r.y+31);
    fs_node_t *root = fs_child(fs_root(), "volumes");
    int count = 0;
    for (fs_node_t *n = root ? root->children : NULL; n; n = n->next) {
        mount_t *m = removable(n);
        if (!m)
            continue;
        int i = count++ - page*3;
        if (i < 0 || i >= 3)
            continue;
        volumes[i].registration = (m->device->parent ?: m->device)->registration;
        strlcpy(volumes[i].name, n->name, sizeof(volumes[i].name));
        rect_t line = rect_make(r.x+6, r.y+36+i*27, r.w-100, 25);
        color_t ink = row(line, OPEN, i);
        widget_icon(line.x+5, line.y+4, 16, ICON_DRIVE);
        gfx_text_n(line.x+28, line.y+5, n->name, 19, ink);
        button(rect_make(r.x+r.w-91, line.y, 82, 24), "Unmount", UNMOUNT, i);
    }
    if (!count)
        gfx_text(r.x+14, r.y+65, "No USB or SD volumes mounted", COLOR_TEXT_DIM);
    arrow(r, count > (page+1)*3);
    footer(r, "drive", "Disk Manager...", DISKS);
}

static void drive_action(unsigned i, bool unmount)
{
    fs_node_t *root = fs_child(fs_root(), "volumes");
    for (fs_node_t *n = root ? root->children : NULL; n; n = n->next) {
        mount_t *m = removable(n);
        if (!m || strcmp(n->name, volumes[i].name) ||
            (m->device->parent ?: m->device)->registration != volumes[i].registration)
            continue;
        if (unmount) {
            fs_result_t result = storage_unmount(m);
            desktop_notify("%s", result ? fs_strerror(result) : "Volume unmounted");
        } else {
            char path[FS_PATH_MAX];
            path_join("/volumes", n->name, path, sizeof(path));
            shell_open_path(path);
        }
        return;
    }
    desktop_notify("Volume no longer available");
}
#endif

static void ssid(char name[33], const uint8_t *s, unsigned n)
{
    for (unsigned i = 0; i < n; i++)
        name[i] = s[i] >= 32 && s[i] < 127 ? s[i] : '?';
    name[n] = 0;
}

static void network(rect_t r)
{
    ciel_wifi_status_t s;
    bool wireless = wifi_status(&s);
    bool online = net_available() && net_config()->configured;
    char addr[20] = "";
    if (online)
        net_format_address(net_config()->address, addr, sizeof(addr));
    title(r, online && !wireless ? ICON_NETWORK : ICON_NETWORK_OFF, "Ethernet");
    right(r, 9, wireless || !net_available() ? "Unavailable" :
          online ? addr : "No address", COLOR_TEXT_DIM);
    divider(r, r.y+31);
    if (!wireless) {
        widget_icon(r.x+12, r.y+43, 16, ICON_NETWORK_OFF);
        gfx_text(r.x+36, r.y+43, "Wi-Fi", COLOR_TEXT);
        right(r, 43, "No adapter", COLOR_TEXT_DIM);
    } else {
        static const char *const state[] = {
            "Disconnected", "Searching...", "Authenticating...", "Associating...",
            "Checking key...", "Connected", "Not found", "Security mismatch",
            "Refused", "Timed out", "No entropy", "Link lost"
        };
        bool joining = s.state >= WIFI_FINDING && s.state < WIFI_UP;
        bool up = s.state == WIFI_UP;
        gfx_text(r.x+12, r.y+42, "Wi-Fi", COLOR_TEXT);
        gfx_text(r.x+70, r.y+42, state[s.state], COLOR_TEXT_DIM);
        if (joining || up)
            button(rect_make(r.x+r.w-99, r.y+37, 90, 24), up ? "Disconnect" : "Cancel", LEAVE, 0);
        else
            button(rect_make(r.x+r.w-84, r.y+37, 75, 24), "Refresh", SCAN, 0);
        widget_panel(rect_make(r.x+8, r.y+66, r.w-16, 112), desktop_colors->ui.surface, COLOR_BORDER);
        char name[33];
        if (up || (joining && s.length)) {
            ssid(name, s.ssid, s.length);
            widget_icon(r.x+18, r.y+79, 16, ICON_NETWORK);
            gfx_text_n(r.x+42, r.y+79, name, 29, COLOR_TEXT);
            gfx_text(r.x+18, r.y+107, online ? addr : up ? "No IPv4 address" :
                     "Connecting...", COLOR_TEXT_DIM);
            char channel[20];
            ksnprintf(channel, sizeof(channel), "Channel %u", s.channel);
            gfx_text(r.x+18, r.y+139, channel, COLOR_TEXT_DIM);
        } else {
            static const char *const sec[] = {"Open", "WPA2", "WEP", "WPA", "Other"};
            int i = 0;
            for (; i < 4 && wifi_result(page*4+i, &rows[i]); i++) {
                wifi_ap_t *ap = rows+i;
                ssid(name, ap->ssid, ap->length);
                rect_t line = rect_make(r.x+10, r.y+68+i*27, r.w-20, 27);
                color_t ink = ap->security == WIFI_OTHER ? COLOR_TEXT_DIM : row(line, JOIN, i);
                if (ap->security)
                    widget_icon_name(line.x+5, line.y+5, 16, "lock");
                gfx_text_n(line.x+28, line.y+6, name, 23, ink);
                right(r, line.y-r.y+6, sec[ap->security], ink);
            }
            if (!i)
                gfx_text(r.x+20, r.y+110, joining ? "Listening for networks..." : "No networks found", COLOR_TEXT_DIM);
            wifi_ap_t more;
            if (page)
                button(rect_make(r.x+r.w-65, r.y+189, 26, 24), "<", PREV, 0);
            if (wifi_result(page*4+4, &more))
                button(rect_make(r.x+r.w-34, r.y+189, 26, 24), ">", NEXT, 0);
        }
    }
    divider(r, r.y+r.h-35);
    rect_t link = rect_make(r.x+6, r.y+r.h-30, 210, 25);
    color_t ink = row(link, NETWORK, 0);
    widget_icon(link.x+5, link.y+4, 16, ICON_SETTINGS);
    gfx_text(link.x+30, link.y+5, "Network settings...", ink);
}

static void connect(const wifi_ap_t *ap)
{
    /* Six bits per character fit even a binary 32-byte SSID in the
     * 63-byte Settings instance key. This is one literal argv element. */
    char arg[CIEL_NAME_MAX] = "wifi:0:";
    arg[5] += ap->security;
    unsigned bits = 0, acc = 0, n = 7;
    for (unsigned i = 0; i < ap->length; i++) {
        acc = (acc << 8) | ap->ssid[i];
        bits += 8;
        while (bits >= 6) {
            bits -= 6;
            arg[n++] = '0' + ((acc >> bits) & 63);
        }
    }
    if (bits)
        arg[n] = '0' + ((acc << (6-bits)) & 63);
    shell_launch_settings(arg);
}

static void more(rect_t r)
{
    int n = 0;
    for (unsigned i = TRAY_APP; i < TRAY_COUNT; i++) {
        if (!shell_tray_exists(i) || shell_tray_item_rect(i).w)
            continue;
        rect_t box = rect_make(r.x+8+28*(n%7), r.y+8+32*(n/7), 26, 26);
        if (hit(box, MORE, i))
            shell_draw_glossy_pill(box, COLOR_PANEL_LIGHT, desktop_colors->bar_middle,
                                   desktop_colors->gloss, COLOR_ACCENT_DARK);
        shell_tray_icon(i, box);
        n++;
    }
    const char *label = hot >= 0 && hot < n ? shell_tray_label(hits[hot].arg) : "Hidden icons";
    gfx_text_n(r.x+10, r.y+r.h-57, label, 24, COLOR_TEXT_DIM);
    footer(r, "settings", "Customize...", SETTINGS);
}

void shell_draw_indicator(tray_item_t item, rect_t r)
{
    n_hits = 0;
    widget_panel(r, COLOR_PANEL, desktop_colors->frame);
    gfx_rect(r.x+1, r.y+1, r.w-2, r.h-2, COLOR_PANEL_LIGHT);
    gfx_gradient_v(r.x+2, r.y+2, r.w-4, r.h-4, COLOR_PANEL_LIGHT, COLOR_PANEL);
    switch (item) {
    case TRAY_BATTERY: battery(r); break;
    case TRAY_VOLUME: sound(r); break;
    case TRAY_MEMORY: memory(r); break;
    case TRAY_NETWORK: network(r); break;
    case TRAY_LAYOUT: language(r); break;
    case TRAY_DRIVES: drives(r); break;
    case TRAY_CLOCK:
        shell_draw_calendar(rect_make(r.x, r.y, r.w, r.h-34));
        footer(r, "clock", "Date and time...", DATE);
        break;
    default: more(r); break;
    }
}

static void level(int v)
{
    audio_set_volume(CLAMP(v, 0, 100));
    if (v > 0)
        audio_set_muted(false);
    preferences_audio_changed();
    shell_damage.popup = shell_damage.taskbar = true;
}

static void activate(hit_t h)
{
    if (h.action == MUTE) {
        audio_set_muted(!audio_is_muted());
        preferences_audio_changed();
    } else if (h.action == NEXT || h.action == PREV) {
        page += h.action == NEXT ? 1 : -1;
        hot = -1;
    } else if (h.action == SCAN || h.action == LEAVE) {
        if (h.action == SCAN)
            wifi_scan();
        else
            wifi_request(NULL);
        page = 0;
        hot = -1;
    } else if (h.action != VOLUME) {
        shell_popup_close();
        switch (h.action) {
        case PLAN: preferences_set_power(h.arg); break;
        case POWER_SETTINGS: shell_launch_settings("power"); break;
        case SETTINGS: shell_launch_settings("taskbar"); break;
        case SOUND: shell_launch_settings("sounds"); break;
        case LAYOUT: shell_launch_settings("keyboard"); break;
        case NETWORK: shell_launch_settings("network"); break;
        case DATE: shell_launch_settings("datetime"); break;
        case DISKS: shell_launch_id("org.ciel.diskman"); break;
        case TASKS: shell_launch_id(APP_TASKMGR); break;
        case LANGUAGE:
            keyboard_set_layout(h.arg);
            preferences_set(PREF_KEYBOARD, h.arg);
            break;
        case OPEN: case UNMOUNT: drive_action(h.arg, h.action == UNMOUNT); break;
        case MORE: shell_tray_activate(h.arg, shell_tray_item_rect(TRAY_MORE), MOUSE_LEFT); break;
        case JOIN: connect(rows+h.arg); break;
        default: break;
        }
    }
    shell_damage.taskbar = true;
    shell_damage.popup = shell_tray_active() != TRAY_COUNT;
}

bool shell_indicator_mouse(const mouse_event_t *ev, rect_t r)
{
    int i = -1;
    for (int j = 0; j < n_hits; j++)
        if (rect_contains(hits[j].r, ev->x, ev->y))
            i = j;
    if (i != hot) {
        hot = i;
        shell_damage.popup = true;
    }
    if (sliding || (i >= 0 && hits[i].action == VOLUME && (ev->pressed & MOUSE_LEFT))) {
        sliding = ev->buttons & MOUSE_LEFT;
        level((ev->x - r.x - 17) * 100 / (r.w - 34));
        return true;
    }
    if (!rect_contains(r, ev->x, ev->y))
        return false;
    if (ev->wheel && shell_tray_active() == TRAY_VOLUME && audio_available())
        level((int)audio_get_volume()+ev->wheel*5);
    if (i >= 0 && (ev->pressed & MOUSE_RIGHT) && hits[i].action == MORE)
        shell_open_indicator_menu(hits[i].arg, ev->x, ev->y);
    else if (i >= 0 && (ev->pressed & MOUSE_LEFT))
        activate(hits[i]);
    return true;
}

bool shell_indicator_key(const key_event_t *key)
{
    if (shell_tray_active() == TRAY_VOLUME && audio_available() &&
        (key->code == KEY_LEFT || key->code == KEY_RIGHT)) {
        level((int)audio_get_volume() + (key->code == KEY_LEFT ? -5 : 5));
        return true;
    }
    if (!n_hits)
        return false;
    if (key->code == KEY_ENTER || key->ch == ' ') {
        if (hot >= 0 && hot < n_hits)
            activate(hits[hot]);
        return true;
    }
    if (key->code == KEY_UP || key->code == KEY_LEFT)
        hot = hot <= 0 ? n_hits-1 : hot-1;
    else if (key->code == KEY_DOWN || key->code == KEY_RIGHT || key->code == KEY_TAB)
        hot = (hot+1)%n_hits;
    else
        return false;
    shell_damage.popup = true;
    return true;
}
