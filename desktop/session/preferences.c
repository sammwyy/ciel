#include <arch/platform.h>
#include <ciel/audio/audio.h>
#include <ciel/device/input.h>
#include <ciel/desktop_shell.h>
#include <ciel/fs/catalog.h>
#include <ciel/fs/path.h>
#include <ciel/fs/storage.h>
#include <ciel/lib/printf.h>
#include <ciel/lib/string.h>
#include <ciel/preferences.h>
#include <ciel/user_window.h>
#include <ciel/window_manager.h>

/* Only explicit choices are recorded. In particular a boot-time fallback
 * must not replace the user's preferred mode on a different adapter. */
static const struct {
    const char *name;
    unsigned min, max;
} keys[PREF_COUNT] = {
    [PREF_THEME] = {"theme", 0, CIEL_THEME_COUNT - 1},
    [PREF_BACKGROUND] = {"background", 0, CIEL_WALLPAPER_PICTURE},
    [PREF_KEYBOARD] = {"keyboard", KEYBOARD_LAYOUT_US, KEYBOARD_LAYOUT_ES},
    [PREF_MOUSE] = {"mouse", 1, 4},
    [PREF_VOLUME] = {"volume", 0, 100},
    [PREF_MUTED] = {"muted", 0, 1},
    [PREF_WIDTH] = {"width", 640, 4096},
    [PREF_HEIGHT] = {"height", 480, 4096},
    [PREF_DEPTH] = {"depth", 16, 32},
    [PREF_SHELL] = {"shell", 0, CIEL_SHELL_MASK},
    [PREF_UX] = {"ux", 0, CIEL_UX_MASK},
    [PREF_SAVER] = {"saver", 0, CIEL_SAVER_LOGO},
    [PREF_SAVER_START] = {"saver_start", 0, CIEL_IDLE_NEVER},
    [PREF_SCREEN_SLEEP] = {"screen_sleep", 0, CIEL_IDLE_NEVER},
    [PREF_POWER] = {"power", 0, CIEL_POWER_COUNT - 1},
    [PREF_MEDIA] = {"media", CIEL_MEDIA_ASK, CIEL_MEDIA_IGNORE},
    [PREF_BAND_COMPOSE] = {"band_compose", CIEL_OPT_AUTO, CIEL_OPT_ENABLED},
    [PREF_BUF16] = {"buf16", CIEL_OPT_AUTO, CIEL_OPT_ENABLED},
};

typedef struct {
    unsigned present;
    uint16_t value[PREF_COUNT];
    bool has_pins;
    size_t pin_count;
    char pins[PREF_MAX_PINS][CIEL_NAME_MAX];
    bool has_tb;
    ciel_taskbar_layout_t tb;
} preferences_t;

static preferences_t pending;
static uint64_t audio_due;
static ciel_display_mode_t boot_mode, preferred;
static uint32_t pref_band_mode = CIEL_OPT_AUTO, pref_buf16_mode = CIEL_OPT_AUTO;
static unsigned initial_mouse, initial_volume;
static bool initial_mute;
static unsigned shell_flags;
static unsigned ux_flags;
static unsigned media_policy;
static ciel_idle_t idle;
static unsigned power_plan = CIEL_POWER_BALANCED;
static char pinned_apps[PREF_MAX_PINS][CIEL_NAME_MAX];
static size_t pinned_count;
static bool pins_dirty;
static ciel_taskbar_layout_t taskbar_layout;
static bool tb_dirty;

static void reset_default_taskbar(ciel_taskbar_layout_t *tb)
{
    memset(tb, 0, sizeof(*tb));
    tb->flags = 0;
    static const ciel_tb_slot_t def[] = {
        {CIEL_TB_ITEM_START,      CIEL_TB_ZONE_LEFT},
        {CIEL_TB_ITEM_PINNED,     CIEL_TB_ZONE_LEFT},
        {CIEL_TB_ITEM_DIVIDER,    CIEL_TB_ZONE_LEFT},
        {CIEL_TB_ITEM_WORKSPACES, CIEL_TB_ZONE_LEFT},
        {CIEL_TB_ITEM_DIVIDER,    CIEL_TB_ZONE_LEFT},
        {CIEL_TB_ITEM_TASKS,      CIEL_TB_ZONE_LEFT},
        {CIEL_TB_ITEM_TRAY,       CIEL_TB_ZONE_RIGHT},
    };
    tb->count = ARRAY_SIZE(def);
    for (unsigned i = 0; i < tb->count; i++)
        tb->items[i] = def[i];
}

