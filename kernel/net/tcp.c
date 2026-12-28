/* Stream transport shared by file descriptors and native HTTP jobs. */

#include <arch/platform.h>
#include <arch/io.h>
#include <ciel/lib/string.h>
#include <ciel/sched/timer.h>
#include <ciel/lib/printf.h>
#include <ciel/mm/heap.h>
#include <uapi/ciel/errors.h>

#include "endpoint.h"

/* One advertised receive window, independent of the document size. Only
 * the worker sends ACKs, outside net_poll (ARP can itself poll for input). */
enum { SMALL_WINDOW = 2 * CIEL_NET_BLOCK };
typedef struct { uint16_t start, end; } span_t;
typedef struct stream {
    uint32_t owner, channel, ip, seq, ack, confirmed;
    uint64_t deadline;
    uint16_t local, remote;
    bool connected, closed, failed, pending;
    unsigned capacity, head, used;
    uint8_t *data;
    endpoint_t *endpoint;
    unsigned attempts;
    bool passive, fin_sent;
    uint32_t peer_window;
    uint16_t flight, sent, closing_probes;
    uint16_t mss, cwnd, threshold;
    unsigned char duplicates;
    bool recovery, active_close;
    uint32_t recover;
    /* Offsets relative to RCV.NXT. Payload stays in the receive ring. */
    span_t ahead[3];
    uint16_t fin_at, high_sack, retry;
    uint8_t *score;
    uint8_t spans, shift;
    bool sack, scaled;
    uint32_t sample_at, sample_end;
    uint16_t srtt, variance;
    bool sampling;
} stream_t;

static stream_t streams[8];

/* Retire the receive window immediately. Keep only the tuple and final ACK
 * for two 30 s segment lifetimes. Worker owns insertion and reclamation. */
typedef struct linger {
    struct linger *next;
    ciel_endpoint_t local, peer;
    uint32_t seq, ack;
    uint64_t expires;
    bool pending, fin;
} linger_t;
static linger_t *retired;

static bool same_address(ciel_endpoint_t a, ciel_endpoint_t b)
{
    return a.port == b.port && a.ipv6 == b.ipv6 &&
           (a.ipv6 ? ip6_equal(a.address6, b.address6) : a.address == b.address);
}

static linger_t *recent(ciel_endpoint_t local, const ciel_endpoint_t *peer)
{
    uint64_t now = timer_ticks();
    for (linger_t *l = retired; l; l = l->next) {
        if (l->expires <= now || l->local.port != local.port || l->local.ipv6 != local.ipv6)
            continue;
        if (peer ? same_address(local, l->local) && same_address(*peer, l->peer) :
            same_address(local, l->local) || (local.ipv6 ? ip6_any(local.address6) : !local.address))
            return l;
    }
    return NULL;
}

bool net_tcp_reserved(ciel_endpoint_t local, const ciel_endpoint_t *peer)
{
    return retired && recent(local, peer);
}

static stream_t *lookup(uint32_t pid, unsigned channel)
{
    for (unsigned i = 0; i < ARRAY_SIZE(streams); i++)
        if (!streams[i].endpoint && streams[i].owner == pid && streams[i].channel == channel)
            return streams + i;
    return NULL;
}

/* Exit can interrupt the worker. Only the worker frees receive buffers. */
void net_http_release(uint32_t pid)
{
    for (unsigned i = 0; i < ARRAY_SIZE(streams); i++)
        if (!streams[i].endpoint && streams[i].owner == pid)
            streams[i].owner = 0;
}

void net_stream_reap(void)
{
    for (unsigned i = 0; i < ARRAY_SIZE(streams); i++)
        if (!streams[i].owner && streams[i].data) {
            kfree(streams[i].data);
            streams[i].data = NULL;
        }
}

static stream_t *allocate(uint32_t pid, unsigned channel)
{
    static uint16_t next_port = 49153;
    for (unsigned i = 0; i < ARRAY_SIZE(streams); i++) {
        stream_t *s = streams + i;
        if (s->owner || s->data)
            continue;
        unsigned capacity = STREAM_WINDOW;
        uint8_t *data = kmalloc(capacity);
        if (!data) {
            capacity = SMALL_WINDOW;
            data = kmalloc(capacity);
        }
        if (!data)
            return NULL;
        bool used;
        do {
            if (!next_port)
                next_port = 49153;
            used = false;
            for (unsigned j = 0; j < ARRAY_SIZE(streams); j++)
                if (streams[j].owner && streams[j].local == next_port)
                    used = true;
            if (used)
                next_port++;
        } while (used);
        *s = (stream_t){.owner=pid, .channel=channel, .data=data, .capacity=capacity, .local=next_port++};
        return s;
    }
    return NULL;
}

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

