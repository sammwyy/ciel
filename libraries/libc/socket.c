#include <netinet/in.h>
#include <string.h>
#include <sys/time.h>
#include <ciel/socket.h>
#include "internal.h"

static int fail(int code)
{
    errno = code;
    return -1;
}

static int request(unsigned op, int fd, ciel_socket_io_t *io)
{
    return __result(invoke(CIEL_SYS_SOCKET, op | CIEL_SOCKET_WIDE, fd, (uintptr_t)io));
}

int socket(int family, int type, int protocol)
{
    if (family != AF_INET && family != AF_INET6)
        return fail(EAFNOSUPPORT);
    unsigned flags = type & SOCK_NONBLOCK ? CIEL_O_NONBLOCK : 0;
    if (family == AF_INET6)
        flags |= CIEL_SOCKET_IPV6;
    type &= ~SOCK_NONBLOCK;
    if (type == SOCK_STREAM && (!protocol || protocol == IPPROTO_TCP))
        return __result(invoke(CIEL_SYS_SOCKET, CIEL_SOCKET_STREAM, -1, flags));
    if (type == SOCK_DGRAM && (!protocol || protocol == IPPROTO_UDP))
        return __result(invoke(CIEL_SYS_SOCKET, CIEL_SOCKET_DATAGRAM, -1, flags));
    return fail(EPROTONOSUPPORT);
}

int setsockopt(int fd, int level, int option, const void *value, socklen_t length)
{
    if (!value)
        return fail(EFAULT);
    if (level != SOL_SOCKET)
        return fail(ENOPROTOOPT);
    ciel_socket_io_t io = {0};
    if (option == SO_REUSEADDR) {
        int reuse;
        if (length < sizeof(reuse))
            return fail(EINVAL);
        memcpy(&reuse, value, sizeof(reuse));
        io.size = reuse != 0;
        return request(CIEL_SOCKET_SET_REUSE, fd, &io);
    }
    if (option != SO_RCVTIMEO && option != SO_SNDTIMEO)
        return fail(ENOPROTOOPT);
    struct timeval tv;
    if (length < sizeof(tv))
        return fail(EINVAL);
    memcpy(&tv, value, sizeof(tv));
    if (tv.tv_usec < 0 || tv.tv_usec >= 1000000 || tv.tv_sec < 0 || tv.tv_sec > INT32_MAX / 1000)
        return fail(EINVAL);
    io.size = tv.tv_sec * 1000 + (tv.tv_usec + 999) / 1000;
    return request(option == SO_RCVTIMEO ? CIEL_SOCKET_SET_RX_MS : CIEL_SOCKET_SET_TX_MS, fd, &io);
}

int getsockopt(int fd, int level, int option, void *value, socklen_t *length)
{
    if (!value || !length)
        return fail(EFAULT);
    if (level != SOL_SOCKET)
        return fail(ENOPROTOOPT);
    unsigned op;
    switch (option) {
    case SO_ERROR: op = CIEL_SOCKET_ERROR; break;
    case SO_TYPE: op = CIEL_SOCKET_TYPE; break;
    case SO_ACCEPTCONN: op = CIEL_SOCKET_ACCEPTING; break;
    case SO_REUSEADDR: op = CIEL_SOCKET_GET_REUSE; break;
    case SO_RCVTIMEO: op = CIEL_SOCKET_GET_RX_MS; break;
    case SO_SNDTIMEO: op = CIEL_SOCKET_GET_TX_MS; break;
    default: return fail(ENOPROTOOPT);
    }
    int result = request(op, fd, &(ciel_socket_io_t){0});
    if (result < 0)
        return -1;
    if (option == SO_RCVTIMEO || option == SO_SNDTIMEO) {
        struct timeval tv = {result / 1000, (result % 1000) * 1000};
        if (*length > sizeof(tv))
            *length = sizeof(tv);
        memcpy(value, &tv, *length);
        return 0;
    }
    if (option == SO_ERROR && result) {
        int saved = errno;
        __result(-result);
        result = errno;
        errno = saved;
    } else if (option == SO_TYPE)
        result = result == CIEL_SOCKET_STREAM ? SOCK_STREAM : SOCK_DGRAM;
    if (*length > sizeof(result))
        *length = sizeof(result);
    memcpy(value, &result, *length);
    return 0;
}

static int to_endpoint(const struct sockaddr *address, socklen_t length, ciel_endpoint_t *ep)
{
    struct sockaddr_in in;
    if (!address || length < sizeof(in))
        return fail(EINVAL);
    memcpy(&in, address, sizeof(in));
    if (in.sin_family == AF_INET6) {
        struct sockaddr_in6 v6;
        if (length < sizeof(v6))
            return fail(EINVAL);
        memcpy(&v6, address, sizeof(v6));
        if (v6.sin6_scope_id > 1)
            return fail(EADDRNOTAVAIL);
        ep->ipv6 = 1;
        ep->port = ntohs(v6.sin6_port);
        memcpy(ep->address6.bytes, v6.sin6_addr.s6_addr, 16);
        return 0;
    }
    if (in.sin_family != AF_INET)
        return fail(EAFNOSUPPORT);
    ep->address = ntohl(in.sin_addr.s_addr);
    ep->port = ntohs(in.sin_port);
    return 0;
}

