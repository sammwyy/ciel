/* Networking core: device state, frame dispatch and public utilities. */

#include <ciel/net/ethernet.h>
#include <ciel/net/wifi.h>
#include <ciel/core/bus.h>
#include <ciel/kernel.h>
#include <ciel/net/net.h>
#include <ciel/lib/printf.h>
#include <ciel/lib/string.h>

#include "net_internal.h"

net_state_t net;

uint16_t net_be16(uint16_t value)
{
    return (uint16_t)((value >> 8) | (value << 8));
}

uint32_t net_be32(uint32_t value)
{
    return ((value & 0x000000FFu) << 24) |
           ((value & 0x0000FF00u) << 8) |
           ((value & 0x00FF0000u) >> 8) |
           ((value & 0xFF000000u) >> 24);
}

uint16_t net_checksum(const void *data, size_t length)
{
    const uint8_t *bytes = data;
    uint32_t sum = 0;
    while (length >= 2) {
        sum += ((uint16_t)bytes[0] << 8) | bytes[1];
        bytes += 2;
        length -= 2;
    }
    if (length)
        sum += (uint16_t)bytes[0] << 8;
    while (sum >> 16)
        sum = (sum & 0xFFFFu) + (sum >> 16);
    return (uint16_t)~sum;
}

void net_poll(void)
{
    uint8_t frame[NET_MTU + 64];
    size_t length;
    for (unsigned budget = 16; budget && (length = ethernet_receive(frame, sizeof(frame))); budget--) {
        if (length < ETH_HDR)
            continue;
        const eth_hdr_t *eth = (const eth_hdr_t *)frame;
        uint16_t type = net_be16(eth->type);
        const uint8_t *payload = frame + ETH_HDR;
        size_t payload_length = length - ETH_HDR;
        if (type == 0x86dd) {
            net_receive_ipv6(eth->src, payload, payload_length);
            continue;
        }
        if (type == 0x0806) {
            net_receive_arp(payload, payload_length);
            continue;
        }
        if (type != 0x0800 || payload_length < IP_HDR)
            continue;
        const ip_hdr_t *ip = (const ip_hdr_t *)payload;
        size_t header = (size_t)(ip->version_ihl & 0x0F) * 4;
        size_t total = net_be16(ip->length);
        if (header < IP_HDR || header > total || total > payload_length ||
            (ip->version_ihl >> 4) != 4 || (net_be16(ip->flags_offset) & 0x3fff) ||
            (net_be32(ip->src) >> 24) == 127 || net_checksum(ip, header))
            continue;
        payload_length = total;
        if (net.dhcp_waiting || !net.config.configured) {
            /* NAT DHCP servers can unicast the offer to the proposed IP.
             * Only pass lease packets to the transaction/MAC checks. */
            if (ip->protocol != 17 || payload_length - header < UDP_HDR)
                continue;
            const udp_hdr_t *udp = (const udp_hdr_t *)(payload + header);
            if (net_be16(udp->src) != DHCP_SERVER || net_be16(udp->dst) != DHCP_CLIENT)
                continue;
        } else if (ip->dst != net_be32(net.config.address))
            continue;
        net_receive_ipv4(ip, payload + header, payload_length - header);
    }
}

bool net_init(void)
{
    memset(&net, 0, sizeof(net));
    if (!ethernet_available() && !wifi_present())
        return false;
    memcpy(net.mac, ethernet_mac(), 6);
    net.initialized = true;
    return ethernet_available() && net_dhcp_exchange(true);
}

bool net_available(void) { return net.initialized && ethernet_available(); }
const net_config_t *net_config(void) { return &net.config; }

bool net_request_dhcp(void)
{
    if (!net_available())
        return false;
    bool result = net_dhcp_exchange(false);
    if (result)
        bus_publish(&(bus_event_t){ BUS_NETWORK_CHANGED, 1, 0, 0 });
    return result;
}

bool net_configure_manual(uint32_t address, uint32_t netmask,
                          uint32_t gateway, uint32_t dns)
{
    if (!net_available() || !address || !netmask || net_async_busy())
        return false;
    net.config.address = address;
    net.config.netmask = netmask;
    net.config.gateway = gateway;
    net.config.dns = dns;
    net.config.configured = true;
    net.arp_valid = false;
    net_dns_cache_flush();
    bus_publish(&(bus_event_t){ BUS_NETWORK_CHANGED, 2, 0, 0 });
    return true;
}

bool net_set_dns(uint32_t dns1, uint32_t dns2)
{
    if (!net_available() || net_async_busy())
        return false;
    net.config.dns = dns1;
    net.config.dns2 = dns2;
    net_dns_cache_flush();
    bus_publish(&(bus_event_t){ BUS_NETWORK_CHANGED, 3, 0, 0 });
    return true;
}

void net_format_address(uint32_t address, char *out, size_t size)
{
    ksnprintf(out, size, "%u.%u.%u.%u", (address >> 24) & 255,
              (address >> 16) & 255, (address >> 8) & 255, address & 255);
}

bool net_parse_address(const char *text, uint32_t *out)
{
    uint32_t value = 0, part = 0;
    int dots = 0;
    const char *p = text;
    if (!text || !out)
        return false;
    while (*p) {
        if (*p >= '0' && *p <= '9') {
            part = part * 10 + (*p - '0');
            if (part > 255)
                return false;
        } else if (*p == '.') {
            if (dots >= 3)
                return false;
            value = (value << 8) | part;
            part = 0;
            dots++;
        } else {
            return false;
        }
        p++;
    }
    if (dots != 3)
        return false;
    *out = (value << 8) | part;
    return true;
}
