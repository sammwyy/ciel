#include <netinet/in.h>
#include <string.h>
#include <ciel/socket.h>
#include "internal.h"

static int fail(int code)
{
    errno = code;
    return -1;
}

static int request(unsigned op, int fd, ciel_socket_io_t *io)
{
    return __result(invoke(CIEL_SYS_SOCKET, op, fd, (uintptr_t)io));
}

int socket(int family, int type, int protocol)
{
    if (family != AF_INET)
        return fail(EAFNOSUPPORT);
    if (type == SOCK_STREAM && (!protocol || protocol == IPPROTO_TCP))
        return request(CIEL_SOCKET_STREAM, -1, NULL);
    if (type == SOCK_DGRAM && (!protocol || protocol == IPPROTO_UDP))
        return request(CIEL_SOCKET_DATAGRAM, -1, NULL);
    return fail(EPROTONOSUPPORT);
}

static int to_endpoint(const struct sockaddr *address, socklen_t length, ciel_endpoint_t *ep)
{
    struct sockaddr_in in;
    if (!address || length < sizeof(in))
        return fail(EINVAL);
    memcpy(&in, address, sizeof(in));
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
