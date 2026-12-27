#include "internal.h"
#include <ciel/net/net.h>
#include <uapi/ciel/settings.h>

uint32_t network_settings(regs_t *frame)
{
    uintptr_t arg = frame->edx;
    switch (frame->ecx) {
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
        return process_network(frame, NET_JOB_DHCP, "eth0", NULL);
    case CIEL_IOCTL_NET_START:
        if (arg != CIEL_IOCTL_NET_DHCP && arg != CIEL_IOCTL_NET_DNS)
            return -1;
        return process_network(NULL, arg == CIEL_IOCTL_NET_DHCP ? NET_JOB_DHCP : NET_JOB_CHECK,
                               "eth0", NULL);
    case CIEL_IOCTL_NET_POLL:
        return process_network_poll();
    case CIEL_IOCTL_NET_PING: {
        char host[16];
        net_format_address(arg, host, sizeof(host));
        return arg ? process_network(frame, NET_JOB_PING, host, NULL) : -1;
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
        return valid ? process_network(frame, NET_JOB_DNS, probe.host, NULL) : -1;
    }
    default:
        return -1;
    }
}

void sys_network(regs_t *frame)
{
    char host[128], path[256];
    frame->eax = frame->ebx <= CIEL_NET_CLOSE &&
                 copy_string(frame->ecx, host, sizeof(host)) &&
                 copy_string(frame->edx, path, sizeof(path)) &&
                 process_user_buffer(frame->esi, CIEL_NET_BLOCK, true) ?
                 process_network(frame, frame->ebx, host, path) : -1;
}
