#include "internal.h"
#include <ciel/audio/user_audio.h>

void sys_audio_open(regs_t *frame)
{
    frame->eax = (uint32_t)user_audio_open(process_current_pid(), frame->ebx);
}

void sys_pcm_open(regs_t *frame)
{
    ciel_pcm_format_t format;
    if (!copy_from_user(&format, frame->ebx, sizeof(format))) {
        frame->eax = (uint32_t)-1;
        return;
    }
    frame->eax = (uint32_t)user_audio_open_format(process_current_pid(),
                                                  &format);
}

void sys_audio_write(regs_t *frame)
{
    int frame_bytes = user_audio_frame_bytes(process_current_pid(),
                                            (int)frame->ebx);
    uint8_t samples[256 * 2 * sizeof(int16_t)];
    if (!frame->edx || frame->edx > 256 || frame_bytes < 0 ||
        !copy_from_user(samples, frame->ecx, frame->edx * (size_t)frame_bytes)) {
        frame->eax = (uint32_t)-1;
        return;
    }
    frame->eax = (uint32_t)user_audio_write_raw(
        process_current_pid(), frame->ebx, samples, frame->edx);
}

void sys_audio_control(regs_t *frame)
{
    frame->eax = (uint32_t)user_audio_control(process_current_pid(),
                                              frame->ebx, frame->ecx);
}

void sys_pcm_wait(regs_t *frame)
{
    int ready = user_audio_wait_ready(process_current_pid(),
                                      frame->ebx, frame->ecx);
    if (ready == 0)
        process_block_audio(frame, frame->ecx);
    frame->eax = ready < 0 ? (uint32_t)-1 : 0;
}
