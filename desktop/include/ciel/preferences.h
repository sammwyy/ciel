#ifndef CIEL_PREFERENCES_H
#define CIEL_PREFERENCES_H

#include <ciel/fs/vfs.h>
#include <uapi/ciel/settings.h>

enum preference {
    PREF_THEME, PREF_BACKGROUND, PREF_KEYBOARD, PREF_MOUSE, PREF_VOLUME, PREF_MUTED,
    PREF_WIDTH, PREF_HEIGHT, PREF_DEPTH, PREF_SHELL, PREF_UX, PREF_MEDIA, PREF_POWER,
    PREF_SAVER, PREF_SAVER_START, PREF_SCREEN_SLEEP, PREF_BAND_COMPOSE, PREF_BUF16,
    PREF_COUNT
};

#define PREF_MAX_PINS 8

void preferences_load(void);
size_t preferences_pinned_count(void);
const char *preferences_pinned_at(size_t index);
bool preferences_is_pinned(const char *app_id);
bool preferences_pin_toggle(const char *app_id);
void preferences_unpin(const char *app_id);
unsigned preferences_shell(void);
unsigned preferences_ux(void);
void preferences_set_ux(unsigned flags);
const ciel_taskbar_layout_t *preferences_taskbar(void);
void preferences_set_taskbar(const ciel_taskbar_layout_t *layout);
const ciel_idle_t *preferences_idle(void);
void preferences_set_idle(const ciel_idle_t *idle);
unsigned preferences_power(void);
void preferences_set_power(unsigned plan);
unsigned preferences_media(void);
void preferences_set_media(unsigned policy);
void preferences_set_shell(unsigned flags);
void preferences_display(void);
void preferences_logout(void);
void preferences_set(enum preference key, unsigned value);
void preferences_save_display(void);
void preferences_save_display_opts(uint32_t band_mode, uint32_t buf16_mode);
void preferences_audio_changed(void);
void preferences_poll(uint64_t now);
fs_result_t session_sync(void);

#endif
