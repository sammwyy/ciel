#include <ciel/api.h>
#include <ciel/msgbox.h>
#include <ciel/string.h>
#include <stdbool.h>
#include <string.h>

static void emit(int fd, const char *s)
{
    if (s && *s)
        ciel_write(fd, s, strlen(s));
}

static bool eq_ci(const char *a, const char *b)
{
    while (*a && *b) {
        char ca = *a++, cb = *b++;
        if (ca >= 'A' && ca <= 'Z') ca += 'a' - 'A';
        if (cb >= 'A' && cb <= 'Z') cb += 'a' - 'A';
        if (ca != cb)
            return false;
    }
    return *a == *b;
}

static void usage(int fd)
{
    emit(fd,
         "usage: dialog [OPTIONS] MESSAGE...\n"
         "Open a dialog window and print the selected button.\n\n"
         "  -t, --title TITLE     window title (default: Ciel)\n"
         "  -i, --icon TYPE       none, info, warning, critical, error, question, success\n"
         "  --icon-name NAME      override system icon name (e.g. drive, delete)\n"
         "  -b, --buttons LIST    comma-separated buttons:\n"
         "                        ok, accept, cancel, yes, no, retry, skip, skip-all,\n"
         "                        replace, replace-all, all, ignore, save, discard, abort\n"
         "  --info | --warning | --critical | --error | --question | --success | --no-icon\n"
         "  -q, --quiet           do not print the chosen button name\n"
         "  -h, --help            show this help\n\n"
         "Exit codes: 0 confirm (ok/accept/yes/save/replace/all),\n"
         "            1 cancel/no/discard/abort/closed, 2 retry/skip/ignore.\n");
}

static const struct {
    unsigned flag;
    const char *name;
    const char *alt;
} button_map[] = {
    { CIEL_MB_OK,          "ok",          NULL },
    { CIEL_MB_ACCEPT,      "accept",      NULL },
    { CIEL_MB_YES,         "yes",         NULL },
    { CIEL_MB_SAVE,        "save",        NULL },
    { CIEL_MB_REPLACE,     "replace",     NULL },
    { CIEL_MB_REPLACE_ALL, "replace-all", "replace_all" },
    { CIEL_MB_RETRY,       "retry",       NULL },
    { CIEL_MB_SKIP,        "skip",        NULL },
    { CIEL_MB_SKIP_ALL,    "skip-all",    "skip_all" },
    { CIEL_MB_ALL,         "all",         NULL },
    { CIEL_MB_IGNORE,      "ignore",      NULL },
    { CIEL_MB_NO,          "no",          NULL },
    { CIEL_MB_DISCARD,     "discard",     NULL },
    { CIEL_MB_ABORT,       "abort",       NULL },
    { CIEL_MB_CANCEL,      "cancel",      NULL },
};

static bool parse_icon(const char *s, ciel_msgbox_icon_t *out)
{
    if (eq_ci(s, "none"))                         { *out = CIEL_MB_ICON_NONE; return true; }
    if (eq_ci(s, "info") || eq_ci(s, "information")) { *out = CIEL_MB_ICON_INFO; return true; }
    if (eq_ci(s, "warning") || eq_ci(s, "warn"))  { *out = CIEL_MB_ICON_WARNING; return true; }
    if (eq_ci(s, "critical") || eq_ci(s, "error")){ *out = CIEL_MB_ICON_CRITICAL; return true; }
    if (eq_ci(s, "question") || eq_ci(s, "ask"))  { *out = CIEL_MB_ICON_QUESTION; return true; }
    if (eq_ci(s, "success") || eq_ci(s, "ok"))    { *out = CIEL_MB_ICON_SUCCESS; return true; }
    return false;
}

static bool parse_buttons(const char *list, unsigned *mask)
{
    unsigned bits = 0;
    const char *p = list;
    while (*p) {
        while (*p == ',' || *p == '|' || *p == ' ')
            p++;
        if (!*p)
            break;
        char tok[24];
        size_t n = 0;
        while (*p && *p != ',' && *p != '|' && *p != ' ') {
            if (n + 1 < sizeof(tok))
                tok[n++] = *p;
            p++;
        }
        tok[n] = '\0';
        bool found = false;
        for (size_t i = 0; i < sizeof(button_map) / sizeof(button_map[0]); i++) {
            if (eq_ci(tok, button_map[i].name) ||
                (button_map[i].alt && eq_ci(tok, button_map[i].alt))) {
                bits |= button_map[i].flag;
                found = true;
                break;
            }
        }
        if (!found) {
            emit(2, "dialog: unknown button '");
            emit(2, tok);
            emit(2, "'\n");
            return false;
        }
    }
    if (!bits)
        return false;
    *mask = bits;
    return true;
}

