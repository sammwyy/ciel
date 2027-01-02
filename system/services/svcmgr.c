#include <ciel/api.h>
#include <ciel/service.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint32_t now_ms(void)
{
    ciel_system_info_t info;
    return ciel_sysinfo(&info) == 0 ? info.uptime_ms : 0;
}

#define MAX_CLIENTS 4
#define MAX_ARGS 8
#define CRASH_WINDOW_MS 15000u
#define CRASH_LIMIT 5u
#define RESTART_DELAY_MS 150u

typedef struct {
    char name[32];
    char description[80];
    char exec[80];
    char args[96];
    uint8_t type;
    uint8_t restart;
    uint8_t enabled;
    uint8_t state;
    uint8_t last_reason;
    uint32_t stop_timeout_ms;
    uint32_t pid;
    uint32_t restarts;
    int32_t last_exit;
    int manual_stop;
    int restart_pending;
    uint32_t stop_deadline_ms;
    uint32_t restart_at_ms;
    uint32_t crash_times[CRASH_LIMIT];
    uint32_t crash_count;
} service_t;

static service_t services[CIEL_SVC_MAX];
static unsigned service_count;
static int listen_fd = -1;
static int clients[MAX_CLIENTS];
static volatile int shutting_down;
static int text_mode;
static int console_handed_off;

static void svc_log(const char *msg)
{
    ciel_klog(msg);
}

static void svc_logf(const char *fmt, const char *a, unsigned b, int c)
{
    char buf[156];
    snprintf(buf, sizeof(buf), fmt, a, b, c);
    ciel_klog(buf);
}

static char *trim(char *s)
{
    while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n')
        s++;
    size_t len = strlen(s);
    while (len && (s[len - 1] == ' ' || s[len - 1] == '\t' ||
                   s[len - 1] == '\r' || s[len - 1] == '\n'))
        s[--len] = '\0';
    return s;
}

static service_t *find_service(const char *name)
{
    for (unsigned i = 0; i < service_count; i++)
        if (!strcmp(services[i].name, name))
            return &services[i];
    return NULL;
}

static service_t *find_or_create_service(const char *name)
{
    service_t *s = find_service(name);
    if (s)
        return s;
    if (service_count >= CIEL_SVC_MAX)
        return NULL;
    s = &services[service_count++];
    memset(s, 0, sizeof(*s));
    strncpy(s->name, name, sizeof(s->name) - 1);
    s->type = CIEL_SVC_TYPE_DAEMON;
    s->restart = CIEL_SVC_RESTART_ON_CRASH;
    s->enabled = 1;
    s->stop_timeout_ms = 2000;
    s->state = CIEL_SVC_STOPPED;
    return s;
}

static int parse_bool(const char *v)
{
    return !strcmp(v, "1") || !strcmp(v, "yes") || !strcmp(v, "true") || !strcmp(v, "on");
}

static void load_config_file(const char *path)
{
    int fd = ciel_open(path);
    if (fd < 0)
        return;
    char buf[4096];
    int n = ciel_read(fd, buf, sizeof(buf) - 1);
    ciel_close(fd);
    if (n <= 0)
        return;
    buf[n] = '\0';

    service_t *cur = NULL;
    char *p = buf;
    while (*p) {
        char *line = p;
        char *nl = strchr(p, '\n');
        if (nl) {
            *nl = '\0';
            p = nl + 1;
        } else {
            p += strlen(p);
        }
        line = trim(line);
        if (!*line || *line == '#' || *line == ';')
            continue;
        if (*line == '[') {
            char *end = strchr(line + 1, ']');
            if (!end)
                continue;
            *end = '\0';
            char *sec = trim(line + 1);
            if (*sec)
                cur = find_or_create_service(sec);
            continue;
        }
        if (!cur)
            continue;
        char *eq = strchr(line, '=');
        if (!eq)
            continue;
        *eq = '\0';
        char *key = trim(line);
        char *val = trim(eq + 1);
        if (!strcmp(key, "exec")) {
            strncpy(cur->exec, val, sizeof(cur->exec) - 1);
            cur->exec[sizeof(cur->exec) - 1] = '\0';
        } else if (!strcmp(key, "args")) {
            strncpy(cur->args, val, sizeof(cur->args) - 1);
            cur->args[sizeof(cur->args) - 1] = '\0';
        } else if (!strcmp(key, "description")) {
            strncpy(cur->description, val, sizeof(cur->description) - 1);
            cur->description[sizeof(cur->description) - 1] = '\0';
        } else if (!strcmp(key, "enabled")) {
            cur->enabled = (uint8_t)parse_bool(val);
        } else if (!strcmp(key, "type")) {
            if (!strcmp(val, "graphical"))
                cur->type = CIEL_SVC_TYPE_GRAPHICAL;
            else
                cur->type = CIEL_SVC_TYPE_DAEMON;
        } else if (!strcmp(key, "restart")) {
            if (!strcmp(val, "always"))
                cur->restart = CIEL_SVC_RESTART_ALWAYS;
            else if (!strcmp(val, "never"))
                cur->restart = CIEL_SVC_RESTART_NEVER;
            else
                cur->restart = CIEL_SVC_RESTART_ON_CRASH;
        } else if (!strcmp(key, "stop_timeout_ms")) {
            int ms = atoi(val);
            if (ms >= 100 && ms <= 30000)
                cur->stop_timeout_ms = (uint32_t)ms;
        }
    }
}

