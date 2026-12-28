#pragma once
#include <stdint.h>

enum {
    CIEL_SOCKET_STREAM, CIEL_SOCKET_DATAGRAM, CIEL_SOCKET_BIND, CIEL_SOCKET_CONNECT,
    CIEL_SOCKET_LISTEN, CIEL_SOCKET_ACCEPT, CIEL_SOCKET_LOCAL, CIEL_SOCKET_PEER,
    CIEL_SOCKET_SEND, CIEL_SOCKET_RECEIVE, CIEL_SOCKET_ERROR, CIEL_SOCKET_TYPE,
    CIEL_SOCKET_ACCEPTING, CIEL_SOCKET_SHUTDOWN,
    CIEL_SOCKET_GET_REUSE, CIEL_SOCKET_SET_REUSE,
    CIEL_SOCKET_GET_RX_MS, CIEL_SOCKET_SET_RX_MS,
    CIEL_SOCKET_GET_TX_MS, CIEL_SOCKET_SET_TX_MS
};
enum { CIEL_SOCKET_STOP_READ = 1, CIEL_SOCKET_STOP_WRITE = 2 };
enum { CIEL_SOCKET_NOWAIT = 1, CIEL_SOCKET_PEEK = 2 };
#define CIEL_SOCKET_WIDE 0x100u /* use ciel_socket_io_t rather than the original IPv4 record */
#define CIEL_SOCKET_IPV6 0x10000u

typedef struct { uint8_t bytes[16]; } ciel_ip6_t;

typedef struct {
    uint32_t address;
    uint16_t port, reserved;
    void *buffer;
    unsigned size, flags;
} ciel_socket_io_v4_t;

/* Same numeric IPv4 representation as the network settings ABI. */
typedef struct {
    uint32_t address;
    uint16_t port, ipv6;
    ciel_ip6_t address6;
} ciel_endpoint_t;

typedef struct {
    ciel_endpoint_t peer;
    void *buffer;
    unsigned size, flags;
} ciel_socket_io_t;
