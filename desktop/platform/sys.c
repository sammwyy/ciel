#include <ciel/api.h>
#include <arch/platform.h>
#include <ciel/audio/audio.h>
#include <ciel/core/accounts.h>
#include <ciel/device/battery.h>
#include <ciel/device/input.h>
#include <ciel/fs/catalog.h>
#include <ciel/fs/recent.h>
#include <ciel/kernel.h>
#include <ciel/lib/string.h>
#include <ciel/mm/memory.h>
#include <ciel/mm/memory_policy.h>
#include <ciel/net/net.h>
#include <ciel/net/wifi.h>
#include <ciel/proc/process.h>
#include <ciel/user_window.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

void r3_ipc_wake_client(uint32_t pid);

/* --- String helpers --- */
size_t r3_strlcpy(char *dst, const char *src, size_t size)
{
    size_t len = src ? strlen(src) : 0;
    if (size) {
        size_t copy = len >= size ? size - 1 : len;
        if (copy && src)
            memcpy(dst, src, copy);
        dst[copy] = '\0';
    }
    return len;
}

size_t r3_strlcat(char *dst, const char *src, size_t size)
{
    size_t dlen = strlen(dst);
    if (dlen >= size)
        return size + strlen(src);
    return dlen + r3_strlcpy(dst + dlen, src, size - dlen);
}

static unsigned char lower_ascii(unsigned char c)
{
    return (c >= 'A' && c <= 'Z') ? (unsigned char)(c + ('a' - 'A')) : c;
}

int r3_strcasecmp(const char *a, const char *b)
{
    while (*a && *b) {
        int d = (int)lower_ascii((unsigned char)*a++) - (int)lower_ascii((unsigned char)*b++);
        if (d) return d;
    }
    return (int)lower_ascii((unsigned char)*a) - (int)lower_ascii((unsigned char)*b);
}

int r3_strncasecmp(const char *a, const char *b, size_t n)
{
    while (n-- && *a && *b) {
        int d = (int)lower_ascii((unsigned char)*a++) - (int)lower_ascii((unsigned char)*b++);
        if (d) return d;
    }
    return n == (size_t)-1 ? 0 : (int)lower_ascii((unsigned char)*a) - (int)lower_ascii((unsigned char)*b);
}

/* --- Kernel log --- */
void klog(const char *fmt, ...)
{
    char buf[160];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    while (n > 0 && (buf[n - 1] == '\n' || buf[n - 1] == '\r'))
        buf[--n] = '\0';
    if (n > 0)
        ciel_klog(buf);
}

/* --- Time & Power --- */
uint64_t timer_ticks(void)
{
    ciel_system_info_t info;
    return ciel_sysinfo(&info) == 0 ? (uint64_t)info.uptime_ms : 0;
}

uint32_t timer_monotonic_us(void)
{
    return (uint32_t)(timer_ticks() * 1000u);
}

void timer_sleep(uint32_t ms)
{
    ciel_wait_item_t dummy = { .kind = CIEL_WAIT_TIMER, .handle = (int)ms };
    ciel_wait_many(&dummy, 1, (int)ms);
}

void rtc_read(rtc_time_t *out)
{
    memset(out, 0, sizeof(*out));
    uint64_t unix_sec = 0;
    if (ciel_wall_time(&unix_sec) < 0 || !unix_sec)
        return;
    time_t t = (time_t)unix_sec;
    struct tm *tm = gmtime(&t);
    if (!tm)
        return;
    out->year = (uint16_t)(tm->tm_year + 1900);
    out->month = (uint8_t)(tm->tm_mon + 1);
    out->day = (uint8_t)tm->tm_mday;
    out->hour = (uint8_t)tm->tm_hour;
    out->minute = (uint8_t)tm->tm_min;
    out->second = (uint8_t)tm->tm_sec;
    out->valid = true;
}

