#include <fcntl.h>
#include "session.h"

static char env[CIEL_ENV_MAX], aliases[512], previous[CIEL_PATH_MAX];
static unsigned used, alias_used;
static bool sourcing, diagnostics;

/* Lookup, completion and help share the same names, including the tools
 * exported by the two multicall executables. */
enum section { Paths, Files, Text, Shell, Variables, Jobs, Users, System,
               Volumes, Network, HTTP, Desktop, Power, SectionCount };
static const struct {
    enum section section;
    bool builtin;
    command_help_t help;
} commands[] = {
#define BUILTIN(group, name, args, desc) {group, true, {#name, args, desc}}
    BUILTIN(Paths, cd, "[DIR|-]", "Change directory. No argument goes home; - goes back."),
    BUILTIN(Shell, help, "[COMMAND|syntax]", "List commands, show usage or explain shell operators."),
    BUILTIN(Shell, history, "", "List recent commands. Up and Down recall them."),
    BUILTIN(Shell, which, "COMMAND", "Show the alias, shell builtin or executable path."),
    BUILTIN(Shell, run, "PROGRAM [ARG]...", "Launch an executable directly, bypassing builtins."),
    BUILTIN(Shell, exit, "[STATUS]", "Leave this shell, returning the last status by default."),
    BUILTIN(Variables, export, "[NAME=VALUE]", "List variables or set one for this shell and children."),
    BUILTIN(Variables, unset, "NAME", "Remove an environment variable."),
    BUILTIN(Variables, alias, "[NAME=COMMAND]", "Use a short name for a command. NAME= clears it."),
    BUILTIN(Variables, source, "FILE", "Run a script in the current shell."),
    BUILTIN(Jobs, jobs, "", "List background and stopped jobs."),
    BUILTIN(Jobs, fg, "[JOB]", "Resume a job in the foreground."),
    BUILTIN(Jobs, bg, "[JOB]", "Resume a stopped job in the background."),
    BUILTIN(Jobs, kill, "PID", "Terminate a process in this session."),
    BUILTIN(Jobs, reap, "PID", "Collect the exit status of an orphan process."),
    BUILTIN(Users, whoami, "", "Print the current username."),
    BUILTIN(Users, users, "", "List user accounts."),
    BUILTIN(Users, id, "", "Print your user and group IDs."),
    BUILTIN(Volumes, umount, "PATH", "Ask Disk Manager to detach an idle volume."),
    BUILTIN(Volumes, unmount, "PATH", "Alias for umount."),
    BUILTIN(System, sysinfo, "[-w]", "Print system information. -w also opens a window."),
    BUILTIN(System, beep, "[HZ] [MS]", "Play a tone (default 880 Hz for 120 ms)."),
    BUILTIN(System, doremi, "", "Play a short scale through the sound card."),
    BUILTIN(Desktop, desktop, "", "Switch from the text console to the desktop."),
    BUILTIN(Desktop, open, "[--with ID] PATH", "Open a document with its default app or a chosen app."),
    BUILTIN(Desktop, refresh, "", "Reload system and personal application manifests."),
    BUILTIN(Desktop, about, "", "Show the Ciel version and open About."),
    BUILTIN(Power, shutdown, "", "Sync writable volumes and turn off the computer."),
    BUILTIN(Power, reboot, "", "Sync writable volumes and restart the computer."),
#undef BUILTIN
#define LOCAL(cmd, entry, group, args, desc) {group, false, {#cmd, args, desc}},
#define NET LOCAL
#include "../commands.def"
#undef NET
#undef LOCAL
    {Desktop, false, {"dialog", "[-t TITLE] [-i ICON] [-b BUTTONS] MESSAGE",
        "Open a dialog window and print the chosen button.\n"
        "  -t, --title TITLE     window title (default: Ciel)\n"
        "  -i, --icon TYPE       none, info, warning, critical, error, question, success\n"
        "  --icon-name NAME      override system icon name\n"
        "  -b, --buttons LIST    ok, accept, cancel, yes, no, retry, skip, skip-all,\n"
        "                        replace, replace-all, all, ignore, save, discard, abort\n\n"
        "  dialog -t \"Confirm\" --question -b yes,no \"Continue?\""}},
    {Shell, false, {"service", "<list|status|start|stop|restart|enable|disable|reload> [NAME]",
        "Manage system services supervised by svcmgr."}},
    {Shell, false, {"shell", "[-c LINE]", "Start a shell or execute one command line."}},
    {Shell, false, {"corebox", "COMMAND [ARG]...", "Use corebox --help to list local tools."}},
    {Network, false, {"netutils", "COMMAND [ARG]...", "Use netutils --help to list network tools."}},
    {Power, true, {"crash", "divide|opcode|gpf|panic", "Trigger a kernel diagnostic fault."}},
};