static void reset_default_pins(void)
{
    static const char *const defaults[] = {
        "org.ciel.explorer", "org.ciel.terminal", "org.ciel.media_player"
    };
    pinned_count = ARRAY_SIZE(defaults);
    for (size_t i = 0; i < pinned_count; i++)
        strlcpy(pinned_apps[i], defaults[i], sizeof(pinned_apps[i]));
}

static fs_result_t flush(void);

size_t preferences_pinned_count(void)
{
    return pinned_count;
}

const char *preferences_pinned_at(size_t index)
{
    return index < pinned_count ? pinned_apps[index] : NULL;
}

bool preferences_is_pinned(const char *app_id)
{
    if (!app_id || !*app_id)
        return false;
    for (size_t i = 0; i < pinned_count; i++)
        if (!strcmp(pinned_apps[i], app_id))
            return true;
    return false;
}

void preferences_unpin(const char *app_id)
{
    if (!app_id || !*app_id)
        return;
    for (size_t i = 0; i < pinned_count; i++) {
        if (!strcmp(pinned_apps[i], app_id)) {
            for (size_t j = i + 1; j < pinned_count; j++)
                strlcpy(pinned_apps[j - 1], pinned_apps[j], sizeof(pinned_apps[0]));
            pinned_count--;
            pins_dirty = true;
            flush();
            shell_preferences_changed();
            return;
        }
    }
}

bool preferences_pin_toggle(const char *app_id)
{
    if (!app_id || !*app_id)
        return false;
    if (preferences_is_pinned(app_id)) {
        preferences_unpin(app_id);
        return false;
    }
    if (pinned_count >= PREF_MAX_PINS) {
        desktop_notify("Taskbar pin limit reached (%u max)", (unsigned)PREF_MAX_PINS);
        return false;
    }
    strlcpy(pinned_apps[pinned_count++], app_id, sizeof(pinned_apps[0]));
    pins_dirty = true;
    flush();
    shell_preferences_changed();
    return true;
}

unsigned preferences_power(void) { return power_plan; }

void preferences_set_power(unsigned plan)
{
    if (plan == power_plan || plan >= CIEL_POWER_COUNT)
        return;
    power_plan = plan;
    preferences_set(PREF_POWER, plan);
    klog("[power] plan=%u\n", plan);
}

unsigned preferences_media(void) { return media_policy; }

void preferences_set_media(unsigned policy)
{
    media_policy = policy;
    preferences_set(PREF_MEDIA, policy);
}

unsigned preferences_shell(void)
{
    return shell_flags;
}

void preferences_set_shell(unsigned flags)
{
    if (flags == shell_flags)
        return;
    shell_flags = flags;
    preferences_set(PREF_SHELL, flags);
    shell_preferences_changed();
}

unsigned preferences_ux(void)
{
    return ux_flags;
}

static void apply_ux_flags(unsigned flags)
{
    mouse_set_natural_scroll((flags & CIEL_UX_NATURAL_SCROLL) != 0);
    keyboard_set_fast_repeat((flags & CIEL_UX_FAST_REPEAT) != 0);
#ifndef CIEL_CONSOLE_ONLY
    desktop_set_dark_mode((flags & CIEL_UX_DARK_MODE) != 0);
#endif
}

void preferences_set_ux(unsigned flags)
{
    flags &= CIEL_UX_MASK;
    if (flags == ux_flags)
        return;
    unsigned changed = flags ^ ux_flags;
    ux_flags = flags;
    apply_ux_flags(flags);
    preferences_set(PREF_UX, flags);
    shell_preferences_changed();
    if (changed & CIEL_UX_WP_FIT_MASK)
        wm_invalidate_all();
}

static void put(preferences_t *p, unsigned key, unsigned value)
{
    p->present |= 1u << key;
    p->value[key] = value;
}

static void parse_pins(preferences_t *p, char *list)
{
    p->has_pins = true;
    p->pin_count = 0;
    while (*list && p->pin_count < PREF_MAX_PINS) {
        char *comma = strchr(list, ',');
        if (comma)
            *comma++ = 0;
        if (*list && strlen(list) < CIEL_NAME_MAX)
            strlcpy(p->pins[p->pin_count++], list, sizeof(p->pins[0]));
        if (!comma)
            break;
        list = comma;
    }
}

const ciel_taskbar_layout_t *preferences_taskbar(void)
{
    if (!taskbar_layout.count)
        reset_default_taskbar(&taskbar_layout);
    return &taskbar_layout;
}

void preferences_set_taskbar(const ciel_taskbar_layout_t *layout)
{
    if (!layout || !layout->count || layout->count > CIEL_TB_MAX_ITEMS)
        return;
    taskbar_layout = *layout;
    taskbar_layout.flags &= CIEL_TB_FLAG_MASK;
    tb_dirty = true;
    flush();
    shell_preferences_changed();
    wm_invalidate_all();
}

