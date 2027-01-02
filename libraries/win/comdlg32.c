#include <ciel/api.h>
#include <ciel/string.h>
#include "bridge.h"
#include "wide.h"

/* Win32 OPENFILENAMEA / OPENFILENAMEW layout (32-bit x86). */
typedef struct {
    uint32_t lStructSize;
    uint32_t hwndOwner;
    uint32_t hInstance;
    const char *lpstrFilter;
    char *lpstrCustomFilter;
    uint32_t nMaxCustFilter;
    uint32_t nFilterIndex;
    char *lpstrFile;
    uint32_t nMaxFile;
    char *lpstrFileTitle;
    uint32_t nMaxFileTitle;
    const char *lpstrInitialDir;
    const char *lpstrTitle;
    uint32_t Flags;
    uint16_t nFileOffset;
    uint16_t nFileExtension;
    const char *lpstrDefExt;
    uint32_t lCustData;
    uint32_t lpfnHook;
    const char *lpTemplateName;
} OPENFILENAMEA;

typedef struct {
    uint32_t lStructSize;
    uint32_t hwndOwner;
    uint32_t hInstance;
    const wide_t *lpstrFilter;
    wide_t *lpstrCustomFilter;
    uint32_t nMaxCustFilter;
    uint32_t nFilterIndex;
    wide_t *lpstrFile;
    uint32_t nMaxFile;
    wide_t *lpstrFileTitle;
    uint32_t nMaxFileTitle;
    const wide_t *lpstrInitialDir;
    const wide_t *lpstrTitle;
    uint32_t Flags;
    uint16_t nFileOffset;
    uint16_t nFileExtension;
    const wide_t *lpstrDefExt;
    uint32_t lCustData;
    uint32_t lpfnHook;
    const wide_t *lpTemplateName;
} OPENFILENAMEW;

/* Matches ciel_file_selection_t in <ciel/file_dialog.h> without pulling libui. */
typedef struct {
    unsigned picked, folder_result;
    char directory[CIEL_PATH_MAX], picks[32][CIEL_NAME_MAX];
} portal_selection_t;

static uint32_t last_cderr;

static void win_to_posix(const char *src, char *dst, size_t cap)
{
    if (!src || !*src) {
        dst[0] = '\0';
        return;
    }
    /* Strip optional drive prefix like C:\ */
    if (((src[0] >= 'A' && src[0] <= 'Z') || (src[0] >= 'a' && src[0] <= 'z')) &&
        src[1] == ':')
        src += 2;
    size_t n = strlcpy(dst, src, cap);
    (void)n;
    for (char *p = dst; *p; p++)
        if (*p == '\\')
            *p = '/';
}

static void posix_to_win(const char *src, char *dst, size_t cap)
{
    strlcpy(dst, src, cap);
    for (char *p = dst; *p; p++)
        if (*p == '/')
            *p = '\\';
}

/* Extract comma-separated extensions from Win32 double-NUL filter pairs:
 * e.g. "Text Files\0*.txt;*.log\0\0" -> "txt,log". */
static void extract_filter(const char *win_filter, char *out, size_t cap)
{
    out[0] = '\0';
    if (!win_filter || !*win_filter)
        return;
    size_t o = 0;
    const char *p = win_filter;
    while (*p) {
        while (*p) p++; /* skip display label */
        p++;
        if (!*p) break;
        const char *spec = p;
        while (*spec) {
            if (spec[0] == '*' && spec[1] == '.' && spec[2] && spec[2] != '*') {
                spec += 2;
                const char *start = spec;
                while (*spec && *spec != ';' && *spec != ' ')
                    spec++;
                size_t len = (size_t)(spec - start);
                if (len && o + len + 2 < cap) {
                    if (o) out[o++] = ',';
                    memcpy(out + o, start, len);
                    o += len;
                    out[o] = '\0';
                }
            } else {
                spec++;
            }
        }
        while (*p) p++;
        p++;
    }
}

static int run_portal(unsigned mode, const char *init_dir, const char *filter_csv,
                      const char *init_name, char out_path[CIEL_PATH_MAX])
{
    char dir[CIEL_PATH_MAX];
    if (init_dir && *init_dir) {
        win_to_posix(init_dir, dir, sizeof(dir));
        ciel_dirent_t info;
        if (*dir != '/' || ciel_stat(dir, &info) != 1 || info.type != CIEL_DIRENT_DIR)
            dir[0] = '\0';
    } else {
        dir[0] = '\0';
    }
    if (!*dir) {
        if (ciel_path(CIEL_PATH_DOCUMENTS, NULL, dir, sizeof(dir)))
            strlcpy(dir, "/", sizeof(dir));
    }

    int pair[2];
    if (ciel_channel_create(pair))
        return 0;
    char kind[2] = {(char)('0' + mode), '\0'};
    const char *args[] = {
        "/system/bin/file_dialog.elf", kind, dir,
        filter_csv ? filter_csv : "", init_name ? init_name : ""
    };
    ciel_spawn_io_t io = {{pair[1], -1, -1}, -1};
    int pid = ciel_spawn_io(args[0], 5, args, &io);
    ciel_close(pair[1]);
    if (pid <= 0) {
        ciel_close(pair[0]);
        return 0;
    }

    int status = 0;
    ciel_wait(pid, &status);

    ciel_message_t msg;
    int ok = 0;
    if (ciel_message_receive(pair[0], &msg) == 1 && msg.descriptor >= 0) {
        int fd = msg.descriptor;
        if (msg.sender_pid == (unsigned)pid && ciel_shared_size(fd) == sizeof(portal_selection_t)) {
            portal_selection_t *sel = ciel_shared_map(fd, CIEL_MAP_READ);
            if (sel && sel->picked >= 1) {
                if (sel->folder_result) {
                    strlcpy(out_path, sel->directory, CIEL_PATH_MAX);
                    ok = 1;
                } else if (!ciel_path_join(sel->directory, sel->picks[0], out_path, CIEL_PATH_MAX)) {
                    ok = 1;
                }
            }
            if (sel)
                ciel_shared_unmap(sel);
        }
        ciel_close(fd);
    }
    ciel_close(pair[0]);
    return ok;
}