const char *command_name(unsigned i)
{
    unsigned count = sizeof(commands) / sizeof(*commands) - !diagnostics;
    return i < count ? commands[i].help.name : NULL;
}

bool internal(const char *name)
{
    for (unsigned i = 0; command_name(i); i++)
        if (eq(commands[i].help.name, name))
            return commands[i].builtin;
    return false;
}

const char *lookup(const char *name, bool alias)
{
    char *block = alias ? aliases : env;
    unsigned n = strlen(name), size = alias ? alias_used : used;
    for (unsigned i = 0; i < size; i += strlen(block + i) + 1)
        if (!strncmp(block + i, name, n) && block[i + n] == '=')
            return block + i + n + 1;
    return NULL;
}

static int assign(const char *key, const char *value, bool alias)
{
    char copy[CIEL_ENV_MAX];
    unsigned cap = alias ? sizeof(aliases) : sizeof(env);
    unsigned *length = alias ? &alias_used : &used;
    char *block = alias ? aliases : env;
    unsigned n = strlen(key), size = 0;
    if (!n || n > 63)
        return error("name", "expected 1 to 63 characters");
    for (unsigned i = 0; i < n; i++) {
        char c = key[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (i && c >= '0' && c <= '9') ||
              c == '_'))
            return error("invalid name", key);
    }
    for (unsigned i = 0; i < *length;) {
        unsigned len = strlen(block + i) + 1;
        if (strncmp(block + i, key, n) || block[i + n] != '=') {
            memcpy(copy + size, block + i, len);
            size += len;
        }
        i += len;
    }
    if (value) {
        unsigned len = strlen(value) + 1;
        if (size + n + 1 + len > cap)
            return error(key, "session storage full");
        memcpy(copy + size, key, n);
        size += n;
        copy[size++] = '=';
        memcpy(copy + size, value, len);
        size += len;
    }
    if (!alias && ciel_environment(copy, size, 1))
        return error(key, "cannot export variable");
    memcpy(block, copy, size);
    *length = size;
    return 0;
}

void variables(void)
{
    int n = ciel_environment(env, sizeof(env), 0);
    used = n > 0 ? n : 0;
    if (!lookup("USER", false))
        assign("USER", ciel_get_user(), false);
    if (!lookup("HOSTNAME", false))
        assign("HOSTNAME", "ciel", false);
    if (interactive && !lookup("TERM", false))
        assign("TERM", "ciel", false);
    if (!lookup("HOME", false))
        assign("HOME", home, false);
    diagnostics = ciel_session(CIEL_SYS_CRASH, 0) == 0;
}

static int settings(int argc, char **argv)
{
    bool alias = eq(argv[0], "alias"), remove = eq(argv[0], "unset");
    if (argc == 1 && !remove) {
        char *data = alias ? aliases : env;
        unsigned size = alias ? alias_used : used;
        for (unsigned i = 0; i < size; i += strlen(data + i) + 1) {
            out(data + i);
            out("\n");
        }
        return 0;
    }
    if (argc != 2)
        return error(argv[0], "expected one name or assignment");
    if (remove)
        return assign(argv[1], NULL, false);
    char *p = argv[1];
    while (*p && *p != '=')
        p++;
    if (!*p)
        return error(argv[0], "expected NAME=value");
    *p++ = 0;
    if (alias) {
        if (!*p)
            return assign(argv[1], NULL, true);
        for (char *s = p; *s; s++)
            if ((unsigned char)*s < ' ')
                return error("alias", "invalid control character");
    }
    return assign(argv[1], p, alias);
}

int source_script(const char *path)
{
    if (sourcing)
        return error("source", "nested source is not supported");
    int fd = open(path, O_RDONLY);
    if (fd < 0)
        return error("source", path);
    sourcing = true;
    int result = 0, r = 0;
    unsigned n = 0;
    char line[LINE], c;
    while (!leaving && (r = read(fd, &c, 1)) >= 0) {
        if (!r || c == '\n') {
            while (n && line[n - 1] == '\r')
                n--;
            line[n] = 0;
            const char *p = line;
            while (*p == ' ' || *p == '\t')
                p++;
            if (*p && *p != '#')
                result = execute(p);
            n = 0;
            if (!r)
                break;
        } else if (!c || n + 1 >= LINE) {
            result = error("source", "invalid or overlong line");
            break;
        } else
            line[n++] = c;
    }
    sourcing = false;
    close(fd);
    return !leaving && r < 0 ? error("source", "read failed") : result;
}

