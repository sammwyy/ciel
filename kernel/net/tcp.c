/* Minimal TCP client used by the HTTP helper. */

#include <arch/platform.h>
#include <ciel/lib/string.h>
#include <ciel/sched/timer.h>
#include <ciel/lib/printf.h>
#include <uapi/ciel/errors.h>

#include "net_internal.h"

/* One advertised receive window, independent of the document size. Only
 * the worker sends ACKs, outside net_poll (ARP can itself poll for input). */
static struct {
    uint32_t owner, ip, seq, ack, confirmed;
    uint64_t expires;
    uint16_t local, remote;
    bool connected, closed, failed, pending;
    unsigned used;
    uint8_t data[2 * CIEL_NET_BLOCK];
} stream;

static uint16_t tcp_checksum(uint32_t source, uint32_t destination,
                             const tcp_hdr_t *tcp, const void *payload,
                             size_t length)
{
    uint8_t pseudo[12 + TCP_HDR + NET_MTU];
    if (length > NET_MTU - TCP_HDR)
        return 0;
    memcpy(pseudo, &source, 4);
    memcpy(pseudo + 4, &destination, 4);
    pseudo[8] = 0;
    pseudo[9] = 6;
    uint16_t total = net_be16((uint16_t)(TCP_HDR + length));
    memcpy(pseudo + 10, &total, 2);
    memcpy(pseudo + 12, tcp, TCP_HDR);
    memcpy(pseudo + 12 + TCP_HDR, payload, length);
    return net_be16(net_checksum(pseudo, 12 + TCP_HDR + length));
}

bool net_send_tcp(uint32_t destination, uint16_t source_port,
                  uint16_t destination_port, uint32_t sequence,
                  uint32_t acknowledgment, uint8_t flags,
                  const void *payload, size_t length)
{
    if (length > NET_MTU - TCP_HDR)
        return false;
    uint8_t data[TCP_HDR + NET_MTU];
    tcp_hdr_t *tcp = (tcp_hdr_t *)data;
    memset(data, 0, TCP_HDR + length);
    tcp->src = net_be16(source_port);
    tcp->dst = net_be16(destination_port);
    tcp->seq = net_be32(sequence);
    tcp->ack = net_be32(acknowledgment);
    tcp->offset = 0x50;
    tcp->flags = flags;
    tcp->window = net_be16(sizeof(stream.data) - stream.used);
    if (length)
        memcpy(data + TCP_HDR, payload, length);
    tcp->checksum = tcp_checksum(net_be32(net.config.address),
                                 net_be32(destination), tcp, payload, length);
    return net_send_ipv4(destination, 6, data, TCP_HDR + length);
}

void net_receive_tcp(const ip_hdr_t *ip, const uint8_t *data, size_t length)
{
    if (!stream.owner || stream.closed || stream.failed || length < TCP_HDR ||
        net_be32(ip->src) != stream.ip)
        return;
    const tcp_hdr_t *tcp = (const tcp_hdr_t *)data;
    if (net_be16(tcp->src) != stream.remote || net_be16(tcp->dst) != stream.local)
        return;
    uint32_t sequence = net_be32(tcp->seq);
    uint8_t flags = tcp->flags;
    size_t header = (size_t)(tcp->offset >> 4) * 4;
    if (header < TCP_HDR || header > length)
        return;
    size_t payload_length = length - header;
    if (flags & TCP_FLAG_RST) {
        stream.failed = true;
        return;
    }
    if (!stream.connected) {
        if ((flags & (TCP_FLAG_SYN | TCP_FLAG_ACK)) == (TCP_FLAG_SYN | TCP_FLAG_ACK) &&
            net_be32(tcp->ack) == stream.seq) {
            stream.ack = sequence + 1;
            stream.connected = true;
        }
        return;
    }
    if ((flags & TCP_FLAG_ACK) && net_be32(tcp->ack) == stream.seq)
        stream.confirmed = stream.seq;
    if (!payload_length && !(flags & TCP_FLAG_FIN))
        return;
    stream.pending = true;
    if (sequence != stream.ack || payload_length > sizeof(stream.data) - stream.used)
        return;
    memcpy(stream.data + stream.used, data + header, payload_length);
    stream.used += payload_length;
    stream.ack += payload_length;
    if (flags & TCP_FLAG_FIN) {
        stream.ack++;
        stream.closed = true;
    }
}

void net_http_release(uint32_t pid)
{
    if (stream.owner == pid)
        stream.owner = 0;
}

static bool send_segment(unsigned flags, const char *bytes, unsigned n)
{
    if (!net_send_tcp(stream.ip, stream.local, stream.remote, stream.seq,
                      stream.ack, flags, bytes, n))
        return false;
    stream.seq += n + !!(flags & (TCP_FLAG_SYN | TCP_FLAG_FIN));
    return true;
}

