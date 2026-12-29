#include <ciel/api.h>
#include <ciel/string.h>

static ciel_display_modes_t modes;

int main(int argc, char **argv)
{
    if (argc != 2)
        return 1;
    if (!strcmp(argv[1], "ram") || !strcmp(argv[1], "disk"))
        return ciel_ioctl(0, CIEL_IOCTL_PROFILE_PERSISTENT, 0) != !strcmp(argv[1], "disk");
    if (!strcmp(argv[1], "picture"))
        return ciel_ioctl(0, CIEL_IOCTL_THEME_GET, 0) != CIEL_THEME_LAVANDA ||
               ciel_ioctl(0, CIEL_IOCTL_WALLPAPER_GET, 0) != CIEL_WALLPAPER_PICTURE;
    char path[CIEL_PATH_MAX];
    if (ciel_path(CIEL_PATH_USER_CONFIG, "desktop.conf", path, sizeof(path)))
        return 2;
    if (!strcmp(argv[1], "invalid")) {
        const char config[] = "theme=999999999999\nbackground=2\nkeyboard=-1\nmouse=0\n"
                              "volume=100x\nmuted=2\nwidth=801\nheight=601\ndepth=32\n";
        int fd = ciel_open(path);
        return fd < 0 || ciel_replace_file(path, fd, config, sizeof(config) - 1) || ciel_close(fd);
    }
    if (!strcmp(argv[1], "set")) {
        if (ciel_ioctl(0, CIEL_IOCTL_THEME_GET, 0) != CIEL_THEME_PINE ||
            ciel_ioctl(0, CIEL_IOCTL_WALLPAPER_GET, 0) != CIEL_WALLPAPER_GRADIENT)
            return 3;
        if (ciel_ioctl(0, CIEL_IOCTL_MOUSE_SPEED_SET, 4) ||
            ciel_ioctl(0, CIEL_IOCTL_KBD_SET_LAYOUT, CIEL_KBD_ES) ||
            ciel_ioctl(0, CIEL_IOCTL_DISPLAY_MODE, (640u << 16) | 480))
            return 4;
        ciel_audio_settings_t audio = {.muted = 1};
        for (unsigned i = 10; i <= 32; i++) {
            audio.volume = i;
            if (ciel_ioctl(0, CIEL_IOCTL_AUDIO_SET, (uintptr_t)&audio))
                return 5;
        }
        return 0;
    }
    int saved = !strcmp(argv[1], "saved");
    ciel_battery_t battery;
    if (ciel_battery_status(&battery) || battery.packs || battery.source ||
        ciel_ioctl(0, CIEL_IOCTL_POWER_GET, 0) != (saved ? CIEL_POWER_SAVER : CIEL_POWER_BALANCED) ||
        ciel_ioctl(0, CIEL_IOCTL_POWER_SET, CIEL_POWER_PERFORMANCE) >= 0)
        return 12;
    ciel_idle_t idle;
    if (ciel_ioctl(0, CIEL_IOCTL_IDLE_GET, (uintptr_t)&idle) ||
        idle.saver != (saved ? CIEL_SAVER_LOGO : CIEL_SAVER_PIPES) ||
        idle.start != (saved ? 1u : CIEL_IDLE_PLAN) || idle.sleep != (saved ? 2u : CIEL_IDLE_PLAN) ||
        ciel_ioctl(0, CIEL_IOCTL_IDLE_SET, (uintptr_t)&idle) >= 0 ||
        ciel_ioctl(0, CIEL_IOCTL_IDLE_PREVIEW, CIEL_SCREEN_OFF) >= 0)
        return 13;
    int partial = !strcmp(argv[1], "partial");
    if (ciel_ioctl(0, CIEL_IOCTL_SHELL_GET, 0) !=
        (saved ? CIEL_HIDE_RECENT | CIEL_CLOCK_SECONDS | CIEL_HIDE_TRAY_APPS : 0) ||
        ciel_ioctl(0, CIEL_IOCTL_SHELL_SET, 0x10001) >= 0)
        return 11;
    int fd = ciel_open(path);
    if ((fd >= 0) != (saved || partial))
        return 6;
    if (fd >= 0)
        ciel_close(fd);
    if (ciel_ioctl(0, CIEL_IOCTL_THEME_GET, 0) != (saved ? CIEL_THEME_PINE : CIEL_THEME_SKY) ||
        ciel_ioctl(0, CIEL_IOCTL_WALLPAPER_GET, 0) != (saved || partial ? 2 : 0))
        return 7;
    if (ciel_ioctl(0, CIEL_IOCTL_KBD_GET_LAYOUT, 0) != (saved ? 1 : 0) ||
        ciel_ioctl(0, CIEL_IOCTL_MOUSE_SPEED_GET, 0) != (saved ? 4 : 2))
        return 8;
    ciel_audio_settings_t audio;
    if (ciel_ioctl(0, CIEL_IOCTL_AUDIO_GET, (uintptr_t)&audio) ||
        audio.volume != (saved ? 32u : 80u) || audio.muted != (unsigned)saved)
        return 9;
    if (ciel_ioctl(0, CIEL_IOCTL_DISPLAY_LIST, (uintptr_t)&modes) ||
        modes.current.width != (saved ? 640 : 800) || modes.current.height != (saved ? 480 : 600) ||
        modes.current.bpp != 32)
        return 10;
    return 0;
}
