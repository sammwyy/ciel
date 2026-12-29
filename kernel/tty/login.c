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

void tty_setup(account_setup_t *form)
{
    console_clear();
    console_write("\n    Ciel Setup / Create the first administrator\n"
                  "    Password: 15 to 127 characters.\n");
    klog("[setup] keyboard prompt\n");
    for (;;) {
        char layout[4];
        console_write("\n    Keyboard: English (US) or Spanish (ES) [US]: ");
        if (!read_field(layout, sizeof(layout), true))
            continue;
        if (!*layout || !kstrcasecmp(layout, "us")) {
            keyboard_set_layout(KEYBOARD_LAYOUT_US);
            break;
        }
        if (!kstrcasecmp(layout, "es")) {
            keyboard_set_layout(KEYBOARD_LAYOUT_ES);
            break;
        }
    }
    for (;;) {
        secret_clear(form, sizeof(*form));
        klog("[setup] administrator prompt (text)\n");
        console_write("\n    Username: ");
        bool valid = read_field(form->name, sizeof(form->name), true);
        console_write("    Password: ");
        valid &= read_field(form->password, sizeof(form->password), false);
        console_write("    Confirm password: ");
        valid &= read_field(form->confirm, sizeof(form->confirm), false);
        const char *error = valid ? account_setup_error(form) : "Field too long.";
        if (!error)
            break;
        console_printf("    %s\n", error);
    }
    console_write("    Creating account...\n");
}

int tty_login(fs_node_t *auth)
{
    unsigned delay = 1;
    console_clear();
    console_set_color(CONSOLE_LCYAN, CONSOLE_BLACK);
    console_write("\n    " CIEL_NAME " " CIEL_VERSION "   /   Sign in\n\n");
    console_set_color(CONSOLE_LGRAY, CONSOLE_BLACK);
    for (unsigned i = 0; account_at(i); i++) {
        const ciel_user_t *user = account_at(i);
        if (!(user->flags & CIEL_ACCOUNT_DISABLED))
            console_printf("    %-16s  %.42s\n", user->username,
                           strcmp(user->username, user->display_name) ? user->display_name : "");
    }
    console_printf("\n    Keyboard: %s\n", keyboard_get_layout() == KEYBOARD_LAYOUT_ES ? "ES" : "US");
    for (;;) {
        char name[32], password[128];
        bool valid = true;
        if (auth) {
            console_write("\n    Username: ");
            klog("[login] user prompt\n");
            valid = read_field(name, sizeof(name), true);
        } else {
            strcpy(name, account_at(0)->username);
            console_printf("\n    Username: %s\n", name);
        }
        console_write("    Password: ");
        klog("[login] %spassword prompt\n", auth ? "" : "demo ");
        valid &= read_field(password, sizeof(password), false);
        unsigned index = 0;
        while (account_at(index) && strcmp(account_at(index)->username, name))
            index++;
        console_write("    Verifying credentials...\n");
        int result = account_authenticate(auth, index, password);
        secret_clear(password, sizeof(password));
        if (result < 0)
            return -1;
        key_event_t key;
        while (keyboard_poll(&key))
            ;
        if (valid && result) {
            console_clear();
            klog("[login] authenticated uid=%u\n", account_at(index)->uid);
            return index;
        }
        console_printf("    Sign-in failed. Retry in %u s.\n", delay);
        char tip[CIEL_LOGIN_TIP_MAX + 1];
        account_tip(auth, index, tip);
        if (*tip)
            console_printf("    Tip: %s\n", tip);
        klog("[login] denied\n");
        timer_sleep(delay * 1000);
        delay = MIN(delay * 2, 16u);
    }
}