static unsigned options(stream_t *s, uint8_t flags, uint8_t *out)
{
    if (flags & TCP_FLAG_SYN) {
        if (!s->endpoint)
            return 0;
        unsigned n = 0;
        if (!s->passive || s->sack) {
            out[n++] = 4;
            out[n++] = 2;
        }
        /* This receive ring fits in 16 bits. Negotiate a zero local
         * shift to let peers advertise their full send allowance. */
        if (!s->passive || s->scaled) {
            out[n++] = 3;
            out[n++] = 3;
            out[n++] = 0;
        }
        while (n & 3)
            out[n++] = 0;
        return n;
    }
    if (!s->sack || !s->spans || !(flags & TCP_FLAG_ACK))
        return 0;
    out[0] = out[1] = 1;
    out[2] = 5;
    out[3] = 2 + 8 * s->spans;
    for (unsigned i = 0; i < s->spans; i++) {
        uint32_t pair[] = {net_be32(s->ack + s->ahead[i].start), net_be32(s->ack + s->ahead[i].end)};
        memcpy(out + 4 + 8 * i, pair, 8);
    }
    return out[3] + 2;
}

static bool net_send_tcp(stream_t *s, uint32_t sequence, uint8_t flags,
                         const void *payload, size_t length)
{
    if (length > NET_MTU - TCP_HDR)
        return false;
    uint8_t data[TCP_HDR + NET_MTU];
    tcp_hdr_t *tcp = (tcp_hdr_t *)data;
    memset(data, 0, TCP_HDR + length);
    tcp->src = net_be16(s->local);
    tcp->dst = net_be16(s->remote);
    tcp->seq = net_be32(sequence);
    tcp->ack = net_be32(s->ack);
    unsigned extra = options(s, flags, data + TCP_HDR);
    if (length + extra > NET_MTU - TCP_HDR - (s->endpoint && s->endpoint->local.ipv6 ? 40 : IP_HDR))
        return false;
    tcp->offset = (TCP_HDR + extra) << 2;
    tcp->flags = flags;
    tcp->window = net_be16(s->capacity - s->used);
    if (length)
        memcpy(data + TCP_HDR + extra, payload, length);
    length += extra;
    if (s->endpoint && s->endpoint->local.ipv6)
        return ip6_send(s->endpoint->local.address6, s->endpoint->peer.address6,
                        6, data, TCP_HDR + length);
    uint32_t src = s->endpoint ? s->endpoint->local.address : net.config.address;
    tcp->checksum = tcp_checksum(net_be32(src),
                                 net_be32(s->ip), tcp, data + TCP_HDR, length);
    if (s->endpoint && s->ip == src) {
        ip_hdr_t ip = {.src = net_be32(src), .dst = net_be32(src)};
        net_receive_tcp(&ip, data, TCP_HDR + length);
        net_worker_wake();
        return true;
    }
    return net_send_ipv4(s->ip, 6, data, TCP_HDR + length);
}

static stream_t *socket_stream(endpoint_t *ep)
{
    stream_t *s = allocate(UINT32_MAX, 0);
    if (!s) {
        ep->error = CIEL_ERR_NO_MEMORY;
        net_socket_notify(ep);
        return NULL;
    }
    ep->stream = s;
    s->endpoint = ep;
    s->mss = ep->local.ipv6 ? 1024 : 536;
    s->threshold = STREAM_SEND_MAX;
    s->ip = ep->peer.address;
    s->remote = ep->peer.port;
    s->local = ep->local.port;
    s->seq = (uint32_t)timer_ticks() ^ arch_cycle_sample() ^ ((uint32_t)s->local << 16);
    s->seq++;
    return s;
}

static bool stream_matches(stream_t *s, ciel_endpoint_t from, ciel_endpoint_t to)
{
    if (!s->owner || s->local != to.port || s->remote != from.port)
        return false;
    endpoint_t *ep = s->endpoint;
    if (to.ipv6)
        return ep && ep->local.ipv6 && ip6_equal(ep->local.address6, to.address6) &&
               ip6_equal(ep->peer.address6, from.address6);
    return s->ip == from.address && (!ep || (!ep->local.ipv6 && ep->local.address == to.address));
}

