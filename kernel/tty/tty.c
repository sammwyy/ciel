#include <arch/platform.h>
#include <ciel/audio/audio.h>
#include <ciel/fs/catalog.h>
#include <ciel/tty/console.h>
#include <ciel/device/input.h>
#include <ciel/mm/memory.h>
#include <ciel/proc/process.h>
#include <ciel/audio/speaker.h>
#include <ciel/fs/storage.h>
#include <ciel/lib/string.h>
#include <ciel/sched/thread.h>
#include <ciel/tty/tty.h>

static int shell;
static bool graphical, transition, locked;
static volatile bool playing;
static void (*diagnostic)(unsigned);

void tty_test_hook(void (*hook)(unsigned))
{
    diagnostic = hook;
}

static void melody(void *arg)
{
    UNUSED(arg);
    audio_play_doremi();
    playing = false;
    thread_exit();
}

static int power(unsigned op)
{
    if (storage_sync_all())
        return -1;
    if (op == CIEL_SYS_REBOOT)
        arch_reboot();
    arch_shutdown();
    return -1;
}

int tty_action(unsigned op, unsigned value)
{
    if (op == CIEL_SYS_BEEP && (value >> 16) >= 20 && (value & 65535) <= 5000) {
        speaker_beep(value >> 16, value & 65535);
        return 0;
    }
    if (op == CIEL_SYS_DOREMI && !playing && audio_available()) {
        kernel_thread_t *worker = thread_spawn("doremi", melody, NULL);
        if (!worker)
            return -1;
        playing = true;
        thread_detach(worker);
        return 0;
    }
    if (!process_session_authorized())
        return -1;
    if (op == CIEL_SYS_SHUTDOWN || op == CIEL_SYS_REBOOT)
        return power(op);
    if (op == CIEL_SYS_DESKTOP && shell == (int)process_current_pid() && graphical &&
        !storage_sync_all()) {
        transition = true;
        return 0;
    }
    if (op == CIEL_SYS_CRASH && diagnostic) {
        if (!value)
            return 0;
        diagnostic(value);
    }
    return -1;
}

void tty_start(const char *warning, bool allow_desktop)
{
    graphical = allow_desktop;
    transition = false;
    console_clear();
    if (warning)
        console_printf("Warning: %s\n", warning);
    const char *argv[] = { "/system/bin/shell.elf" };
    fs_node_t *file = command_resolve(fs_root(), argv[0]);
    shell = process_spawn(file, known_path(CIEL_PATH_HOME), 1, argv);
    if (shell <= 0)
        console_write("Recovery console\nCommands: mem, retry, reboot, shutdown\nrecovery> ");
    klog("[tty] text console ready\n");
}

void tty_locked_recovery(void)
{
    locked = true;
    console_write("\n    Recovery console (locked)\n    Commands: mem, reboot, shutdown\n\nrecovery> ");
    klog("[tty] refusing unauthenticated fallback; locked recovery\n");
}

/* This monitor cannot run commands from removable media, or start a
 * system shell after authentication or profile selection failed. */
static void monitor(char c)
{
    static char line[16];
    static unsigned length;
    if (c == '\n') {
        line[length] = 0;
        length = 0;
        console_putc(c);
        if (!locked && !strcmp(line, "retry")) {
            tty_start(NULL, graphical);
            return;
        }
        if (!strcmp(line, "reboot") || !strcmp(line, "shutdown"))
            power(*line == 'r' ? CIEL_SYS_REBOOT : CIEL_SYS_SHUTDOWN);
        else if (!strcmp(line, "mem"))
            console_printf("%u KiB free\n", (unsigned)(pmm_free_bytes() / 1024));
        else
            console_write(locked ? "mem, reboot, shutdown\n" : "mem, retry, reboot, shutdown\n");
        console_write("recovery> ");
    } else if (c == '\b' && length) {
        length--;
        console_putc(c);
    } else if (c >= ' ' && length + 1 < sizeof(line)) {
        line[length++] = c;
        console_putc(c);
    }
}

bool tty_step(void *context)
{
    UNUSED(context);
    if (shell > 0 && process_reap(shell, NULL)) {
        shell = 0;
        if (transition)
            return true;
        tty_start(NULL, graphical);
    }
    key_event_t key;
    while (keyboard_poll(&key)) {
        char c = key.ch;
        if (key.code == KEY_DELETE)
            c = 4;
        else if (key.code && key.code <= 31)
            c = key.code;
        if ((key.mods & KMOD_CTRL) && (c | 32) >= 'a' && (c | 32) <= 'z')
            c &= 31;
        if (shell <= 0)
            monitor(c);
        else if (key.code >= KEY_UP && key.code <= KEY_END) {
            process_console_key(shell, 27);
            process_console_key(shell, '[');
            process_console_key(shell, "ABDCHF"[key.code - KEY_UP]);
        } else if (c)
            process_console_key(shell, c);
    }
    return false;
}