static void override_path(char out[128])
{
    if (ciel_path(CIEL_PATH_CONFIG, "services.conf", out, 128) < 0)
        strcpy(out, "/system/registry/services.local");
}

static void save_overrides(void)
{
    char path[128];
    override_path(path);
    char buf[2048];
    size_t pos = 0;
    pos += (size_t)snprintf(buf + pos, sizeof(buf) - pos,
                            "# Local service overrides\n");
    for (unsigned i = 0; i < service_count && pos + 80 < sizeof(buf); i++) {
        pos += (size_t)snprintf(buf + pos, sizeof(buf) - pos,
                                "[%s]\nenabled=%s\n",
                                services[i].name,
                                services[i].enabled ? "yes" : "no");
    }
    ciel_replace_file(path, -1, buf, (unsigned)pos);
}

static void load_all_configs(void)
{
    load_config_file("/system/registry/services.conf");
    char path[128];
    override_path(path);
    load_config_file(path);
}

static void ensure_console_handoff(int enable)
{
    if (console_handed_off == enable)
        return;
    console_handed_off = enable;
    ciel_ioctl(0, CIEL_IOCTL_CONSOLE_HANDOFF, enable ? 1u : 0u);
}

static int any_graphical_active(void)
{
    for (unsigned i = 0; i < service_count; i++) {
        if (services[i].type == CIEL_SVC_TYPE_GRAPHICAL &&
            (services[i].state == CIEL_SVC_RUNNING ||
             services[i].state == CIEL_SVC_STOPPING ||
             services[i].restart_pending))
            return 1;
    }
    return 0;
}

static int start_service(service_t *s)
{
    if (!s || !s->exec[0])
        return CIEL_ERR_INVALID;
    if (s->state == CIEL_SVC_RUNNING && s->pid)
        return 0;

    ciel_dirent_t st;
    if (ciel_stat(s->exec, &st) < 0 || st.type != CIEL_DIRENT_FILE) {
        s->state = CIEL_SVC_MISSING;
        svc_logf("[svc ] %s missing executable (state=%u, rc=%d)", s->name, s->state, -1);
        return CIEL_ERR_NOT_FOUND;
    }

    if (s->type == CIEL_SVC_TYPE_GRAPHICAL)
        ensure_console_handoff(0);

    char argbuf[96];
    strncpy(argbuf, s->args, sizeof(argbuf) - 1);
    argbuf[sizeof(argbuf) - 1] = '\0';

    const char *argv[MAX_ARGS + 2];
    int argc = 0;
    argv[argc++] = s->exec;
    char *p = argbuf;
    while (*p && argc <= MAX_ARGS) {
        while (*p == ' ' || *p == '\t')
            p++;
        if (!*p)
            break;
        argv[argc++] = p;
        while (*p && *p != ' ' && *p != '\t')
            p++;
        if (*p)
            *p++ = '\0';
    }
    argv[argc] = NULL;

    int pid = ciel_spawn(s->exec, argc, argv);
    if (pid <= 0) {
        s->state = CIEL_SVC_FAILED;
        svc_logf("[svc ] failed to spawn %s (pid=%u, rc=%d)", s->name, 0, pid);
        if (s->type == CIEL_SVC_TYPE_GRAPHICAL && !any_graphical_active())
            ensure_console_handoff(1);
        return pid < 0 ? pid : CIEL_ERR_NO_MEMORY;
    }

    s->pid = (uint32_t)pid;
    s->state = CIEL_SVC_RUNNING;
    s->manual_stop = 0;
    s->restart_pending = 0;
    svc_logf("[svc ] started %s (pid=%u, restarts=%d)", s->name, s->pid, (int)s->restarts);
    return 0;
}