/* Index the original queued write, not the sliding ACK origin. One bit
 * per byte handles arbitrary splits without allocating per SACK block. */
static void mark_sacked(stream_t *s, unsigned start, unsigned end)
{
    if (!s->score && !(s->score = kcalloc(1, STREAM_SEND_MAX / 8)))
        return;
    start += s->sent;
    end += s->sent;
    s->high_sack = MAX(end, s->high_sack);
    while (start < end && (start & 7)) {
        s->score[start / 8] |= 1u << (start & 7);
        start++;
    }
    if (end - start >= 8) {
        memset(s->score + start / 8, 255, (end - start) / 8);
        start = end & ~7u;
    }
    for (; start < end; start++)
        s->score[start / 8] |= 1u << (start & 7);
}

static bool sacked(stream_t *s, unsigned offset)
{
    return offset < s->high_sack && (s->score[offset / 8] & (1u << (offset & 7)));
}

static void clear_score(stream_t *s)
{
    kfree(s->score);
    s->score = NULL;
    s->high_sack = s->retry = 0;
}

static void peer_options(stream_t *s, const uint8_t *data, unsigned header, bool syn)
{
    for (unsigned at = TCP_HDR; at < header && data[at];) {
        unsigned kind = data[at++];
        if (kind == 1)
            continue;
        if (at == header || data[at] < 2 || data[at] > header - at + 1)
            break;
        if (syn && kind == 2 && data[at] == 4) {
            unsigned size = data[at + 1] * 256u + data[at + 2];
            if (size)
                s->mss = MIN(size, 1024u);
        } else if (syn && kind == 3 && data[at] == 3) {
            s->scaled = true;
            s->shift = MIN(data[at + 1], 14u);
        } else if (syn && kind == 4 && data[at] == 2) {
            s->sack = true;
        } else if (!syn && kind == 5 && s->sack && data[at] >= 10 && (data[at] - 2) % 8 == 0) {
            for (unsigned i = 1; i < data[at] - 1u; i += 8) {
                uint32_t pair[2];
                memcpy(pair, data + at + i, sizeof(pair));
                uint32_t start = net_be32(pair[0]) - s->confirmed;
                uint32_t end = net_be32(pair[1]) - s->confirmed;
                if (start && start < end && end <= s->flight)
                    mark_sacked(s, start, end);
            }
        }
        at += data[at] - 1;
    }
    if (syn)
        s->cwnd = 2 * s->mss;
}

static unsigned rto(const stream_t *s)
{
    return s->srtt ? MIN(3000u, MAX(200u, s->srtt + 4u * s->variance)) : 400u;
}

static void sample_rtt(stream_t *s, uint32_t ack)
{
    if (!s->sampling || (int32_t)(ack - s->sample_end) < 0)
        return;
    s->sampling = false;
    unsigned ms = (uint32_t)timer_ticks() - s->sample_at;
    ms = MAX(1u, MIN(ms, 3000u));
    if (!s->srtt) {
        s->srtt = ms;
        s->variance = (ms + 1) / 2;
    } else {
        unsigned error = ms > s->srtt ? ms - s->srtt : s->srtt - ms;
        s->variance = (3 * s->variance + error + 2) / 4;
        s->srtt = (7 * s->srtt + ms + 4) / 8;
    }
}

