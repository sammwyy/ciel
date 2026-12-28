#include <ciel/api.h>
#include <ciel/string.h>

int main(int argc, char **argv)
{
    if (argc == 2 && !strcmp(argv[1], "spanish"))
        return ciel_ioctl(0, CIEL_IOCTL_KBD_GET_LAYOUT, 0) != CIEL_KBD_ES;
    if (argc == 2 && !strcmp(argv[1], "check")) {
        ciel_audio_settings_t audio;
        if (ciel_ioctl(0, CIEL_IOCTL_AUDIO_GET, (uintptr_t)&audio) ||
            !audio.muted || audio.volume < 45 || audio.volume > 55)
            return 1;
        if (ciel_ioctl(0, CIEL_IOCTL_SHELL_GET, 0) != (CIEL_HIDE_MEMORY | CIEL_HIDE_CLOCK))
            return 2;
        return ciel_ioctl(0, CIEL_IOCTL_KBD_GET_LAYOUT, 0) != CIEL_KBD_US;
    }
    int win = ciel_gui_open("Tray probe", 210, 122);
    if (win < 0 || ciel_gui_present(win, "Click the music icon", 20, 1))
        return 3;
    ciel_tray_item_t item = {.handle = win+1, .icon = "music", .tooltip = "Test",
                             .flags = CIEL_TRAY_ANCHOR};
    if (ciel_gui_tray(&item) >= 0)
        return 4;
    item.handle = win;
    if (ciel_gui_tray(&item) || ciel_gui_tray(&item))
        return 5;
    ciel_gui_event_t e;
    while (ciel_gui_event(win, &e) == 1 && e.type != CIEL_GUI_CLOSE) {
        if (e.type != CIEL_GUI_TRAY)
            continue;
        if (e.code != CIEL_GUI_MOUSE_LEFT || e.y != 568 || e.x < 500 || e.x > 610)
            return 6;
        item.flags = CIEL_TRAY_REMOVE;
        if (ciel_gui_tray(&item) || ciel_gui_tray(&item) >= 0)
            return 7;
        item.flags = CIEL_TRAY_NOTIFY;
        /* Process exit must release the second registration automatically. */
        return ciel_gui_tray(&item) != 0;
    }
    return 8;
}
