#ifndef CIEL_UAPI_APPS_H
#define CIEL_UAPI_APPS_H

#include "errors.h"

#define CIEL_PATH_MAX 512
#define CIEL_NAME_MAX 64
#define CIEL_ICON_KEY_MAX (CIEL_NAME_MAX + 1)

enum {
    CIEL_APP_INVALID = -1, CIEL_APP_UNSUPPORTED = -2, CIEL_APP_AMBIGUOUS = -3,
    CIEL_APP_ARCH = -4, CIEL_APP_VERSION = -5, CIEL_APP_NO_GUI = -6,
    CIEL_APP_FAILED = -7, CIEL_APP_BUSY = -8, CIEL_APP_IO = -9,
    CIEL_APP_DEPENDENCY = -10, CIEL_APP_REFUSED = -11, CIEL_APP_ELF = -12,
    CIEL_APP_ACTIVATED = 0
};

enum { CIEL_ROLE = 1, CIEL_EXTENSION, CIEL_MIME, CIEL_DOCUMENT, CIEL_OTHER_APPS };
#define CIEL_DEFAULT_HANDLER (~0u)
enum { CIEL_HANDLER_QUERY, CIEL_HANDLER_SET, CIEL_HANDLER_LIST, CIEL_HANDLER_OPEN };

static inline const char *ciel_launch_error(int status)
{
    switch (status) {
    case CIEL_APP_ARCH: return "Unsupported CPU architecture";
    case CIEL_APP_VERSION: return "Requires a newer version of Ciel";
    case CIEL_APP_NO_GUI: return "Requires the graphical desktop";
    case CIEL_APP_AMBIGUOUS: return "Choose an application";
    case CIEL_APP_UNSUPPORTED: return "No compatible application";
    case CIEL_APP_IO: return "Cannot access file or preferences";
    case CIEL_APP_DEPENDENCY: return "Missing shared library";
    case CIEL_APP_REFUSED: return "Application cannot accept this request";
    case CIEL_APP_ELF: return "Invalid or unreadable ELF executable";
    case CIEL_APP_BUSY: return "Application is busy or closing";
    case CIEL_ERR_NO_MEMORY: return "Not enough memory to launch. Close an application.";
    case CIEL_APP_FAILED: return "Cannot launch: check access and libraries";
    default: return "Invalid request or application not installed";
    }
}

enum {
    CIEL_PATH_HOME, CIEL_PATH_DESKTOP, CIEL_PATH_DOCUMENTS,
    CIEL_PATH_DOWNLOADS, CIEL_PATH_PICTURES, CIEL_PATH_MUSIC,
    CIEL_PATH_VIDEOS, CIEL_PATH_TEMP, CIEL_PATH_RUN, CIEL_PATH_SHARED,
    CIEL_PATH_VOLUMES, CIEL_PATH_USER_APPS, CIEL_PATH_USER_BIN,
    CIEL_APP_ID, CIEL_APP_BUNDLE, CIEL_APP_CONFIG, CIEL_APP_DATA,
    CIEL_APP_CACHE, CIEL_APP_GLOBAL_CONFIG, CIEL_APP_GLOBAL_DATA,
    CIEL_COMMAND_PATH, CIEL_PATH_CWD, CIEL_PATH_USER_CONFIG, CIEL_PATH_CONFIG,
    CIEL_PATH_USER_DATA, CIEL_PATH_USER_CACHE,
    CIEL_PATH_FONTS, CIEL_PATH_GLOBAL_FONTS, CIEL_PATH_USER_FONTS,
    CIEL_PATH_CERTS, CIEL_PATH_GLOBAL_CERTS, CIEL_PATH_USER_CERTS
};

typedef struct {
    char id[CIEL_NAME_MAX];
    char name[CIEL_NAME_MAX];
    char icon[CIEL_ICON_KEY_MAX];
    char version[32];
    unsigned graphical, personal;
} ciel_app_info_t;

typedef struct {
    ciel_app_info_t app;
    unsigned kind;
    char key[CIEL_NAME_MAX];
} ciel_handler_t;

/* Only the request contains caller addresses, copied before dispatch. */
typedef struct {
    unsigned kind, index;
    const char *key, *id, *argument;
} ciel_handler_request_t;

#endif