static bool reassemble(stream_t *s, uint32_t sequence, const uint8_t *data, unsigned n, bool fin)
{
    unsigned window = s->capacity - s->used;
    int32_t offset = sequence - s->ack;
    if (offset < 0) {
        unsigned skip = s->ack - sequence;
        if (skip > n)
            return false;
        data += skip;
        n -= skip;
        offset = 0;
    }
    unsigned start = offset;
    if (start >= window || n > window - start)
        return false;
    unsigned end = start + n;
    /* Store the offset just past FIN so zero always means no pending FIN. */
    if (s->fin_at && end >= s->fin_at)
        return false;
    if (fin && end < window && !s->fin_at) {
        for (unsigned i = 0; i < s->spans; i++)
            if (s->ahead[i].end > end)
                return false;
        s->fin_at = end + 1;
    }
    if (n) {
        unsigned lo = start, hi = end;
        for (unsigned i = 0; i < s->spans;) {
            span_t b = s->ahead[i];
            if (b.start > hi || b.end < lo) {
                i++;
                continue;
            }
            lo = MIN(lo, b.start);
            hi = MAX(hi, b.end);
            s->ahead[i] = s->ahead[--s->spans];
        }
        if (lo && s->spans == ARRAY_SIZE(s->ahead))
            return false;
        unsigned tail = (s->head + s->used + start) % s->capacity;
        unsigned first = MIN(n, s->capacity - tail);
        memcpy(s->data + tail, data, first);
        if (first < n)
            memcpy(s->data, data + first, n - first);
        if (lo) {
            memmove(s->ahead + 1, s->ahead, s->spans * sizeof(span_t));
            s->ahead[0] = (span_t){lo, hi};
            s->spans++;
            return false;
        }
        for (unsigned i = 0; i < s->spans; i++) {
            s->ahead[i].start -= hi;
            s->ahead[i].end -= hi;
        }
        if (s->endpoint && s->endpoint->stop_read)
            s->head = (s->head + hi) % s->capacity;
        else
            s->used += hi;
        s->ack += hi;
        if (s->fin_at)
            s->fin_at -= hi;
    } else if (start)
        return false;
    if (s->fin_at == 1) {
        s->ack++;
        s->closed = true;
    }
    return true;
}

static void receive_tcp(ciel_endpoint_t from, ciel_endpoint_t to, const uint8_t *data, size_t length)
{
    if (length < TCP_HDR)
        return;
    const tcp_hdr_t *tcp = (const tcp_hdr_t *)data;
    from.port = net_be16(tcp->src);
    to.port = net_be16(tcp->dst);
    size_t header = (size_t)(tcp->offset >> 4) * 4;
    if (header < TCP_HDR || header > length || !from.port || !to.port)
        return;
    stream_t *s = NULL;
    for (unsigned i = 0; i < ARRAY_SIZE(streams); i++)
        if (stream_matches(&streams[i], from, to)) {
            s = streams + i;
            break;
        }
    uint32_t sequence = net_be32(tcp->seq);
    uint8_t flags = tcp->flags;
    if (!s && retired) {
        linger_t *l = recent(to, &from);
        if (l) {
            if ((flags & TCP_FLAG_FIN) && !(flags & (TCP_FLAG_SYN | TCP_FLAG_RST)) &&
                sequence + (uint32_t)(length - header) + l->fin == l->ack) {
                if (!l->fin)
                    l->ack++;
                l->fin = l->pending = true;
                l->expires = timer_ticks() + 60000;
            }
            return;
        }
    }
    if (!s && (flags & (TCP_FLAG_SYN | TCP_FLAG_RST | TCP_FLAG_ACK | TCP_FLAG_FIN)) == TCP_FLAG_SYN) {
        endpoint_t *ep = net_socket_incoming(from, to);
        if (ep && (s = socket_stream(ep))) {
            s->passive = true;
            peer_options(s, data, header, true);
            s->ack = sequence + 1;
        } else if (to.ipv6 ? ip6_equal(from.address6, to.address6) : from.address == to.address) {
            for (unsigned i = 0; i < ARRAY_SIZE(streams); i++) {
                stream_t *client = streams + i;
                if (client->endpoint && !client->connected && stream_matches(client, to, from))
                    client->failed = true;
            }
        }
        return;
    }
    if (!s || s->failed)
        return;
    size_t payload_length = length - header;
    if (flags & TCP_FLAG_RST) {
        s->failed = true;
        return;
    }
    if (!s->connected) {
        if (!(flags & TCP_FLAG_ACK) || net_be32(tcp->ack) != s->seq ||
            (s->passive ? sequence != s->ack : !(flags & TCP_FLAG_SYN)))
            return;
        s->connected = true;
        s->peer_window = net_be16(tcp->window);
        s->confirmed = s->seq;
        s->attempts = 0;
        s->deadline = 0;
        if (s->endpoint) {
            s->endpoint->connected = true;
            net_socket_notify(s->endpoint);
        }
        if (!s->passive) {
            if (s->endpoint)
                peer_options(s, data, header, true);
            s->ack = sequence + 1;
            s->pending = s->endpoint != NULL;
            return;
        }
    }
    uint32_t ack = net_be32(tcp->ack);
    if ((flags & TCP_FLAG_ACK) && (ack == s->seq ||
        (s->endpoint && s->flight && ack - s->confirmed <= s->flight))) {
        unsigned advance = ack - s->confirmed;
        unsigned advertised = (unsigned)net_be16(tcp->window) << s->shift;
        if (s->flight && !advance && !payload_length && sequence == s->ack &&
            !(flags & (TCP_FLAG_FIN | TCP_FLAG_SYN)) && s->peer_window &&
            s->peer_window == advertised) {
            if (!s->recovery && s->duplicates < 3)
                s->duplicates++;
            else if (s->recovery)
                s->cwnd = MIN(STREAM_SEND_MAX, s->cwnd + s->mss);
        } else
            s->duplicates = 0;
        if (s->flight && advance) {
            sample_rtt(s, ack);
            s->flight -= advance;
            s->sent += advance;
            s->attempts = 0;
            s->deadline = s->flight ? timer_ticks() + rto(s) : 0;
            unsigned growth = s->cwnd < s->threshold ? MIN(advance, s->mss) :
                              MAX(1u, (unsigned)s->mss * MIN(advance, s->mss) / s->cwnd);
            if (s->recovery) {
                if ((int32_t)(ack - s->recover) >= 0) {
                    s->recovery = false;
                    s->cwnd = s->threshold;
                } else if (s->sent >= s->retry)
                    s->duplicates = 3; /* Partial ACK: retransmit the next hole. */
            } else
                s->cwnd = MIN(STREAM_SEND_MAX, s->cwnd + growth);
        }
        s->confirmed = ack;
        if (s->flight && header > TCP_HDR)
            peer_options(s, data, header, false);
        if (s->endpoint && sequence == s->ack) {
            s->peer_window = advertised;
            if (s->peer_window && !s->attempts && !s->flight)
                s->deadline = 0;
        }
    }
    if (s->connected && (flags & TCP_FLAG_SYN) && !s->passive)
        s->pending = true;
    if (s->closed && (flags & TCP_FLAG_FIN))
        s->pending = true;
    if (s->closed || (!payload_length && !(flags & TCP_FLAG_FIN)))
        return;
    s->pending = true;
    if (!reassemble(s, sequence, data + header, payload_length, flags & TCP_FLAG_FIN))
        return;
    if (s->endpoint) {
        s->endpoint->eof = s->closed;
        net_socket_notify(s->endpoint);
    }
}

