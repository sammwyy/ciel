#include "session.h"

static char env[CIEL_ENV_MAX], aliases[512], previous[CIEL_PATH_MAX];
static unsigned used, alias_used;
static bool sourcing, diagnostics;

const char *const builtins[] = {
    "cd",      "exit",    "export",   "unset",  "alias",   "history", "source", "jobs", "fg",
    "bg",      "help",    "which",    "run",    "refresh", "kill",    "reap",   "open", "about",
    "whoami", "users", "id",
    "sysinfo", "desktop", "shutdown", "reboot", "beep",    "doremi",  NULL};

bool internal(const char *name)
{
    for (unsigned i = 0; builtins[i]; i++)
        if (eq(builtins[i], name))
            return true;
    return diagnostics && eq(name, "crash");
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
            if (*s <= ' ')
                return error("alias", "use a single command name or path");
    }
    return assign(argv[1], p, alias);
}

static int source(const char *path)
{
    if (sourcing)
        return error("source", "nested source is not supported");
    int fd = ciel_open(path);
    if (fd < 0)
        return error("source", path);
    sourcing = true;
    int result = 0, r = 0;
    unsigned n = 0;
    char line[LINE], c;
    while (!leaving && (r = ciel_read(fd, &c, 1)) >= 0) {
        if (!r || c == '\n') {
            line[n] = 0;
            if (n && *line != '#')
                result = execute(line);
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
    ciel_close(fd);
    return !leaving && r < 0 ? error("source", "read failed") : result;
}

static int help(const char *name)
{
    static const struct {
        const char *name, *args;
    } tools[] = {
#define LOCAL(cmd, entry, usage) {#cmd, usage},
#define NET LOCAL
#include "../commands.def"
    };
    if (!name) {
        out("Session: ");
        for (unsigned i = 0; builtins[i]; i++) {
            out(builtins[i]);
            out(" ");
        }
        if (diagnostics)
            out("crash ");
        out("\nTools: ");
    }
    for (unsigned i = 0; i < sizeof(tools) / sizeof(*tools); i++) {
        if (!name) {
            out(tools[i].name);
            out(" ");
        } else if (eq(name, tools[i].name)) {
            out(name);
            out(" ");
            out(tools[i].args);
            out("\n");
            return 0;
        }
    }
    if (!name) {
        out("\nPipes: |   Files: < > >> 2>   Jobs: &  Ctrl+Z  fg  bg  Ctrl+C\n");
        return 0;
    }
    if (!internal(name))
        return error("help", "unknown command");
    out(name);
    out(eq(name, "cd")                            ? " [directory|-]"
        : eq(name, "open")                        ? " [--with id] path"
        : eq(name, "alias") || eq(name, "export") ? " [NAME=value]"
        : eq(name, "run")                         ? " program [arguments]"
        : eq(name, "source")                      ? " file"
        : eq(name, "fg") || eq(name, "bg")        ? " [job]"
        : eq(name, "which")                       ? " command"
        : eq(name, "kill") || eq(name, "reap")    ? " pid"
        : eq(name, "unset")                       ? " NAME"
        : eq(name, "exit")                        ? " [status]"
        : eq(name, "sysinfo")                     ? " [-w]"
        : eq(name, "beep")                        ? " [Hz] [ms]"
        : eq(name, "crash")                       ? " divide|opcode|gpf|panic"
                                                  : "");
    return !out("\n");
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
        if (argc > 2 || !*to || ciel_path(CIEL_PATH_CWD, NULL, here, sizeof(here)) ||
            ciel_chdir(to))
            return error("cd", "directory unavailable");
        ciel_strlcpy(previous, here, sizeof(previous));
        return 0;
    }
    if (eq(name, "alias") || eq(name, "unset") || eq(name, "export"))
        return settings(argc, argv);
    if (eq(name, "help"))
        return help(a);
    if (eq(name, "history")) {
        history();
        return 0;
    }
    if (eq(name, "source"))
        return argc == 2 ? source(a) : error("usage", "source file");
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