NORETURN void arch_reboot(void)
{
    ciel_ioctl(0, CIEL_IOCTL_POWER_ACTION, CIEL_ACTION_REBOOT);
    for (;;) timer_sleep(100);
}
NORETURN void arch_shutdown(void)
{
    ciel_ioctl(0, CIEL_IOCTL_POWER_ACTION, CIEL_ACTION_SHUTDOWN);
    for (;;) timer_sleep(100);
}
NORETURN void arch_halt(void)     { for (;;) timer_sleep(100); }

/* --- Memory & Policy --- */
uint64_t pmm_free_bytes(void)
{
    ciel_system_info_t info;
    return ciel_sysinfo(&info) == 0 ? (uint64_t)info.memory_free_kib * 1024u : 0;
}

uint64_t pmm_total_bytes(void)
{
    ciel_system_info_t info;
    return ciel_sysinfo(&info) == 0 ? (uint64_t)info.memory_total_kib * 1024u : 0;
}

uint64_t pmm_used_bytes(void)
{
    uint64_t total = pmm_total_bytes(), free_b = pmm_free_bytes();
    return total > free_b ? total - free_b : 0;
}

uint32_t pmm_peak_kib(void)
{
    ciel_system_info_t info;
    return ciel_sysinfo(&info) == 0 ? info.memory_total_kib - info.memory_free_kib : 0;
}

const memory_policy_t *memory_policy(void)
{
    static memory_policy_t pol;
    static bool init;
    if (!init) {
        init = true;
        uint64_t total = pmm_total_bytes();
        pol.cache_windows = total >= 12u * 1024u * 1024u;
        pol.name = pol.cache_windows ? "standard" : "compact";
        pol.cache_slots = pol.cache_windows ? 64 : 16;
    }
    return &pol;
}

/* --- Input (pumped from CIEL_IOCTL_DISP_INPUT) --- */
static key_event_t key_q[32];
static unsigned key_head, key_count;
static mouse_event_t mouse_cur;
static bool has_mouse_ev, mouse_present_flag;
static uint8_t cur_mods;
static int mouse_x_pos, mouse_y_pos;

static void record_activation(uint32_t pid);

void r3_input_pump(void)
{
    ciel_disp_input_t inp;
    if (ciel_disp_input(&inp) < 0)
        return;
    cur_mods = inp.mods;
    mouse_present_flag = inp.mouse_present != 0;
    for (uint32_t i = 0; i < inp.key_count && key_count < ARRAY_SIZE(key_q); i++) {
        unsigned tail = (key_head + key_count) % ARRAY_SIZE(key_q);
        key_q[tail] = (key_event_t){
            .code = inp.keys[i].code,
            .ch = (char)inp.keys[i].ch,
            .mods = inp.keys[i].mods,
            .scan = inp.keys[i].scan,
            .generation = inp.keys[i].generation,
        };
        key_count++;
    }
    if (inp.has_mouse) {
        mouse_cur = (mouse_event_t){
            .x = inp.mouse.x, .y = inp.mouse.y,
            .dx = inp.mouse.dx, .dy = inp.mouse.dy,
            .wheel = inp.mouse.wheel,
            .buttons = inp.mouse.buttons,
            .pressed = inp.mouse.pressed,
            .released = inp.mouse.released,
            .moved = inp.mouse.moved != 0,
        };
        mouse_x_pos = inp.mouse.x;
        mouse_y_pos = inp.mouse.y;
        has_mouse_ev = true;
    }
    for (unsigned i = 0; i < inp.sevt_count; i++) {
        const ciel_session_event_t *ev = &inp.sevts[i];
        if (ev->kind == CIEL_SEVT_CHILD_EXIT)
            desktop_user_window_child_exit(ev->pid, ev->arg1, ev->arg2);
        else if (ev->kind == CIEL_SEVT_ACTIVATE) {
            if (ev->arg1)
                record_activation(ev->pid);
            desktop_activate(ev->pid);
            r3_ipc_wake_client(ev->pid);
        }
        else if (ev->kind == CIEL_SEVT_HANDLERS_CHANGED)
            desktop_handlers_changed();
    }
}