void net_receive_tcp(const ip_hdr_t *ip, const uint8_t *data, size_t length)
{
    uint32_t local = net_be32(ip->dst);
    if (length < TCP_HDR || (local != net.config.address && local != LOOPBACK) ||
        tcp_checksum(ip->src, ip->dst, (const tcp_hdr_t *)data, data + TCP_HDR, length - TCP_HDR))
        return;
    /* The BSP may preempt the worker between packets, not during a ring update. */
    bool saved = irq_save();
    receive_tcp((ciel_endpoint_t){.address = net_be32(ip->src)},
                (ciel_endpoint_t){.address = local}, data, length);
    irq_restore(saved);
}

void net_receive_tcp6(ciel_ip6_t src, ciel_ip6_t dst, const uint8_t *data, size_t length)
{
    bool saved = irq_save();
    receive_tcp((ciel_endpoint_t){.ipv6 = 1, .address6 = src},
                (ciel_endpoint_t){.ipv6 = 1, .address6 = dst}, data, length);
    irq_restore(saved);
}

static unsigned drain(stream_t *s, uint8_t *out, unsigned limit, bool peek)
{
    unsigned n = MIN(s->used, limit);
    unsigned first = MIN(n, s->capacity - s->head);
    memcpy(out, s->data + s->head, first);
    if (first < n)
        memcpy(out + first, s->data, n - first);
    if (!peek) {
        s->head = (s->head + n) % s->capacity;
        s->used -= n;
    }
    return n;
}

bool net_tcp_readable(const endpoint_t *ep)
{
    return ep->stream && ep->stream->used;
}

int net_tcp_receive(endpoint_t *ep, void *buffer, unsigned size, bool peek)
{
    if (!size)
        return 0;
    if (!net_tcp_readable(ep))
        return ep->eof ? 0 : CIEL_AGAIN;
    unsigned n = drain(ep->stream, buffer, size, peek);
    if (!peek) {
        ep->stream->pending = true;
        net_worker_wake();
    }
    return n;
}

