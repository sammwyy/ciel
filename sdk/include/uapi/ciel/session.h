#ifndef CIEL_SESSION_H
#define CIEL_SESSION_H

#define CIEL_FDS 32
#define CIEL_ENV_MAX 1024
#define CIEL_AGAIN (-2)
#define CIEL_STOPPED (-3)
#define CIEL_BROKEN_PIPE (-4)
#define CIEL_CHILD_CHANGED (-5)

/* HTTP reads return a byte count, zero at EOF or a negative error. */
enum {
    CIEL_NET_PING, CIEL_NET_DNS, CIEL_NET_HTTP, CIEL_NET_DHCP,
    CIEL_NET_GET, CIEL_NET_HEAD, CIEL_NET_READ, CIEL_NET_CLOSE,
    CIEL_NET_REQUEST, CIEL_NET_CONNECT, CIEL_NET_SEND
};
#define CIEL_TCP_CHUNK 256u
#define CIEL_TCP_CHANNELS 4u
#define CIEL_NET_CHANNEL_SHIFT 8u
#define CIEL_NET_BLOCK 2048u
#define CIEL_HTTP_AGENT_MAX 64u
typedef struct {
    const char *path, *agent;
    unsigned method; /* CIEL_NET_GET or CIEL_NET_HEAD */
} ciel_http_request_t;

#define CIEL_WAIT_MAX 32u
#define CIEL_WAIT_FOREVER (-1)
enum { CIEL_WAIT_FD = 1, CIEL_WAIT_PROCESS, CIEL_WAIT_WINDOW, CIEL_WAIT_TIMER, CIEL_WAIT_POLL, CIEL_WAIT_DISPLAY };
enum {
    CIEL_READABLE = 1, CIEL_WRITABLE = 2, CIEL_HANGUP = 4,
    CIEL_EXITED = 8, CIEL_EVENT = 16, CIEL_EXPIRED = 32,
    CIEL_INVALID_FD = 64, CIEL_POLL_ERROR = 128
};
typedef struct {
    unsigned kind;
    int handle; /* fd, child PID, window handle or relative milliseconds */
    unsigned events, ready;
} ciel_wait_item_t;

enum { CIEL_PAIR_PIPE, CIEL_PAIR_PTY, CIEL_PAIR_MESSAGES };
#define CIEL_MESSAGE_MAX 256u
#define CIEL_MESSAGE_DEPTH 24u
typedef struct {
    unsigned size;
    int descriptor; /* -1 for no attachment */
    unsigned sender_pid, sender_uid; /* filled by the kernel */
    unsigned char data[CIEL_MESSAGE_MAX];
} ciel_message_t;

#define CIEL_SHARED_MAX 262144u
enum { CIEL_MAP_READ = 1, CIEL_MAP_WRITE = 2 };

#define CIEL_CURRENT_USER (~0u)
#define CIEL_GROUP_ADMINS 100u
#define CIEL_GROUP_USERS 101u
#define CIEL_ACCOUNT_DISABLED 1u
#define CIEL_ACCOUNT_DEMO 2u /* runtime only, never accepted on a profile disk */
#define CIEL_LOGIN_TIP_MAX 48
#define CIEL_LOGIN_TIP_FILE "login.tip"
typedef struct {
    unsigned uid, gid;
    char username[32], display_name[48];
    unsigned flags;
} ciel_user_t;

/* Simultaneous source descriptors for child's 0/1/2. -1 closes a slot.
 * group -1 inherits; 0 creates a job; positive joins a held sibling job. */
typedef struct {
    int fd[3];
    int group;
} ciel_spawn_io_t;

enum {
    CIEL_JOB_FG, CIEL_JOB_BG, CIEL_JOB_STOP, CIEL_JOB_PROMPT,
    CIEL_JOB_KILL, CIEL_JOB_REAP, CIEL_JOB_SESSION
};
enum {
    CIEL_TTY_SIZE, CIEL_TTY_RESIZE, CIEL_TTY_RAW, CIEL_TTY_COOKED,
    CIEL_TTY_MASTER, CIEL_TTY_COLOR, CIEL_TTY_GET_MODE, CIEL_TTY_SET_MODE,
    CIEL_TTY_FLUSH_INPUT, CIEL_TTY_GET_ATTR, CIEL_TTY_SET_ATTR, CIEL_TTY_DRAIN,
    CIEL_TTY_FLUSH_OUTPUT, CIEL_TTY_FLUSH_BOTH
};
enum { CIEL_TTY_LINE = 1, CIEL_TTY_ECHO = 2, CIEL_TTY_SIGNALS = 4 };
enum { CIEL_TTY_WAIT_OUTPUT = 8, CIEL_TTY_DISCARD_INPUT = 16 };
#define CIEL_TTY_MIN_SHIFT 8u
#define CIEL_TTY_TIME_SHIFT 16u
#define CIEL_TTY_INPUT_SHIFT 24u
enum { CIEL_TTY_ICRNL = 1, CIEL_TTY_INLCR = 2, CIEL_TTY_IGNCR = 4, CIEL_TTY_ISTRIP = 8 };
#define CIEL_TTY_ECHONL (1u << 28)
#define CIEL_TTY_NOFLSH (1u << 29)
enum {
    CIEL_SYS_DESKTOP, CIEL_SYS_SHUTDOWN, CIEL_SYS_REBOOT, CIEL_SYS_BEEP,
    CIEL_SYS_DOREMI, CIEL_SYS_CRASH
};
enum {
    CIEL_FS_TOUCH, CIEL_FS_MKDIRS, CIEL_FS_REMOVE_TREE, CIEL_FS_UNMOUNT,
    CIEL_FS_MODIFIED, CIEL_FS_COPY, CIEL_FS_MOVE, CIEL_FS_GENERATION,
    CIEL_FS_SYMLINK, CIEL_FS_READLINK
};

enum {
    CIEL_EXIT_UNKNOWN = 0,
    CIEL_EXIT_NORMAL  = 1, /* voluntary exit / return from main */
    CIEL_EXIT_KILLED  = 2, /* manual kill / SIGTERM / SIGINT / SIGKILL */
    CIEL_EXIT_CRASH   = 3, /* CPU exception, page-in fault, or SIGABRT */
};

enum {
    CIEL_ACTION_REBOOT   = 1,
    CIEL_ACTION_SHUTDOWN = 2,
    CIEL_ACTION_LOGOUT   = 3,
};

#endif