static int stop_service(service_t *s, int will_restart)
{
    if (!s)
        return CIEL_ERR_NOT_FOUND;
    s->restart_pending = will_restart ? 1 : 0;
    s->manual_stop = will_restart ? 0 : 1;
    if (!s->pid || (s->state != CIEL_SVC_RUNNING && s->state != CIEL_SVC_STOPPING)) {
        s->state = CIEL_SVC_STOPPED;
        return 0;
    }
    s->state = CIEL_SVC_STOPPING;
    s->stop_deadline_ms = now_ms() + s->stop_timeout_ms;
    /* Ask the service to exit safely via SIGTERM first. */
    if (kill((pid_t)s->pid, SIGTERM) < 0)
        ciel_terminate((int)s->pid);
    svc_logf("[svc ] stopping %s safely (pid=%u, timeout=%d)",
             s->name, s->pid, (int)s->stop_timeout_ms);
    return 0;
}

static int record_crash_allowed(service_t *s, uint32_t now)
{
    uint32_t kept = 0;
    for (uint32_t i = 0; i < s->crash_count && i < CRASH_LIMIT; i++) {
        if (now - s->crash_times[i] < CRASH_WINDOW_MS)
            s->crash_times[kept++] = s->crash_times[i];
    }
    s->crash_count = kept;
    if (s->crash_count >= CRASH_LIMIT)
        return 0;
    s->crash_times[s->crash_count++] = now;
    return 1;
}

static void handle_service_exit(service_t *s)
{
    uint32_t pid = s->pid;
    int status = 0;
    if (ciel_wait((int)pid, &status) < 0)
        return;
    unsigned reason = ciel_exit_reason(pid);
    s->pid = 0;
    s->last_exit = status;
    s->last_reason = (uint8_t)reason;

    if (s->restart_pending) {
        s->state = CIEL_SVC_STOPPED;
        s->restart_at_ms = now_ms() + 50;
        return;
    }

    if (s->manual_stop) {
        s->manual_stop = 0;
        s->state = CIEL_SVC_STOPPED;
        svc_logf("[svc ] %s stopped cleanly (pid=%u, status=%d)", s->name, pid, status);
        if (s->type == CIEL_SVC_TYPE_GRAPHICAL && !any_graphical_active())
            ensure_console_handoff(1);
        return;
    }

    if (reason == CIEL_EXIT_KILLED) {
        /* Explicit manual kill (kill <pid>, Task Manager, SIGTERM/SIGKILL):
         * NEVER auto-restart; fall back cleanly to the text console if graphical. */
        s->state = CIEL_SVC_STOPPED;
        svc_logf("[svc ] %s killed manually (pid=%u, status=%d) — not restarting",
                 s->name, pid, status);
        if (s->type == CIEL_SVC_TYPE_GRAPHICAL && !any_graphical_active())
            ensure_console_handoff(1);
        return;
    }

    int crashed = (reason == CIEL_EXIT_CRASH) ||
                  (reason == CIEL_EXIT_NORMAL && status != 0) ||
                  (reason == CIEL_EXIT_UNKNOWN && status != 0);
    int should_restart = 0;
    if (!shutting_down) {
        if (s->restart == CIEL_SVC_RESTART_ALWAYS)
            should_restart = 1;
        else if (s->restart == CIEL_SVC_RESTART_ON_CRASH && crashed)
            should_restart = 1;
    }

    if (should_restart) {
        uint32_t now = now_ms();
        if (record_crash_allowed(s, now)) {
            s->restarts++;
            s->state = CIEL_SVC_STOPPED;
            s->restart_pending = 1;
            s->restart_at_ms = now + RESTART_DELAY_MS;
            svc_logf("[svc ] %s crashed (pid=%u, status=%d) — scheduling restart",
                     s->name, pid, status);
            return;
        }
        s->state = CIEL_SVC_FAILED;
        svc_logf("[svc ] %s crash-loop limit reached (pid=%u, status=%d)",
                 s->name, pid, status);
    } else {
        s->state = CIEL_SVC_STOPPED;
        svc_logf("[svc ] %s exited cleanly (pid=%u, status=%d)", s->name, pid, status);
    }

    if (s->type == CIEL_SVC_TYPE_GRAPHICAL && !any_graphical_active())
        ensure_console_handoff(1);
}

