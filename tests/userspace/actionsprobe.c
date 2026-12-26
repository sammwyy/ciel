#include <ciel/libc.h>
#include <ciel/string.h>

int main(int argc, char **argv)
{
    if (argc > 1 && strcmp(argv[1], "--playlist") == 0) {
        int ok = ciel_copy("/apps/media/demo.wav",
                            "/users/sammy/one.wav") == 0 &&
                 ciel_copy("/apps/media/demo.wav",
                            "/users/sammy/two.wav") == 0;
        const char *message = ok ? "ring3: playlist ready\n" :
                                   "ring3: playlist FAILED\n";
        ciel_write(1, message, strlen(message));
        return ok ? 0 : 1;
    }
    const char *dir = "/users/sammy/actions-probe";
    const char *source = "/users/sammy/actions-probe/source";
    const char *copy = "/users/sammy/actions-probe/copy";
    const char *moved = "/users/sammy/actions-probe/moved";
    int ok = ciel_mkdir(dir) == 0;
    int fd = ciel_open_flags(source, CIEL_O_WRONLY | CIEL_O_CREAT);
    ok &= fd >= 0;
    if (fd >= 0) {
        ok &= ciel_write(fd, "seed", 4) == 4;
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
    ok &= ciel_copy(source, moved) == -1;
    ok &= ciel_rename(source, "/apps/forbidden") == -1;
    ok &= ciel_rename(source, "/system/forbidden") == -1;
    ok &= ciel_rename(source, "/drive/forbidden") == -1;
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
    const char *sample = "/users/sammy/actions-probe/demo.wav";
    ciel_dirent_t original, copied;
    ok &= ciel_stat("/apps/media/demo.wav", &original) == 1 &&
          original.size > 64 * 1024;
    ok &= ciel_copy("/apps/media/demo.wav", sample) == 0;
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