bool keyboard_poll(key_event_t *out)
{
    if (!key_count)
        return false;
    *out = key_q[key_head];
    key_head = (key_head + 1) % ARRAY_SIZE(key_q);
    key_count--;
    return true;
}

bool keyboard_held(uint16_t scan, uint16_t generation)
{
    return ciel_ioctl(0, CIEL_IOCTL_KEY_HELD, ((uint32_t)generation << 16) | scan) == 1;
}

uint8_t keyboard_mods(void) { return cur_mods; }
void keyboard_set_layout(keyboard_layout_t l) { ciel_ioctl(0, CIEL_IOCTL_KBD_SET_LAYOUT, (unsigned)l); }
keyboard_layout_t keyboard_get_layout(void)
{
    int r = ciel_ioctl(0, CIEL_IOCTL_KBD_GET_LAYOUT, 0);
    return r == 1 ? KEYBOARD_LAYOUT_ES : KEYBOARD_LAYOUT_US;
}
void keyboard_set_fast_repeat(bool fast) { ciel_ioctl(0, CIEL_IOCTL_KBD_FAST_REPEAT, fast ? 1u : 0u); }

bool mouse_present(void) { return mouse_present_flag; }
bool mouse_poll(mouse_event_t *out)
{
    if (!has_mouse_ev)
        return false;
    *out = mouse_cur;
    has_mouse_ev = false;
    return true;
}
void mouse_position(int *x, int *y)
{
    if (x) *x = mouse_x_pos;
    if (y) *y = mouse_y_pos;
}
void mouse_get_position(int *x, int *y) { mouse_position(x, y); }
uint8_t mouse_buttons(void) { return mouse_cur.buttons; }
void mouse_set_bounds(int w, int h) { (void)w; (void)h; }
void mouse_set_speed(int speed) { ciel_ioctl(0, CIEL_IOCTL_MOUSE_SPEED_SET, (unsigned)speed); }
int mouse_get_speed(void)
{
    int s = ciel_ioctl(0, CIEL_IOCTL_MOUSE_SPEED_GET, 0);
    return s > 0 ? s : 2;
}
int mouse_speed(void) { return mouse_get_speed(); }
void mouse_set_natural_scroll(bool enabled) { (void)enabled; }

/* --- Audio / Battery / Power / Net / Wi-Fi --- */
bool audio_available(void)
{
    return ciel_audio_control(0, CIEL_AUDIO_AVAILABLE) > 0;
}

static ciel_audio_settings_t audio_get_settings(void)
{
    ciel_audio_settings_t st = { 80, 0 };
    ciel_ioctl(0, CIEL_IOCTL_AUDIO_GET, (unsigned)(uintptr_t)&st);
    return st;
}

void audio_set_volume(unsigned vol)
{
    ciel_audio_settings_t st = audio_get_settings();
    st.volume = vol;
    ciel_ioctl(0, CIEL_IOCTL_AUDIO_SET, (unsigned)(uintptr_t)&st);
}

void audio_set_muted(bool muted)
{
    ciel_audio_settings_t st = audio_get_settings();
    st.muted = muted ? 1u : 0u;
    ciel_ioctl(0, CIEL_IOCTL_AUDIO_SET, (unsigned)(uintptr_t)&st);
}

bool audio_is_muted(void) { return audio_get_settings().muted != 0; }
unsigned audio_get_volume(void) { return audio_get_settings().volume; }
void audio_beep(unsigned freq, unsigned ms) { (void)freq; (void)ms; ciel_session(CIEL_SYS_BEEP, 0); }
void speaker_beep(unsigned freq, unsigned ms) { audio_beep(freq, ms); }