static void fill_resp(ciel_svc_resp_t *r, const service_t *s, int status)
{
    memset(r, 0, sizeof(*r));
    r->status = status;
    r->total = service_count;
    if (!s)
        return;
    r->pid = s->pid;
    r->restarts = s->restarts;
    r->last_exit = s->last_exit;
    r->state = s->state;
    r->type = s->type;
    r->restart = s->restart;
    r->enabled = s->enabled;
    r->last_reason = s->last_reason;
    strncpy(r->name, s->name, sizeof(r->name) - 1);
    strncpy(r->exec, s->exec, sizeof(r->exec) - 1);
    strncpy(r->description, s->description, sizeof(r->description) - 1);
}

static void handle_client_msg(int fd)
{
    ciel_message_t msg;
    int n = ciel_message_receive(fd, &msg);
    if (n <= 0) {
        if (n == 0 || n != CIEL_AGAIN) {
            for (int i = 0; i < MAX_CLIENTS; i++)
                if (clients[i] == fd) {
                    ciel_close(fd);
                    clients[i] = -1;
                }
        }
        return;
    }
    if (msg.size < sizeof(ciel_svc_req_t))
        return;
    ciel_svc_req_t req;
    memcpy(&req, msg.data, sizeof(req));
    req.name[sizeof(req.name) - 1] = '\0';

    ciel_svc_resp_t resp;
    memset(&resp, 0, sizeof(resp));
    resp.total = service_count;

    switch (req.op) {
    case CIEL_SVC_OP_LIST:
        if (req.index < service_count)
            fill_resp(&resp, &services[req.index], 1);
        else
            resp.status = 0;
        break;
    case CIEL_SVC_OP_STATUS: {
        service_t *s = find_service(req.name);
        if (!s)
            resp.status = CIEL_ERR_NOT_FOUND;
        else
            fill_resp(&resp, s, 0);
        break;
    }
    case CIEL_SVC_OP_START: {
        service_t *s = find_service(req.name);
        if (!s)
            resp.status = CIEL_ERR_NOT_FOUND;
        else {
            s->crash_count = 0;
            int rc = start_service(s);
            fill_resp(&resp, s, rc);
        }
        break;
    }
    case CIEL_SVC_OP_STOP: {
        service_t *s = find_service(req.name);
        if (!s)
            resp.status = CIEL_ERR_NOT_FOUND;
        else {
            int rc = stop_service(s, 0);
            fill_resp(&resp, s, rc);
        }
        break;
    }
    case CIEL_SVC_OP_RESTART: {
        service_t *s = find_service(req.name);
        if (!s)
            resp.status = CIEL_ERR_NOT_FOUND;
        else {
            s->crash_count = 0;
            if (s->pid && s->state == CIEL_SVC_RUNNING) {
                int rc = stop_service(s, 1);
                fill_resp(&resp, s, rc);
            } else {
                int rc = start_service(s);
                fill_resp(&resp, s, rc);
            }
        }
        break;
    }
    case CIEL_SVC_OP_ENABLE:
    case CIEL_SVC_OP_DISABLE: {
        service_t *s = find_service(req.name);
        if (!s)
            resp.status = CIEL_ERR_NOT_FOUND;
        else {
            s->enabled = (req.op == CIEL_SVC_OP_ENABLE) ? 1 : 0;
            save_overrides();
            fill_resp(&resp, s, 0);
        }
        break;
    }
    case CIEL_SVC_OP_RELOAD:
        load_all_configs();
        resp.total = service_count;
        resp.status = 0;
        break;
    default:
        resp.status = CIEL_ERR_INVALID;
        break;
    }

    ciel_message_t reply;
    memset(&reply, 0, sizeof(reply));
    reply.descriptor = -1;
    reply.size = sizeof(resp);
    memcpy(reply.data, &resp, sizeof(resp));
    ciel_message_send(fd, &reply);
}

static void on_sigterm(int sig)
{
    (void)sig;
    shutting_down = 1;
}

