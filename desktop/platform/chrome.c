/* Ring-3 icon and chrome drawing via CIEL_SYS_ICON (zero duplicate atlas). */
#include <ciel/api.h>
#include <ciel/compositor.h>
#include <ciel/gfx/graphics.h>
#include <ciel/kernel.h>
#include <ciel/lib/string.h>
#include <ciel/mm/heap.h>
#include <ciel/window_manager.h>

typedef struct {
    char name[CIEL_ICON_KEY_MAX];
    int size;
    uint32_t pixels[];
} r3_icon_cache_t;

static r3_icon_cache_t *cache[24];
static unsigned cache_count;

void icon_cache_clear(void)
{
    while (cache_count)
        kfree(cache[--cache_count]);
}

static const uint32_t *fetch_icon(const char *name, int size)
{
    if (!name || size < 8 || size > 64 || strlen(name) >= CIEL_ICON_KEY_MAX)
        return NULL;
    for (unsigned i = 0; i < cache_count; i++) {
        if (cache[i]->size == size && !strcmp(cache[i]->name, name)) {
            r3_icon_cache_t *hit = cache[i];
            if (i) {
                memmove(cache + 1, cache, i * sizeof(*cache));
                cache[0] = hit;
            }
            return hit->pixels;
        }
    }
    size_t bytes = (size_t)size * (size_t)size * sizeof(uint32_t);
    r3_icon_cache_t *entry = kmalloc(sizeof(*entry) + bytes);
    if (!entry)
        return NULL;
    if (ciel_icon(name, (unsigned)size, entry->pixels) < 0) {
        kfree(entry);
        return NULL;
    }
    strlcpy(entry->name, name, sizeof(entry->name));
    entry->size = size;
    if (cache_count == ARRAY_SIZE(cache))
        kfree(cache[--cache_count]);
    memmove(cache + 1, cache, cache_count * sizeof(*cache));
    cache[0] = entry;
    cache_count++;
    return entry->pixels;
}

bool icon_render(const char *name, int size, uint32_t *out)
{
    if (!name || size <= 0 || !out)
        return false;
    const uint32_t *px = fetch_icon(name, size);
    if (px) {
        memcpy(out, px, (size_t)size * (size_t)size * sizeof(uint32_t));
        return true;
    }
    return ciel_icon(name, (unsigned)size, out) == 0;
}

bool widget_icon_name(int x, int y, int size, const char *name)
{
    if (!name || size <= 0 || !gfx_active())
        return false;
    const uint32_t *pixels = fetch_icon(name, size);
    if (!pixels)
        return false;
    gfx_blit_image(rect_make(x, y, size, size), pixels, size, size);
    return true;
}

static const char *widget_icon_resource(icon_t icon)
{
    static const char *const names[ICON_COUNT] = {
        [ICON_TERMINAL] = "terminal",       [ICON_FOLDER] = "folder",
        [ICON_FILE] = "file",               [ICON_INFO] = "info",
        [ICON_CHIP] = "chip",               [ICON_POWER] = "power",
        [ICON_RESTART] = "restart",         [ICON_EDITOR] = "editor",
        [ICON_CIEL] = "ciel",               [ICON_BACK] = "back",
        [ICON_FORWARD] = "forward",         [ICON_UP] = "up",
        [ICON_HOME] = "home",               [ICON_DRIVE] = "drive",
        [ICON_REFRESH] = "refresh",         [ICON_SAVE] = "save",
        [ICON_NEW] = "new",                 [ICON_UNDO] = "undo",
        [ICON_REDO] = "redo",               [ICON_PLAY] = "play",
        [ICON_PAUSE] = "pause",             [ICON_VOLUME] = "volume",
        [ICON_VOLUME_MUTE] = "volume_mute", [ICON_NETWORK] = "network",
        [ICON_NETWORK_OFF] = "network_off", [ICON_MEMORY] = "memory",
        [ICON_SETTINGS] = "settings",       [ICON_TASKMGR] = "taskmgr",
        [ICON_COMPUTER] = "computer",       [ICON_APP] = "app",
        [ICON_MENU_FOLDER] = "menu_folder", [ICON_MUSIC] = "music",
        [ICON_IMAGE] = "image",             [ICON_CALCULATOR] = "calculator",
        [ICON_CALENDAR] = "calendar",       [ICON_CLOCK] = "clock",
        [ICON_DESKTOP] = "desktop",         [ICON_LOGOUT] = "logout",
        [ICON_USER] = "user",               [ICON_WARNING] = "warning",
        [ICON_ERROR] = "error",
    };
    return icon >= 0 && icon < ICON_COUNT ? names[icon] : NULL;
}

void widget_icon(int x, int y, int size, icon_t icon)
{
    const char *name = widget_icon_resource(icon);
    if (name)
        (void)widget_icon_name(x, y, size, name);
}

void widget_panel(rect_t r, color_t fill, color_t border)
{
    gfx_fill_rect(r.x, r.y, r.w, r.h, fill);
    gfx_bevel(r.x + 1, r.y + 1, r.w - 2, r.h - 2, COLOR_PANEL_LIGHT,
              desktop_colors->inactive);
    gfx_rect(r.x, r.y, r.w, r.h, border);
}

void widget_text_centered(rect_t r, const char *text, color_t color)
{
    int tw = gfx_text_width(text);
    gfx_clip_push(r);
    gfx_text(r.x + (r.w - tw) / 2, r.y + (r.h - FONT_H) / 2, text, color);
    gfx_clip_pop();
}
