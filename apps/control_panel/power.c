#include "power.h"
#include <ciel/string.h>

static ciel_battery_t battery;
static int plan, saved;

void power_refresh(void)
{
    ciel_battery_status(&battery);
    int current = ciel_ioctl(0, CIEL_IOCTL_POWER_GET, 0);
    if (current >= 0 && current < CIEL_POWER_COUNT) {
        if (plan == saved)
            plan = current;
        saved = current;
    }
}

bool power_changed(void)
{
    return plan != saved;
}

bool power_apply(void)
{
    if (plan != saved && ciel_ioctl(0, CIEL_IOCTL_POWER_SET, plan))
        return false;
    saved = plan;
    return true;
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
    ciel_canvas_text(c, x, 101, w, "Power plan", t->foreground);
    int step = (w+6)/3;
    for (int i = 0; i < CIEL_POWER_COUNT; i++)
        ciel_canvas_button(c, x+i*step, 124, step-6, 28, names[i], i == plan);
    ciel_canvas_text(c, x, 161, w, details[plan], t->muted);
    ciel_canvas_text(c, x, 196, w, "At 5% on battery, Ciel shuts down after 20 s.", t->foreground);
}

void power_event(ciel_gui_event_t e, int w)
{
    if (e.type == CIEL_GUI_KEY) {
        if (e.code == CIEL_KEY_LEFT || e.code == CIEL_KEY_RIGHT)
            plan = (plan + (e.code == CIEL_KEY_LEFT ? 2 : 1)) % CIEL_POWER_COUNT;
    } else if (e.y >= 124 && e.y < 152) {
        int step = (w+6)/3, dx = e.x-22;
        if (dx >= 0 && dx / step < CIEL_POWER_COUNT && dx % step < step-6)
            plan = dx / step;
    }
}
