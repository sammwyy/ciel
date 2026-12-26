#include <ciel/string.h>
#include <ciel/ui.h>

#define PATH_CAP CIEL_PATH_MAX
#define INPUT_CAP CIEL_PATH_MAX

static ciel_ui_t ui;
static char cwd[PATH_CAP] = "/";
static char input[INPUT_CAP];
static unsigned input_len;
static int foreground;

static void print(const char *text)
{
    ciel_ui_puts(&ui, text);
}

static void path_join(const char *name, char *path)
{
    if (*name == '~' && (!name[1] || name[1] == '/')) {
        char home[PATH_CAP];
        if (ciel_path(CIEL_PATH_HOME, 0, home, sizeof(home)) < 0 ||
            ciel_path_join(home, name[1] ? name + 2 : "", path, PATH_CAP) < 0)
            path[0] = 0;
    } else if (ciel_path_join(cwd, name, path, PATH_CAP) < 0)
        path[0] = 0;
}

static const char *command_name(const char *name, char *path)
{
    for (const char *at = name; *at; at++)
        if (*at == '/') {
            path_join(name, path);
            return path;
        }
    return name;
}

static int builtin(const char *name)
{
    static const char *const names[] = {
        "help", "ls", "cd", "pwd", "cat", "echo", "touch", "mkdir", "rm",
        "run", "open", "clear", "exit", "which", "refresh", "sync"
    };
    for (unsigned i = 0; i < sizeof(names) / sizeof(*names); i++)
        if (!strcmp(name, names[i]))
            return 1;
    return 0;
}

static void prompt(void)
{
    print("ciel:");
    print(cwd);
    print("$ ");
    print(input);
    ciel_ui_present(&ui);
}

static void list_dir(const char *path)
{
    ciel_dirent_t entry;
    int fd = ciel_opendir(path), result = -1;
    while (fd >= 0 && (result = ciel_readdir(fd, &entry)) == 1) {
        print(entry.name);
        if (entry.type == CIEL_DIRENT_DIR)
            print("/");
        print("\n");
    }
    if (fd >= 0)
        ciel_close(fd);
    if (result < 0)
        print("ls: cannot read directory\n");
}

static void read_file(const char *path)
{
    int fd = ciel_open(path);
    if (fd < 0) {
        print("cat: cannot open file\n");
        return;
    }
    char buffer[256];
    int count;
    while ((count = ciel_read(fd, buffer, sizeof(buffer) - 1)) > 0) {
        for (int i = 0; i < count; i++)
            if (buffer[i] < 32 && buffer[i] != '\n')
                buffer[i] = ' ';
        buffer[count] = '\0';
        print(buffer);
    }
    ciel_close(fd);
    print("\n");
}

/* open consumes the rest as a single path. Never feed it back to execute. */
static void open_document(char *arg)
{
    while (*arg == ' ')
        arg++;
    const char *id = NULL;
    if (!strncmp(arg, "--with ", 7)) {
        arg += 7;
        id = arg;
        while (*arg && *arg != ' ')
            arg++;
        if (*arg)
            *arg++ = 0;
        while (*arg == ' ')
            arg++;
    }
    size_t len = strlen(arg);
    if (len >= 2 && (*arg == '"' || *arg == '\'') && arg[len - 1] == *arg) {
        arg[len - 1] = 0;
        arg++;
    }
    if (!*arg) {
        print("open [--with ID] path\n");
        return;
    }
    char path[PATH_CAP];
    path_join(arg, path);
    int result = id ? ciel_open_with(path, id) : ciel_open_file(path);
    if (result == CIEL_APP_AMBIGUOUS) {
        print("Choose with open --with ID path:\n");
        ciel_handler_t item;
        for (unsigned i = 0; ciel_handler(CIEL_DOCUMENT, path, i, &item) == 1; i++) {
            print(item.app.id);
            print("  ");
            print(item.app.name);
            print("\n");
        }
    } else if (result < 0) {
        print("open: ");
        print(ciel_launch_message(result));
        print("\n");
    }
}