static bool repair(stream_t *s, endpoint_t *ep, unsigned start, unsigned end)
{
    start = MAX(start, s->sent);
    while (start < end && sacked(s, start))
        start++;
    if (start >= end || start - s->sent >= s->peer_window)
        return false;
    end = MIN(end, MIN(start + s->mss, s->sent + s->peer_window));
    unsigned next = start + 1;
    while (next < end && !sacked(s, next))
        next++;
    s->retry = next;
    s->pending = false;
    if (!net_send_tcp(s, s->confirmed + (start - s->sent), TCP_FLAG_ACK,
                      ep->tx->data + start, next - start))
        ep->error = CIEL_ERR_UNREACHABLE;
    return true;
}

/* The queued write is its own retransmission buffer. sent is the cumulative
 * ACK offset; flight is the unacknowledged suffix of the transmitted bytes. */
static void send_window(stream_t *s, endpoint_t *ep, uint64_t now)
{
    if (s->flight && (now >= s->deadline || s->duplicates == 3)) {
        if (!s->peer_window && !ep->released) {
            s->deadline = now + 1000;
            s->sampling = false;
            if (!net_send_tcp(s, s->confirmed, TCP_FLAG_ACK, ep->tx->data + s->sent, 1))
                ep->error = CIEL_ERR_UNREACHABLE;
            return;
        }
        if (s->attempts == 4) {
            ep->error = CIEL_ERR_TIMEOUT;
            return;
        }
        if (!s->recovery || now >= s->deadline)
            s->threshold = MAX(2 * s->mss, s->flight / 2);
        s->duplicates = 0;
        s->sampling = false; /* Karn: retransmitted bytes have ambiguous RTT. */
        s->recovery = now < s->deadline;
        if (s->recovery) {
            s->recover = s->seq;
            s->cwnd = MIN(STREAM_SEND_MAX, s->threshold + 3u * s->mss);
            s->deadline = now + rto(s);
        } else {
            s->cwnd = s->mss;
            clear_score(s); /* A receiver can renege before cumulative ACK. */
            s->deadline = now + (rto(s) << ++s->attempts);
        }
        repair(s, ep, s->sent, s->sent + s->flight);
        return;
    }
    /* Pace further repairs one per worker pass. Only holes below the
     * highest reported byte qualify, never the unsignalled tail. */
    if (s->recovery && s->retry < s->high_sack && repair(s, ep, s->retry, s->high_sack))
        return;
    if (!s->flight && !s->peer_window && now >= s->deadline) {
        s->deadline = now + 1000;
        s->pending = false;
        if (ep->released && s->closing_probes++ >= 4)
            ep->error = CIEL_ERR_TIMEOUT;
        else if (!net_send_tcp(s, s->seq - 1, TCP_FLAG_ACK, ep->tx->data + s->sent, 1))
            ep->error = CIEL_ERR_UNREACHABLE;
        return;
    }
    for (unsigned budget = 4; budget; budget--) {
        unsigned limit = MIN(s->peer_window, s->cwnd);
        unsigned offset = s->sent + s->flight;
        if (offset >= ep->tx->size || s->flight >= limit)
            break;
        unsigned n = MIN(ep->tx->size - offset, MIN(s->mss, limit - s->flight));
        if (!s->flight) {
            s->deadline = now + rto(s);
            s->sample_at = now;
            s->sample_end = s->seq + n;
            s->sampling = true;
        }
        s->pending = false;
        s->seq += n;
        s->flight += n;
        if (!net_send_tcp(s, s->seq - n, TCP_FLAG_ACK, ep->tx->data + offset, n)) {
            ep->error = CIEL_ERR_UNREACHABLE;
            break;
        }
    }
}

