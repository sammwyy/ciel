#include "internal.h"
#include <ciel/net/net.h>
#include <uapi/ciel/settings.h>

uint32_t network_settings(unsigned request, uintptr_t arg)
{
    switch (request) {
    case CIEL_IOCTL_NET_GET: {
        const net_config_t *config = net_config();
        ciel_net_settings_t settings = {
            .address = config->address, .netmask = config->netmask,
            .gateway = config->gateway, .dns = config->dns,
            .configured = config->configured, .available = net_available(),
        };
        return copy_to_user(arg, &settings, sizeof(settings)) ? 0 : -1;
    }
    case CIEL_IOCTL_NET_MANUAL: {
        ciel_net_settings_t settings;
        if (!copy_from_user(&settings, arg, sizeof(settings)))
            return -1;
        uint32_t inverse = ~settings.netmask;
        return settings.address && settings.netmask && !(inverse & (inverse + 1)) &&
               net_configure_manual(settings.address, settings.netmask,
                                    settings.gateway, settings.dns) ? 0 : -1;
    }
    case CIEL_IOCTL_NET_DHCP:
        return net_request_dhcp() ? 0 : -1;
    case CIEL_IOCTL_NET_PING: {
        uint32_t elapsed = 0;
        return arg && net_ping(arg, 250, &elapsed) ? elapsed : (uint32_t)-1;
    }
    case CIEL_IOCTL_NET_DNS: {
        ciel_dns_probe_t probe;
        if (!process_user_buffer(arg, sizeof(probe), true) ||
            !copy_from_user(&probe, arg, sizeof(probe)))
            return -1;
        bool valid = false;
        for (unsigned i = 1; i < sizeof(probe.host); i++)
            if (!probe.host[i]) {
                valid = true;
                break;
            }
        probe.address = 0;
        bool ok = valid && net_dns_lookup(probe.host, &probe.address, 500);
        return copy_to_user(arg, &probe, sizeof(probe)) && ok ? 0 : -1;
    }
    default:
        return -1;
    }
}

void sys_network(regs_t *frame)
{
    char host[128], path[256];
    frame->eax = frame->ebx <= NET_JOB_HTTP &&
                 copy_string(frame->ecx, host, sizeof(host)) &&
                 copy_string(frame->edx, path, sizeof(path)) &&
                 process_user_buffer(frame->esi, 2048, true) ?
                 process_network(frame, host, path) : -1;
}