static ciel_battery_t cached_bat;
const ciel_battery_t *battery_status(void)
{
    static uint64_t next_poll;
    uint64_t now = timer_ticks();
    if (!next_poll || now >= next_poll) {
        memset(&cached_bat, 0, sizeof(cached_bat));
        ciel_battery_status(&cached_bat);
        next_poll = now + 2000;
    }
    return &cached_bat;
}
bool battery_present(void) { return battery_status()->packs != 0; }
uint64_t battery_shutdown_at(void) { return 0; }

bool aml_power_plan_get(unsigned *plan)
{
    int r = ciel_ioctl(0, CIEL_IOCTL_POWER_GET, 0);
    if (r < 0) return false;
    if (plan) *plan = (unsigned)r;
    return true;
}
bool aml_power_plan_set(unsigned plan) { return ciel_ioctl(0, CIEL_IOCTL_POWER_SET, plan) == 0; }
bool aml_panel_get(ciel_panel_t *out) { return ciel_ioctl(0, CIEL_IOCTL_PANEL_GET, (unsigned)(uintptr_t)out) == 0; }
bool aml_panel_set(unsigned level) { return ciel_ioctl(0, CIEL_IOCTL_BRIGHTNESS, level) == 0; }

static net_config_t net_cfg;
bool net_available(void)
{
    ciel_net_settings_t st;
    memset(&st, 0, sizeof(st));
    if (ciel_ioctl(0, CIEL_IOCTL_NET_GET, (unsigned)(uintptr_t)&st) < 0)
        return false;
    net_cfg.configured = st.configured != 0;
    net_cfg.dhcp = false;
    net_cfg.address = st.address;
    net_cfg.mask = st.netmask;
    net_cfg.gateway = st.gateway;
    net_cfg.dns = st.dns;
    return st.available != 0;
}
const net_config_t *net_config(void) { net_available(); return &net_cfg; }
void net_format_address(uint32_t addr, char *buf, size_t cap)
{
    snprintf(buf, cap, "%u.%u.%u.%u",
             (addr >> 24) & 255, (addr >> 16) & 255, (addr >> 8) & 255, addr & 255);
}

bool wifi_status(ciel_wifi_status_t *out)
{
    memset(out, 0, sizeof(*out));
    return ciel_ioctl(0, CIEL_IOCTL_WIFI_STATUS, (unsigned)(uintptr_t)out) == 0;
}
bool wifi_present(void)
{
    ciel_wifi_status_t st;
    return wifi_status(&st) && (st.mac[0] | st.mac[1] | st.mac[2] | st.mac[3] | st.mac[4] | st.mac[5]) != 0;
}
bool wifi_result(unsigned index, wifi_ap_t *out) { (void)index; (void)out; return false; }
void wifi_scan(void) {}
void wifi_request(const ciel_wifi_join_t *join)
{
    if (!join)
        ciel_ioctl(0, CIEL_IOCTL_WIFI_LEAVE, 0);
    else
        ciel_ioctl(0, CIEL_IOCTL_WIFI_JOIN, (unsigned)(uintptr_t)join);
}

/* --- Accounts --- */
static ciel_user_t cur_user;
static bool cur_user_loaded;

const ciel_user_t *account_current(void)
{
    if (!cur_user_loaded) {
        if (ciel_account(CIEL_CURRENT_USER, &cur_user) > 0) {
            cur_user_loaded = true;
        } else {
            memset(&cur_user, 0, sizeof(cur_user));
            strlcpy(cur_user.username, "user", sizeof(cur_user.username));
        }
    }
    return &cur_user;
}

bool account_verify_current(const char *password)
{
    return ciel_ioctl(0, CIEL_IOCTL_ACCOUNT_VERIFY, (unsigned)(uintptr_t)password) == 0;
}

bool account_is_demo(void)
{
    const ciel_user_t *u = account_current();
    return u && (u->flags & CIEL_ACCOUNT_DEMO);
}