static int file_dialog_a(OPENFILENAMEA *ofn, unsigned mode)
{
    last_cderr = 0;
    if (!ofn || !ofn->lpstrFile || ofn->nMaxFile < 2) {
        last_cderr = 0x0001; /* CDERR_STRUCTSIZE */
        return 0;
    }
    char filter[128] = "";
    extract_filter(ofn->lpstrFilter, filter, sizeof(filter));
    const char *base = "";
    if (ofn->lpstrFile[0]) {
        base = ofn->lpstrFile;
        for (const char *p = base; *p; p++)
            if (*p == '\\' || *p == '/')
                base = p + 1;
    }
    char chosen[CIEL_PATH_MAX];
    if (!run_portal(mode, ofn->lpstrInitialDir, filter, mode == 3 ? base : "", chosen))
        return 0;

    char win_path[CIEL_PATH_MAX];
    posix_to_win(chosen, win_path, sizeof(win_path));
    size_t len = strlen(win_path);
    if (len + 1 > ofn->nMaxFile) {
        last_cderr = 0x3003; /* FNERR_BUFFERTOOSMALL */
        return 0;
    }
    memcpy(ofn->lpstrFile, win_path, len + 1);
    const char *fname = win_path, *ext = NULL;
    for (const char *p = win_path; *p; p++) {
        if (*p == '\\') { fname = p + 1; ext = NULL; }
        else if (*p == '.') ext = p + 1;
    }
    ofn->nFileOffset = (uint16_t)(fname - win_path);
    ofn->nFileExtension = ext ? (uint16_t)(ext - win_path) : 0;
    if (ofn->lpstrFileTitle && ofn->nMaxFileTitle)
        strlcpy(ofn->lpstrFileTitle, fname, ofn->nMaxFileTitle);
    return 1;
}

static int WINAPI GetOpenFileNameA(OPENFILENAMEA *ofn) { return file_dialog_a(ofn, 0); }
static int WINAPI GetSaveFileNameA(OPENFILENAMEA *ofn) { return file_dialog_a(ofn, 3); }

static int file_dialog_w(OPENFILENAMEW *ofn, unsigned mode)
{
    last_cderr = 0;
    if (!ofn || !ofn->lpstrFile || ofn->nMaxFile < 2) {
        last_cderr = 0x0001;
        return 0;
    }
    char init_dir[CIEL_PATH_MAX] = "", init_file[CIEL_PATH_MAX] = "";
    if (ofn->lpstrInitialDir)
        to_utf8(ofn->lpstrInitialDir, -1, init_dir, sizeof(init_dir));
    if (ofn->lpstrFile[0])
        to_utf8(ofn->lpstrFile, -1, init_file, sizeof(init_file));
    const char *base = init_file;
    for (const char *p = base; *p; p++)
        if (*p == '\\' || *p == '/')
            base = p + 1;
    char chosen[CIEL_PATH_MAX];
    if (!run_portal(mode, init_dir, "", mode == 3 ? base : "", chosen))
        return 0;
    char win_path[CIEL_PATH_MAX];
    posix_to_win(chosen, win_path, sizeof(win_path));
    if (!from_utf8(win_path, (int)strlen(win_path) + 1, ofn->lpstrFile, (int)ofn->nMaxFile)) {
        last_cderr = 0x3003;
        return 0;
    }
    const char *fname = win_path, *ext = NULL;
    for (const char *p = win_path; *p; p++) {
        if (*p == '\\') { fname = p + 1; ext = NULL; }
        else if (*p == '.') ext = p + 1;
    }
    ofn->nFileOffset = (uint16_t)(fname - win_path);
    ofn->nFileExtension = ext ? (uint16_t)(ext - win_path) : 0;
    if (ofn->lpstrFileTitle && ofn->nMaxFileTitle)
        from_utf8(fname, (int)strlen(fname) + 1, ofn->lpstrFileTitle, (int)ofn->nMaxFileTitle);
    return 1;
}

static int WINAPI GetOpenFileNameW(OPENFILENAMEW *ofn) { return file_dialog_w(ofn, 0); }
static int WINAPI GetSaveFileNameW(OPENFILENAMEW *ofn) { return file_dialog_w(ofn, 3); }
static uint32_t WINAPI CommDlgExtendedError(void) { return last_cderr; }

void *ciel_win_resolve(const char *symbol, uint16_t ordinal)
{
    (void)ordinal;
    if (!symbol) return NULL;
    EXPORT(GetOpenFileNameA);
    EXPORT(GetOpenFileNameW);
    EXPORT(GetSaveFileNameA);
    EXPORT(GetSaveFileNameW);
    EXPORT(CommDlgExtendedError);
    return NULL;
}
