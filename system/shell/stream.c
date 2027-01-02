/* The interactive shell owns editing in raw mode. Foreground programs get
 * canonical terminal input with driver echo unless they explicitly opt out. */
#include <fcntl.h>
#include "session.h"

/* Streamed shell history backed directly by ~/.shlog (zero in-RAM history buffer). */
static char hist_path[CIEL_PATH_MAX];

static uint64_t hist_size(void)
{
    ciel_dirent_t st;
    if (!hist_path[0] || ciel_stat(hist_path, &st) != 1 || st.type != CIEL_DIRENT_FILE)
        return 0;
    return st.size;
}

void history_init(void)
{
    if (ciel_path_join(home, ".shlog", hist_path, sizeof(hist_path))) {
        hist_path[0] = '\0';
        return;
    }
    ciel_dirent_t st;
    if (ciel_stat(hist_path, &st) != 1) {
        int fd = open(hist_path, O_WRONLY | O_CREAT, 0666);
        if (fd >= 0)
            close(fd);
    }
}

/* Stream backward from *cursor in 256-byte chunks to read the preceding line. */
static bool hist_prev(uint64_t *cursor, char out[LINE])
{
    if (!hist_path[0] || *cursor == 0)
        return false;
    int fd = open(hist_path, O_RDONLY);
    if (fd < 0)
        return false;
    uint64_t fsize = hist_size();
    uint64_t end = *cursor > fsize ? fsize : *cursor;
    char chunk[256];

    /* Skip trailing newlines / carriage returns right before cursor. */
    while (end > 0) {
        uint64_t start = end > sizeof(chunk) ? end - sizeof(chunk) : 0;
        unsigned want = (unsigned)(end - start);
        if (ciel_seek(fd, start) < 0) { close(fd); return false; }
        int got = read(fd, chunk, want);
        if (got <= 0) { close(fd); return false; }
        while (got > 0 && (chunk[got - 1] == '\n' || chunk[got - 1] == '\r')) {
            got--;
            end--;
        }
        if (got > 0)
            break;
    }
    if (end == 0) {
        close(fd);
        return false;
    }

    /* Scan backward for the start of this line. */
    uint64_t line_start = 0, pos = end;
    while (pos > 0) {
        uint64_t start = pos > sizeof(chunk) ? pos - sizeof(chunk) : 0;
        unsigned want = (unsigned)(pos - start);
        if (ciel_seek(fd, start) < 0) { close(fd); return false; }
        int got = read(fd, chunk, want);
        if (got <= 0) { close(fd); return false; }
        for (int i = got - 1; i >= 0; i--) {
            if (chunk[i] == '\n') {
                line_start = start + (uint64_t)i + 1;
                goto found;
            }
        }
        pos = start;
    }

found:
    if (ciel_seek(fd, line_start) < 0) { close(fd); return false; }
    uint64_t span = end - line_start;
    unsigned want = span >= LINE ? LINE - 1 : (unsigned)span;
    unsigned got_total = 0;
    while (got_total < want) {
        int r = read(fd, out + got_total, want - got_total);
        if (r <= 0)
            break;
        got_total += (unsigned)r;
    }
    while (got_total > 0 && (out[got_total - 1] == '\r' || out[got_total - 1] == '\n'))
        got_total--;
    out[got_total] = '\0';
    close(fd);
    *cursor = line_start;
    return true;
}

/* Stream forward past the current line at *cursor to read the next line (or EOF). */
static bool hist_next(uint64_t *cursor, char out[LINE], bool *at_end)
{
    *at_end = false;
    if (!hist_path[0])
        return false;
    uint64_t fsize = hist_size();
    if (*cursor >= fsize) {
        *at_end = true;
        out[0] = '\0';
        return true;
    }
    int fd = open(hist_path, O_RDONLY);
    if (fd < 0)
        return false;

    /* Advance past current line's '\n'. */
    uint64_t pos = *cursor;
    char chunk[256];
    if (ciel_seek(fd, pos) < 0) { close(fd); return false; }
    bool past_nl = false;
    while (!past_nl) {
        int got = read(fd, chunk, sizeof(chunk));
        if (got <= 0) {
            close(fd);
            *cursor = fsize;
            *at_end = true;
            out[0] = '\0';
            return true;
        }
        for (int i = 0; i < got; i++) {
            pos++;
            if (chunk[i] == '\n') {
                past_nl = true;
                break;
            }
        }
    }
    if (pos >= fsize) {
        close(fd);
        *cursor = fsize;
        *at_end = true;
        out[0] = '\0';
        return true;
    }

    /* Read the next line starting at pos. */
    if (ciel_seek(fd, pos) < 0) { close(fd); return false; }
    unsigned len = 0;
    for (;;) {
        int got = read(fd, chunk, sizeof(chunk));
        if (got <= 0)
            break;
        for (int i = 0; i < got; i++) {
            if (chunk[i] == '\n')
                goto done;
            if (chunk[i] != '\r' && len + 1 < LINE)
                out[len++] = chunk[i];
        }
    }
done:
    out[len] = '\0';
    close(fd);
    *cursor = pos;
    return true;
}

