#include <arch/io.h>
#include <ciel/lib/string.h>
#include <ciel/mm/heap.h>
#include <uapi/ciel/syscall.h>
#include "endpoint.h"

/* User slices and the pinned network worker alternate on the BSP. Last
 * close detaches the file, but only the worker reclaims the endpoint:
 * an ARP lookup may still be asleep with a reference to its transmit data. */
static endpoint_t *sockets[16];
typedef struct {
    file_t file;
    endpoint_t *endpoint;
} socket_file_t;

static void detach(file_t *file)
{
    endpoint_t *ep = ((socket_file_t *)file)->endpoint;
    ep->file = NULL;
    ep->released = true;
    net_worker_wake();
}

bool net_is_socket(const file_t *file)
{
    return file && file->release == detach;
}

unsigned net_socket_bytes(file_t *file, unsigned op, unsigned size)
{
    endpoint_t *ep = ((socket_file_t *)file)->endpoint;
    unsigned limit = ep->datagram ? DATAGRAM_MAX :
                     op == CIEL_SOCKET_SEND ? STREAM_SEND_MAX : STREAM_WINDOW;
    return MIN(limit, size);
}

static int attach(endpoint_t *ep, file_t **out)
{
    socket_file_t *s = kcalloc(1, sizeof(*s));
    if (!s)
        return CIEL_ERR_NO_MEMORY;
    s->file.refs = 1;
    s->file.release = detach;
    s->endpoint = ep;
    ep->listener = NULL;
    *out = ep->file = &s->file;
    return 0;
}

static endpoint_t *allocate(void)
{
    for (unsigned i = 0; i < ARRAY_SIZE(sockets); i++)
        if (!sockets[i])
            return sockets[i] = kcalloc(1, sizeof(endpoint_t));
    return NULL;
}

int net_socket_open(file_t **out, bool datagram, bool ipv6)
{
    if (!net_async_init())
        return CIEL_ERR_NO_MEMORY;
    endpoint_t *ep = allocate();
    if (!ep)
        return CIEL_ERR_NO_SPACE;
    ep->datagram = datagram;
    ep->local.ipv6 = ipv6;
    int result = attach(ep, out);
    ep->released = result != 0;
    net_worker_wake();
    return result;
}

void net_socket_notify(endpoint_t *ep)
{
    bool saved = irq_save();
    if (ep->listener)
        ep = ep->listener;
    if (ep->file)
        process_socket_changed(ep->file);
    irq_restore(saved);
}

static bool matches(ciel_endpoint_t local, ciel_endpoint_t dst)
{
    if (local.ipv6 != dst.ipv6 || !local.port || local.port != dst.port)
        return false;
    if (local.ipv6)
        return ip6_any(local.address6) || ip6_equal(local.address6, dst.address6);
    return !local.address || local.address == dst.address;
}

static bool busy(endpoint_t *binding, ciel_endpoint_t local, bool explicit_port)
{
    if (!binding->datagram && (!explicit_port || !binding->reuse) && net_tcp_reserved(local, NULL))
        return true;
    for (unsigned i = 0; i < ARRAY_SIZE(sockets); i++) {
        endpoint_t *ep = sockets[i];
        if (!ep || ep->datagram != binding->datagram || (ep->released && !ep->tx) ||
            (!matches(ep->local, local) && !matches(local, ep->local)))
            continue;
        /* Allow a restarted listener beside surviving accepted streams,
         * never a second listener or ambiguous datagram recipient. */
        if (explicit_port && binding->reuse && ep->passive && ep->reuse && ep->connected)
            continue;
        return true;
    }
    return false;
}

static int bind_endpoint(endpoint_t *ep, ciel_endpoint_t local)
{
    static uint16_t next = 32768;
    if (ep->local.port)
        return CIEL_ERR_INVALID;
    if (local.ipv6 != ep->local.ipv6)
        return CIEL_ERR_ADDRESS;
    if (local.ipv6 ? !ip6_any(local.address6) && !ip6_local(local.address6) :
        local.address && local.address != LOOPBACK && local.address != net.config.address)
        return CIEL_ERR_ADDRESS;
    /* Reserve the DHCP/DNS ports and the HTTP worker's TCP client range. */
    if (ep->datagram ? local.port == 49152 || (!local.ipv6 && local.port == DHCP_CLIENT) :
                       !local.ipv6 && local.port > 49152)
        return CIEL_ERR_ADDRESS_BUSY;
    if (!local.port) {
        do {
            local.port = next++;
            if (next == 49152)
                next = 32768;
        } while (busy(ep, local, false));
    } else if (busy(ep, local, true))
        return CIEL_ERR_ADDRESS_BUSY;
    ep->local = local;
    net_worker_wake();
    return 0;
}

