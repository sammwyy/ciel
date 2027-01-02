#include "internal.h"
#include <ciel/compositor.h>
#include <ciel/window_manager.h>

/* All GUI window operations are served by the Ring-3 desktop server over IPC.
 * Only the kernel-backed icon atlas (CIEL_SYS_ICON) and file preview cache
 * (CIEL_SYS_PREVIEW) remain as direct kernel syscalls. */
void sys_gui_open(regs_t *frame)           { frame->eax = (uint32_t)-1; }
void sys_gui_cells(regs_t *frame)          { frame->eax = (uint32_t)-1; }
void sys_gui_present(regs_t *frame)        { frame->eax = (uint32_t)-1; }
void sys_gui_event(regs_t *frame)          { frame->eax = (uint32_t)-1; }
void sys_gui_drag(regs_t *frame)           { frame->eax = (uint32_t)-1; }
void sys_gui_close(regs_t *frame)          { frame->eax = (uint32_t)-1; }
void sys_gui_blit(regs_t *frame)           { frame->eax = (uint32_t)-1; }
void sys_gui_surface_size(regs_t *frame)   { frame->eax = (uint32_t)-1; }
void sys_gui_surface_config(regs_t *frame) { frame->eax = (uint32_t)-1; }
void sys_gui_surface_tile(regs_t *frame)   { frame->eax = (uint32_t)-1; }
void sys_gui_surface_update(regs_t *frame) { frame->eax = (uint32_t)-1; }
void sys_gui_theme(regs_t *frame)
{
    unsigned bytes = frame->ecx ? frame->ecx : CIEL_GUI_THEME_V1_SIZE;
    if (bytes > sizeof(ciel_gui_theme_t)) {
        frame->eax = (uint32_t)-1;
        return;
    }
    ciel_gui_theme_t theme = desktop_colors->ui;
    if (bytes == CIEL_GUI_THEME_V1_SIZE)
        theme.revision = 1;
    frame->eax = copy_to_user(frame->ebx, &theme, bytes) ? 0 : (uint32_t)-1;
}
void sys_gui_resize(regs_t *frame)         { frame->eax = (uint32_t)-1; }
void sys_gui_hover(regs_t *frame)          { frame->eax = (uint32_t)-1; }
void sys_gui_timer(regs_t *frame)          { frame->eax = (uint32_t)-1; }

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
