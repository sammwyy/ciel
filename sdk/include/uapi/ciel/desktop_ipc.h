#ifndef CIEL_UAPI_DESKTOP_IPC_H
#define CIEL_UAPI_DESKTOP_IPC_H

#include <stdint.h>
#include "desktop.h"
#include "settings.h"

#define CIEL_DESKTOP_IPC_NAME "ciel.desktop"
#define CIEL_DIPC_SLOT_SIZE   16384u
#define CIEL_DIPC_SHM_SLOTS   16u
#define CIEL_DIPC_SHM_SIZE    16384u
#define CIEL_DIPC_SHM_MEDIUM  (CIEL_DIPC_SLOT_SIZE * 8u)
#define CIEL_DIPC_SHM_LARGE   (CIEL_DIPC_SLOT_SIZE * CIEL_DIPC_SHM_SLOTS)

#define CIEL_DIPC_F_NOREPLY   1u

enum {
    CIEL_DIPC_HELLO = 1,
    CIEL_DIPC_REPLY = 2,
    CIEL_DIPC_EVENT = 3,

    CIEL_DIPC_OPEN = 10,
    CIEL_DIPC_CLOSE,
    CIEL_DIPC_RESIZE,
    CIEL_DIPC_SURFACE_SIZE,
    CIEL_DIPC_SURFACE_CONFIG,
    CIEL_DIPC_SURFACE_TILE,
    CIEL_DIPC_SURFACE_UPDATE,
    CIEL_DIPC_PRESENT,
    CIEL_DIPC_BLIT,
    CIEL_DIPC_HOVER,
    CIEL_DIPC_TIMER,
    CIEL_DIPC_THEME,
    CIEL_DIPC_TRAY,
    CIEL_DIPC_DRAG,

    CIEL_DIPC_WINDOW_TYPE = 30,
    CIEL_DIPC_WINDOW_DIALOG,
    CIEL_DIPC_WINDOW_CONFIRM_CLOSE,
    CIEL_DIPC_WINDOW_KEY_EDGES,
    CIEL_DIPC_REQUEST_FRAME,
    CIEL_DIPC_FRAME_STATS,

    CIEL_DIPC_THEME_GET = 40,
    CIEL_DIPC_THEME_SET,
    CIEL_DIPC_THEME_PREVIEW,
    CIEL_DIPC_WALLPAPER_GET,
    CIEL_DIPC_WALLPAPER_SET,
    CIEL_DIPC_WALLPAPER_IMAGE,
    CIEL_DIPC_SHELL_GET,
    CIEL_DIPC_SHELL_SET,
    CIEL_DIPC_UX_GET,
    CIEL_DIPC_UX_SET,
    CIEL_DIPC_TASKBAR_GET,
    CIEL_DIPC_TASKBAR_SET,
    CIEL_DIPC_IDLE_GET,
    CIEL_DIPC_IDLE_SET,
    CIEL_DIPC_IDLE_PREVIEW,
    CIEL_DIPC_DISPLAY_APPLY,
    CIEL_DIPC_DISPLAY_OPTS_SET,
};

/* Header is 24 bytes; payload up to 232 bytes -> total <= 256 (CIEL_MESSAGE_MAX). */
#define CIEL_DIPC_PAYLOAD_MAX 232u

typedef struct {
    uint16_t type;
    uint16_t flags;
    uint32_t seq;
    int32_t  handle;
    uint32_t a;
    uint32_t b;
    uint32_t c;
    uint8_t  payload[CIEL_DIPC_PAYLOAD_MAX];
} ciel_dipc_msg_t;

typedef struct {
    uint16_t type; /* CIEL_DIPC_REPLY */
    uint16_t flags;
    uint32_t seq;
    int32_t  status;
    uint32_t data_len;
    uint8_t  payload[CIEL_DIPC_PAYLOAD_MAX];
} ciel_dipc_reply_t;

typedef struct {
    uint16_t type; /* CIEL_DIPC_EVENT */
    uint16_t flags;
    int32_t  handle;
    ciel_gui_event_t event;
} ciel_dipc_event_t;

#endif /* CIEL_UAPI_DESKTOP_IPC_H */