static int execute(char *command)
{
    while (*command == ' ')
        command++;
    if (!strncmp(command, "open", 4) && (!command[4] || command[4] == ' ')) {
        open_document(command + 4);
        return 0;
    }
    char *args[16];
    unsigned argc = 0;
    while (*command) {
        while (*command == ' ')
            command++;
        if (!*command)
            break;
        if (argc == 16) {
            print("too many arguments\n");
            return 0;
        }
        args[argc++] = command;
        while (*command && *command != ' ')
            command++;
        if (*command)
            *command++ = '\0';
    }
    if (!argc)
        return 0;
    char path[PATH_CAP];
    if (strcmp(args[0], "which") == 0 && argc == 2) {
        char result[PATH_CAP];
        if (builtin(args[1]))
            print("built-in");
        else if (!ciel_command_resolve(command_name(args[1], path), result, sizeof(result)))
            print(result);
        else
            print("not found");
        print("\n");
    } else if (strcmp(args[0], "refresh") == 0) {
        if (ciel_app_refresh() < 0)
            print("refresh: insufficient memory\n");
    } else if (strcmp(args[0], "sync") == 0) {
        if (ciel_sync() < 0)
            print("sync: disk flush failed\n");
    } else if (strcmp(args[0], "help") == 0)
        print("help ls cd pwd cat echo touch mkdir rm which refresh sync run open clear exit\n");
    else if (strcmp(args[0], "pwd") == 0) {
        print(cwd);
        print("\n");
    } else if (strcmp(args[0], "ls") == 0) {
        path_join(argc > 1 ? args[1] : ".", path);
        list_dir(path);
    } else if (strcmp(args[0], "cd") == 0) {
        path_join(argc > 1 ? args[1] : "~", path);
        if (ciel_chdir(path) == 0)
            ciel_strlcpy(cwd, path, sizeof(cwd));
        else
            print("cd: not a directory\n");
    } else if (strcmp(args[0], "cat") == 0 && argc > 1) {
        path_join(args[1], path);
        read_file(path);
    } else if (strcmp(args[0], "echo") == 0) {
        unsigned end = argc;
        int fd = -1;
        for (unsigned i = 1; i + 1 < argc; i++) {
            if (strcmp(args[i], ">") != 0)
                continue;
            path_join(args[i + 1], path);
            fd = ciel_open_flags(path, CIEL_O_WRONLY |
                                        CIEL_O_CREAT | CIEL_O_TRUNC);
            end = i;
            break;
        }
        if (end != argc && fd < 0)
            print("echo: cannot create file\n");
        int failed = 0;
        for (unsigned i = 1; i < end; i++) {
            if (i != 1) {
                if (fd >= 0)
                    failed |= ciel_write(fd, " ", 1) != 1;
                else if (end == argc)
                    print(" ");
            }
            if (fd >= 0)
                failed |= ciel_write(fd, args[i], strlen(args[i])) != (int)strlen(args[i]);
            else if (end == argc)
                print(args[i]);
        }
        if (fd >= 0) {
            if (failed || ciel_write(fd, "\n", 1) != 1)
                print("echo: incomplete write\n");
            ciel_close(fd);
        } else if (end == argc) {
            print("\n");
        }
    } else if (strcmp(args[0], "touch") == 0 && argc > 1) {
        path_join(args[1], path);
        int fd = ciel_open_flags(path, CIEL_O_WRONLY | CIEL_O_CREAT);
        if (fd < 0)
            print("touch: cannot create file\n");
        else
            ciel_close(fd);
    } else if (strcmp(args[0], "mkdir") == 0 && argc > 1) {
        path_join(args[1], path);
        if (ciel_mkdir(path) < 0)
            print("mkdir: cannot create directory\n");
    } else if (strcmp(args[0], "rm") == 0 && argc > 1) {
        path_join(args[1], path);
        if (ciel_unlink(path) < 0)
            print("rm: cannot remove path\n");
    } else if (strcmp(args[0], "clear") == 0) {
        ciel_ui_clear(&ui);
    } else if (strcmp(args[0], "exit") == 0) {
        return 1;
    } else {
        unsigned first = !strcmp(args[0], "run");
        if (argc <= first || (!first && builtin(args[0]))) {
            print("invalid arguments\n");
            return 0;
        }
        const char *name = command_name(args[first], path);
        char argument[PATH_CAP];
        if (argc > first + 1 && args[first + 1][0] == '~' &&
            (args[first + 1][1] == '/' || !args[first + 1][1])) {
            path_join(args[first + 1], argument);
            if (!argument[0]) {
                print("path too long\n");
                return 0;
            }
            args[first + 1] = argument;
        }
        int pid = ciel_spawn(name, argc - first, (const char *const *)(args + first));
        if (pid < 0) {
            print(pid == -1 ? "cannot start command" : ciel_launch_message(pid));
            print("\n");
        } else if (pid > 0)
            foreground = pid;
    }
    return 0;
}