static int route(endpoint_t *ep, ciel_endpoint_t dst, bool connect)
{
    if (ep->local.ipv6 != dst.ipv6)
        return CIEL_ERR_ADDRESS;
    if (dst.ipv6) {
        ciel_ip6_t source;
        if (!dst.port || !ip6_source(dst.address6, &source))
            return CIEL_ERR_UNREACHABLE;
        if (!ip6_any(ep->local.address6) && !ip6_equal(ep->local.address6, source))
            return CIEL_ERR_ADDRESS;
        if (!ep->local.port) {
            int rc = bind_endpoint(ep, (ciel_endpoint_t){.ipv6 = 1});
            if (rc)
                return rc;
        }
        if (connect) {
            ep->local.address6 = source;
            ep->peer = dst;
        }
        return 0;
    }
    if (!dst.address || !dst.port)
        return CIEL_ERR_DESTINATION;
    bool loop = dst.address == LOOPBACK;
    if (!loop && (!net.config.configured || dst.address >= 0xe0000000u ||
                  (dst.address >> 24) == 127))
        return CIEL_ERR_UNREACHABLE;
    uint32_t src = loop ? LOOPBACK : net.config.address;
    if (ep->local.address && ep->local.address != src)
        return CIEL_ERR_ADDRESS;
    if (!ep->local.port) {
        int rc = bind_endpoint(ep, (ciel_endpoint_t){0});
        if (rc)
            return rc;
    }
    if (connect) {
        ep->local.address = src;
        ep->peer = dst;
    }
    return 0;
}

static packet_t *packet(ciel_endpoint_t peer, const void *data, unsigned n)
{
    packet_t *p = kmalloc(sizeof(*p) + n);
    if (p) {
        *p = (packet_t){.peer = peer, .size = n};
        if (n)
            memcpy(p->data, data, n);
    }
    return p;
}

void net_datagram_receive(ciel_endpoint_t src, ciel_endpoint_t dst, const void *data, unsigned n)
{
    bool saved = irq_save();
    for (unsigned i = 0; i < ARRAY_SIZE(sockets); i++) {
        endpoint_t *ep = sockets[i];
        if (!ep || ep->released || !ep->datagram || !matches(ep->local, dst) ||
            (ep->connected && !matches(ep->peer, src)))
            continue;
        packet_t *p = ep->queued < 4 ? packet(src, data, n) : NULL;
        if (p) {
            if (ep->last)
                ep->last->next = p;
            else
                ep->first = p;
            ep->last = p;
            ep->queued++;
            net_socket_notify(ep);
        }
        break;
    }
    irq_restore(saved);
}

endpoint_t *net_socket_incoming(ciel_endpoint_t src, ciel_endpoint_t dst)
{
    for (unsigned i = 0; i < ARRAY_SIZE(sockets); i++) {
        endpoint_t *listener = sockets[i];
        if (!listener || listener->released || !listener->backlog || !matches(listener->local, dst))
            continue;
        unsigned pending = 0;
        for (unsigned j = 0; j < ARRAY_SIZE(sockets); j++)
            pending += sockets[j] && sockets[j]->listener == listener;
        if (pending >= listener->backlog)
            break;
        endpoint_t *ep = allocate();
        if (ep) {
            ep->local = dst;
            ep->peer = src;
            ep->listener = listener;
            ep->passive = true;
            ep->reuse = listener->reuse;
            ep->rx_ms = listener->rx_ms;
            ep->tx_ms = listener->tx_ms;
        }
        return ep;
    }
    return NULL;
}

static endpoint_t *pending(endpoint_t *listener)
{
    for (unsigned i = 0; i < ARRAY_SIZE(sockets); i++) {
        endpoint_t *ep = sockets[i];
        if (ep && ep->listener == listener && ep->connected && !ep->error)
            return ep;
    }
    return NULL;
}

int net_socket_ready(file_t *file, unsigned events)
{
    endpoint_t *ep = ((socket_file_t *)file)->endpoint;
    if (ep->error)
        return ep->error_read ? CIEL_HANGUP : CIEL_POLL_ERROR;
    if (ep->backlog)
        return pending(ep) ? events & CIEL_READABLE : 0;
    unsigned ready = ep->stop_write && (ep->eof || ep->stop_read) ? CIEL_HANGUP : 0;
    if (ep->first || ep->eof || ep->stop_read || net_tcp_readable(ep))
        ready |= events & CIEL_READABLE;
    if ((ep->datagram || ep->connected) && !ep->tx)
        ready |= events & CIEL_WRITABLE;
    return ready;
}