static void parse_tb_layout(preferences_t *p, const char *s)
{
    if (!p->has_tb) {
        reset_default_taskbar(&p->tb);
        p->has_tb = true;
    }
    p->tb.count = 0;
    while (*s && p->tb.count < CIEL_TB_MAX_ITEMS) {
        uint8_t zone = CIEL_TB_ZONE_LEFT;
        if (*s == 'L') zone = CIEL_TB_ZONE_LEFT;
        else if (*s == 'C') zone = CIEL_TB_ZONE_CENTER;
        else if (*s == 'R') zone = CIEL_TB_ZONE_RIGHT;
        else break;
        s++;
        if (*s < '1' || *s >= '0' + CIEL_TB_ITEM_KIND_COUNT)
            break;
        uint8_t kind = (uint8_t)(*s - '0');
        s++;
        p->tb.items[p->tb.count++] = (ciel_tb_slot_t){kind, zone};
        if (*s == ',')
            s++;
    }
    if (!p->tb.count)
        reset_default_taskbar(&p->tb);
}

static void parse_line(preferences_t *p, char *line)
{
    char *digits = strchr(line, '=');
    if (!digits)
        return;
    *digits++ = 0;
    if (!strcmp(line, "pinned")) {
        parse_pins(p, digits);
        return;
    }
    if (!strcmp(line, "tb_layout")) {
        parse_tb_layout(p, digits);
        return;
    }
    if (!*digits)
        return;
    unsigned n = 0;
    for (; *digits; digits++) {
        if (*digits < '0' || *digits > '9')
            return;
        n = n * 10 + (*digits - '0');
        if (n > UINT16_MAX)
            return;
    }
    if (!strcmp(line, "tb_flags")) {
        if (!p->has_tb) {
            reset_default_taskbar(&p->tb);
            p->has_tb = true;
        }
        p->tb.flags = n & CIEL_TB_FLAG_MASK;
        return;
    }
    for (unsigned i = 0; i < PREF_COUNT; i++)
        if (!strcmp(line, keys[i].name) && n >= keys[i].min && n <= keys[i].max) {
            put(p, i, n);
            return;
        }
}

static fs_result_t read_profile(fs_node_t *node, preferences_t *p)
{
    char text[640];
    if (node->type != FS_FILE || node->vnode.multiple_links || node->size >= sizeof(text))
        return FS_ERR_FORMAT;
    size_t n = node->size;
    if (n && !fs_read_at(node, 0, text, n))
        return FS_ERR_IO;
    text[n] = 0;
    if (strlen(text) != n)
        return FS_ERR_FORMAT;
    char *line = text;
    while (*line) {
        char *end = strchr(line, '\n');
        if (end)
            *end++ = 0;
        size_t len = strlen(line);
        if (len && line[len - 1] == '\r')
            line[len - 1] = 0;
        parse_line(p, line);
        if (!end)
            break;
        line = end;
    }
    return FS_OK;
}

/* Merge just the changed keys with the current file. The home is projected
 * by the VFS after login, so RAMFS and disk profiles follow the same path. */
