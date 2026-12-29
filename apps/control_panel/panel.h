#ifndef CONTROL_PANEL_H
#define CONTROL_PANEL_H

enum section {
    DISPLAY, APPEARANCE, DEFAULTS, SOUNDS,
    MOUSE, KEYBOARD, HARDWARE, DRIVES,
    NETWORK, USERS, DATETIME, ABOUT,
    SHORTCUTS, TASKBAR, NOTICES, PRIVACY, SECTION_COUNT, POWER
};

int settings_dialog(enum section section, const char *title, const char *icon);
int wireless_dialog(const char *network);

#endif
