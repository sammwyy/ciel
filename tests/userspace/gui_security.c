#include <ciel/api.h>
#include <ciel/string.h>

int main(void)
{
    ciel_gui_event_t event;
    ciel_dirent_t entry;
    ciel_system_info_t info;
    int ok = ciel_gui_close(1) == -1 &&
             ciel_gui_event(1, &event) == -1 &&
             ciel_gui_present(1, (const char *)0x00100000u, 1, 1) == -1 &&
             ciel_gui_event(1, (ciel_gui_event_t *)0x00100000u) == -1 &&
             ciel_open_flags("/apps/terminal.app/main.elf",
                              CIEL_O_WRONLY | CIEL_O_TRUNC) == CIEL_ERR_READ_ONLY &&
             ciel_unlink("/apps/terminal.app/main.elf") == CIEL_ERR_READ_ONLY &&
             ciel_stat("/apps/terminal.app/main.elf", &entry) == 1 &&
             ciel_sysinfo((ciel_system_info_t *)0x00100000u) == -1 &&
             ciel_sysinfo(&info) == 0 && info.memory_total_kib > 0 &&
             ciel_ioctl(3, CIEL_IOCTL_KBD_SET_LAYOUT, CIEL_KBD_ES) == -1 &&
             ciel_ioctl(0, CIEL_IOCTL_KBD_SET_LAYOUT, 99) == -1 &&
             ciel_pty((int *)0x00100000u) == -1 &&
             ciel_gui_cells(1, "x", (const unsigned char *)0x00100000u, 1, 1) == -1 &&
             ciel_gui_blit(1, (const uint32_t *)0x00100000u, 32, 16) == -1 &&
             ciel_gui_timer(1, 20) == -1 &&
             ciel_job(CIEL_JOB_KILL, 1) == -1 &&
             ciel_kill(1) == -1 &&
             ciel_audio_open(1) == -1 &&
             ciel_audio_write(1, (const int16_t *)0x00100000u, 1) == -1 &&
             ciel_audio_control(1, CIEL_AUDIO_CLOSE) == -1;
    const char *message = ok ? "ring3: GUI handles and files isolated\n" :
                               "ring3: GUI isolation FAILED\n";
    ciel_write(1, message, strlen(message));
    return ok ? 0 : 1;
}