void source_rc(void)
{
    char path[CIEL_PATH_MAX];
    ciel_dirent_t info;
    if (ciel_path_join(home, ".shrc", path, sizeof(path)))
        return;
    if (ciel_stat(path, &info) != 1) {
        int fd = open(path, O_WRONLY | O_CREAT | O_EXCL, 0666);
        if (fd >= 0) {
            static const char tmpl[] =
                "# Ciel shell startup script (~/.shrc)\n"
                "# Commands here run automatically when an interactive shell opens.\n";
            write_all(fd, tmpl, sizeof(tmpl) - 1);
            close(fd);
        }
        return;
    }
    if (info.type == CIEL_DIRENT_FILE)
        source_script(path);
}

int help(const char *name)
{
    if (name) {
        if (eq(name, "syntax"))
            return !out("  a | b       pipe output from a to b\n"
                        "  a && b      run b on success    a || b  on failure\n"
                        "  a ; b       run in sequence     a &     background\n"
                        "  < FILE      read input          > FILE  write output\n"
                        "  >> FILE     append output       2> FILE write errors\n"
                        "  $NAME       variable            $?      last status\n"
                        "  Ctrl+C      cancel              Ctrl+Z  suspend\n\n"
                        "  grep -in shell /system/docs/help.txt | head -n5\n"
                        "  echo \"${HOME}/music\" > /tmp/path\n");
        for (unsigned i = 0; command_name(i); i++)
            if (eq(name, commands[i].help.name))
                return command_help(&commands[i].help, 1);
        return error("help: unknown command", name);
    }
    static const char *const labels[] = {"Paths", "Files", "Text", "Shell", "Variables",
        "Jobs", "Users", "System", "Volumes", "Network", "HTTP", "Desktop", "Power"};
    int size = ciel_tty(1, CIEL_TTY_SIZE, 0);
    unsigned width = size > 0 ? size & 65535 : 80;
    bool color = ciel_tty(1, CIEL_TTY_COLOR, 0) == 1;
    if (color) out("\033[92m");
    out("Ciel shell");
    if (color) out("\033[0m");
    out(width < 47 ? "\n" : "   ");
    out("help COMMAND   |   COMMAND --help\n\n");
    for (unsigned group = 0; group < SectionCount; group++) {
        const char *label = labels[group];
        if (color) out("\033[96m");
        out(label);
        if (color) out("\033[0m");
        unsigned indent = width < 28 ? 2 : 11;
        if (indent == 2)
            out("\n  ");
        else
            write_all(1, "           ", indent - strlen(label));
        unsigned col = indent;
        for (unsigned i = 0; command_name(i); i++) {
            if (commands[i].section != group)
                continue;
            const char *word = commands[i].help.name;
            unsigned n = strlen(word);
            if (col != indent && col + 1 + n >= width) {
                out("\n");
                write_all(1, "           ", indent);
                col = indent;
            }
            if (col != indent) {
                out(" ");
                col++;
            }
            if (!out(word))
                return 1;
            col += n;
        }
        out("\n");
    }
    return !out("\nhelp syntax   |   pipes, redirects, jobs and variables\n");
}

static int open_document(int argc, char **argv)
{
    bool choose = argc >= 2 && eq(argv[1], "--with");
    int i = choose ? 3 : 1;
    if (i >= argc)
        return error("usage", "open [--with ID] path");
    char path[CIEL_PATH_MAX];
    unsigned n = 0;
    for (; i < argc; i++) {
        unsigned len = strlen(argv[i]);
        if (n + len + !!n >= sizeof(path))
            return error("open", "path too long");
        if (n)
            path[n++] = ' ';
        memcpy(path + n, argv[i], len + 1);
        n += len;
    }
    int pid = choose ? ciel_open_with(path, argv[2]) : ciel_open_file(path);
    if (pid == CIEL_APP_AMBIGUOUS) {
        ciel_handler_t h;
        for (unsigned k = 0; ciel_handler(CIEL_DOCUMENT, path, k, &h) == 1; k++) {
            text(2, "open --with ");
            text(2, h.app.id);
            text(2, "\n");
        }
    }
    return pid < 0 ? error("open", ciel_launch_message(pid)) : 0;
}

