#include "internal.h"
#include <ciel/window_manager.h>
#include <ciel/user_window.h>

void sys_gui_open(regs_t *frame)
{
    char title[64];
    if (!frame->ecx || frame->ecx >= sizeof(title) ||
        !copy_from_user(title, frame->ebx, frame->ecx)) {
        frame->eax = (uint32_t)-1;
        return;
    }
    title[frame->ecx] = '\0';
    frame->eax = (uint32_t)desktop_user_window_open(process_current_pid(),
                     title, (int)frame->edx, (int)frame->esi);
}

void sys_gui_cells(regs_t *frame)
{
    unsigned columns = frame->esi & 65535, rows = frame->esi >> 16;
    unsigned n = columns * rows;
    frame->eax = n <= CIEL_GUI_TEXT_SIZE && process_user_buffer(frame->ecx, n, false) &&
                 process_user_buffer(frame->edx, n, false) ?
                 desktop_user_window_present(process_current_pid(), frame->ebx,
                     (char *)frame->ecx, n, columns, (uint8_t *)frame->edx) : -1;
}

void sys_gui_present(regs_t *frame)
{
    if (!frame->edx || frame->edx > CIEL_GUI_TEXT_SIZE ||
        !process_user_buffer(frame->ecx, frame->edx, false)) {
        frame->eax = (uint32_t)-1;
        return;
    }
    frame->eax = (uint32_t)desktop_user_window_present(process_current_pid(),
                        frame->ebx, (const char *)(uintptr_t)frame->ecx,
                        frame->edx, frame->esi, NULL);
}

void sys_gui_event(regs_t *frame)
{
    if (!process_user_buffer(frame->ecx, sizeof(ciel_gui_event_t), true)) {
        frame->eax = (uint32_t)-1;
        return;
    }
    ciel_gui_event_t event;
    int result = desktop_user_window_next(process_current_pid(), frame->ebx,
                                           &event);
    if (result == 0)
        process_block_gui(frame, frame->ecx);
    if (result > 0 && !copy_to_user(frame->ecx, &event, sizeof(event)))
        result = -1;
    frame->eax = (uint32_t)result;
}

void sys_gui_drag(regs_t *frame)
{
    ciel_drag_request_t r;
    unsigned op = frame->ecx;
    frame->eax = CIEL_ERR_INVALID;
    if (!copy_from_user(&r, frame->edx, sizeof(r)))
        return;
    if (op == CIEL_DRAG_FILES || op == CIEL_DRAG_FOLDER || op == CIEL_DRAG_READ) {
        unsigned limit = op == CIEL_DRAG_READ ? CIEL_DROP_MAX + CIEL_PATH_MAX :
                         op == CIEL_DRAG_FILES ? CIEL_DROP_MAX : CIEL_PATH_MAX;
        if (!r.bytes || r.bytes > limit ||
            !process_user_buffer(r.address, r.bytes, op == CIEL_DRAG_READ))
            return;
    }
    frame->eax = desktop_user_drag(process_current_pid(), frame->ebx, op, &r);
}

void sys_gui_close(regs_t *frame)
{
    frame->eax = (uint32_t)desktop_user_window_close(process_current_pid(),
                                                      frame->ebx);
}

void sys_gui_blit(regs_t *frame)
{
    if (!frame->edx || !frame->esi ||
        frame->edx > CIEL_GUI_IMAGE_WIDTH ||
        frame->esi > CIEL_GUI_IMAGE_HEIGHT ||
        !process_user_buffer(frame->ecx,
                             frame->edx * frame->esi * sizeof(uint32_t),
                             false)) {
        frame->eax = (uint32_t)-1;
        return;
    }
    frame->eax = (uint32_t)desktop_user_window_blit(
        process_current_pid(), frame->ebx,
        (const uint32_t *)(uintptr_t)frame->ecx, frame->edx, frame->esi);
}

void sys_gui_surface_size(regs_t *frame)
{
    ciel_gui_size_t size;
    if (!process_user_buffer(frame->ecx, sizeof(size), true)) {
        frame->eax = (uint32_t)-1;
        return;
    }
    int result = desktop_user_window_size(process_current_pid(),
                                           frame->ebx, &size);
    if (result == 0 && !copy_to_user(frame->ecx, &size, sizeof(size)))
        result = -1;
    frame->eax = (uint32_t)result;
}

void sys_gui_surface_config(regs_t *frame)
{
    frame->eax = (uint32_t)desktop_user_window_surface_config(
        process_current_pid(), frame->ebx, frame->ecx, frame->edx);
}

void sys_gui_surface_tile(regs_t *frame)
{
    ciel_gui_tile_t tile;
    if (!copy_from_user(&tile, frame->ebx, sizeof(tile))) {
        frame->eax = (uint32_t)-1;
        return;
    }
    if (!tile.width || !tile.height ||
        tile.width > CIEL_GUI_TILE_MAX_WIDTH ||
        tile.height > CIEL_GUI_TILE_MAX_HEIGHT ||
        !process_user_buffer(tile.pixels,
                             (size_t)tile.width * tile.height *
                                 sizeof(uint32_t), false)) {
        frame->eax = (uint32_t)-1;
        return;
    }
    frame->eax = (uint32_t)desktop_user_window_surface_tile(
        process_current_pid(), &tile,
        (const uint32_t *)(uintptr_t)tile.pixels);
}

void sys_gui_surface_update(regs_t *frame)
{
    frame->eax = (uint32_t)desktop_user_window_surface_update(
        process_current_pid(), frame->ebx, frame->ecx);
}

void sys_preview(regs_t *frame)
{
    frame->eax = process_preview(frame->ebx, frame->ecx, frame->edx, frame->esi);
}

void sys_icon(regs_t *frame)
{
    char name[CIEL_ICON_KEY_MAX];
    uint32_t size = frame->ecx;
    if (!size || size > CIEL_ICON_MAX ||
        !copy_string(frame->ebx, name, sizeof(name)) ||
        !process_user_buffer(frame->edx, size * size * sizeof(uint32_t),
                             true)) {
        frame->eax = (uint32_t)-1;
        return;
    }
    frame->eax = icon_render(name, (int)size,
                             (uint32_t *)(uintptr_t)frame->edx) ? 0
                                                                : (uint32_t)-1;
}

void sys_gui_theme(regs_t *frame)
{
    unsigned bytes = frame->ecx ? frame->ecx : CIEL_GUI_THEME_V1_SIZE;
    if (bytes != CIEL_GUI_THEME_V1_SIZE &&
        bytes != sizeof(ciel_gui_theme_t)) {
        frame->eax = (uint32_t)-1;
        return;
    }
    ciel_gui_theme_t theme;
    desktop_user_window_theme(&theme);
    if (bytes == CIEL_GUI_THEME_V1_SIZE)
        theme.revision = 1;
    frame->eax = copy_to_user(frame->ebx, &theme, bytes) ? 0 : -1;
}

void sys_gui_resize(regs_t *frame)
{
    frame->eax = desktop_user_window_resize(process_current_pid(), frame->ebx,
                                             frame->ecx, frame->edx);
}

void sys_gui_hover(regs_t *frame)
{
    frame->eax = desktop_user_window_hover(process_current_pid(), frame->ebx, frame->ecx);
}

void sys_gui_timer(regs_t *frame)
{
    frame->eax = (uint32_t)desktop_user_window_timer(
        process_current_pid(), frame->ebx, frame->ecx);
}