int main(void)
{
    if (ciel_path(CIEL_PATH_CWD, 0, cwd, sizeof(cwd)) < 0)
        return 1;
    if (ciel_ui_open(&ui, "Terminal", 500, 320) < 0)
        return 1;
    if (ciel_gui_console_attach(ui.handle) < 0)
        return 1;
    print("Ciel terminal - type help for commands\n");
    prompt();
    ciel_gui_event_t event;
    while (ciel_gui_event(ui.handle, &event) == 1) {
        if (event.type == CIEL_GUI_CLOSE)
            break;
        if (event.type == CIEL_GUI_OUTPUT) {
            char buffer[1025];
            int count;
            while ((count = ciel_gui_console_read(ui.handle, buffer, 1024)) > 0) {
                for (int i = 0; i < count; i++)
                    if (buffer[i] < 32 && buffer[i] != '\n')
                        buffer[i] = ' ';
                buffer[count] = '\0';
                print(buffer);
            }
            ciel_ui_present(&ui);
            continue;
        }
        if (event.type == CIEL_GUI_CHILD_EXIT) {
            int pid = (int)event.code;
            ciel_wait(pid, 0);
            if (pid == foreground) {
                foreground = 0;
                print("\n");
                prompt();
            }
            continue;
        }
        if (event.type != CIEL_GUI_KEY)
            continue;
        if (foreground) {
            if ((event.mods & CIEL_MOD_CTRL) &&
                (event.ch == 'c' || event.ch == 'C'))
                ciel_kill(foreground);
            else if (event.code == CIEL_KEY_ENTER)
                ciel_tty_send(foreground, '\n');
            else if (event.code == CIEL_KEY_BACKSPACE)
                ciel_tty_send(foreground, '\b');
            else if (event.ch >= 32 && event.ch < 127)
                ciel_tty_send(foreground, event.ch);
            continue;
        }
        if (event.code == CIEL_KEY_ENTER) {
            print("\n");
            int exit_requested = execute(input);
            if (exit_requested)
                break;
            input_len = 0;
            input[0] = '\0';
            if (foreground)
                ciel_ui_present(&ui);
            else
                prompt();
        } else if (event.code == CIEL_KEY_BACKSPACE && input_len) {
            input[--input_len] = '\0';
            if (ui.x) {
                ui.cells[ui.y * ui.columns + --ui.x] = ' ';
                ciel_ui_present(&ui);
            }
        } else if (event.ch >= 32 && event.ch < 127 &&
                   input_len + 1 < INPUT_CAP) {
            input[input_len++] = event.ch;
            input[input_len] = '\0';
            char one[] = { (char)event.ch, '\0' };
            print(one);
            ciel_ui_present(&ui);
        }
    }
    if (foreground)
        ciel_kill(foreground);
    ciel_gui_close(ui.handle);
    return 0;
}