int net_stream_send(uint32_t pid, const char *data, unsigned bytes)
{
    if (pid != stream.owner || stream.closed || stream.failed || !bytes || bytes > CIEL_TCP_CHUNK)
        return -1;
    uint32_t start = stream.seq;
    stream.confirmed = start;
    /* One outstanding segment. Never retain a user buffer across a yield. */
    for (unsigned attempt = 0; attempt < 4; attempt++) {
        if (!net_send_tcp(stream.ip, stream.local, stream.remote, start, stream.ack,
                          TCP_FLAG_ACK, data, bytes))
            break;
        stream.seq = start + bytes;
        uint64_t deadline = timer_ticks() + (500u << attempt);
        while (timer_ticks() < deadline) {
            net_poll();
            if (stream.failed || net_cancelled())
                return -1;
            if (stream.confirmed == stream.seq) {
                stream.expires = timer_ticks() + 10000;
                return bytes;
            }
            if (!net_pause())
                return -1;
        }
    }
    stream.failed = true;
    return -1;
}

static bool begin(uint32_t pid, const char *host, const char *path, net_job_kind_t kind,
                  const char *agent)
{
    char name[128], request[512 + CIEL_HTTP_AGENT_MAX];
    strlcpy(name, host, sizeof(name));
    unsigned port = kind == NET_JOB_CONNECT ? 0 : 80;
    for (char *p = name; *p; p++) {
        if (*p == ':') {
            *p++ = 0;
            port = 0;
            while (*p) {
                if (*p < '0' || *p > '9' || (port = port * 10 + *p++ - '0') > 65535)
                    return false;
            }
            break;
        }
        if (*p <= ' ' || *p == '/' || *p == '@')
            return false;
    }
    if (!port || !*name || *path != '/')
        return false;
    for (const char *p = path; *p; p++)
        if ((unsigned char)*p <= ' ')
            return false;
    uint32_t address;
    if (!net_parse_address(name, &address) && !net_dns_lookup(name, &address, 3000))
        return false;
    static uint16_t next_port = 49153;
    if (!next_port)
        next_port = 49153;
    memset(&stream, 0, sizeof(stream));
    stream.owner = pid;
    stream.ip = address;
    stream.local = next_port++;
    stream.remote = port;
    stream.seq = timer_ticks() ^ 0x54435031u;
    if (!send_segment(TCP_FLAG_SYN, NULL, 0))
        return false;
    uint64_t until = timer_ticks() + 5000;
    while (!stream.connected) {
        net_poll();
        if (stream.failed || timer_ticks() >= until || (!stream.connected && !net_pause()))
            return false;
    }
    if (kind == NET_JOB_CONNECT)
        return send_segment(TCP_FLAG_ACK, NULL, 0);
    int n = ksnprintf(request, sizeof(request),
                      "%s %s HTTP/1.0\r\nHost: %s\r\n%s%s%sConnection: close\r\n\r\n",
                      kind == NET_JOB_HEAD ? "HEAD" : "GET", path, host,
                      *agent ? "User-Agent: " : "", agent, *agent ? "\r\n" : "");
    return n > 0 && (size_t)n < sizeof(request) && send_segment(TCP_FLAG_ACK, request, n);
}

int net_http_read(uint32_t pid, net_job_kind_t kind, const char *host,
                  const char *path, const char *agent, char *response)
{
    bool legacy = kind == NET_JOB_HTTP;
    if (kind == NET_JOB_CLOSE) {
        if (stream.owner == pid && !stream.closed)
            send_segment(TCP_FLAG_RST | TCP_FLAG_ACK, NULL, 0);
        net_http_release(pid);
        return 0;
    }
    if (kind == NET_JOB_READ) {
        if (stream.owner != pid)
            return -1;
    } else {
        if (stream.owner && stream.owner != pid && timer_ticks() < stream.expires)
            return CIEL_ERR_BUSY;
        if (!begin(pid, host, path, kind, agent))
            goto fail;
        if (kind == NET_JOB_CONNECT) {
            stream.expires = timer_ticks() + 10000;
            return 0;
        }
    }
    /* Time out only periods without progress, not the whole transfer. */
    uint64_t until = timer_ticks() + 5000;
    while (!stream.closed && (!stream.used || legacy)) {
        net_poll();
        if (stream.failed || timer_ticks() >= until || net_cancelled() ||
            (legacy && stream.used >= CIEL_NET_BLOCK))
            goto fail;
        if (stream.closed || (stream.used && !legacy))
            break;
        if (stream.pending && !send_segment(TCP_FLAG_ACK, NULL, 0))
            goto fail;
        stream.pending = false;
        if (!net_pause())
            goto fail;
    }
    unsigned n = MIN(stream.used, CIEL_NET_BLOCK);
    memcpy(response, stream.data, n);
    stream.used -= n;
    memmove(stream.data, stream.data + n, stream.used);
    if ((stream.pending || (n && !stream.closed)) &&
        !send_segment(TCP_FLAG_ACK | (stream.closed ? TCP_FLAG_FIN : 0), NULL, 0))
        goto fail;
    stream.pending = false;
    stream.expires = timer_ticks() + 10000;
    if (legacy) {
        if (!n || n == CIEL_NET_BLOCK)
            goto fail;
        response[n] = 0;
    }
    if (legacy || !n)
        net_http_release(pid);
    return n;
fail:
    net_http_release(pid);
    return -1;
}
