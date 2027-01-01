#include "internal.h"

#define CLIP_HIST_MAX 8
#define CLIP_HIST_LEN 256

static uint8_t clipboard[CIEL_CLIPBOARD_MAX];
static uint32_t clipboard_size, clipboard_kind;

static char     hist_text[CLIP_HIST_MAX][CLIP_HIST_LEN];
static uint16_t hist_len[CLIP_HIST_MAX];
static size_t   hist_count;

static void history_record(const uint8_t *data, uint32_t size)
{
    if (!size)
        return;
    size_t len = size < CLIP_HIST_LEN - 1 ? size : CLIP_HIST_LEN - 1;
    /* Remove duplicate if already in history so it promotes to slot 0. */
    for (size_t i = 0; i < hist_count; i++) {
        if (hist_len[i] == len && !memcmp(hist_text[i], data, len)) {
            for (size_t j = i; j > 0; j--) {
                memcpy(hist_text[j], hist_text[j - 1], CLIP_HIST_LEN);
                hist_len[j] = hist_len[j - 1];
            }
            memcpy(hist_text[0], data, len);
            hist_text[0][len] = '\0';
            hist_len[0] = (uint16_t)len;
            return;
        }
    }
    if (hist_count < CLIP_HIST_MAX)
        hist_count++;
    for (size_t j = hist_count - 1; j > 0; j--) {
        memcpy(hist_text[j], hist_text[j - 1], CLIP_HIST_LEN);
        hist_len[j] = hist_len[j - 1];
    }
    memcpy(hist_text[0], data, len);
    hist_text[0][len] = '\0';
    hist_len[0] = (uint16_t)len;
}

size_t clipboard_history_count(void)
{
    return hist_count;
}

const char *clipboard_history_at(size_t index, size_t *len)
{
    if (index >= hist_count)
        return NULL;
    if (len)
        *len = hist_len[index];
    return hist_text[index];
}

bool clipboard_history_select(size_t index)
{
    if (index >= hist_count || !hist_len[index])
        return false;
    uint16_t len = hist_len[index];
    memcpy(clipboard, hist_text[index], len);
    clipboard_size = len;
    clipboard_kind = CIEL_CLIPBOARD_TEXT;
    history_record(clipboard, clipboard_size);
    return true;
}

void clipboard_clear(void)
{
    memset(clipboard, 0, sizeof(clipboard));
    memset(hist_text, 0, sizeof(hist_text));
    memset(hist_len, 0, sizeof(hist_len));
    clipboard_size = clipboard_kind = 0;
    hist_count = 0;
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
    if (clipboard_kind == CIEL_CLIPBOARD_TEXT)
        history_record(clipboard, clipboard_size);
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
