#ifndef CIEL_UAPI_SERVICE_H
#define CIEL_UAPI_SERVICE_H

#include <stdint.h>

#define CIEL_SVC_IPC_NAME "ciel.svcmgr"
#define CIEL_SVC_MAX 16u

enum {
    CIEL_SVC_TYPE_DAEMON    = 0,
    CIEL_SVC_TYPE_GRAPHICAL = 1,
};

enum {
    CIEL_SVC_RESTART_NEVER    = 0,
    CIEL_SVC_RESTART_ON_CRASH = 1,
    CIEL_SVC_RESTART_ALWAYS   = 2,
};

enum {
    CIEL_SVC_STOPPED  = 0,
    CIEL_SVC_RUNNING  = 1,
    CIEL_SVC_STOPPING = 2,
    CIEL_SVC_FAILED   = 3,
    CIEL_SVC_MISSING  = 4,
};

enum {
    CIEL_SVC_OP_LIST    = 1,
    CIEL_SVC_OP_STATUS  = 2,
    CIEL_SVC_OP_START   = 3,
    CIEL_SVC_OP_STOP    = 4,
    CIEL_SVC_OP_RESTART = 5,
    CIEL_SVC_OP_ENABLE  = 6,
    CIEL_SVC_OP_DISABLE = 7,
    CIEL_SVC_OP_RELOAD  = 8,
};

typedef struct {
    uint32_t op;
    uint32_t index;
    char name[32];
} ciel_svc_req_t;

/* Kept <= CIEL_MESSAGE_MAX (256 bytes). */
typedef struct {
    int32_t status;      /* 0 ok, >0 more items for LIST, <0 error */
    uint32_t total;
    uint32_t pid;
    uint32_t restarts;
    int32_t last_exit;
    uint8_t state;       /* CIEL_SVC_* */
    uint8_t type;        /* CIEL_SVC_TYPE_* */
    uint8_t restart;     /* CIEL_SVC_RESTART_* */
    uint8_t enabled;
    uint8_t last_reason; /* CIEL_EXIT_* */
    uint8_t reserved[3];
    char name[32];
    char exec[80];
    char description[80];
} ciel_svc_resp_t;

#endif /* CIEL_UAPI_SERVICE_H */
