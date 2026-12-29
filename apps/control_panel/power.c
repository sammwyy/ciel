#include "power.h"
#include <ciel/string.h>

static ciel_battery_t battery;
static ciel_panel_t panel;
static int plan, saved;
static ciel_idle_t idle, original;

static bool idle_changed(void)
{
    return idle.start != original.start || idle.sleep != original.sleep ||
           idle.saver != original.saver;
}

void power_refresh(void)
{
    ciel_battery_status(&battery);
    ciel_ioctl(0, CIEL_IOCTL_PANEL_GET, (uintptr_t)&panel);
    if (!idle_changed() && !ciel_ioctl(0, CIEL_IOCTL_IDLE_GET, (uintptr_t)&original))
        idle = original;
    int current = ciel_ioctl(0, CIEL_IOCTL_POWER_GET, 0);
    if (current >= 0 && current < CIEL_POWER_COUNT) {
        if (plan == saved)
            plan = current;
        saved = current;
    }
}

bool power_changed(void)
{
    return plan != saved || idle_changed();
}

bool power_apply(void)
{
    if (plan != saved && ciel_ioctl(0, CIEL_IOCTL_POWER_SET, plan))
        return false;
    saved = plan;
    if (idle_changed() && ciel_ioctl(0, CIEL_IOCTL_IDLE_SET, (uintptr_t)&idle))
        return false;
    original = idle;
    return true;
}

static void delay_row(ciel_canvas_t *c, int x, int y, unsigned value, bool sleep)
{
    char text[24] = "", number[11];
    if (value == CIEL_IDLE_NEVER)
        ciel_strlcpy(text, "Never", sizeof(text));
    else {
        if (!value)
            ciel_strlcpy(text, "Plan ", sizeof(text));
        ciel_u32(number, ciel_idle_minutes(plan, value, sleep));
        ciel_strlcpy(text + strlen(text), number, sizeof(text) - strlen(text));
        ciel_strlcpy(text + strlen(text), " min", sizeof(text) - strlen(text));
    }
    ciel_canvas_text(c, x, y+5, 134, sleep ? "Display sleep" : "Start saver", c->theme->foreground);
    ciel_canvas_button(c, x+138, y, 26, 25, "<", false);
    ciel_canvas_text(c, x+174, y+5, 106, text, c->theme->foreground);
    ciel_canvas_button(c, x+280, y, 26, 25, ">", false);
}

void power_paint(ciel_canvas_t *c, int x, int w)
{
    const ciel_gui_theme_t *t = c->theme;
    unsigned flags = battery.flags;
    const char *state = !battery.packs ? "No battery detected" :
                        flags & CIEL_BATTERY_CHARGING ? "Charging" :
                        flags & CIEL_BATTERY_DISCHARGING ? "On battery" :
                        flags & CIEL_AC_ONLINE ? "Plugged in, not charging" : "Not charging";
    ciel_canvas_icon(c, "power", x, 49, 32);
    ciel_canvas_text(c, x+44, 55, w-100, state, t->foreground);
    if (flags & CIEL_BATTERY_LEVEL) {
        char s[12];
        ciel_u32(s, battery.percent);
        ciel_strlcpy(s + strlen(s), "%", 2);
        ciel_canvas_text(c, x+w-40, 55, 40, s, t->foreground);
        ciel_canvas_frame(c, x+44, 76, w-44, 8, t->border);
        ciel_canvas_fill(c, x+46, 78, (w-48)*battery.percent/100, 4,
                         battery.percent <= 15 ? t->danger : t->accent);
    }
    static const char *const names[] = {"Power saver", "Balanced", "Performance"};
    static const char *const details[] = {
        "Desktop limit of 30 fps",
        "45 fps on battery, 60 fps on external power",
        "Desktop limit of 60 fps"
    };
    ciel_canvas_text(c, x, 92, w, "Power plan", t->foreground);
    int step = (w+6)/3;
    for (int i = 0; i < CIEL_POWER_COUNT; i++)
        ciel_canvas_button(c, x+i*step, 112, step-6, 28, names[i], i == plan);
    ciel_canvas_text(c, x, 145, w, details[plan], t->muted);
    ciel_canvas_fill(c, x, 168, w, 1, t->border);
    ciel_canvas_text(c, x, 182, 132, "Screen saver", t->foreground);
    ciel_canvas_button(c, x+138, 176, 81, 26, "Pipes", idle.saver == CIEL_SAVER_PIPES);
    ciel_canvas_button(c, x+224, 176, 82, 26, "Ciel", idle.saver == CIEL_SAVER_LOGO);
    ciel_canvas_button(c, x+314, 176, w-314, 26, "Preview", false);
    delay_row(c, x, 208, idle.start, false);
    delay_row(c, x, 240, idle.sleep, true);
    ciel_canvas_button(c, x+314, 240, w-314, 25, "Sleep now", false);
    ciel_canvas_text(c, x, 276, w, "At 5% on battery, Ciel shuts down after 20 s.", t->muted);
    if (panel.levels) {
        char level[12] = "?";
        if (panel.brightness)
            ciel_u32(level, panel.brightness);
        ciel_canvas_text(c, x, 302, 104, "Brightness", t->foreground);
        ciel_canvas_button(c, x+106, 297, 26, 25, "-", false);
        ciel_canvas_text(c, x+140, 302, 25, level, t->foreground);
        ciel_canvas_button(c, x+168, 297, 26, 25, "+", false);
    }
    if (panel.lid)
        ciel_canvas_text(c, x+202, 302, 98, panel.lid == CIEL_LID_OPEN ? "Lid open" :
                         "Lid closed", t->muted);
    unsigned hottest = 0;
    for (unsigned i = 0; i < 4; i++)
        if (panel.temperature[i] > hottest)
            hottest = panel.temperature[i];
    if (hottest) {
        char text[20] = "Max ";
        int degrees = (int)(hottest + 5) / 10 - 273;
        if (degrees < 0)
            text[4] = '-';
        ciel_u32(text + strlen(text), degrees < 0 ? -degrees : degrees);
        ciel_strlcpy(text + strlen(text), " C", 3);
        ciel_canvas_text(c, x+302, 302, w-302, text, t->muted);
    }
}