static void remember(const char *line)
{
    if (!hist_path[0])
        return;
    const char *p = line;
    while (*p == ' ' || *p == '\t')
        p++;
    if (!*p)
        return;
    uint64_t cur = hist_size();
    char prev[LINE];
    if (cur > 0 && hist_prev(&cur, prev) && eq(prev, line))
        return;
    int fd = open(hist_path, O_WRONLY | O_CREAT | O_APPEND, 0666);
    if (fd < 0)
        return;
    write_all(fd, line, strlen(line));
    write_all(fd, "\n", 1);
    close(fd);
}

void history(void)
{
    if (!hist_path[0])
        return;
    int fd = open(hist_path, O_RDONLY);
    if (fd < 0)
        return;
    char buf[256], line[LINE];
    unsigned num = 0, len = 0;
    int r;
    while ((r = read(fd, buf, sizeof(buf))) > 0) {
        for (int i = 0; i < r; i++) {
            if (buf[i] == '\n') {
                while (len && line[len - 1] == '\r')
                    len--;
                line[len] = '\0';
                if (len) {
                    number(++num);
                    out("  ");
                    out(line);
                    out("\n");
                }
                len = 0;
            } else if (len + 1 < LINE) {
                line[len++] = buf[i];
            }
        }
    }
    if (len) {
        line[len] = '\0';
        number(++num);
        out("  ");
        out(line);
        out("\n");
    }
    close(fd);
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

static unsigned common_prefix_len(const char *a, const char *b)
{
    unsigned n = 0;
    while (a[n] && b[n] && a[n] == b[n])
        n++;
    return n;
}

static void add_candidate(char list[][CIEL_NAME_MAX], unsigned *hits, unsigned max_list,
                          char lcp[CIEL_NAME_MAX], const char *name, bool is_dir,
                          bool *single_is_dir)
{
    if (*hits == 0) {
        strlcpy(lcp, name, CIEL_NAME_MAX);
        *single_is_dir = is_dir;
    } else {
        unsigned n = common_prefix_len(lcp, name);
        lcp[n] = '\0';
        *single_is_dir = false;
    }
    if (*hits < max_list)
        strlcpy(list[*hits], name, CIEL_NAME_MAX);
    (*hits)++;
}

static void complete(char line[LINE])
{
    char *word = line, *part = line;
    bool escaped = false;
    for (char *p = line; *p; p++) {
        if (*p == '\\' && !escaped) {
            escaped = true;
            continue;
        }
        if (*p == ' ' && !escaped)
            word = part = p + 1;
        else if (*p == '/')
            part = p + 1;
        escaped = false;
    }
    static const char *const common_flags[] = {
        "-a", "-f", "-h", "-i", "-l", "-n", "-r", "-v", "--help", "--info", "--warning", "--critical"
    };
    char lcp[CIEL_NAME_MAX] = "", cands[16][CIEL_NAME_MAX], dir_path[LINE];
    unsigned hits = 0, len = strlen(part);
    bool is_dir = false;

    if (word > line && word[0] == '-' && part == word) {
        for (unsigned i = 0; i < sizeof(common_flags) / sizeof(*common_flags); i++)
            if (!strncmp(common_flags[i], part, len))
                add_candidate(cands, &hits, 16, lcp, common_flags[i], false, &is_dir);
    } else if (part == line) {
        const char *name;
        for (unsigned i = 0; (name = command_name(i)); i++)
            if (!strncmp(name, part, len))
                add_candidate(cands, &hits, 16, lcp, name, false, &is_dir);
        /* Also search /system/bin executables */
        int bfd = ciel_opendir("/system/bin");
        ciel_dirent_t item;
        while (bfd >= 0 && ciel_readdir(bfd, &item) == 1) {
            size_t nl = strlen(item.name);
            if (nl > 4 && !strcmp(item.name + nl - 4, ".elf"))
                item.name[nl - 4] = '\0';
            if (!strncmp(item.name, part, len)) {
                bool dup = false;
                for (unsigned j = 0; j < hits && j < 16; j++)
                    if (!strcmp(cands[j], item.name))
                        dup = true;
                if (!dup)
                    add_candidate(cands, &hits, 16, lcp, item.name, false, &is_dir);
            }
        }
        if (bfd >= 0)
            close(bfd);
    }
    if (!hits) {
        unsigned plen = (unsigned)(part - word);
        if (plen >= sizeof(dir_path))
            plen = sizeof(dir_path) - 1;
        memcpy(dir_path, word, plen);
        dir_path[plen] = '\0';
        char open_dir[CIEL_PATH_MAX];
        if (dir_path[0] == '~' && (dir_path[1] == '/' || !dir_path[1]) && *home) {
            size_t hl = strlcpy(open_dir, home, sizeof(open_dir));
            if (dir_path[1])
                strlcpy(open_dir + hl, dir_path + 1, sizeof(open_dir) - hl);
        } else {
            strlcpy(open_dir, *dir_path ? dir_path : ".", sizeof(open_dir));
        }
        int fd = ciel_opendir(open_dir);
        ciel_dirent_t item;
        while (fd >= 0 && ciel_readdir(fd, &item) == 1) {
            if (item.name[0] == '.' && part[0] != '.')
                continue;
            if (!strncmp(item.name, part, len))
                add_candidate(cands, &hits, 16, lcp, item.name,
                              item.type == CIEL_DIRENT_DIR, &is_dir);
        }
        if (fd >= 0)
            close(fd);
    }
    if (!hits)
        return;
    if (strlen(lcp) > len || hits == 1) {
        /* Write completion with space escaping if needed. */
        char out_buf[CIEL_NAME_MAX * 2];
        size_t o = 0;
        for (const char *s = lcp; *s && o + 2 < sizeof(out_buf); s++) {
            if (*s == ' ')
                out_buf[o++] = '\\';
            out_buf[o++] = *s;
        }
        if (hits == 1 && is_dir && o + 1 < sizeof(out_buf))
            out_buf[o++] = '/';
        out_buf[o] = '\0';
        if ((size_t)(part - line) + o < LINE)
            strlcpy(part, out_buf, LINE - (size_t)(part - line));
    } else if (hits > 1) {
        out("\r\n");
        unsigned shown = hits < 16 ? hits : 16;
        for (unsigned i = 0; i < shown; i++) {
            out(cands[i]);
            out(i + 1 < shown ? "  " : "");
        }
        if (hits > shown)
            out("  ...");
        out("\r\n");
        prompt();
    }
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

static bool search_history(const char *needle, uint64_t *cursor, char match_out[LINE])
{
    uint64_t cur = *cursor;
    char cand[LINE];
    while (hist_prev(&cur, cand)) {
        if (contains_substr(cand, needle)) {
            strlcpy(match_out, cand, LINE);
            *cursor = cur;
            return true;
        }
    }
    return false;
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
    char query[64] = "", matched[LINE] = "";
    unsigned qlen = 0;
    uint64_t cur = hist_size();
    bool has_match = search_history(query, &cur, matched);
    redraw_search(query, has_match ? matched : "");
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
            if (has_match) {
                strlcpy(line, matched, LINE);
                out(line);
            } else {
                line[0] = '\0';
            }
            return 2;
        }
        if (c == 18) {
            uint64_t next_cur = cur;
            char next_match[LINE];
            if (search_history(query, &next_cur, next_match)) {
                cur = next_cur;
                strlcpy(matched, next_match, LINE);
                has_match = true;
            }
        } else if (c == '\b' || c == 127) {
            if (qlen) {
                query[--qlen] = '\0';
                cur = hist_size();
                has_match = search_history(query, &cur, matched);
            }
        } else if (c == 27 || c == '\t') {
            out("\r\033[2K");
            prompt();
            if (has_match) {
                strlcpy(line, matched, LINE);
                out(line);
            } else {
                line[0] = '\0';
            }
            return 1;
        } else if (c >= ' ' && c < 127 && qlen + 1 < sizeof(query)) {
            query[qlen++] = c;
            query[qlen] = '\0';
            cur = hist_size();
            has_match = search_history(query, &cur, matched);
        }
        redraw_search(query, has_match ? matched : "");
    }
}

int readline(char *line)
{
    unsigned n = 0, cursor = 0, esc = 0;
    uint64_t hist_cur = hist_size();
    bool in_hist = false, overflow = false;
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
            if (c == 'A') {
                char prev[LINE];
                if (!hist_prev(&hist_cur, prev))
                    continue;
                in_hist = true;
                strlcpy(line, prev, LINE);
                cursor = n = strlen(line);
            } else if (c == 'B') {
                if (!in_hist)
                    continue;
                bool at_end = false;
                char next[LINE];
                if (!hist_next(&hist_cur, next, &at_end))
                    continue;
                in_hist = !at_end;
                strlcpy(line, next, LINE);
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