int builtin(int argc, char **argv)
{
    char *name = argv[0], *a = argc > 1 ? argv[1] : NULL;
    if (argc == 2 && help_flag(a))
        return help(name);
    if (eq(name, "whoami") || eq(name, "users") || eq(name, "id")) {
        if (argc != 1)
            return error(name, "no arguments expected");
        bool all = eq(name, "users");
        ciel_user_t u;
        for (unsigned i = 0; ; i++) {
            int r = ciel_account(all ? i : CIEL_CURRENT_USER, &u);
            if (r != 1)
                return r < 0 ? error(name, ciel_strerror(r)) : 0;
            out(u.username);
            if (!eq(name, "whoami")) {
                out("  uid="); number(u.uid);
                out("  gid="); number(u.gid);
                out(u.gid == CIEL_GROUP_ADMINS ? " (admins)  " : " (users)  ");
                out(u.display_name);
                if (u.flags & CIEL_ACCOUNT_DISABLED)
                    out("  [disabled]");
            }
            out("\n");
            if (!all)
                return 0;
        }
    }
    if (eq(name, "cd")) {
        char here[CIEL_PATH_MAX];
        const char *to = !a ? home : eq(a, "-") ? previous : a;
        if (argc > 2 || !*to || !getcwd(here, sizeof(here)) || chdir(to))
            return error("cd", "directory unavailable");
        strlcpy(previous, here, sizeof(previous));
        return 0;
    }
    if (eq(name, "alias") || eq(name, "unset") || eq(name, "export"))
        return settings(argc, argv);
    if (eq(name, "help"))
        return argc <= 2 ? help(a) : error("usage", "help [COMMAND|syntax]");
    if (eq(name, "history")) {
        history();
        return 0;
    }
    if (eq(name, "source"))
        return argc == 2 ? source_script(a) : error("usage", "source file");
    if (eq(name, "refresh"))
        return ciel_app_refresh() ? error(name, "catalog refresh failed") : 0;
    if (eq(name, "open"))
        return open_document(argc, argv);
    if (eq(name, "which")) {
        if (argc != 2)
            return error("usage", "which command");
        char path[CIEL_PATH_MAX];
        const char *alias = lookup(a, true);
        if (alias)
            out(alias);
        else if (internal(a))
            out("shell builtin");
        else if (!ciel_command_resolve(a, path, sizeof(path)))
            out(path);
        else
            return error(a, "not found");
        return !out("\n");
    }
    if (eq(name, "jobs") || eq(name, "kill") || eq(name, "reap") || eq(name, "fg") ||
        eq(name, "bg"))
        return job_command(argc, argv);
    if (eq(name, "exit")) {
        if (a && decimal(a) < 0)
            return error(name, "expected status code");
        leaving = true;
        return a ? decimal(a) : last_status;
    }
    if (eq(name, "sysinfo") || eq(name, "about")) {
        bool about = eq(name, "about");
        ciel_system_info_t s;
        if (ciel_sysinfo(&s))
            return 1;
        out("Ciel " CIEL_VERSION "\n");
        if (!about) {
            out(s.platform);
            out("\n");
            out(s.cpu);
            out("\n");
            out(s.clock);
            out("\n");
            number(s.memory_free_kib);
            out(" KiB free of ");
            number(s.memory_total_kib);
            out(" KiB\n");
            number(s.screen_width);
            out("x");
            number(s.screen_height);
            out("  uptime ");
            number(s.uptime_ms / 1000);
            out(" s  nodes ");
            number(s.fs_nodes);
            out("\n");
        }
        if (about || (a && eq(a, "-w"))) {
            int pid = ciel_app_launch(about ? "org.ciel.about" : "org.ciel.sysinfo", NULL);
            if (pid < 0)
                return error(name, ciel_launch_message(pid));
        }
        return 0;
    }
    if (eq(name, "umount") || eq(name, "unmount")) {
        if (argc != 2)
            return 2;
        const char *args[] = {"diskman", "unmount", a};
        ciel_spawn_io_t io = {{0, 1, 2}, 0};
        int pid = ciel_spawn_io(args[0], 3, args, &io), status;
        if (pid <= 0 || ciel_job(CIEL_JOB_FG, pid))
            return error(name, "cannot start diskman");
        int r = ciel_wait(pid, &status);
        ciel_job(CIEL_JOB_PROMPT, 0);
        return r < 0 ? 1 : status;
    }
    unsigned op, value = 0;
    if (eq(name, "beep")) {
        int hz = a ? decimal(a) : 880, ms = argc > 2 ? decimal(argv[2]) : 120;
        if (hz < 20 || hz > 65535 || ms < 1 || ms > 5000)
            return error(name, "invalid frequency or duration");
        value = ((unsigned)hz << 16) | ms;
        op = CIEL_SYS_BEEP;
    } else if (eq(name, "doremi"))
        op = CIEL_SYS_DOREMI;
    else if (eq(name, "crash") && a) {
        value = eq(a, "divide")   ? 1
                : eq(a, "opcode") ? 2
                : eq(a, "gpf")    ? 3
                : eq(a, "panic")  ? 4
                                  : 0;
        if (!value)
            return 1;
        op = CIEL_SYS_CRASH;
    } else if (eq(name, "reboot"))
        op = CIEL_SYS_REBOOT;
    else if (eq(name, "shutdown"))
        op = CIEL_SYS_SHUTDOWN;
    else if (eq(name, "desktop"))
        op = CIEL_SYS_DESKTOP;
    else
        return error(name, "invalid action");
    if (ciel_session(op, value))
        return error(name, "action unavailable, denied or sync failed");
    if (op == CIEL_SYS_DESKTOP)
        leaving = true;
    return 0;
}
