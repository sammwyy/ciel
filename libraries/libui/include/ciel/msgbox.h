#ifndef CIEL_LIBUI_MSGBOX_H
#define CIEL_LIBUI_MSGBOX_H

#include <stdint.h>

/* Bitmask button flags for ciel_msgbox(). Combine freely with '|'. */
enum {
    CIEL_MB_NONE        = 0u,
    CIEL_MB_OK          = 1u << 0,
    CIEL_MB_ACCEPT      = 1u << 1,
    CIEL_MB_YES         = 1u << 2,
    CIEL_MB_SAVE        = 1u << 3,
    CIEL_MB_REPLACE     = 1u << 4,
    CIEL_MB_REPLACE_ALL = 1u << 5,
    CIEL_MB_RETRY       = 1u << 6,
    CIEL_MB_SKIP        = 1u << 7,
    CIEL_MB_SKIP_ALL    = 1u << 8,
    CIEL_MB_ALL         = 1u << 9,
    CIEL_MB_IGNORE      = 1u << 10,
    CIEL_MB_NO          = 1u << 11,
    CIEL_MB_DISCARD     = 1u << 12,
    CIEL_MB_ABORT       = 1u << 13,
    CIEL_MB_CANCEL      = 1u << 14,
};

/* Standard icon categories; each category plays a distinct system chime. */
typedef enum {
    CIEL_MB_ICON_NONE = 0,
    CIEL_MB_ICON_INFO,
    CIEL_MB_ICON_WARNING,
    CIEL_MB_ICON_CRITICAL,
    CIEL_MB_ICON_QUESTION,
    CIEL_MB_ICON_SUCCESS,
} ciel_msgbox_icon_t;

/* Opens a real CIEL_WIN_DIALOG window (always-on-top, non-resizable, no
 * minimize/maximize) displaying `title`, word-wrapped `body`, the buttons
 * selected by the `buttons` bitmask, and `icon` with its system chime.
 * Returns the single CIEL_MB_* flag chosen by the user, or CIEL_MB_CANCEL
 * (if present in `buttons`) / CIEL_MB_NONE when closed via Escape or 'x'. */
unsigned ciel_msgbox(const char *title, const char *body,
                     unsigned buttons, ciel_msgbox_icon_t icon);

/* Same as ciel_msgbox(), allowing an optional system icon name override
 * (e.g. "drive", "delete", "settings") while retaining the category's chime
 * and accent color. Pass NULL or "" to use the default category icon. */
unsigned ciel_msgbox_ex(const char *title, const char *body,
                        unsigned buttons, ciel_msgbox_icon_t icon,
                        const char *custom_icon);

#endif
