#include <ciel/arch.h>
#include <ciel/console.h>
#include <ciel/fs.h>
#include <ciel/input.h>
#include <ciel/kernel.h>
#include <ciel/process.h>
#include <ciel/sh.h>
#include <ciel/storage.h>
#include <ciel/tty.h>

#define TTY_LINE_MAX 512

static shell_t *tty_shell;
static bool desktop_available;
static char tty_line[TTY_LINE_MAX];
static size_t tty_line_length;

static void tty_prompt(shell_t *sh)
{
    vga_text_printf("%s $ ", shell_cwd(sh));
}

static bool tty_execute(shell_t *sh, const char *line)
{
    stream_t out;
    stream_init(&out);
    out.putc_fn = vga_text_putc;
    shell_execute(sh, line, &out);
    vga_text_write(stream_text(&out));
    stream_free(&out);

    char arg[FS_PATH_MAX];
    sh_request_t sh_request = shell_take_request(sh, arg, sizeof(arg));
    switch (sh_request) {
    case SH_REQ_DESKTOP:
        if (!desktop_available) {
            vga_text_write("Desktop unavailable without the application archive.\n");
            break;
        }
        return true;
    case SH_REQ_CLEAR:
        vga_text_clear();
        break;
    case SH_REQ_REBOOT:
    case SH_REQ_SHUTDOWN:
        if (storage_sync_all()) {
            vga_text_write("Disk sync failed; shutdown cancelled.\n");
            break;
        }
        if (sh_request == SH_REQ_REBOOT)
            arch_reboot();
        arch_shutdown();
        break;
    case SH_REQ_EXIT:
        vga_text_write(desktop_available ? "Use 'desktop' to start the graphical session.\n" :
                                           "Use 'shutdown' to turn off Ciel.\n");
        break;
    case SH_REQ_ABOUT:
    case SH_REQ_SYSINFO:
        vga_text_write("This command requires the desktop. Run 'desktop'.\n");
        break;
    case SH_REQ_NONE:
        break;
    }
    return false;
}

void tty_start(const char *warning, bool allow_desktop)
{
    desktop_available = allow_desktop;
    tty_shell = shell_create("/");
    if (!tty_shell)
        panic("cannot allocate text shell");
    tty_line_length = 0;

    vga_text_clear();
    vga_text_write("Ciel text console\n");
    if (warning) {
        vga_text_set_color(VGA_YELLOW, VGA_BLACK);
        vga_text_printf("[WARN] %s\n", warning);
        vga_text_set_color(VGA_LGRAY, VGA_BLACK);
    }
    vga_text_write(allow_desktop ? "Type 'help' for commands or 'desktop' for graphics.\n\n" :
                                   "Type 'help' for commands.\n\n");
    klog("[tty] text console ready\n");
    tty_prompt(tty_shell);
}

bool tty_step(void *context)
{
    UNUSED(context);
    key_event_t key;
    while (keyboard_poll(&key)) {
        if ((key.mods & KMOD_CTRL) && (key.ch == 'c' || key.ch == 'C')) {
            vga_text_write("^C\n");
            process_cancel_input();
            tty_line_length = 0;
            tty_prompt(tty_shell);
        } else if (process_feed_key(&key)) {
            continue;
        } else if (key.code == KEY_BACKSPACE) {
            if (tty_line_length) {
                tty_line_length--;
                vga_text_putc('\b');
            }
        } else if (key.code == KEY_ENTER) {
            tty_line[tty_line_length] = '\0';
            vga_text_putc('\n');
            if (tty_execute(tty_shell, tty_line)) {
                shell_destroy(tty_shell);
                tty_shell = NULL;
                klog("[tty] starting desktop\n");
                return true;
            }
            tty_line_length = 0;
            tty_prompt(tty_shell);
        } else if (key.ch >= ' ' && key.ch <= '~' &&
                   tty_line_length + 1 < sizeof(tty_line)) {
            tty_line[tty_line_length++] = key.ch;
            vga_text_putc(key.ch);
        }
    }
    return false;
}
