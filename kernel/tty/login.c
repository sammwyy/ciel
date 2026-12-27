#include <arch/platform.h>
#include <ciel/core/accounts.h>
#include <ciel/device/input.h>
#include <ciel/kernel.h>
#include <ciel/lib/string.h>
#include <ciel/sched/runloop.h>
#include <ciel/tty/console.h>
#include <ciel/tty/tty.h>

static bool read_field(char *out, unsigned capacity, bool echo)
{
    unsigned length = 0;
    bool overflow = false;
    for (;;) {
        key_event_t key;
        if (!keyboard_poll(&key)) {
            kernel_loop_step(NULL, NULL);
            arch_idle();
            continue;
        }
        if (key.code == KEY_ENTER) {
            console_putc('\n');
            out[length] = 0;
            return !overflow;
        }
        if (key.code == KEY_BACKSPACE && length) {
            out[--length] = 0;
            if (echo)
                console_write("\b \b");
        } else if (key.ch >= 32 && key.ch <= 126) {
            if (length + 1 >= capacity)
                overflow = true;
            else {
                out[length++] = key.ch;
                if (echo)
                    console_putc(key.ch);
            }
        }
    }
}

int tty_login(fs_node_t *auth)
{
    unsigned delay = 1;
    fs_hold(auth);
    console_clear();
    console_set_color(CONSOLE_LCYAN, CONSOLE_BLACK);
    console_write("\n    " CIEL_NAME " " CIEL_VERSION "   /   Sign in\n\n");
    console_set_color(CONSOLE_LGRAY, CONSOLE_BLACK);
    for (unsigned i = 0; account_at(i); i++) {
        const ciel_user_t *user = account_at(i);
        if (!user->flags)
            console_printf("    %-16s  %.42s\n", user->username,
                           strcmp(user->username, user->display_name) ? user->display_name : "");
    }
    console_write("\n    Keyboard: US\n");
    for (;;) {
        char name[32], password[128];
        struct { unsigned uid; uint8_t salt[16], hash[32]; } record;
        console_write("\n    Username: ");
        klog("[login] user prompt\n");
        bool valid = read_field(name, sizeof(name), true);
        console_write("    Password: ");
        klog("[login] password prompt\n");
        valid &= read_field(password, sizeof(password), false);
        unsigned index = 0;
        while (account_at(index) && strcmp(account_at(index)->username, name))
            index++;
        if (!account_at(index)) {
            valid = false;
            index = 0;
        }
        if (!fs_read_at(auth, index * sizeof(record), &record, sizeof(record)) ||
            record.uid != account_at(index)->uid) {
            secret_clear(password, sizeof(password));
            secret_clear(&record, sizeof(record));
            fs_drop(auth);
            return -1;
        }
        console_write("    Verifying credentials...\n");
        valid &= !account_at(index)->flags;
        valid &= account_verify(password, record.salt, record.hash);
        secret_clear(password, sizeof(password));
        secret_clear(&record, sizeof(record));
        key_event_t key;
        while (keyboard_poll(&key))
            ;
        if (valid) {
            fs_drop(auth);
            console_clear();
            klog("[login] authenticated uid=%u\n", account_at(index)->uid);
            return index;
        }
        console_printf("    Sign-in failed. Retry in %u s.\n", delay);
        klog("[login] denied\n");
        timer_sleep(delay * 1000);
        delay = MIN(delay * 2, 16u);
    }
}
