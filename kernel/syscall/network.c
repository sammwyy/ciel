#include "internal.h"
#include <ciel/core/digest.h>
#include <ciel/net/net.h>
#include <ciel/net/wifi.h>
#include <uapi/ciel/settings.h>

void sys_socket(regs_t *frame)
{
    frame->eax = process_socket(frame);
}

uint32_t network_settings(regs_t *frame)
{
    uintptr_t arg = frame->edx;
    switch (frame->ecx) {
    case CIEL_IOCTL_WIFI_STATUS: {
        ciel_wifi_status_t status;
        return wifi_status(&status) && copy_to_user(arg, &status, sizeof(status)) ? 0 : -1;
    }
    case CIEL_IOCTL_WIFI_JOIN: {
        ciel_wifi_join_t join;
        bool ok = copy_from_user(&join, arg, sizeof(join)) && wifi_request(&join);
        secret_clear(&join, sizeof(join));
        return ok ? 0 : -1;
    }
    case CIEL_IOCTL_WIFI_LEAVE:
        return wifi_request(NULL) ? 0 : -1;
    case CIEL_IOCTL_NET_GET: {
        const net_config_t *config = net_config();
        ciel_net_settings_t settings = {
            .address = config->address, .netmask = config->netmask,
            .gateway = config->gateway, .dns = config->dns, .dns2 = config->dns2,
            .configured = config->configured, .available = net_available(),
        };
        return copy_to_user(arg, &settings, sizeof(settings)) ? 0 : -1;
    }
    case CIEL_IOCTL_NET_MANUAL: {
        ciel_net_settings_t settings;
        if (!copy_from_user(&settings, arg, sizeof(settings)))
            return -1;
        uint32_t inverse = ~settings.netmask;
        if (!(settings.address && settings.netmask && !(inverse & (inverse + 1)) &&
              net_configure_manual(settings.address, settings.netmask,
                                   settings.gateway, settings.dns)))
            return -1;
        net_set_dns(settings.dns, settings.dns2);
        return 0;
    }
    case CIEL_IOCTL_NET_DNS_CACHE: {
        ciel_dns_cache_t snapshot;
        net_dns_cache_get(&snapshot);
        return copy_to_user(arg, &snapshot, sizeof(snapshot)) ? 0 : -1;
    }
    case CIEL_IOCTL_NET_DNS_FLUSH:
        return net_dns_cache_flush();
    case CIEL_IOCTL_NET_DNS_SET: {
        ciel_dns_servers_t servers;
        if (!copy_from_user(&servers, arg, sizeof(servers)))
            return -1;
        return net_set_dns(servers.dns1, servers.dns2) ? 0 : -1;
    }
    case CIEL_IOCTL_NET_DHCP:
        return process_network(frame, NET_JOB_DHCP, "eth0", NULL, NULL);
    case CIEL_IOCTL_NET_START:
        if (arg != CIEL_IOCTL_NET_DHCP && arg != CIEL_IOCTL_NET_DNS)
            return -1;
        return process_network(NULL, arg == CIEL_IOCTL_NET_DHCP ? NET_JOB_DHCP : NET_JOB_CHECK,
                               "eth0", NULL, NULL);
    case CIEL_IOCTL_NET_POLL:
        return process_network_poll();
    case CIEL_IOCTL_NET_PING: {
        char host[16];
        net_format_address(arg, host, sizeof(host));
        return arg ? process_network(frame, NET_JOB_PING, host, NULL, NULL) : -1;
    }
    case CIEL_IOCTL_NET_DNS6:
    case CIEL_IOCTL_NET_DNS: {
        bool v6 = frame->ecx == CIEL_IOCTL_NET_DNS6;
        char host[sizeof(((ciel_dns_probe_t *)0)->host)];
        if (!process_user_buffer(arg, v6 ? sizeof(ciel_dns6_probe_t) : sizeof(ciel_dns_probe_t), true) ||
            !copy_string(arg, host, sizeof(host)) || !host[0])
            return -1;
        return process_network(frame, v6 ? NET_JOB_DNS6 : NET_JOB_DNS, host, NULL, NULL);
    }
    default:
        return -1;
    }
}

void sys_network(regs_t *frame)
{
    char host[128], path[256], agent[CIEL_HTTP_AGENT_MAX] = "";
    unsigned kind = frame->ebx & 255, channel = frame->ebx >> CIEL_NET_CHANNEL_SHIFT;
    if (channel >= CIEL_TCP_CHANNELS || (channel && kind != CIEL_NET_SEND &&
        kind != CIEL_NET_READ && kind != CIEL_NET_CONNECT && kind != CIEL_NET_CLOSE)) {
        frame->eax = CIEL_ERR_INVALID;
        return;
    }
    if (kind == CIEL_NET_CLOSE) {
        frame->eax = process_network(frame, NET_JOB_CLOSE, "tcp", NULL, NULL);
        return;
    }
    uintptr_t target = frame->edx;
    if (kind == CIEL_NET_SEND) {
        frame->eax = frame->edx && frame->edx <= CIEL_TCP_CHUNK &&
                     copy_from_user(path, frame->ecx, frame->edx) ?
                     process_network(frame, NET_JOB_SEND, "tcp", path, NULL) : CIEL_ERR_INVALID;
        return;
    }
    if (kind == CIEL_NET_CONNECT) {
        frame->eax = copy_string(frame->ecx, host, sizeof(host)) ?
                     process_network(frame, NET_JOB_CONNECT, host, NULL, NULL) : CIEL_ERR_INVALID;
        return;
    }
    if (kind == CIEL_NET_REQUEST) {
        ciel_http_request_t request;
        if (!copy_from_user(&request, target, sizeof(request)) ||
            (request.method != CIEL_NET_GET && request.method != CIEL_NET_HEAD) ||
            !copy_string((uintptr_t)request.agent, agent, sizeof(agent)) || !agent[0]) {
            frame->eax = CIEL_ERR_INVALID;
            return;
        }
        for (const char *p = agent; *p; p++)
            if (*p < ' ' || *p > '~') {
                frame->eax = CIEL_ERR_INVALID;
                return;
            }
        kind = request.method;
        target = (uintptr_t)request.path;
    }
    if (kind > CIEL_NET_CLOSE || !copy_string(frame->ecx, host, sizeof(host)) ||
        !copy_string(target, path, sizeof(path)) || !process_user_buffer(frame->esi, CIEL_NET_BLOCK, true)) {
        frame->eax = CIEL_ERR_INVALID;
        return;
    }
    if (kind == CIEL_NET_READ) {
        unsigned n = net_stream_buffered(process_current_pid(), channel, (void *)frame->esi);
        if (n) {
            frame->eax = n;
            return;
        }
    }
    frame->eax = process_network(frame, kind, host, path, agent);
}