static int transmit(endpoint_t *ep, ciel_socket_io_t *io)
{
    ciel_endpoint_t dst = io->peer.port || io->peer.address || io->peer.ipv6 ? io->peer : ep->peer;
    unsigned n = io->size;
    if (ep->datagram) {
        if (n > (dst.ipv6 ? NET_MTU - 40 - UDP_HDR : DATAGRAM_MAX))
            return CIEL_ERR_MESSAGE_SIZE;
        int rc = route(ep, dst, false);
        if (rc)
            return rc;
        if (dst.ipv6 ? ip6_local(dst.address6) : dst.address == LOOPBACK || dst.address == net.config.address) {
            ciel_endpoint_t src = dst;
            src.port = ep->local.port;
            net_datagram_receive(src, dst, io->buffer, n);
            return n;
        }
    } else {
        if (!ep->connected)
            return CIEL_ERR_NOT_CONNECTED;
        if (ep->stop_write)
            return CIEL_BROKEN_PIPE;
        if (io->peer.port || io->peer.address || io->peer.ipv6)
            return CIEL_ERR_CONNECTED;
        if (!n)
            return 0;
        n = net_socket_bytes(ep->file, CIEL_SOCKET_SEND, n);
    }
    if (ep->tx)
        return CIEL_AGAIN;
    ep->tx = packet(dst, io->buffer, n);
    if (!ep->tx && !ep->datagram && n > 1024) {
        n = 1024;
        ep->tx = packet(dst, io->buffer, n);
    }
    if (!ep->tx)
        return CIEL_ERR_NO_MEMORY;
    net_worker_wake();
    return n;
}

static int receive(endpoint_t *ep, ciel_socket_io_t *io)
{
    bool peek = io->flags & CIEL_SOCKET_PEEK;
    if (!ep->datagram) {
        if (!ep->connected)
            return CIEL_ERR_NOT_CONNECTED;
        io->peer = ep->peer;
        return ep->stop_read ? 0 : net_tcp_receive(ep, io->buffer, io->size, peek);
    }
    packet_t *p = ep->first;
    if (!p)
        return CIEL_AGAIN;
    unsigned n = MIN(p->size, io->size);
    if (n)
        memcpy(io->buffer, p->data, n);
    io->peer = p->peer;
    if (!peek) {
        ep->first = p->next;
        if (!ep->first)
            ep->last = NULL;
        ep->queued--;
        kfree(p);
    }
    return n;
}

unsigned net_socket_timeout(file_t *file, unsigned op)
{
    endpoint_t *ep = ((socket_file_t *)file)->endpoint;
    return op == CIEL_SOCKET_SEND || op == CIEL_SOCKET_CONNECT ? ep->tx_ms : ep->rx_ms;
}

