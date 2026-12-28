/* One local link, no forwarding. Never route loopback onto Ethernet. */
#include <ciel/lib/string.h>
#include <ciel/sched/timer.h>
#include "endpoint.h"

typedef struct PACKED {
    uint32_t version;
    uint16_t length;
    uint8_t next, hops;
    ciel_ip6_t src, dst;
} header_t;

static const ciel_ip6_t loop = {{[15] = 1}};
static struct {
    ciel_ip6_t ip;
    uint8_t mac[6];
    uint64_t expires;
    bool waiting;
} neighbor;

bool ip6_equal(ciel_ip6_t a, ciel_ip6_t b)
{
    return !memcmp(a.bytes, b.bytes, 16);
}

bool ip6_any(ciel_ip6_t ip)
{
    return ip6_equal(ip, (ciel_ip6_t){0});
}

static ciel_ip6_t link_address(void)
{
    return (ciel_ip6_t){{0xfe, 0x80, [8] = net.mac[0] ^ 2, net.mac[1], net.mac[2],
                         0xff, 0xfe, net.mac[3], net.mac[4], net.mac[5]}};
}

static bool on_link(ciel_ip6_t ip)
{
    static const uint8_t prefix[8] = {0xfe, 0x80};
    return !memcmp(ip.bytes, prefix, sizeof(prefix));
}

bool ip6_local(ciel_ip6_t ip)
{
    return ip6_equal(ip, loop) || (net_available() && ip6_equal(ip, link_address()));
}

bool ip6_source(ciel_ip6_t peer, ciel_ip6_t *local)
{
    if (ip6_equal(peer, loop))
        *local = loop;
    else if (net_available() && on_link(peer))
        *local = link_address();
    else
        return false;
    return true;
}

static uint16_t checksum(ciel_ip6_t src, ciel_ip6_t dst, unsigned protocol,
                         const uint8_t *data, unsigned n)
{
    /* The pseudo-header ends on a word boundary; combine partial sums. */
    uint32_t sum = n + protocol + (uint16_t)~net_checksum(src.bytes, 16) +
                   (uint16_t)~net_checksum(dst.bytes, 16) + (uint16_t)~net_checksum(data, n);
    while (sum >> 16)
        sum = (sum & 65535) + (sum >> 16);
    return net_be16((uint16_t)~sum);
}

static bool emit(const uint8_t mac[6], ciel_ip6_t src, ciel_ip6_t dst, unsigned proto,
                 const uint8_t *data, unsigned n)
{
    uint8_t frame[NET_MTU];
    header_t header = {net_be32(6u << 28), net_be16(n), proto, proto == 58 ? 255 : 64, src, dst};
    if (n > sizeof(frame) - sizeof(header))
        return false;
    memcpy(frame, &header, sizeof(header));
    memcpy(frame + sizeof(header), data, n);
    return net_send_frame(mac, 0x86dd, frame, sizeof(header) + n);
}

static ciel_ip6_t solicited(ciel_ip6_t ip)
{
    return (ciel_ip6_t){{0xff, 2, [11] = 1, 0xff, ip.bytes[13], ip.bytes[14], ip.bytes[15]}};
}

static bool discovery(const uint8_t mac[6], ciel_ip6_t dst, ciel_ip6_t target, bool reply)
{
    ciel_ip6_t src = link_address();
    uint8_t message[32] = {reply ? 136 : 135, [4] = reply ? 0x60 : 0, [24] = reply ? 2 : 1, 1};
    memcpy(message + 8, target.bytes, 16);
    memcpy(message + 26, net.mac, 6);
    uint16_t check = checksum(src, dst, 58, message, sizeof(message));
    memcpy(message + 2, &check, 2);
    return emit(mac, src, dst, 58, message, sizeof(message));
}