static fs_result_t profile(preferences_t *p, bool save)
{
    char path[FS_PATH_MAX], text[640];
    const char *config = known_path(CIEL_PATH_USER_CONFIG);
    path_join(config, "desktop.conf", path, sizeof(path));
    fs_node_t *node;
    fs_result_t result = fs_resolve(fs_root(), path, &node);
    file_t *expected = NULL;
    if (!result) {
        result = read_profile(node, p);
        if (result || !save)
            return result;
        unsigned changes = pending.present;
        for (unsigned i = 0; i < PREF_COUNT; i++)
            if ((p->present & (1u << i)) && pending.value[i] == p->value[i])
                changes &= ~(1u << i);
        if (!changes && !pins_dirty && !tb_dirty)
            return FS_OK;
        if ((result = file_open(node, 0, &expected)))
            return result;
    } else if (result != FS_ERR_NOENT)
        return result;
    else if (save && (result = fs_mkdir_p(fs_root(), config, &node)))
        return result;
    if (!save)
        return FS_OK;

    size_t used = 0;
    for (unsigned i = 0; i < PREF_COUNT; i++) {
        if (pending.present & (1u << i))
            put(p, i, pending.value[i]);
        if (i >= PREF_WIDTH && i <= PREF_DEPTH && !p->value[i])
            continue;
        if (!(p->present & (1u << i)))
            continue;
        int n = ksnprintf(text + used, sizeof(text) - used, "%s=%u\n", keys[i].name, p->value[i]);
        if (n < 0 || (size_t)n >= sizeof(text) - used) {
            file_close(expected);
            return FS_ERR_NOSPACE;
        }
        used += n;
    }
    if (pins_dirty || p->has_pins) {
        const char (*src)[CIEL_NAME_MAX] = pins_dirty ? pinned_apps : p->pins;
        size_t cnt = pins_dirty ? pinned_count : p->pin_count;
        int n = ksnprintf(text + used, sizeof(text) - used, "pinned=");
        if (n < 0 || (size_t)n >= sizeof(text) - used) {
            file_close(expected);
            return FS_ERR_NOSPACE;
        }
        used += n;
        for (size_t i = 0; i < cnt; i++) {
            n = ksnprintf(text + used, sizeof(text) - used, "%s%s", i ? "," : "", src[i]);
            if (n < 0 || (size_t)n >= sizeof(text) - used) {
                file_close(expected);
                return FS_ERR_NOSPACE;
            }
            used += n;
        }
        if (used + 1 >= sizeof(text)) {
            file_close(expected);
            return FS_ERR_NOSPACE;
        }
        text[used++] = '\n';
    }
    if (tb_dirty || p->has_tb) {
        const ciel_taskbar_layout_t *tb = tb_dirty ? &taskbar_layout : &p->tb;
        static const char zch[3] = {'L', 'C', 'R'};
        int n = ksnprintf(text + used, sizeof(text) - used, "tb_flags=%u\ntb_layout=",
                          (unsigned)(tb->flags & CIEL_TB_FLAG_MASK));
        if (n < 0 || (size_t)n >= sizeof(text) - used) {
            file_close(expected);
            return FS_ERR_NOSPACE;
        }
        used += n;
        for (uint32_t i = 0; i < tb->count; i++) {
            uint8_t z = tb->items[i].zone < 3 ? tb->items[i].zone : 0;
            n = ksnprintf(text + used, sizeof(text) - used, "%s%c%u",
                          i ? "," : "", zch[z], (unsigned)tb->items[i].kind);
            if (n < 0 || (size_t)n >= sizeof(text) - used) {
                file_close(expected);
                return FS_ERR_NOSPACE;
            }
            used += n;
        }
        if (used + 1 >= sizeof(text)) {
            file_close(expected);
            return FS_ERR_NOSPACE;
        }
        text[used++] = '\n';
    }
    result = fs_replace(path, expected, text, used);
    file_close(expected);
    return result;
}

static fs_result_t flush(void)
{
    if (!pending.present && !pins_dirty && !tb_dirty)
        return FS_OK;
    preferences_t p = {0};
    fs_result_t r = profile(&p, true);
    pending.present = 0;
    pins_dirty = false;
    tb_dirty = false;
    audio_due = 0;
    if (r) {
        klog("[prefs] save failed: %s\n", fs_strerror(r));
        if (desktop_available())
            desktop_notify("Settings applied but not saved");
    }
    return r;
}

void preferences_set(enum preference key, unsigned value)
{
    put(&pending, key, value);
    flush();
}

const ciel_idle_t *preferences_idle(void) { return &idle; }

void preferences_set_idle(const ciel_idle_t *settings)
{
    idle = *settings;
    put(&pending, PREF_SAVER, idle.saver);
    put(&pending, PREF_SAVER_START, idle.start);
    put(&pending, PREF_SCREEN_SLEEP, idle.sleep);
    flush();
}

void preferences_save_display(void)
{
    const fb_info_t *fb = gfx_info();
    bool automatic = gfx_fit_status() == CIEL_FIT_AUTO;
    put(&pending, PREF_WIDTH, automatic ? 0 : fb->width);
    put(&pending, PREF_HEIGHT, automatic ? 0 : fb->height);
    put(&pending, PREF_DEPTH, automatic ? 0 : fb->bpp);
    flush();
}

void preferences_save_display_opts(uint32_t band_mode, uint32_t buf16_mode)
{
    pref_band_mode = band_mode;
    pref_buf16_mode = buf16_mode;
    put(&pending, PREF_BAND_COMPOSE, band_mode);
    put(&pending, PREF_BUF16, buf16_mode);
    flush();
}

void preferences_audio_changed(void)
{
    /* Coalesce slider motion and wheel events, not individual PCM writes. */
    put(&pending, PREF_VOLUME, audio_get_volume());
    put(&pending, PREF_MUTED, audio_is_muted());
    audio_due = timer_ticks() + 500;
    if (!desktop_available())
        flush();
}

