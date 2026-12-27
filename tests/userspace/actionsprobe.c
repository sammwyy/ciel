#include <ciel/api.h>
#include <ciel/string.h>

int main(void)
{
    char dir[CIEL_PATH_MAX];
    const char *source = "source", *copy = "copy", *moved = "moved";
    if (ciel_path(CIEL_PATH_HOME, "actions-probe", dir, sizeof(dir)) ||
        ciel_mkdir(dir) || ciel_chdir(dir))
        return 1;
    int ok = 1;
    int fd = ciel_open_flags(source, CIEL_O_RDWR | CIEL_O_CREAT);
    ok &= fd >= 0;
    if (fd >= 0) {
        ok &= ciel_write(fd, "seed", 4) == 4;
        int reader = ciel_open(source);
        char live[5] = {0};
        ok &= ciel_rename(source, moved) == 0 && ciel_unlink(moved) == 0;
        int replacement = ciel_open_flags(source, CIEL_O_CREAT | CIEL_O_WRONLY);
        ok &= replacement >= 0 && ciel_write(replacement, "seed", 4) == 4;
        ciel_close(replacement);
        ok &= ciel_seek(fd, 0) == 0 && ciel_write(fd, "live", 4) == 4;
        ok &= ciel_read(reader, live, 4) == 4 && !strcmp(live, "live");
        ok &= ciel_seek(reader, 0x100000009ULL) == 0x100000009ULL &&
              ciel_read(reader, live, 1) == 0;
        ciel_close(reader);
        ciel_close(fd);
    }
    ok &= ciel_copy(source, copy) == 0;
    fd = ciel_open(copy);
    char text[8] = {0};
    ok &= fd >= 0;
    if (fd >= 0) {
        ok &= ciel_seek(fd, 1) == 1;
        ok &= ciel_read(fd, text, 3) == 3;
        ciel_close(fd);
    }
    ok &= strcmp(text, "eed") == 0;
    ok &= ciel_rename(copy, moved) == 0;
    ok &= ciel_copy(source, moved) == CIEL_ERR_EXISTS;
    ok &= ciel_rename(source, "/apps/forbidden") == CIEL_ERR_CROSS_DEVICE;
    ok &= ciel_rename(source, "/system/forbidden") == CIEL_ERR_CROSS_DEVICE;
    ok &= ciel_rename(source, "/volumes/forbidden") == CIEL_ERR_READ_ONLY;
    int invalid;
    __asm__ volatile("int $0x80" : "=a"(invalid)
                     : "a"(CIEL_SYS_COPY), "b"(source),
                       "c"(strlen(source)), "d"(0xfffffffcu), "S"(8u)
                     : "memory");
    ok &= invalid == -1;
    __asm__ volatile("int $0x80" : "=a"(invalid)
                     : "a"(CIEL_SYS_CLIPBOARD_SET),
                       "b"(0xfffffffcu), "c"(8u),
                       "d"(CIEL_CLIPBOARD_TEXT) : "memory");
    ok &= invalid == -1;
    unsigned kind = 0;
    ok &= ciel_clipboard_set("hello", 5, CIEL_CLIPBOARD_TEXT) == 0;
    ok &= ciel_clipboard_get(text, sizeof(text), &kind) == 5;
    ok &= kind == CIEL_CLIPBOARD_TEXT &&
          memcmp(text, "hello", 5) == 0;
    const char *sample = "demo.wav";
    ciel_dirent_t original, copied;
    ok &= ciel_stat("/apps/media_player.app/assets/demo.wav", &original) == 1 &&
          original.size > 64 * 1024;
    ok &= ciel_copy("/apps/media_player.app/assets/demo.wav", sample) == 0;
    ok &= ciel_stat(sample, &copied) == 1 &&
          copied.size == original.size;
    fd = ciel_open(sample);
    ok &= fd >= 0;
    if (fd >= 0) {
        ok &= ciel_seek(fd, 44) == 44;
        ciel_close(fd);
    }
    ciel_audio_settings_t audio;
    if (ciel_ioctl(0, CIEL_IOCTL_AUDIO_GET,
                    (unsigned)(uintptr_t)&audio) == 0) {
        ciel_audio_settings_t bad = audio;
        bad.volume = 101;
        ok &= ciel_ioctl(0, CIEL_IOCTL_AUDIO_SET,
                          (unsigned)(uintptr_t)&bad) == -1;
        ciel_audio_settings_t after;
        ok &= ciel_ioctl(0, CIEL_IOCTL_AUDIO_GET,
                          (unsigned)(uintptr_t)&after) == 0 &&
              after.volume == audio.volume;
    }
    ciel_net_settings_t network, after_network;
    ok &= ciel_ioctl(0, CIEL_IOCTL_NET_GET,
                      (unsigned)(uintptr_t)&network) == 0;
    ciel_net_settings_t invalid_network = network;
    invalid_network.address = 0x0a000002u;
    invalid_network.netmask = 0xff00ff00u;
    ok &= ciel_ioctl(0, CIEL_IOCTL_NET_MANUAL,
                      (unsigned)(uintptr_t)&invalid_network) == -1;
    ok &= ciel_ioctl(0, CIEL_IOCTL_NET_GET,
                      (unsigned)(uintptr_t)&after_network) == 0 &&
          memcmp(&after_network, &network, sizeof(network)) == 0;
    ok &= ciel_ioctl(0, CIEL_IOCTL_NET_GET, 0xfffffffcu) == -1;
    if (network.configured && network.gateway) {
        ok &= ciel_ioctl(0, CIEL_IOCTL_NET_PING, network.gateway) >= 0;
        ok &= ciel_ioctl(0, CIEL_IOCTL_NET_START, CIEL_IOCTL_NET_DHCP) == 0 &&
              ciel_ioctl(0, CIEL_IOCTL_NET_START, CIEL_IOCTL_NET_DHCP) < 0;
        int result = CIEL_AGAIN;
        for (unsigned i = 0; result == CIEL_AGAIN && i < 100; i++) {
            ciel_wait_many(NULL, 0, 20);
            result = ciel_ioctl(0, CIEL_IOCTL_NET_POLL, 0);
        }
        ok &= result == 0 && ciel_ioctl(0, CIEL_IOCTL_NET_POLL, 0) == -1;
    }
    ok &= ciel_ioctl(0, CIEL_IOCTL_WALLPAPER, 99) == -1;
    ok &= ciel_ioctl(0, CIEL_IOCTL_DISPLAY_MODE, 0) == -1;
    ciel_unlink(sample);
    ciel_unlink(moved);
    ciel_unlink(source);
    ciel_unlink(dir);
    const char *result = ok ? "ring3: actions isolated\n" :
                              "ring3: actions FAILED\n";
    ciel_write(1, result, strlen(result));
    return ok ? 0 : 1;
}