static void brightness(int step)
{
    int level = (int)panel.brightness + step;
    if (panel.brightness && level > 0 && level <= (int)panel.levels &&
        !ciel_ioctl(0, CIEL_IOCTL_BRIGHTNESS, level))
        panel.brightness = level;
}

static void adjust(uint32_t *delay, bool forward)
{
    static const unsigned choices[] = {CIEL_IDLE_PLAN, 1, 2, 3, 5, 10, 15, 30, 60, CIEL_IDLE_NEVER};
    unsigned n = sizeof(choices)/sizeof(*choices), i = 0;
    while (i < n && choices[i] < *delay)
        i++;
    *delay = choices[(i + (forward ? 1 : n-1)) % n];
}

void power_event(ciel_gui_event_t e, int w)
{
    int x = e.x-22, y = e.y;
    if (e.type == CIEL_GUI_KEY) {
        if (e.code == CIEL_KEY_LEFT || e.code == CIEL_KEY_RIGHT)
            plan = (plan + (e.code == CIEL_KEY_LEFT ? 2 : 1)) % CIEL_POWER_COUNT;
        else if (e.ch == '-' || e.ch == '+' || e.ch == '=')
            brightness(e.ch == '-' ? -1 : 1);
        else if (e.ch == 'c')
            idle.saver = !idle.saver;
        else if (e.ch == 'p' || e.ch == 's')
            ciel_ioctl(0, CIEL_IOCTL_IDLE_PREVIEW, e.ch == 'p' ? idle.saver : CIEL_SCREEN_OFF);
        else if (e.ch == '1' || e.ch == '2')
            adjust(e.ch == '1' ? &idle.start : &idle.sleep, !(e.mods & CIEL_MOD_SHIFT));
    } else if (y >= 297 && y < 322) {
        if ((x >= 106 && x < 132) || (x >= 168 && x < 194))
            brightness(x < 132 ? -1 : 1);
    } else if (y >= 112 && y < 140) {
        int step = (w+6)/3;
        if (x >= 0 && x / step < CIEL_POWER_COUNT && x % step < step-6)
            plan = x / step;
    } else if (y >= 176 && y < 202) {
        if (x >= 138 && x < 219)
            idle.saver = CIEL_SAVER_PIPES;
        else if (x >= 224 && x < 306)
            idle.saver = CIEL_SAVER_LOGO;
        else if (x >= 314)
            ciel_ioctl(0, CIEL_IOCTL_IDLE_PREVIEW, idle.saver);
    } else if (y >= 240 && y < 265 && x >= 314)
        ciel_ioctl(0, CIEL_IOCTL_IDLE_PREVIEW, CIEL_SCREEN_OFF);
    else if ((x >= 138 && x < 164) || (x >= 280 && x < 306)) {
        if (y >= 208 && y < 233)
            adjust(&idle.start, x >= 280);
        if (y >= 240 && y < 265)
            adjust(&idle.sleep, x >= 280);
    }
}