void preferences_poll(uint64_t now)
{
    if (audio_due && now >= audio_due)
        flush();
}

fs_result_t session_sync(void)
{
    fs_result_t saved = flush();
    fs_result_t synced = storage_sync_all();
    return synced ? synced : saved;
}

void preferences_load(void)
{
    initial_mouse = mouse_speed();
    initial_volume = audio_get_volume();
    initial_mute = audio_is_muted();
    preferences_t p = {0};
    fs_result_t r = profile(&p, false);
    if (r)
        klog("[prefs] using defaults: %s\n", fs_strerror(r));
    shell_flags = p.value[PREF_SHELL];
    ux_flags = p.value[PREF_UX] & CIEL_UX_MASK;
    pins_dirty = false;
    tb_dirty = false;
    if (p.has_pins) {
        pinned_count = p.pin_count;
        for (size_t i = 0; i < pinned_count; i++)
            strlcpy(pinned_apps[i], p.pins[i], sizeof(pinned_apps[i]));
    } else {
        reset_default_pins();
    }
    if (p.has_tb)
        taskbar_layout = p.tb;
    else
        reset_default_taskbar(&taskbar_layout);
    apply_ux_flags(ux_flags);
    idle = (ciel_idle_t){p.value[PREF_SAVER], p.value[PREF_SAVER_START], p.value[PREF_SCREEN_SLEEP]};
    power_plan = p.present & (1u << PREF_POWER) ? p.value[PREF_POWER] : CIEL_POWER_BALANCED;
    media_policy = p.value[PREF_MEDIA];
#ifndef CIEL_CONSOLE_ONLY
    desktop_load_theme(p.value[PREF_THEME], (ux_flags & CIEL_UX_DARK_MODE) != 0);
    if (!desktop_set_wallpaper(p.value[PREF_BACKGROUND]))
        desktop_set_wallpaper(DESKTOP_WALLPAPER_DEFAULT);
#endif
    if (p.present & (1u << PREF_KEYBOARD))
        keyboard_set_layout(p.value[PREF_KEYBOARD]);
    if (p.present & (1u << PREF_MOUSE))
        mouse_set_speed(p.value[PREF_MOUSE]);
    if (p.present & (1u << PREF_VOLUME))
        audio_set_volume(p.value[PREF_VOLUME]);
    if (p.present & (1u << PREF_MUTED))
        audio_set_muted(p.value[PREF_MUTED]);
    preferred = (ciel_display_mode_t){p.value[PREF_WIDTH], p.value[PREF_HEIGHT], p.value[PREF_DEPTH], 0};
    pref_band_mode = (p.present & (1u << PREF_BAND_COMPOSE)) ? p.value[PREF_BAND_COMPOSE] : CIEL_OPT_AUTO;
    pref_buf16_mode = (p.present & (1u << PREF_BUF16)) ? p.value[PREF_BUF16] : CIEL_OPT_AUTO;
}

void preferences_display(void)
{
    const fb_info_t *fb = gfx_info();
    if (!boot_mode.width)
        boot_mode = (ciel_display_mode_t){fb->width, fb->height, fb->bpp, 0};
    if (preferred.width) {
        if (gfx_resize(preferred))
            gfx_set_fit(false);
        else
            klog("[prefs] saved display mode unavailable\n");
    }
    ciel_display_opts_t opts = { .band_mode = pref_band_mode, .buf16_mode = pref_buf16_mode };
    gfx_apply_display_opts(&opts);
}

void preferences_logout(void)
{
    shell_media_cancel();
    pending.present = 0;
    pins_dirty = false;
    tb_dirty = false;
    reset_default_pins();
    reset_default_taskbar(&taskbar_layout);
    audio_due = 0;
    desktop_load_theme(CIEL_THEME_SKY, false);
    desktop_set_wallpaper(DESKTOP_WALLPAPER_DEFAULT);
    keyboard_set_layout(KEYBOARD_LAYOUT_US);
    ux_flags = 0;
    apply_ux_flags(0);
    mouse_set_speed(initial_mouse);
    audio_set_volume(initial_volume);
    audio_set_muted(initial_mute);
    if (gfx_set_fit(true))
        gfx_poll_window(timer_ticks());
    else if (!gfx_resize(boot_mode))
        klog("[prefs] could not restore boot display mode\n");
    pref_band_mode = CIEL_OPT_AUTO;
    pref_buf16_mode = CIEL_OPT_AUTO;
    ciel_display_opts_t opts = { .band_mode = CIEL_OPT_AUTO, .buf16_mode = CIEL_OPT_AUTO };
    gfx_apply_display_opts(&opts);
}
