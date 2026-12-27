#ifndef CIEL_PREFERENCES_H
#define CIEL_PREFERENCES_H

#include <ciel/fs/vfs.h>

enum preference {
    PREF_THEME, PREF_BACKGROUND, PREF_KEYBOARD, PREF_MOUSE, PREF_VOLUME, PREF_MUTED,
    PREF_WIDTH, PREF_HEIGHT, PREF_DEPTH, PREF_COUNT
};

void preferences_load(void);
void preferences_display(void);
void preferences_logout(void);
void preferences_set(enum preference key, unsigned value);
void preferences_save_display(void);
void preferences_audio_changed(void);
void preferences_poll(uint64_t now);
fs_result_t session_sync(void);

#endif
