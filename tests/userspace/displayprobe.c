#include <ciel/api.h>
#include <ciel/string.h>

static ciel_display_modes_t modes;

static int apply(ciel_display_mode_t mode)
{
    return ciel_ioctl(0, CIEL_IOCTL_DISPLAY_APPLY, (unsigned)(uintptr_t)&mode);
}

static int current(ciel_display_mode_t expected)
{
    ciel_system_info_t info;
    return !ciel_ioctl(0, CIEL_IOCTL_DISPLAY_LIST, (unsigned)(uintptr_t)&modes) &&
           modes.count && modes.count <= CIEL_DISPLAY_MODES &&
           !memcmp(&modes.current, &expected, sizeof(expected)) &&
           !ciel_sysinfo(&info) && info.screen_width == expected.width &&
           info.screen_height == expected.height;
}

int main(void)
{
    if (ciel_ioctl(0, CIEL_IOCTL_DISPLAY_LIST, (unsigned)(uintptr_t)&modes))
        return 1;
    ciel_display_mode_t original = modes.current;
    ciel_display_mode_t invalid = original;
    invalid.hz = 777;
    if (apply(invalid) >= 0 || apply((ciel_display_mode_t){1, 1, 16, 0}) >= 0 ||
        !current(original))
        return 2;
    ciel_display_mode_t target[2];
    unsigned count = 0;
    for (unsigned i = 0; i < modes.count; i++)
        if (modes.modes[i].width == 640 && modes.modes[i].height == 480 && count < 2)
            target[count++] = modes.modes[i];
    if (!count || original.width == 640)
        return 3;
    ciel_system_info_t before, after;
    if (ciel_sysinfo(&before))
        return 6;
    for (unsigned i = 0; i < count; i++)
        if (apply(target[i]) || !current(target[i]))
            return 4;
    unsigned released = (original.width * original.height - 640 * 480) / 256;
    if (ciel_sysinfo(&after) || after.memory_free_kib + 64 < before.memory_free_kib + released)
        return 7;
    if (apply(original) || !current(original))
        return 5;
    /* Driver-provided 16:9 modes must work even without a matching VBE ID. */
    for (unsigned i = 0; i < modes.count; i++) {
        ciel_display_mode_t wide = modes.modes[i];
        if (wide.width != 960 || wide.height != 540 || wide.bpp != 32)
            continue;
        if (apply(wide) || !current(wide))
            return 8;
        return apply(original) || !current(original) ? 9 : 0;
    }
    return 10;
}
