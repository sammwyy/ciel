#include <ciel/api.h>
#include <ciel/string.h>

static int old_palette_is_bounded(void)
{
    struct {
        uint32_t colors[CIEL_GUI_THEME_V1_SIZE / sizeof(uint32_t)];
        uint32_t guard;
    } old = { .guard = 0x13579bdfu };
    int result;
    __asm__ volatile ("int $0x80"
                      : "=a"(result)
                      : "a"(CIEL_SYS_GUI_THEME), "b"((uint32_t)&old),
                        "c"(0u), "d"(0u)
                      : "memory");
    return result == 0 && old.colors[0] == 1 &&
           old.guard == 0x13579bdfu;
}

int main(void)
{
    int handle = ciel_gui_open("Surface test", 240, 180);
    if (handle < 0)
        return 1;
    ciel_gui_size_t size;
    ciel_gui_theme_t theme;
    ciel_memory_info_t before, after;
    uint32_t pixel = 0x00335577;
    int ok = ciel_gui_surface_size(handle, &size) == 0 &&
             size.width > 32 && size.height > 32 &&
             ciel_gui_theme(&theme) == 0 && theme.revision == 2 &&
             old_palette_is_bounded() &&
             ciel_gui_surface_size(handle,
                    (ciel_gui_size_t *)0x00100000u) == -1 &&
             ciel_gui_surface_config(handle, 0, 32) == -1 &&
             ciel_gui_surface_config(handle, size.width + 1, 32) == -1 &&
             ciel_process_memory(ciel_getpid(), &before) == 0 &&
             ciel_gui_surface_config(handle, 32, 32) == 0 &&
             ciel_process_memory(ciel_getpid(), &after) == 0 &&
             after.graphics_kib == before.graphics_kib + 4 &&
             ciel_gui_surface_update(handle + 1, 0) == -1 &&
             ciel_gui_surface_update(handle, 2) == -1 &&
             ciel_gui_surface_update(handle, 1) == -1 &&
             ciel_gui_surface_update(handle, 0) == 0 &&
             ciel_gui_surface_tile(handle, 0, 0, 1, 1,
                                   (const uint32_t *)0x00100000u) == -1 &&
             ciel_gui_surface_tile(handle, 32, 0, 1, 1, &pixel) == -1 &&
             ciel_gui_surface_tile(handle, 0xffffffffu, 0, 1, 1,
                                   &pixel) == -1 &&
             ciel_gui_surface_tile(handle, 0, 0, 65, 1, &pixel) == -1 &&
             ciel_gui_surface_tile(handle + 1, 0, 0, 1, 1, &pixel) == -1 &&
             ciel_gui_surface_tile(handle, 0, 0, 1, 1, &pixel) == 0 &&
             ciel_gui_surface_update(handle, 1) == 0 &&
             ciel_gui_surface_update(handle, 1) == -1 &&
             ciel_gui_close(handle) == 0 &&
             ciel_process_memory(ciel_getpid(), &after) == 0 &&
             !after.graphics_kib && !after.cache_kib &&
             ciel_gui_surface_update(handle, 0) == -1 &&
             ciel_gui_surface_tile(handle, 0, 0, 1, 1, &pixel) == -1;
    if (!ok)
        ciel_gui_close(handle);
    const char *message = ok ? "ring3: surface bounds and theme isolated\n" :
                               "ring3: surface isolation FAILED\n";
    ciel_write(1, message, strlen(message));
    return ok ? 0 : 1;
}
