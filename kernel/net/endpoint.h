#pragma once
#include <ciel/net/socket.h>
#include <uapi/ciel/errors.h>
#include "net_internal.h"

#define LOOPBACK 0x7f000001u
#define DATAGRAM_MAX (NET_MTU - IP_HDR - UDP_HDR)
#define STREAM_WINDOW (8u * CIEL_NET_BLOCK)
#define STREAM_SEND_MAX 4096u

typedef struct packet {
    struct packet *next;
    ciel_endpoint_t peer;
    unsigned size;
    uint8_t data[];
} packet_t;

typedef struct endpoint {
    file_t *file;
    struct endpoint *listener;
    struct stream *stream;
    ciel_endpoint_t local, peer;
    packet_t *tx, *first, *last;
    unsigned queued, backlog, rx_ms, tx_ms;
    int error;
    bool datagram, released, connecting, connected, eof;
    bool async_connect, error_read;
    bool stop_read, stop_write, fin_acked;
    bool reuse, passive;
} endpoint_t;

void net_worker_wake(void);
void net_ipv6_reset_link(void);
unsigned net_sockets_service(void);
void net_socket_notify(endpoint_t *ep);
void net_datagram_receive(ciel_endpoint_t src, ciel_endpoint_t dst, const void *data, unsigned n);
endpoint_t *net_socket_incoming(ciel_endpoint_t src, ciel_endpoint_t dst);
void net_tcp_step(endpoint_t *ep);
int net_tcp_receive(endpoint_t *ep, void *buffer, unsigned size, bool peek);
bool net_tcp_readable(const endpoint_t *ep);
void net_tcp_release(endpoint_t *ep);
bool net_tcp_reserved(ciel_endpoint_t local, const ciel_endpoint_t *peer);
bool net_tcp_linger(void);
bool ip6_equal(ciel_ip6_t a, ciel_ip6_t b);
bool ip6_any(ciel_ip6_t ip);
bool ip6_local(ciel_ip6_t ip);
bool ip6_source(ciel_ip6_t peer, ciel_ip6_t *local);
bool ip6_service(void);
bool ip6_send(ciel_ip6_t src, ciel_ip6_t dst, unsigned protocol, uint8_t *data, unsigned n);
bool ip6_datagram(ciel_endpoint_t src, ciel_endpoint_t dst, const void *data, unsigned n);
void net_receive_tcp6(ciel_ip6_t src, ciel_ip6_t dst, const uint8_t *data, size_t length);