bool account_installed(void)
{
    return !account_is_demo();
}

unsigned account_count(void)
{
    unsigned n = 0;
    ciel_user_t tmp;
    while (n < 16 && ciel_account(n, &tmp) > 0)
        n++;
    return n ? n : 1;
}

/* --- Catalog --- */
static app_entry_t *cat_list;
static size_t cat_count;
static uint32_t cat_gen;

static void sync_catalog(void)
{
    ciel_catalog_entry_t probe;
    memset(&probe, 0, sizeof(probe));
    probe.index = ~0u;
    if (ciel_ioctl(0, CIEL_IOCTL_CATALOG_LIST, (unsigned)(uintptr_t)&probe) < 0)
        return;
    if (cat_list && probe.generation == cat_gen && probe.index == cat_count)
        return;
    free(cat_list);
    cat_list = NULL;
    cat_count = 0;
    cat_gen = probe.generation;
    if (!probe.index)
        return;
    cat_list = calloc(probe.index, sizeof(*cat_list));
    if (!cat_list)
        return;
    for (uint32_t i = 0; i < probe.index; i++) {
        ciel_catalog_entry_t e;
        memset(&e, 0, sizeof(e));
        e.index = i;
        if (ciel_ioctl(0, CIEL_IOCTL_CATALOG_LIST, (unsigned)(uintptr_t)&e) != 1)
            break;
        app_entry_t *dst = &cat_list[cat_count++];
        r3_strlcpy(dst->_id, e.id, sizeof(dst->_id));
        r3_strlcpy(dst->_name, e.name, sizeof(dst->_name));
        r3_strlcpy(dst->_version, e.version, sizeof(dst->_version));
        r3_strlcpy(dst->_summary, e.summary, sizeof(dst->_summary));
        r3_strlcpy(dst->_bundle, e.bundle, sizeof(dst->_bundle));
        r3_strlcpy(dst->_exec, e.exec, sizeof(dst->_exec));
        r3_strlcpy(dst->_category, e.category, sizeof(dst->_category));
        r3_strlcpy(dst->_icon_name, e.icon_name, sizeof(dst->_icon_name));
        r3_strlcpy(dst->_icon_key, e.icon_key, sizeof(dst->_icon_key));
        dst->id = dst->_id;
        dst->name = dst->_name[0] ? dst->_name : NULL;
        dst->version = dst->_version[0] ? dst->_version : NULL;
        dst->summary = dst->_summary[0] ? dst->_summary : NULL;
        dst->bundle = dst->_bundle[0] ? dst->_bundle : NULL;
        dst->exec = dst->_exec[0] ? dst->_exec : NULL;
        dst->category = dst->_category[0] ? dst->_category : NULL;
        dst->icon_name = dst->_icon_name[0] ? dst->_icon_name : NULL;
        dst->icon_key = dst->_icon_key[0] ? dst->_icon_key : NULL;
        dst->revision = e.revision;
        dst->personal = (e.flags & CIEL_CAT_PERSONAL) != 0;
        dst->shortcut = (e.flags & CIEL_CAT_SHORTCUT) != 0;
        dst->conflict = (e.flags & CIEL_CAT_CONFLICT) != 0;
        dst->single_instance = (e.flags & CIEL_CAT_SINGLE) != 0;
        dst->available = (e.flags & CIEL_CAT_AVAILABLE) != 0;
    }
}

bool catalog_refresh(void)
{
    ciel_ioctl(0, CIEL_IOCTL_CATALOG_REFRESH, 0);
    cat_gen = 0;
    sync_catalog();
    return true;
}

uint32_t catalog_generation(void)
{
    ciel_catalog_entry_t probe = { .index = ~0u };
    if (ciel_ioctl(0, CIEL_IOCTL_CATALOG_LIST, (unsigned)(uintptr_t)&probe) == 0)
        return probe.generation;
    return cat_gen;
}

