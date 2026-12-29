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
static const ciel_ip6_t nodes = {{0xff, 2, [15] = 1}};
static struct {
    ciel_ip6_t address, router, resolver;
    uint64_t resolver_end;
    uint64_t valid, preferred, route, tentative, retry;
    unsigned requests;
    bool direct;
} slaac;
static struct {
    ciel_ip6_t ip;
    uint8_t mac[6];
    uint64_t expires;
    bool waiting;
} neighbor;

void net_ipv6_reset_link(void)
{
    memset(&neighbor, 0, sizeof(neighbor));
    memset(&slaac, 0, sizeof(slaac));
}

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

static bool global(ciel_ip6_t ip)
{
    return (ip.bytes[0] & 0xe0) == 0x20 || (ip.bytes[0] & 0xfe) == 0xfc;
}

static bool direct(ciel_ip6_t ip)
{
    return slaac.direct && !memcmp(ip.bytes, slaac.address.bytes, 8);
}

bool ip6_local(ciel_ip6_t ip)
{
    return ip6_equal(ip, loop) || (net_available() && (ip6_equal(ip, link_address()) ||
           (!slaac.tentative && slaac.valid > timer_ticks() && ip6_equal(ip, slaac.address))));
}

bool ip6_source(ciel_ip6_t peer, ciel_ip6_t *local)
{
    if (ip6_equal(peer, loop))
        *local = loop;
    else if (net_available() && on_link(peer))
        *local = link_address();
    else if (net_available() && global(peer) && !slaac.tentative &&
             slaac.preferred > timer_ticks() &&
             (direct(peer) || ip6_equal(peer, slaac.address) || slaac.route > timer_ticks()))
        *local = slaac.address;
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

static uint32_t seconds(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | (p[1] << 16) | (p[2] << 8) | p[3];
}

static void advertise(ciel_ip6_t router, const uint8_t *data, unsigned n)
{
    if (n < 16 || !on_link(router))
        return;
    const uint8_t *prefix = NULL, *rdnss = NULL;
    for (unsigned i = 16; i < n;) {
        if (n - i < 2 || !data[i + 1] || data[i + 1] * 8u > n - i)
            return;
        if (data[i] == 3 && data[i + 1] == 4 && data[i + 2] == 64 &&
            (data[i + 3] & 0x40) && seconds(data + i + 8) <= seconds(data + i + 4)) {
            ciel_ip6_t network;
            memcpy(network.bytes, data + i + 16, 16);
            if (global(network) && !prefix)
                prefix = data + i;
        }
        if (data[i] == 25 && data[i + 1] >= 3 && (data[i + 1] & 1) && !rdnss)
            rdnss = data + i;
        i += data[i + 1] * 8u;
    }
    uint64_t now = timer_ticks();
    if (rdnss) {
        ciel_ip6_t server;
        memcpy(server.bytes, rdnss + 8, 16);
        unsigned ttl = seconds(rdnss + 4);
        if ((on_link(server) || global(server)) && (ttl || ip6_equal(server, slaac.resolver))) {
            slaac.resolver = server;
            slaac.resolver_end = now + 1000ull * ttl;
        }
    }
    unsigned lifetime = data[6] * 256u + data[7];
    if (lifetime || ip6_equal(router, slaac.router)) {
        slaac.router = router;
        slaac.route = now + 1000ull * lifetime;
    }
    if (!prefix)
        return;
    ciel_ip6_t address = link_address();
    memcpy(address.bytes, prefix + 16, 8);
    if (!ip6_equal(address, slaac.address) || now >= slaac.valid) {
        if (!seconds(prefix + 4))
            return;
        slaac.address = address;
        slaac.tentative = 1;
    }
    slaac.valid = now + 1000ull * seconds(prefix + 4);
    slaac.preferred = now + 1000ull * seconds(prefix + 8);
    slaac.direct = prefix[3] & 0x80;
    slaac.requests = 0;
    slaac.retry = MIN(slaac.preferred, slaac.route);
}

/* A socket or a DNS job can trigger discovery without delaying IPv4 boot. */
bool ip6_service(void)
{
    uint64_t now = timer_ticks();
    if (slaac.tentative == 1) {
        ciel_ip6_t dst = solicited(slaac.address), src = {0};
        uint8_t mac[] = {0x33, 0x33, 0xff, net.mac[3], net.mac[4], net.mac[5]};
        uint8_t ns[24] = {135};
        memcpy(ns + 8, slaac.address.bytes, 16);
        uint16_t check = checksum(src, dst, 58, ns, sizeof(ns));
        memcpy(ns + 2, &check, 2);
        if (!emit(mac, src, dst, 58, ns, sizeof(ns)))
            slaac.valid = slaac.preferred = 0;
        slaac.tentative = now + 1000;
    }
    if (slaac.tentative && now >= slaac.tentative)
        slaac.tentative = 0;
    if (now >= slaac.retry && slaac.requests < 3) {
        const ciel_ip6_t routers = {{0xff, 2, [15] = 2}};
        uint8_t mac[] = {0x33, 0x33, 0, 0, 0, 2};
        uint8_t rs[16] = {133, [8] = 1, 1};
        memcpy(rs + 10, net.mac, 6);
        uint16_t check = checksum(link_address(), routers, 58, rs, sizeof(rs));
        memcpy(rs + 2, &check, 2);
        emit(mac, link_address(), routers, 58, rs, sizeof(rs));
        slaac.requests++;
        slaac.retry = now + 4000;
    }
    return slaac.tentative || (slaac.requests && now < slaac.retry);
}

bool ip6_resolver(uint8_t peer[16], uint64_t deadline)
{
    if (slaac.resolver_end <= timer_ticks() && !slaac.tentative)
        slaac.retry = slaac.requests = 0;
    do {
        ip6_service();
        net_poll();
        ciel_ip6_t src;
        if (slaac.resolver_end > timer_ticks() && ip6_source(slaac.resolver, &src)) {
            memcpy(peer, slaac.resolver.bytes, 16);
            return true;
        }
    } while (timer_ticks() < deadline && net_pause());
    return false;
}

bool ip6_query(const uint8_t peer[16], const void *data, unsigned n)
{
    ciel_endpoint_t dst = {.ipv6 = 1, .port = DNS_PORT};
    memcpy(dst.address6.bytes, peer, 16);
    return ip6_datagram((ciel_endpoint_t){.ipv6 = 1, .port = 49152}, dst, data, n);
}

static bool discovery(const uint8_t mac[6], ciel_ip6_t dst, ciel_ip6_t target, bool reply)
{
    ciel_ip6_t src = reply ? target : (global(target) ? slaac.address : link_address());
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
    ciel_ip6_t next = dst;
    if (global(dst)) {
        if (!ip6_equal(src, slaac.address) || slaac.valid <= timer_ticks() || slaac.tentative)
            return false;
        if (!direct(dst)) {
            if (slaac.route <= timer_ticks())
                return false;
            next = slaac.router;
        }
    } else if (!on_link(dst) || !ip6_equal(src, link_address()))
        return false;
    return resolve(next) &&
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
    if (ip6_any(src.address6) && !ip6_source(dst.address6, &src.address6))
        return false;
    return ip6_send(src.address6, dst.address6, 17, segment, n + UDP_HDR);
}

void net_receive_ipv6(const uint8_t mac[6], const uint8_t *frame, size_t length)
{
    const header_t *h = (const header_t *)frame;
    if (length < sizeof(*h) || frame[0] >> 4 != 6 || !h->hops || (mac[0] & 1))
        return;
    unsigned n = net_be16(h->length);
    const uint8_t *data = frame + sizeof(*h);
    ciel_ip6_t local = h->dst;
    bool unicast = !ip6_equal(local, loop) && ip6_local(local);
    if (n > length - sizeof(*h) || n > NET_MTU - sizeof(*h) ||
        (!on_link(h->src) && !global(h->src) && !ip6_any(h->src)) ||
        (!unicast && !(h->next == 58 && (ip6_equal(local, solicited(link_address())) ||
                                        ip6_equal(local, nodes)))) ||
        checksum(h->src, h->dst, h->next, data, n))
        return;
    if (h->next == 58 && h->hops == 255 && n >= 16 && data[0] == 134 && !data[1] &&
        (unicast || ip6_equal(local, nodes))) {
        advertise(h->src, data, n);
        return;
    }
    if (h->next == 58 && h->hops == 255 && n >= 24 && !data[1]) {
        ciel_ip6_t target;
        memcpy(target.bytes, data + 8, 16);
        if (slaac.tentative && ip6_equal(target, slaac.address) && memcmp(mac, net.mac, 6) &&
            (data[0] == 136 || (data[0] == 135 && ip6_any(h->src)))) {
            slaac.valid = slaac.preferred = slaac.tentative = 0;
            return;
        }
        if (data[0] == 135 && ip6_local(target) && !ip6_equal(target, loop) &&
            (ip6_equal(local, target) || ip6_equal(local, solicited(target))) && !ip6_any(h->src))
            discovery(mac, h->src, target, true);
        else if (data[0] == 136 && unicast && (data[4] & 0x40) && neighbor.waiting &&
                 ip6_equal(target, neighbor.ip) && ip6_equal(target, h->src) &&
                 n >= 32 && data[24] == 2 && data[25] == 1 && !memcmp(data + 26, mac, 6)) {
            memcpy(neighbor.mac, mac, 6);
            neighbor.expires = timer_ticks() + 30000;
        }
    } else if (!unicast || ip6_any(h->src) || ip6_local(h->src))
        return;
    else if (h->next == 6)
        net_receive_tcp6(h->src, local, data, n);
    else if (h->next == 17 && n >= UDP_HDR) {
        const udp_hdr_t *udp = (const udp_hdr_t *)data;
        if (!udp->checksum || net_be16(udp->length) != n || !udp->dst)
            return;
        if (net_be16(udp->dst) == 49152) {
            if (net.dns_ipv6 && net_be16(udp->src) == DNS_PORT && !memcmp(h->src.bytes, net.dns_peer, 16))
                net_dns_receive(data + UDP_HDR, n - UDP_HDR);
            return;
        }
        net_datagram_receive((ciel_endpoint_t){.port = net_be16(udp->src), .ipv6 = 1, .address6 = h->src},
                             (ciel_endpoint_t){.port = net_be16(udp->dst), .ipv6 = 1, .address6 = local},
                             data + UDP_HDR, n - UDP_HDR);
    }
}
