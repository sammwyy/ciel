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
        const char *name;
        for (unsigned i = 0; (name = command_name(i)); i++) {
            if (!strncmp(name, part, len)) {
                hits++;
                strlcpy(match, name, sizeof(match));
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
                strlcpy(match, item.name, sizeof(match));
            }
        if (fd >= 0)
            close(fd);
    }
    if (hits == 1 && part - line + strlen(match) < LINE)
        strlcpy(part, match, LINE - (part - line));
}

static bool contains_substr(const char *haystack, const char *needle)
{
    if (!*needle)
        return true;
    unsigned nlen = strlen(needle);
    for (const char *p = haystack; *p; p++)
        if (!strncmp(p, needle, nlen))
            return true;
    return false;
}

static int search_history(const char *needle, int start_idx)
{
    for (int i = start_idx; i >= 0; i--)
        if (contains_substr(recall((unsigned)i), needle))
            return i;
    return -1;
}

static void redraw_search(const char *query, const char *match)
{
    out("\r\033[2K(reverse-i-search)`");
    out(query);
    out("': ");
    if (match)
        out(match);
}

static int reverse_search(char *line)
{
    char query[64] = "";
    unsigned qlen = 0;
    int match = entries ? (int)entries - 1 : -1;
    redraw_search(query, match >= 0 ? recall((unsigned)match) : "");
    for (;;) {
        char c;
        int r = ciel_read(0, &c, 1);
        if (r == CIEL_CHILD_CHANGED) {
            collect();
            continue;
        }
        if (r <= 0 || c == 3 || c == 7) {
            out("\r\033[2K");
            prompt();
            line[0] = '\0';
            return 0;
        }
        if (c == '\n' || c == '\r') {
            out("\r\033[2K");
            prompt();
            if (match >= 0) {
                strlcpy(line, recall((unsigned)match), LINE);
                out(line);
            } else {
                line[0] = '\0';
            }
            return 2;
        }
        if (c == 18) {
            if (match > 0) {
                int next = search_history(query, match - 1);
                if (next >= 0)
                    match = next;
            }
        } else if (c == '\b' || c == 127) {
            if (qlen) {
                query[--qlen] = '\0';
                match = entries ? search_history(query, (int)entries - 1) : -1;
            }
        } else if (c == 27 || c == '\t') {
            out("\r\033[2K");
            prompt();
            if (match >= 0) {
                strlcpy(line, recall((unsigned)match), LINE);
                out(line);
            } else {
                line[0] = '\0';
            }
            return 1;
        } else if (c >= ' ' && c < 127 && qlen + 1 < sizeof(query)) {
            query[qlen++] = c;
            query[qlen] = '\0';
            match = entries ? search_history(query, (int)entries - 1) : -1;
        }
        redraw_search(query, match >= 0 ? recall((unsigned)match) : "");
    }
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
        if (c == 18) {
            int res = reverse_search(line);
            cursor = n = strlen(line);
            if (res == 2) {
                out("\n");
                remember(line);
                return (int)n;
            }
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
                strlcpy(line, index == entries ? "" : recall(index), LINE);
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
        } else if (c == 1) {
            cursor = 0;
        } else if (c == 5) {
            cursor = n;
        } else if (c == 21 && cursor) {
            memmove(line, line + cursor, n - cursor + 1);
            n -= cursor;
            cursor = 0;
        } else if (c == 11 && cursor < n) {
            line[cursor] = '\0';
            n = cursor;
        } else if (c == 23 && cursor) {
            unsigned p = cursor;
            while (p > 0 && line[p - 1] == ' ')
                p--;
            while (p > 0 && line[p - 1] != ' ')
                p--;
            memmove(line + p, line + cursor, n - cursor + 1);
            n -= cursor - p;
            cursor = p;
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