const app_entry_t *catalog_entries(size_t *count)
{
    sync_catalog();
    if (count)
        *count = cat_count;
    return cat_list;
}

const app_entry_t *catalog_find(const char *id)
{
    if (!id || !*id)
        return NULL;
    sync_catalog();
    for (size_t i = 0; i < cat_count; i++)
        if (!strcmp(cat_list[i].id, id))
            return &cat_list[i];
    return NULL;
}

bool catalog_available(const app_entry_t *app) { return app && app->available; }
const app_entry_t *catalog_owner(const fs_node_t *node)
{
    if (!node) return NULL;
    sync_catalog();
    for (size_t i = 0; i < cat_count; i++) {
        size_t blen = strlen(cat_list[i].bundle);
        if (blen && !strncmp(node->path, cat_list[i].bundle, blen))
            return &cat_list[i];
    }
    return NULL;
}
const fs_node_t *catalog_icon(const char *id) { (void)id; return NULL; }

const char *known_path(unsigned kind)
{
    static char cache[12][FS_PATH_MAX];
    if (kind >= ARRAY_SIZE(cache))
        return "/";
    if (!cache[kind][0]) {
        if (ciel_path(kind, NULL, cache[kind], sizeof(cache[kind])) < 0)
            r3_strlcpy(cache[kind], "/", sizeof(cache[kind]));
    }
    return cache[kind];
}

/* --- Recent files & Clipboard history --- */
recent_files_t *recent_load(void)
{
    recent_files_t *list = calloc(1, sizeof(*list));
    if (!list)
        return NULL;
    for (unsigned i = 0; i < RECENT_FILES_MAX; i++) {
        ciel_recent_entry_t e = { .index = i };
        if (ciel_ioctl(0, CIEL_IOCTL_RECENT_LIST, (unsigned)(uintptr_t)&e) != 1)
            break;
        r3_strlcpy(list->paths[list->count++], e.path, FS_PATH_MAX);
    }
    return list;
}

bool recent_clear(void)
{
    return ciel_ioctl(0, CIEL_IOCTL_RECENT_CLEAR, 0) == 0;
}

size_t clipboard_history_count(void)
{
    ciel_clip_entry_t e = { .index = 0 };
    if (ciel_ioctl(0, CIEL_IOCTL_CLIP_HIST_GET, (unsigned)(uintptr_t)&e) < 0)
        return 0;
    return e.total;
}

const char *clipboard_history_at(size_t index, size_t *len)
{
    static char text_buf[128];
    ciel_clip_entry_t e = { .index = (uint32_t)index };
    if (ciel_ioctl(0, CIEL_IOCTL_CLIP_HIST_GET, (unsigned)(uintptr_t)&e) != 1)
        return NULL;
    r3_strlcpy(text_buf, e.text, sizeof(text_buf));
    if (len)
        *len = strlen(text_buf);
    return text_buf;
}

bool clipboard_history_select(size_t index)
{
    return ciel_ioctl(0, CIEL_IOCTL_CLIP_HIST_SELECT, (unsigned)index) == 0;
}

/* --- Process / Launch / Graphics budget --- */
static char last_missing[64];

int process_launch(const char *id, const char *cwd, const char *argument)
{
    if (cwd && *cwd)
        ciel_chdir(cwd);
    int r = ciel_app_launch(id, argument);
    if (cwd && *cwd)
        ciel_chdir("/");
    if (r < 0 && id)
        r3_strlcpy(last_missing, id, sizeof(last_missing));
    return r;
}

int process_open(const char *cwd, unsigned kind, const char *key,
                 const char *id, const char *argument)
{
    if (cwd && *cwd)
        ciel_chdir(cwd);
    int r;
    if (kind == CIEL_ROLE)
        r = ciel_launch_default(key, argument);
    else if (id && *id)
        r = ciel_open_with(key, id);
    else
        r = ciel_open_file(key);
    if (cwd && *cwd)
        ciel_chdir("/");
    if (r < 0 && key)
        r3_strlcpy(last_missing, key, sizeof(last_missing));
    return r;
}

