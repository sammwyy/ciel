#ifndef CIEL_PREFERENCES_H
#define CIEL_PREFERENCES_H

#include <ciel/fs/vfs.h>
#include <uapi/ciel/settings.h>

enum preference {
    PREF_THEME, PREF_BACKGROUND, PREF_KEYBOARD, PREF_MOUSE, PREF_VOLUME, PREF_MUTED,
    PREF_WIDTH, PREF_HEIGHT, PREF_DEPTH, PREF_SHELL, PREF_UX, PREF_MEDIA, PREF_POWER,
    PREF_SAVER, PREF_SAVER_START, PREF_SCREEN_SLEEP, PREF_COUNT
};

void preferences_load(void);
unsigned preferences_shell(void);
unsigned preferences_ux(void);
void preferences_set_ux(unsigned flags);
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
void preferences_audio_changed(void);
void preferences_poll(uint64_t now);
fs_result_t session_sync(void);

#endif