int net_socket_request(file_t *file, unsigned op, ciel_socket_io_t *io, file_t **accepted)
{
    endpoint_t *ep = ((socket_file_t *)file)->endpoint;
    if (op == CIEL_SOCKET_ERROR) {
        /* Read the notification once, without reviving the failed transport. */
        int error = ep->error_read ? 0 : ep->error;
        ep->error_read = ep->error != 0;
        return -error;
    }
    if (op == CIEL_SOCKET_TYPE)
        return ep->datagram ? CIEL_SOCKET_DATAGRAM : CIEL_SOCKET_STREAM;
    if (op == CIEL_SOCKET_ACCEPTING)
        return ep->backlog != 0;
    switch (op) {
    case CIEL_SOCKET_GET_REUSE: return ep->reuse;
    case CIEL_SOCKET_SET_REUSE: ep->reuse = io->size != 0; return 0;
    case CIEL_SOCKET_GET_RX_MS: return ep->rx_ms;
    case CIEL_SOCKET_GET_TX_MS: return ep->tx_ms;
    case CIEL_SOCKET_SET_RX_MS:
    case CIEL_SOCKET_SET_TX_MS:
        if (io->size > INT32_MAX)
            return CIEL_ERR_INVALID;
        if (op == CIEL_SOCKET_SET_RX_MS)
            ep->rx_ms = io->size;
        else
            ep->tx_ms = io->size;
        return 0;
    }
    if (ep->error)
        return ep->error;
    switch (op) {
    case CIEL_SOCKET_BIND: return bind_endpoint(ep, io->peer);
    case CIEL_SOCKET_LOCAL: io->peer = ep->local; return 0;
    case CIEL_SOCKET_PEER:
        if (!ep->connected)
            return CIEL_ERR_NOT_CONNECTED;
        io->peer = ep->peer;
        return 0;
    case CIEL_SOCKET_CONNECT: {
        if (ep->backlog)
            return CIEL_ERR_INVALID;
        if (ep->connecting) {
            if (ep->async_connect)
                return ep->connected ? CIEL_ERR_CONNECTED : CIEL_ERR_ALREADY;
            if (!ep->connected)
                return CIEL_AGAIN;
            ep->connecting = false;
            return 0;
        }
        if (ep->connected && !ep->datagram)
            return CIEL_ERR_CONNECTED;
        if (!ep->datagram && ep->local.port)
            for (unsigned i = 0; i < ARRAY_SIZE(sockets); i++) {
                endpoint_t *other = sockets[i];
                if (other && other != ep && !other->datagram && other->local.port == ep->local.port &&
                    matches(other->peer, io->peer) && (other->stream || !other->released || other->tx))
                    return CIEL_ERR_ADDRESS_BUSY;
            }
        int rc = route(ep, io->peer, true);
        if (rc)
            return rc;
        if (ep->datagram) {
            ep->connected = true;
            return 0;
        }
        if (net_tcp_reserved(ep->local, &ep->peer))
            return CIEL_ERR_ADDRESS_BUSY;
        ep->connecting = true;
        ep->async_connect = file->flags & CIEL_O_NONBLOCK;
        net_worker_wake();
        return ep->async_connect ? CIEL_ERR_IN_PROGRESS : CIEL_AGAIN;
    }
    case CIEL_SOCKET_LISTEN:
        if (ep->datagram || ep->connected || ep->connecting)
            return CIEL_ERR_UNSUPPORTED;
        if (!ep->local.port) {
            int rc = bind_endpoint(ep, (ciel_endpoint_t){.ipv6 = ep->local.ipv6});
            if (rc)
                return rc;
        }
        ep->backlog = MIN(MAX(io->size, 1u), 4u);
        net_worker_wake();
        return 0;
    case CIEL_SOCKET_ACCEPT: {
        if (!ep->backlog || !accepted)
            return CIEL_ERR_INVALID;
        endpoint_t *child = pending(ep);
        if (!child)
            return CIEL_AGAIN;
        io->peer = child->peer;
        return attach(child, accepted);
    }
    case CIEL_SOCKET_SEND: return transmit(ep, io);
    case CIEL_SOCKET_RECEIVE: return receive(ep, io);
    case CIEL_SOCKET_SHUTDOWN:
        if (!io->size || io->size & ~(CIEL_SOCKET_STOP_READ | CIEL_SOCKET_STOP_WRITE))
            return CIEL_ERR_INVALID;
        if (ep->datagram)
            return CIEL_ERR_UNSUPPORTED;
        if (!ep->connected)
            return CIEL_ERR_NOT_CONNECTED;
        ep->stop_read |= !!(io->size & CIEL_SOCKET_STOP_READ);
        ep->stop_write |= !!(io->size & CIEL_SOCKET_STOP_WRITE);
        net_socket_notify(ep);
        net_worker_wake();
        return 0;
    default: return CIEL_ERR_INVALID;
    }
}

static void dispose(endpoint_t *ep)
{
    for (unsigned i = 0; i < ARRAY_SIZE(sockets); i++)
        if (sockets[i] && sockets[i]->listener == ep) {
            sockets[i]->listener = NULL;
            sockets[i]->released = true;
        }
    while (ep->first) {
        packet_t *p = ep->first;
        ep->first = p->next;
        kfree(p);
    }
    kfree(ep->tx);
    kfree(ep);
}

unsigned net_sockets_service(void)
{
    bool active = false, ethernet = false, ipv6 = false;
    for (unsigned i = 0; i < ARRAY_SIZE(sockets); i++) {
        endpoint_t *ep = sockets[i];
        if (!ep)
            continue;
        ipv6 |= ep->local.ipv6;
        if (ep->datagram && ep->tx) {
            packet_t *p = ep->tx;
            if (!(p->peer.ipv6 ? ip6_datagram(ep->local, p->peer, p->data, p->size) :
                  net_send_udp(p->peer.address, ep->local.port, p->peer.port, p->data, p->size)))
                ep->error = CIEL_ERR_UNREACHABLE;
            ep->tx = NULL;
            kfree(p);
            net_socket_notify(ep);
        } else if (!ep->datagram && !ep->error && (ep->stream || ep->connecting))
            net_tcp_step(ep);
        if (ep->listener && ep->error)
            ep->released = true;
        if (ep->released && (!ep->tx || ep->error)) {
            net_tcp_release(ep);
            bool saved = irq_save();
            sockets[i] = NULL;
            dispose(ep);
            irq_restore(saved);
        } else if (!ep->error) {
            ethernet |= ep->local.port && (ep->local.ipv6 ?
                        !ip6_equal(ep->local.address6, (ciel_ip6_t){{[15] = 1}}) :
                        ep->local.address != LOOPBACK);
            active |= ep->tx || (ep->stream && !ep->connected) || ep->released ||
                      (ep->stop_write && !ep->fin_acked);
        }
    }
    if (ipv6 && net_available())
        ethernet |= ip6_service();
    bool linger = net_tcp_linger();
    if ((ethernet || linger) && net_available()) {
        net_poll();
        if (!active && !ethernet)
            return 100;
        active = true;
    }
    return active ? 3 : 0;
}
