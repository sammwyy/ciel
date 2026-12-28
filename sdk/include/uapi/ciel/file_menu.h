#ifndef CIEL_FILE_MENU_H
#define CIEL_FILE_MENU_H

/* Shared by the desktop and Files. The shell delegates each operation to
 * Files as one argument, never a shell command: --desktop:<verb>:<basename>. */
#define CIEL_DESKTOP_ACTION "--desktop:"
enum {
    CIEL_FM_OPEN = 'o', CIEL_FM_CHOOSE = 'w', CIEL_FM_RUN = 'e',
    CIEL_FM_CUT = 'x', CIEL_FM_COPY = 'c', CIEL_FM_PASTE = 'v',
    CIEL_FM_LINK = 'l', CIEL_FM_RENAME = 'r', CIEL_FM_DELETE = 'd',
    CIEL_FM_PROPERTIES = 'p', CIEL_FM_NEW_FILE = 'f', CIEL_FM_NEW_DIR = 'n'
};

typedef struct {
    const char *label, *icon;
    unsigned action;
} ciel_file_command_t;

enum { CIEL_FILE_MENU_MAX = 10 };

static inline unsigned ciel_file_menu(ciel_file_command_t *out, int file, int executable,
                                      int multiple, int desktop)
{
    unsigned n = 0;
    out[n++] = (ciel_file_command_t){"Open", "folder", CIEL_FM_OPEN};
    if (file)
        out[n++] = (ciel_file_command_t){"Open with...", "settings", CIEL_FM_CHOOSE};
    if (file && executable)
        out[n++] = (ciel_file_command_t){"Run program", "app", CIEL_FM_RUN};
    out[n++] = (ciel_file_command_t){"Cut       Ctrl+X", "cut", CIEL_FM_CUT};
    out[n++] = (ciel_file_command_t){"Copy      Ctrl+C", "copy", CIEL_FM_COPY};
    out[n++] = (ciel_file_command_t){"Paste     Ctrl+V", "paste", CIEL_FM_PASTE};
    if (!multiple) {
        if (!desktop)
            out[n++] = (ciel_file_command_t){"Create desktop link", "desktop", CIEL_FM_LINK};
        out[n++] = (ciel_file_command_t){"Rename        F2", "rename", CIEL_FM_RENAME};
        out[n++] = (ciel_file_command_t){"Delete       Del", "delete", CIEL_FM_DELETE};
    }
    out[n++] = (ciel_file_command_t){"Properties", "info", CIEL_FM_PROPERTIES};
    return n;
}

#endif