const char *process_missing(void) { return last_missing; }

const char *process_app_id(uint32_t pid)
{
    static char buf[64];
    ciel_process_info_t info;
    for (unsigned i = 0; ciel_proclist(i, &info) > 0; i++) {
        if (info.pid == pid) {
            r3_strlcpy(buf, info.app_id[0] ? info.app_id : info.executable, sizeof(buf));
            return buf;
        }
    }
    buf[0] = '\0';
    return buf;
}

bool process_kill(uint32_t pid) { return ciel_terminate((int)pid) == 0; }

bool process_info(size_t index, process_info_t *out)
{
    static char exec_buf[64], app_buf[64];
    ciel_process_info_t info;
    if (ciel_proclist((unsigned)index, &info) <= 0)
        return false;
    r3_strlcpy(exec_buf, info.executable, sizeof(exec_buf));
    r3_strlcpy(app_buf, info.app_id, sizeof(app_buf));
    out->pid = info.pid;
    out->parent_pid = info.parent_pid;
    out->state = (process_state_t)info.state;
    out->status = info.status;
    out->pages = info.pages;
    out->cpu_ticks = info.cpu_ms;
    out->executable = exec_buf;
    out->app_id = app_buf;
    return true;
}

void process_gui_wake(uint32_t pid) { r3_ipc_wake_client(pid); }
static uint32_t pending_activations[16];
static unsigned pending_act_count;

static void record_activation(uint32_t pid)
{
    if (!pid)
        return;
    for (unsigned i = 0; i < pending_act_count; i++)
        if (pending_activations[i] == pid)
            return;
    if (pending_act_count < ARRAY_SIZE(pending_activations))
        pending_activations[pending_act_count++] = pid;
}

bool process_activation_event(uint32_t pid)
{
    for (unsigned i = 0; i < pending_act_count; i++) {
        if (pending_activations[i] == pid) {
            pending_activations[i] = pending_activations[--pending_act_count];
            return true;
        }
    }
    return false;
}

size_t process_graphics_room(unsigned pid)
{
    ciel_disp_gfx_budget_t req = { .pid = pid, .update = 0 };
    if (ciel_ioctl(0, CIEL_IOCTL_DISP_GFX_BUDGET, (unsigned)(uintptr_t)&req) == 0)
        return req.room;
    uint64_t free_b = pmm_free_bytes();
    return free_b > 512u * 1024u ? (size_t)MIN(free_b - 512u * 1024u, 2u * 1024u * 1024u) : 0;
}

void process_graphics_update(unsigned pid, size_t bytes)
{
    ciel_disp_gfx_budget_t req = { .pid = pid, .bytes = (uint32_t)bytes, .update = 1 };
    ciel_ioctl(0, CIEL_IOCTL_DISP_GFX_BUDGET, (unsigned)(uintptr_t)&req);
}
bool process_foreground_terminal(unsigned pid, unsigned *terminal) { (void)pid; (void)terminal; return false; }

/* --- Disk prompt / media stubs --- */
void shell_media_cancel(void) {}
int  shell_disk_prompt(unsigned pid) { (void)pid; return 0; }
bool shell_disk_prompt_active(void) { return false; }
bool shell_disk_prompt_key(const key_event_t *ev) { (void)ev; return false; }
bool shell_disk_prompt_mouse(const mouse_event_t *ev) { (void)ev; return false; }
void shell_draw_disk_prompt(void) {}
bool shell_media_poll(void) { return false; }
bool shell_disk_tick(void) { return false; }
bool shell_disk_key(const key_event_t *ev) { (void)ev; return false; }
bool shell_disk_mouse(const mouse_event_t *ev) { (void)ev; return false; }