static int receive_address(int fd, unsigned op, ciel_socket_io_t *io,
                           struct sockaddr *address, socklen_t *length)
{
    if (address && !length)
        return fail(EFAULT);
    int rc = request(op, fd, io);
    if (rc >= 0 && address && io->peer.ipv6) {
        struct sockaddr_in6 in = {.sin6_family = AF_INET6, .sin6_port = htons(io->peer.port)};
        memcpy(in.sin6_addr.s6_addr, io->peer.address6.bytes, 16);
        if (in.sin6_addr.s6_addr[0] == 0xfe && (in.sin6_addr.s6_addr[1] & 0xc0) == 0x80)
            in.sin6_scope_id = 1;
        memcpy(address, &in, *length < sizeof(in) ? *length : sizeof(in));
        *length = sizeof(in);
        return rc;
    }
    if (rc >= 0 && address) {
        struct sockaddr_in in = {.sin_family = AF_INET, .sin_port = htons(io->peer.port),
                                 .sin_addr = {htonl(io->peer.address)}};
        memcpy(address, &in, *length < sizeof(in) ? *length : sizeof(in));
        *length = sizeof(in);
    }
    return rc;
}

int bind(int fd, const struct sockaddr *address, socklen_t length)
{
    ciel_socket_io_t io = {0};
    return to_endpoint(address, length, &io.peer) ? -1 : request(CIEL_SOCKET_BIND, fd, &io);
}

int connect(int fd, const struct sockaddr *address, socklen_t length)
{
    ciel_socket_io_t io = {0};
    return to_endpoint(address, length, &io.peer) ? -1 : request(CIEL_SOCKET_CONNECT, fd, &io);
}

int listen(int fd, int backlog)
{
    ciel_socket_io_t io = {.size = backlog > 0 ? (unsigned)backlog : 1};
    return request(CIEL_SOCKET_LISTEN, fd, &io);
}

int shutdown(int fd, int how)
{
    if (how != SHUT_RD && how != SHUT_WR && how != SHUT_RDWR)
        return fail(EINVAL);
    ciel_socket_io_t io = {.size = (how != SHUT_WR ? CIEL_SOCKET_STOP_READ : 0) |
                                  (how != SHUT_RD ? CIEL_SOCKET_STOP_WRITE : 0)};
    return request(CIEL_SOCKET_SHUTDOWN, fd, &io);
}

int accept(int fd, struct sockaddr *address, socklen_t *length)
{
    return receive_address(fd, CIEL_SOCKET_ACCEPT, &(ciel_socket_io_t){0}, address, length);
}

int getsockname(int fd, struct sockaddr *address, socklen_t *length)
{
    return !address ? fail(EFAULT) :
        receive_address(fd, CIEL_SOCKET_LOCAL, &(ciel_socket_io_t){0}, address, length);
}

int getpeername(int fd, struct sockaddr *address, socklen_t *length)
{
    return !address ? fail(EFAULT) :
        receive_address(fd, CIEL_SOCKET_PEER, &(ciel_socket_io_t){0}, address, length);
}

ssize_t sendto(int fd, const void *data, size_t size, int flags,
               const struct sockaddr *address, socklen_t length)
{
    if (flags & ~(MSG_DONTWAIT | MSG_NOSIGNAL))
        return fail(ENOTSUP);
    ciel_socket_io_t io = {.buffer = (void *)data, .size = size,
                           .flags = flags & MSG_DONTWAIT ? CIEL_SOCKET_NOWAIT : 0};
    if (address && to_endpoint(address, length, &io.peer))
        return -1;
    return request(CIEL_SOCKET_SEND, fd, &io);
}

ssize_t recvfrom(int fd, void *data, size_t size, int flags,
                 struct sockaddr *address, socklen_t *length)
{
    if (flags & ~(MSG_DONTWAIT | MSG_PEEK))
        return fail(ENOTSUP);
    ciel_socket_io_t io = {.buffer = data, .size = size,
                           .flags = (flags & MSG_DONTWAIT ? CIEL_SOCKET_NOWAIT : 0) |
                                    (flags & MSG_PEEK ? CIEL_SOCKET_PEEK : 0)};
    return receive_address(fd, CIEL_SOCKET_RECEIVE, &io, address, length);
}

ssize_t send(int fd, const void *data, size_t size, int flags)
{
    return sendto(fd, data, size, flags, NULL, 0);
}

ssize_t recv(int fd, void *data, size_t size, int flags)
{
    return recvfrom(fd, data, size, flags, NULL, NULL);
}