void net_tcp_step(endpoint_t *ep)
{
    stream_t *s = ep->stream ? ep->stream : socket_stream(ep);
    if (!s)
        return;
    uint64_t now = timer_ticks();
    if (s->failed) {
        ep->error = s->connected ? CIEL_ERR_RESET : CIEL_ERR_REFUSED;
    } else {
        if (ep->stop_read && s->used) {
            s->head = (s->head + s->used) % s->capacity;
            s->used = 0;
            s->pending = true;
        }
        if (ep->tx && s->sent == ep->tx->size) {
            clear_score(s);
            kfree(ep->tx);
            ep->tx = NULL;
            s->sent = s->closing_probes = 0;
            net_socket_notify(ep);
        }
        if (s->fin_sent && !ep->fin_acked && s->confirmed == s->seq) {
            s->attempts = 0;
            s->deadline = 0;
            ep->fin_acked = true;
            net_socket_notify(ep);
        }
        if (s->connected && ep->tx)
            send_window(s, ep, now);
        /* FIN occupies one sequence number, after the last data ACK. Keep
         * the receive side live for peers which reply only after EOF. */
        bool fin = ep->stop_write && !ep->tx && !ep->fin_acked;
        if ((!s->connected || fin) && now >= s->deadline) {
            if (s->attempts == 4) {
                ep->error = CIEL_ERR_TIMEOUT;
            } else {
                unsigned flags = s->connected ? TCP_FLAG_ACK :
                    TCP_FLAG_SYN | (s->passive ? TCP_FLAG_ACK : 0);
                if (fin) {
                    flags |= TCP_FLAG_FIN;
                    if (!s->fin_sent)
                        s->active_close = !s->closed;
                    s->fin_sent = true;
                }
                if (fin && !s->attempts)
                    s->seq++;
                s->deadline = now + (400u << s->attempts++);
                s->pending = false;
                if (!net_send_tcp(s, s->seq - 1, flags, NULL, 0))
                    ep->error = CIEL_ERR_UNREACHABLE;
            }
        } else if (s->connected && s->pending) {
            s->pending = false;
            if (!net_send_tcp(s, s->seq, TCP_FLAG_ACK, NULL, 0))
                ep->error = CIEL_ERR_UNREACHABLE;
        }
    }
    if (ep->error)
        net_socket_notify(ep);
}

void net_tcp_release(endpoint_t *ep)
{
    stream_t *s = ep->stream;
    if (!s)
        return;
    if (s->connected && !s->failed && !ep->error) {
        if (!s->fin_sent) {
            s->active_close = !s->closed;
            s->seq++;
            net_send_tcp(s, s->seq - 1, TCP_FLAG_FIN | TCP_FLAG_ACK, NULL, 0);
        }
        if (s->active_close) {
            linger_t **tail = &retired;
            unsigned count = 0;
            while (*tail && (*tail)->next) {
                tail = &(*tail)->next;
                count++;
            }
            linger_t *l = count >= 31 ? *tail : kmalloc(sizeof(*l));
            if (l) {
                if (l == *tail)
                    *tail = NULL;
                *l = (linger_t){retired, ep->local, ep->peer, s->seq, s->ack,
                                timer_ticks() + 60000, s->pending, s->closed};
                retired = l;
            }
        }
    }
    clear_score(s);
    kfree(s->data);
    *s = (stream_t){0};
}

bool net_tcp_linger(void)
{
    bool ethernet = false;
    for (linger_t **link = &retired; *link;) {
        linger_t *l = *link;
        if (timer_ticks() >= l->expires) {
            *link = l->next;
            kfree(l);
            continue;
        }
        if (l->pending) {
            endpoint_t ep = {.local = l->local, .peer = l->peer};
            stream_t s = {.endpoint = &ep, .ip = l->peer.address, .local = l->local.port,
                          .remote = l->peer.port, .ack = l->ack};
            l->pending = false;
            net_send_tcp(&s, l->seq, TCP_FLAG_ACK, NULL, 0);
        }
        ethernet |= l->local.ipv6 ? !ip6_equal(l->peer.address6, l->local.address6) :
                                    l->local.address != LOOPBACK;
        link = &l->next;
    }
    return ethernet;
}

/* BSP syscall, with the worker idle. Leave the last block for the worker
 * to advertise the reopened window, deliver FIN and handle cancellation. */
unsigned net_stream_buffered(uint32_t pid, unsigned channel, void *out)
{
    if (!pid || net_async_busy())
        return 0;
    stream_t *s = lookup(pid, channel);
    return s && !s->pending && !s->failed && s->used > CIEL_NET_BLOCK ?
           drain(s, out, CIEL_NET_BLOCK, false) : 0;
}

static bool send_segment(stream_t *s, unsigned flags, const char *bytes, unsigned n)
{
    if (!net_send_tcp(s, s->seq, flags, bytes, n))
        return false;
    s->seq += n + !!(flags & (TCP_FLAG_SYN | TCP_FLAG_FIN));
    return true;
}

