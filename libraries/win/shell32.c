#include <ciel/api.h>
#include "bridge.h"
#include "wide.h"

static int folder(int id, char *out)
{
    unsigned kind;
    switch (id & 255) {
    case 0: case 16: kind = CIEL_PATH_DESKTOP; break;
    case 5: kind = CIEL_PATH_DOCUMENTS; break;
    case 13: kind = CIEL_PATH_MUSIC; break;
    case 14: kind = CIEL_PATH_VIDEOS; break;
    case 26: kind = CIEL_PATH_USER_CONFIG; break;
    case 28: kind = CIEL_PATH_USER_DATA; break;
    case 39: kind = CIEL_PATH_PICTURES; break;
    case 40: kind = CIEL_PATH_HOME; break;
    default: return 0;
    }
    return out && !ciel_path(kind, NULL, out, 260);
}

static int WINAPI SHGetFolderPathA(unsigned hwnd, int id, void *token, unsigned flags, char *out)
{
    (void)hwnd;
    return !token && flags <= 1 && folder(id, out) ? 0 : 0x80070057;
}
static int WINAPI SHGetFolderPathW(unsigned hwnd, int id, void *token, unsigned flags, wide_t *out)
{
    char path[260];
    return !SHGetFolderPathA(hwnd, id, token, flags, path) &&
           from_utf8(path, strlen(path)+1, out, 260) ? 0 : 0x80070057;
}
static int WINAPI SHGetSpecialFolderPathA(unsigned hwnd, char *out, int id, int create)
{
    (void)hwnd; (void)create;
    return folder(id, out);
}
static int WINAPI ShellExecuteA(unsigned hwnd, const char *op, const char *file,
                                const char *args, const char *dir, int mode)
{
    (void)hwnd; (void)mode;
    if (!file || (op && *op && strcmp(op, "open")) || (args && *args) || (dir && *dir))
        return 31;
    char path[CIEL_PATH_MAX];
    if (strlcpy(path, file, sizeof(path)) >= sizeof(path)) return 2;
    for (char *p = path; *p; p++)
        if (*p == '\\') *p = '/';
    return ciel_open_file(path) < 0 ? 31 : 33;
}

void *ciel_win_resolve(const char *symbol, uint16_t ordinal)
{
    (void)ordinal;
    if (!symbol) return NULL;
    EXPORT(SHGetFolderPathA); EXPORT(SHGetFolderPathW); EXPORT(SHGetSpecialFolderPathA);
    EXPORT(ShellExecuteA);
    return NULL;
}