int main(int argc, char **argv)
{
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--text"))
            text_mode = 1;
    }
    for (int i = 0; i < MAX_CLIENTS; i++)
        clients[i] = -1;

    signal(SIGTERM, on_sigterm);
    signal(SIGINT, on_sigterm);

    listen_fd = ciel_ipc_bind(CIEL_SVC_IPC_NAME);
    if (listen_fd < 0)
        svc_log("[svc ] warning: could not bind " CIEL_SVC_IPC_NAME);

    load_all_configs();
    svc_log("[svc ] service supervisor ready");

    int started_graphical = 0;
    for (unsigned i = 0; i < service_count; i++) {
        service_t *s = &services[i];
        if (!s->enabled)
            continue;
        if (s->type == CIEL_SVC_TYPE_GRAPHICAL && text_mode)
            continue;
        if (start_service(s) == 0 && s->type == CIEL_SVC_TYPE_GRAPHICAL)
            started_graphical = 1;
    }
    if (!started_graphical)
        ensure_console_handoff(1);

    for (;;) {
        if (shutting_down) {
            int alive = 0;
            for (unsigned i = 0; i < service_count; i++) {
                if (services[i].pid) {
                    if (services[i].state == CIEL_SVC_RUNNING)
                        stop_service(&services[i], 0);
                    alive = 1;
                }
            }
            if (!alive)
                break;
        }

        uint32_t now = now_ms();
        int has_timer = 0;
        for (unsigned i = 0; i < service_count; i++) {
            service_t *s = &services[i];
            if (s->state == CIEL_SVC_STOPPING && s->pid) {
                if ((int32_t)(now - s->stop_deadline_ms) >= 0) {
                    svc_logf("[svc ] %s stop timeout — terminating (pid=%u, rc=%d)",
                             s->name, s->pid, 0);
                    ciel_terminate((int)s->pid);
                } else {
                    has_timer = 1;
                }
            }
            if (s->restart_pending && !s->pid && !shutting_down) {
                if ((int32_t)(now - s->restart_at_ms) >= 0) {
                    s->restart_pending = 0;
                    start_service(s);
                } else {
                    has_timer = 1;
                }
            }
        }

        ciel_wait_item_t items[CIEL_WAIT_MAX];
        unsigned count = 0;
        if (listen_fd >= 0 && count < CIEL_WAIT_MAX) {
            items[count++] = (ciel_wait_item_t){
                .kind = CIEL_WAIT_FD, .handle = listen_fd, .events = CIEL_READABLE
            };
        }
        for (int i = 0; i < MAX_CLIENTS && count < CIEL_WAIT_MAX; i++) {
            if (clients[i] >= 0) {
                items[count++] = (ciel_wait_item_t){
                    .kind = CIEL_WAIT_FD, .handle = clients[i], .events = CIEL_READABLE
                };
            }
        }
        for (unsigned i = 0; i < service_count && count < CIEL_WAIT_MAX; i++) {
            if (services[i].pid) {
                items[count++] = (ciel_wait_item_t){
                    .kind = CIEL_WAIT_PROCESS, .handle = (int)services[i].pid,
                    .events = CIEL_EXITED
                };
            }
        }

        int n = ciel_wait_many(items, count, has_timer ? 100 : -1);
        if (n <= 0)
            continue;

        for (unsigned i = 0; i < count; i++) {
            if (!items[i].ready)
                continue;
            if (items[i].kind == CIEL_WAIT_FD && items[i].handle == listen_fd) {
                int cfd = ciel_ipc_accept(listen_fd);
                if (cfd >= 0) {
                    int placed = 0;
                    for (int c = 0; c < MAX_CLIENTS; c++) {
                        if (clients[c] < 0) {
                            clients[c] = cfd;
                            placed = 1;
                            break;
                        }
                    }
                    if (!placed)
                        ciel_close(cfd);
                }
            } else if (items[i].kind == CIEL_WAIT_FD) {
                handle_client_msg(items[i].handle);
            } else if (items[i].kind == CIEL_WAIT_PROCESS) {
                for (unsigned s = 0; s < service_count; s++) {
                    if (services[s].pid == (uint32_t)items[i].handle) {
                        handle_service_exit(&services[s]);
                        break;
                    }
                }
            }
        }
    }

    if (listen_fd >= 0)
        ciel_close(listen_fd);
    for (int i = 0; i < MAX_CLIENTS; i++)
        if (clients[i] >= 0)
            ciel_close(clients[i]);
    return 0;
}
