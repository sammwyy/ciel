#include <ciel/crypto.h>
#include <ciel/string.h>
#include <ciel/widgets.h>
#include <ciel/wifi.h>
#include <crypto.h>
#include "panel.h"

static ciel_widget_view_t view;
static ciel_input_edit_t edit;
static ciel_wifi_join_t join;
static char name[33], pass[64];
static const char *error;
static bool waiting;

static int digit(char c)
{
    if (c >= '0' && c <= '9')
        return c-'0';
    c |= 32;
    return c >= 'a' && c <= 'f' ? c-'a'+10 : -1;
}

static bool decode(uint8_t *dst, const char *hex, unsigned bytes)
{
    for (unsigned i = 0; i < bytes; i++) {
        int a = digit(hex[2*i]), b = digit(hex[2*i+1]);
        if (a < 0 || b < 0)
            return false;
        dst[i] = a*16 + b;
    }
    return true;
}

static ciel_box_t field(void)
{
    return (ciel_box_t){14, 83, view.width-28, 26};
}

static void paint(ciel_widget_view_t *v, ciel_canvas_t *c, void *unused)
{
    (void)unused;
    static const char *const modes[] = {
        "Open network - not encrypted", "WPA2 Personal (AES)",
        "WEP - insecure", "WPA Personal (TKIP) - insecure"
    };
    const ciel_gui_theme_t *t = c->theme;
    int w = v->width, h = v->height;
    ciel_canvas_icon(c, join.security ? "lock" : "network", 14, 13, 32);
    ciel_canvas_text(c, 56, 11, w-68, name, t->foreground);
    ciel_canvas_text(c, 56, 31, w-68, modes[join.security],
                     join.security == WIFI_WPA2_PSK ? t->muted : t->danger);
    if (waiting)
        ciel_canvas_text(c, 14, 79, w-28, "Connecting...", t->foreground);
    else if (join.security) {
        ciel_canvas_text(c, 14, 60, w-28, join.security == WIFI_WEP ?
                         "Key 0 (10 or 26 hex digits)" : "Password (8-63 characters)", t->foreground);
        char mask[64];
        unsigned n = strlen(pass);
        memset(mask, '*', n);
        mask[n] = 0;
        ciel_canvas_input(c, field(), mask, &edit, true);
    } else
        ciel_canvas_text(c, 14, 76, w-28, "Connect without a password?", t->foreground);
    if (error)
        ciel_canvas_text(c, 14, 118, w-28, error, t->danger);
    if (!waiting)
        ciel_canvas_button(c, w-196, h-39, 87, 27, "Connect", true);
    ciel_canvas_button(c, w-100, h-39, 87, 27, "Cancel", false);
}

static void submit(void)
{
    unsigned n = strlen(pass);
    bool ok = true;
    if (join.security == WIFI_WEP) {
        join.wep_bytes = n/2;
        ok = (n == 10 || n == 26) && decode(join.pmk, pass, n/2);
    } else if (join.security)
        ok = n >= 8 && !pbkdf2_sha1(pass, n, join.ssid, join.length, 4096, join.pmk, 32);
    int result = ok ? ciel_ioctl(0, CIEL_IOCTL_WIFI_JOIN, (uintptr_t)&join) : -1;
    ciel_secret_clear(join.pmk, sizeof(join.pmk));
    ciel_secret_clear(pass, sizeof(pass));
    edit = (ciel_input_edit_t){0};
    if (result)
        error = ok ? "Adapter busy or unavailable" : "Check the key and try again";
    else {
        error = NULL;
        waiting = true;
        ciel_gui_timer(view.handle, 200);
    }
}

int wireless_dialog(const char *network)
{
    size_t n = strlen(network);
    if (n < 4 || n > 45 || (n-2)%4 == 1 || network[1] != ':' ||
        network[0] < '0' || network[0] > '0'+WIFI_WPA)
        return 2;
    join.security = network[0]-'0';
    unsigned bits = 0, acc = 0;
    for (size_t i = 2; i < n; i++) {
        unsigned v = network[i]-'0';
        if (v >= 64)
            return 2;
        acc = (acc << 6) | v;
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            join.ssid[join.length++] = acc >> bits;
        }
    }
    for (unsigned i = 0; i < join.length; i++)
        name[i] = join.ssid[i] >= 32 && join.ssid[i] < 127 ? join.ssid[i] : '?';
    if (ciel_widget_open(&view, "Connect to Wi-Fi", 364, 212) < 0)
        return 1;
    ciel_ioctl(0, CIEL_IOCTL_WINDOW_DIALOG, (uintptr_t)"network");
    view.on_paint = paint;
    ciel_gui_event_t e;
    while (ciel_widget_pump(&view, &e) == 1) {
        bool key = e.type == CIEL_GUI_KEY;
        int x = e.x - (int)view.width, y = e.y - (int)view.height;
        bool click = e.type == CIEL_GUI_MOUSE && (e.code & CIEL_GUI_MOUSE_LEFT) &&
                     y >= -39 && y < -12;
        if (e.type == CIEL_GUI_CLOSE || (key && e.code == CIEL_KEY_ESCAPE) ||
            (click && x >= -100 && x < -13)) {
            if (waiting)
                ciel_ioctl(0, CIEL_IOCTL_WIFI_LEAVE, 0);
            break;
        }
        if (waiting) {
            if (e.type != CIEL_GUI_TIMER)
                continue;
            ciel_wifi_status_t s;
            if (ciel_ioctl(0, CIEL_IOCTL_WIFI_STATUS, (uintptr_t)&s))
                break;
            if (s.state == WIFI_UP)
                break;
            if (s.state > WIFI_IDLE && s.state < WIFI_UP)
                continue;
            ciel_gui_timer(view.handle, 0);
            waiting = false;
            error = s.state == WIFI_NO_ENTROPY ? "Random source unavailable" :
                    s.state == WIFI_NOT_FOUND ? "Network not found" :
                    s.state == WIFI_MISMATCH ? "Network security changed" :
                    "Could not connect. Check the network key.";
        } else if ((key && e.code == CIEL_KEY_ENTER) || (click && x >= -196 && x < -109))
            submit();
        else if (join.security && !(key && (e.mods & CIEL_MOD_CTRL) && (e.ch | 32) != 'a')) {
            ciel_input_event(&edit, field(), pass, sizeof(pass), &e);
            if (key)
                error = NULL;
        }
        view.dirty = true;
    }
    ciel_secret_clear(pass, sizeof(pass));
    ciel_secret_clear(&join, sizeof(join));
    ciel_widget_close(&view);
    return 0;
}
