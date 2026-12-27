/* The interactive shell owns editing in raw mode. Foreground programs get
 * canonical terminal input with driver echo unless they explicitly opt out. */
#include "session.h"

static char logbook[4096];
static unsigned used, entries;

static const char *recall(unsigned index)
{
    const char *s = logbook;
    while (index--)
        s += strlen(s) + 1;
    return s;
}

static void remember(const char *line)
{
    unsigned len = strlen(line) + 1;
    if (len == 1 || (entries && eq(recall(entries - 1), line)))
        return;
    while (entries >= 64 || used + len > sizeof(logbook)) {
        unsigned old = strlen(logbook) + 1;
        used -= old;
        entries--;
        memmove(logbook, logbook + old, used);
    }
    memcpy(logbook + used, line, len);
    used += len;
    entries++;
}

void history(void)
{
    for (unsigned i = 0; i < entries; i++) {
        number(i + 1);
        out("  ");
        out(recall(i));
        out("\n");
    }
}

static void prompt(void)
{
    char cwd[CIEL_PATH_MAX];
    if (ciel_path(CIEL_PATH_CWD, NULL, cwd, sizeof(cwd)))
        return;
    bool color = ciel_tty(0, CIEL_TTY_COLOR, 0) == 1;
    if (color)
        out("\033[92m");
    out(ciel_get_user());
    out("@ciel");
    if (color)
        out("\033[0m");
    out(":");
    if (color)
        out("\033[96m");
    unsigned n = strlen(home);
    if (!strncmp(home, cwd, n) && (!cwd[n] || cwd[n] == '/')) {
        out("~");
        out(cwd + n);
    } else
        out(cwd);
    if (color)
        out("\033[0m");
    out("$ ");
}

static void complete(char line[LINE])
{
    char *word = line, *part = line;
    for (char *p = line; *p; p++) {
        if (*p == ' ')
            word = part = p + 1;
        if (*p == '/')
            part = p + 1;
    }
    char match[CIEL_NAME_MAX], path[LINE];
    unsigned hits = 0, len = strlen(part);
    if (part == line) {
        static const char *const names[] = {
#define LOCAL(name, entry, args) #name,
#define NET LOCAL
#include "../commands.def"
            "corebox", "shell", NULL};
        for (unsigned set = 0; set < 2; set++) {
            const char *const *items = set ? names : builtins;
            for (int i = 0; items[i]; i++)
                if (!strncmp(items[i], part, len)) {
                    hits++;
                    ciel_strlcpy(match, items[i], sizeof(match));
                }
        }
    }
    if (!hits) {
        memcpy(path, word, part - word);
        path[part - word] = 0;
        int fd = ciel_opendir(*path ? path : ".");
        ciel_dirent_t item;
        while (fd >= 0 && ciel_readdir(fd, &item) == 1)
            if (!strncmp(item.name, part, len)) {
                hits++;
                ciel_strlcpy(match, item.name, sizeof(match));
            }
        if (fd >= 0)
            ciel_close(fd);
    }
    if (hits == 1 && part - line + strlen(match) < LINE)
        ciel_strlcpy(part, match, LINE - (part - line));
}

int readline(char *line)
{
    unsigned n = 0, cursor = 0, index = entries, esc = 0;
    bool overflow = false;
    line[0] = 0;
    if (interactive)
        prompt();
    for (;;) {
        char c;
        int r = ciel_read(0, &c, 1);
        if (r == CIEL_CHILD_CHANGED) {
            collect();
            continue;
        }
        if (r <= 0 || (interactive && c == 4 && !n))
            return n && !overflow ? (int)n : -1;
        if (interactive && c == 3) {
            out("^C\n");
            last_status = 130;
            return 0;
        }
        if (overflow) {
            if (c == '\n' || c == '\r') {
                error("\nshell", "input line exceeds 511 bytes");
                last_status = 2;
                return 0;
            }
            continue;
        }
        if (c == '\n' || c == '\r') {
            if (interactive) {
                out("\n");
                remember(line);
            }
            return n;
        }
        if (!interactive) {
            if (n + 1 >= LINE || !c) {
                error("shell", "invalid input line");
                last_status = 2;
                return -1;
            }
            line[n++] = c;
            line[n] = 0;
            continue;
        }
        if (c == 12) {
            out("\033[2J\033[H");
            prompt();
            out(line);
            cursor = n;
            continue;
        }
        if (c == 27) {
            esc = 1;
            continue;
        }
        if (esc == 1) {
            esc = c == '[' ? 2 : 0;
            continue;
        }
        unsigned old = n, start = cursor;
        if (esc) {
            esc = 0;
            if ((c == 'A' && index) || (c == 'B' && index < entries)) {
                if (c == 'A')
                    index--;
                else
                    index++;
                ciel_strlcpy(line, index == entries ? "" : recall(index), LINE);
                cursor = n = strlen(line);
            } else if (c == 'D' && cursor)
                cursor--;
            else if (c == 'C' && cursor < n)
                cursor++;
            else if (c == 'H')
                cursor = 0;
            else if (c == 'F')
                cursor = n;
            else
                continue;
        } else if (c == '\t') {
            complete(line);
            cursor = n = strlen(line);
        } else if ((c == '\b' || c == 127) && cursor) {
            memmove(line + cursor - 1, line + cursor, n - cursor + 1);
            cursor--;
            n--;
        } else if (c == 4 && cursor < n) {
            memmove(line + cursor, line + cursor + 1, n - cursor);
            n--;
        } else if (c >= ' ' && c < 127) {
            if (n + 1 >= LINE) {
                overflow = true;
                continue;
            }
            memmove(line + cursor + 1, line + cursor, n - cursor + 1);
            line[cursor++] = c;
            if (n++ == start) {
                write_all(1, &c, 1);
                continue;
            }
        } else
            continue;
        char erase[LINE];
        memset(erase, '\b', LINE);
        write_all(1, erase, start);
        out(line);
        if (old > n) {
            memset(erase, ' ', old - n);
            write_all(1, erase, old - n);
            memset(erase, '\b', old - n);
        }
        for (unsigned i = cursor; i < (old > n ? old : n); i++)
            out("\033[D");
    }
}