static bool resolve(ciel_ip6_t dst)
{
    if (neighbor.expires > timer_ticks() && ip6_equal(neighbor.ip, dst))
        return true;
    uint8_t mac[6] = {0x33, 0x33, 0xff, dst.bytes[13], dst.bytes[14], dst.bytes[15]};
    neighbor.ip = dst;
    neighbor.expires = 0;
    neighbor.waiting = true;
    uint64_t deadline = timer_ticks() + 1000;
    if (discovery(mac, solicited(dst), dst, false)) {
        while (timer_ticks() < deadline) {
            net_poll();
            if (neighbor.expires || !net_pause())
                break;
        }
    }
    neighbor.waiting = false;
    return neighbor.expires != 0;
}

bool ip6_send(ciel_ip6_t src, ciel_ip6_t dst, unsigned protocol, uint8_t *data, unsigned n)
{
    if (n > NET_MTU - sizeof(header_t) || n < (protocol == 6 ? TCP_HDR : UDP_HDR))
        return false;
    uint16_t check = checksum(src, dst, protocol, data, n);
    if (protocol == 17 && !check)
        check = 0xffff;
    memcpy(data + (protocol == 6 ? 16 : 6), &check, 2);
    if (ip6_equal(src, dst) && protocol == 6) {
        net_receive_tcp6(src, dst, data, n);
        net_worker_wake();
        return true;
    }
    return on_link(dst) && ip6_equal(src, link_address()) && resolve(dst) &&
           emit(neighbor.mac, src, dst, protocol, data, n);
}

bool ip6_datagram(ciel_endpoint_t src, ciel_endpoint_t dst, const void *data, unsigned n)
{
    uint8_t segment[NET_MTU - sizeof(header_t)];
    udp_hdr_t udp = {net_be16(src.port), net_be16(dst.port), net_be16(n + UDP_HDR), 0};
    if (n > sizeof(segment) - UDP_HDR)
        return false;
    memcpy(segment, &udp, UDP_HDR);
    memcpy(segment + UDP_HDR, data, n);
    return ip6_send(link_address(), dst.address6, 17, segment, n + UDP_HDR);
}

void net_receive_ipv6(const uint8_t mac[6], const uint8_t *frame, size_t length)
{
    const header_t *h = (const header_t *)frame;
    if (length < sizeof(*h) || frame[0] >> 4 != 6 || !h->hops || (mac[0] & 1))
        return;
    unsigned n = net_be16(h->length);
    const uint8_t *data = frame + sizeof(*h);
    ciel_ip6_t local = link_address();
    bool unicast = ip6_equal(h->dst, local);
    if (n > length - sizeof(*h) || n > NET_MTU - sizeof(*h) ||
        !on_link(h->src) || ip6_equal(h->src, local) ||
        (!unicast && !(h->next == 58 && ip6_equal(h->dst, solicited(local)))) ||
        checksum(h->src, h->dst, h->next, data, n))
        return;
    if (h->next == 58 && h->hops == 255 && n >= 24 && !data[1]) {
        ciel_ip6_t target;
        memcpy(target.bytes, data + 8, 16);
        if (data[0] == 135 && ip6_equal(target, local))
            discovery(mac, h->src, local, true);
        else if (data[0] == 136 && unicast && (data[4] & 0x40) && neighbor.waiting &&
                 ip6_equal(target, neighbor.ip) && ip6_equal(target, h->src) &&
                 n >= 32 && data[24] == 2 && data[25] == 1 && !memcmp(data + 26, mac, 6)) {
            memcpy(neighbor.mac, mac, 6);
            neighbor.expires = timer_ticks() + 30000;
        }
    } else if (h->next == 6)
        net_receive_tcp6(h->src, local, data, n);
    else if (h->next == 17 && n >= UDP_HDR) {
        const udp_hdr_t *udp = (const udp_hdr_t *)data;
        if (!udp->checksum || net_be16(udp->length) != n || !udp->dst)
            return;
        net_datagram_receive((ciel_endpoint_t){.port = net_be16(udp->src), .ipv6 = 1, .address6 = h->src},
                             (ciel_endpoint_t){.port = net_be16(udp->dst), .ipv6 = 1, .address6 = local},
                             data + UDP_HDR, n - UDP_HDR);
    }
}