static const char *button_name(unsigned flag)
{
    for (size_t i = 0; i < sizeof(button_map) / sizeof(button_map[0]); i++)
        if (button_map[i].flag == flag)
            return button_map[i].name;
    return "none";
}

static void append_message(char *dst, size_t cap, size_t *len, const char *src)
{
    if (*len > 0 && *len + 1 < cap)
        dst[(*len)++] = ' ';
    for (const char *p = src; *p && *len + 1 < cap; p++) {
        if (p[0] == '\\' && p[1] == 'n') {
            dst[(*len)++] = '\n';
            p++;
        } else {
            dst[(*len)++] = *p;
        }
    }
    dst[*len] = '\0';
}

int main(int argc, char **argv)
{
    const char *title = "Ciel";
    const char *custom_icon = NULL;
    ciel_msgbox_icon_t icon = CIEL_MB_ICON_INFO;
    unsigned buttons = CIEL_MB_OK;
    bool quiet = false;
    char body[1024];
    size_t body_len = 0;
    body[0] = '\0';

    bool options = true;
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (options && strcmp(a, "--") == 0) {
            options = false;
            continue;
        }
        if (options && a[0] == '-' && a[1] != '\0') {
            if (strcmp(a, "-h") == 0 || strcmp(a, "--help") == 0) {
                usage(1);
                return 0;
            }
            if (strcmp(a, "-q") == 0 || strcmp(a, "--quiet") == 0) {
                quiet = true;
                continue;
            }
            if (strcmp(a, "-t") == 0 || strcmp(a, "--title") == 0) {
                if (++i >= argc) { emit(2, "dialog: missing title\n"); return 64; }
                title = argv[i];
                continue;
            }
            if (strcmp(a, "-i") == 0 || strcmp(a, "--icon") == 0) {
                if (++i >= argc || !parse_icon(argv[i], &icon)) {
                    emit(2, "dialog: invalid icon type\n");
                    return 64;
                }
                continue;
            }
            if (strcmp(a, "--icon-name") == 0) {
                if (++i >= argc) { emit(2, "dialog: missing icon name\n"); return 64; }
                custom_icon = argv[i];
                continue;
            }
            if (strcmp(a, "-b") == 0 || strcmp(a, "--buttons") == 0) {
                if (++i >= argc || !parse_buttons(argv[i], &buttons))
                    return 64;
                continue;
            }
            if (strcmp(a, "--info") == 0)     { icon = CIEL_MB_ICON_INFO; continue; }
            if (strcmp(a, "--warning") == 0)  { icon = CIEL_MB_ICON_WARNING; continue; }
            if (strcmp(a, "--critical") == 0 || strcmp(a, "--error") == 0) {
                icon = CIEL_MB_ICON_CRITICAL; continue;
            }
            if (strcmp(a, "--question") == 0) { icon = CIEL_MB_ICON_QUESTION; continue; }
            if (strcmp(a, "--success") == 0)  { icon = CIEL_MB_ICON_SUCCESS; continue; }
            if (strcmp(a, "--no-icon") == 0)  { icon = CIEL_MB_ICON_NONE; continue; }
            emit(2, "dialog: unknown option '");
            emit(2, a);
            emit(2, "'\n");
            return 64;
        }
        append_message(body, sizeof(body), &body_len, a);
    }

    if (!body_len) {
        usage(2);
        return 64;
    }

    unsigned choice = ciel_msgbox_ex(title, body, buttons, icon, custom_icon);
    if (!quiet) {
        emit(1, button_name(choice));
        emit(1, "\n");
    }
    if (choice & (CIEL_MB_OK | CIEL_MB_ACCEPT | CIEL_MB_YES | CIEL_MB_SAVE |
                  CIEL_MB_REPLACE | CIEL_MB_REPLACE_ALL | CIEL_MB_ALL))
        return 0;
    if (choice & (CIEL_MB_RETRY | CIEL_MB_SKIP | CIEL_MB_SKIP_ALL | CIEL_MB_IGNORE))
        return 2;
    return 1;
}
