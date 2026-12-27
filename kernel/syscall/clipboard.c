#include "internal.h"

static uint8_t clipboard[CIEL_CLIPBOARD_MAX];
static uint32_t clipboard_size, clipboard_kind;

void clipboard_clear(void)
{
    memset(clipboard, 0, sizeof(clipboard));
    clipboard_size = clipboard_kind = 0;
}

void sys_clipboard_set(regs_t *frame)
{
    if (!frame->ecx || frame->ecx > sizeof(clipboard) ||
        frame->edx < CIEL_CLIPBOARD_TEXT ||
        frame->edx > CIEL_CLIPBOARD_FILE_MOVE ||
        !copy_from_user(clipboard, frame->ebx, frame->ecx)) {
        frame->eax = (uint32_t)-1;
        return;
    }
    clipboard_size = frame->ecx;
    clipboard_kind = frame->edx;
    frame->eax = 0;
}

void sys_clipboard_get(regs_t *frame)
{
    if (!clipboard_size || frame->ecx < clipboard_size ||
        !process_user_buffer(frame->edx, sizeof(uint32_t), true) ||
        !copy_to_user(frame->ebx, clipboard, clipboard_size) ||
        !copy_to_user(frame->edx, &clipboard_kind, sizeof(clipboard_kind))) {
        frame->eax = (uint32_t)-1;
        return;
    }
    frame->eax = clipboard_size;
}
