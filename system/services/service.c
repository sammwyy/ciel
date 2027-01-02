#include <ciel/api.h>
#include <ciel/service.h>
#include <stdio.h>
#include <string.h>

static const char *state_str(uint8_t s)
{
    switch (s) {
    case CIEL_SVC_RUNNING:  return "running";
    case CIEL_SVC_STOPPING: return "stopping";
    case CIEL_SVC_FAILED:   return "failed";
    case CIEL_SVC_MISSING:  return "missing";
    default:                return "stopped";
    }
}

static const char *policy_str(uint8_t r)
{
    switch (r) {
    case CIEL_SVC_RESTART_ALWAYS:   return "always";
    case CIEL_SVC_RESTART_ON_CRASH: return "on-crash";
    default:                        return "never";
    }
}

static const char *reason_str(uint8_t r)
{
    switch (r) {
    case CIEL_EXIT_NORMAL: return "normal";
    case CIEL_EXIT_KILLED: return "killed";
    case CIEL_EXIT_CRASH:  return "crash";
    default:               return "-";
    }
}

static int rpc(int fd, const ciel_svc_req_t *req, ciel_svc_resp_t *resp)
{
    ciel_message_t msg;
    memset(&msg, 0, sizeof(msg));
    msg.descriptor = -1;
    msg.size = sizeof(*req);
    memcpy(msg.data, req, sizeof(*req));
    int rc = ciel_message_send(fd, &msg);
    if (rc < 0)
        return rc;
    ciel_wait_item_t item = {
        .kind = CIEL_WAIT_FD, .handle = fd, .events = CIEL_READABLE
    };
    if (ciel_wait_many(&item, 1, 3000) <= 0)
        return CIEL_ERR_TIMEOUT;
    int n = ciel_message_receive(fd, &msg);
    if (n <= 0 || msg.size < sizeof(*resp))
        return -1;
    memcpy(resp, msg.data, sizeof(*resp));
    return 0;
}

static void print_row(const ciel_svc_resp_t *r)
{
    printf("%-12s %-9s %-5u %-4u %-9s %-4s %s\n",
           r->name, state_str(r->state), r->pid, r->restarts,
           policy_str(r->restart), r->enabled ? "yes" : "no", r->exec);
}

static void usage(void)
{
    printf("Usage: service <list|status|start|stop|restart|enable|disable|reload> [name]\n");
}

int main(int argc, char **argv)
{
    const char *cmd = argc > 1 ? argv[1] : "list";
    if (!strcmp(cmd, "-h") || !strcmp(cmd, "--help")) {
        usage();
        return 0;
    }

    int fd = ciel_ipc_connect(CIEL_SVC_IPC_NAME);
    if (fd < 0) {
        printf("service: supervisor (%s) is not running\n", CIEL_SVC_IPC_NAME);
        return 1;
    }

    ciel_svc_req_t req;
    ciel_svc_resp_t resp;
    memset(&req, 0, sizeof(req));

    if (!strcmp(cmd, "list") || (!strcmp(cmd, "status") && argc < 3)) {
        printf("%-12s %-9s %-5s %-4s %-9s %-4s %s\n",
               "SERVICE", "STATE", "PID", "RST", "RESTART", "BOOT", "EXECUTABLE");
        req.op = CIEL_SVC_OP_LIST;
        for (uint32_t i = 0; i < CIEL_SVC_MAX; i++) {
            req.index = i;
            if (rpc(fd, &req, &resp) < 0 || resp.status <= 0)
                break;
            print_row(&resp);
        }
        ciel_close(fd);
        return 0;
    }

    if (!strcmp(cmd, "reload")) {
        req.op = CIEL_SVC_OP_RELOAD;
        if (rpc(fd, &req, &resp) < 0 || resp.status < 0) {
            printf("service: reload failed\n");
            ciel_close(fd);
            return 1;
        }
        printf("Reloaded %u service(s).\n", resp.total);
        ciel_close(fd);
        return 0;
    }

    if (argc < 3) {
        usage();
        ciel_close(fd);
        return 1;
    }

    strncpy(req.name, argv[2], sizeof(req.name) - 1);
    if (!strcmp(cmd, "status"))
        req.op = CIEL_SVC_OP_STATUS;
    else if (!strcmp(cmd, "start"))
        req.op = CIEL_SVC_OP_START;
    else if (!strcmp(cmd, "stop"))
        req.op = CIEL_SVC_OP_STOP;
    else if (!strcmp(cmd, "restart"))
        req.op = CIEL_SVC_OP_RESTART;
    else if (!strcmp(cmd, "enable"))
        req.op = CIEL_SVC_OP_ENABLE;
    else if (!strcmp(cmd, "disable"))
        req.op = CIEL_SVC_OP_DISABLE;
    else {
        usage();
        ciel_close(fd);
        return 1;
    }

    if (rpc(fd, &req, &resp) < 0) {
        printf("service: communication error\n");
        ciel_close(fd);
        return 1;
    }
    if (resp.status < 0) {
        printf("service: %s %s failed (%s)\n", cmd, req.name, ciel_strerror(resp.status));
        ciel_close(fd);
        return 1;
    }

    if (req.op == CIEL_SVC_OP_STATUS) {
        printf("Name:        %s\n", resp.name);
        if (resp.description[0])
            printf("Description: %s\n", resp.description);
        printf("State:       %s (pid %u)\n", state_str(resp.state), resp.pid);
        printf("Type:        %s\n", resp.type == CIEL_SVC_TYPE_GRAPHICAL ? "graphical" : "daemon");
        printf("Boot:        %s\n", resp.enabled ? "enabled" : "disabled");
        printf("Restart:     %s (count: %u)\n", policy_str(resp.restart), resp.restarts);
        printf("Last exit:   %d (%s)\n", resp.last_exit, reason_str(resp.last_reason));
        printf("Executable:  %s\n", resp.exec);
    } else {
        printf("%s: %s (pid %u, boot=%s)\n",
               resp.name, state_str(resp.state), resp.pid,
               resp.enabled ? "enabled" : "disabled");
    }

    ciel_close(fd);
    return 0;
}