int net_stream_send(uint32_t pid, unsigned channel, const char *data, unsigned bytes)
{
    stream_t *s = lookup(pid, channel);
    if (!s || s->closed || s->failed || !bytes || bytes > CIEL_TCP_CHUNK)
        return -1;
    uint32_t start = s->seq;
    s->confirmed = start;
    /* One outstanding segment. Never retain a user buffer across a yield. */
    for (unsigned attempt = 0; attempt < 4; attempt++) {
        if (!net_send_tcp(s, start, TCP_FLAG_ACK, data, bytes))
            break;
        s->seq = start + bytes;
        uint64_t deadline = timer_ticks() + (500u << attempt);
        while (timer_ticks() < deadline) {
            net_poll();
            if (s->failed || net_cancelled())
                return -1;
            if (s->confirmed == s->seq) {
                return bytes;
            }
            if (!net_pause())
                return -1;
        }
    }
    s->failed = true;
    return -1;
}

static bool begin(stream_t *s, const char *host, const char *path, net_job_kind_t kind,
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
    s->ip = address;
    s->remote = port;
    s->seq = timer_ticks() ^ 0x54435031u;
    if (!send_segment(s, TCP_FLAG_SYN, NULL, 0))
        return false;
    uint64_t until = timer_ticks() + 5000;
    while (!s->connected) {
        net_poll();
        if (s->failed || timer_ticks() >= until || (!s->connected && !net_pause()))
            return false;
    }
    if (kind == NET_JOB_CONNECT)
        return send_segment(s, TCP_FLAG_ACK, NULL, 0);
    int n = ksnprintf(request, sizeof(request),
                      "%s %s HTTP/1.0\r\nHost: %s\r\n%s%s%sConnection: close\r\n\r\n",
                      kind == NET_JOB_HEAD ? "HEAD" : "GET", path, host,
                      *agent ? "User-Agent: " : "", agent, *agent ? "\r\n" : "");
    return n > 0 && (size_t)n < sizeof(request) && send_segment(s, TCP_FLAG_ACK, request, n);
}

int net_http_read(uint32_t pid, unsigned channel, net_job_kind_t kind, const char *host,
                  const char *path, const char *agent, char *response)
{
    bool legacy = kind == NET_JOB_HTTP;
    stream_t *s = lookup(pid, channel);
    if (kind == NET_JOB_CLOSE) {
        if (s) {
            if (!s->closed)
                send_segment(s, TCP_FLAG_RST | TCP_FLAG_ACK, NULL, 0);
            s->owner = 0;
        }
        return 0;
    }
    if (kind == NET_JOB_READ) {
        if (!s)
            return -1;
    } else {
        if (s || !(s = allocate(pid, channel)))
            return CIEL_ERR_BUSY;
        if (!begin(s, host, path, kind, agent))
            goto fail;
        if (kind == NET_JOB_CONNECT)
            return 0;
    }
    if (!s->deadline)
        s->deadline = timer_ticks() + 5000;
    if (!legacy && s->used && !s->closed) {
        net_poll();
        if (s->failed || net_cancelled())
            goto fail;
    }
    while (!s->closed && (!s->used || legacy)) {
        net_poll();
        if (s->failed || timer_ticks() >= s->deadline || net_cancelled() ||
            (legacy && s->used >= CIEL_NET_BLOCK))
            goto fail;
        if (s->closed || (s->used && !legacy))
            break;
        if (s->pending && !send_segment(s, TCP_FLAG_ACK, NULL, 0))
            goto fail;
        s->pending = false;
        if (!net_pause())
            goto fail;
        if (!legacy)
            return CIEL_AGAIN;
    }
    unsigned n = drain(s, (uint8_t *)response, CIEL_NET_BLOCK, false);
    if ((s->pending || (n && !s->closed)) &&
        !send_segment(s, TCP_FLAG_ACK | (s->closed ? TCP_FLAG_FIN : 0), NULL, 0))
        goto fail;
    s->pending = false;
    s->deadline = 0;
    if (legacy) {
        if (!n || n == CIEL_NET_BLOCK)
            goto fail;
        response[n] = 0;
    }
    if (legacy || !n)
        s->owner = 0;
    return n;
fail:
    s->owner = 0;
    return -1;
}
