#include <arpa/inet.h>
#include <errno.h>
#include <netdb.h>
#include <string.h>
#include <sys/time.h>
#include <unistd.h>
#include <ciel/errors.h>
#include <ciel/transport.h>

static int dial(const char *host, const char *port, int family, int flags)
{
    struct addrinfo hints = {.ai_family = family, .ai_socktype = SOCK_STREAM,
                             .ai_flags = flags | AI_NUMERICSERV};
    struct addrinfo *info;
    if (getaddrinfo(host, port, &hints, &info))
        return CIEL_ERR_UNREACHABLE;
    int fd = socket(family, SOCK_STREAM, 0);
    if (fd < 0) {
        freeaddrinfo(info);
        return CIEL_ERR_NO_DESCRIPTORS;
    }
    struct timeval timeout = {.tv_sec = 5};
    int failed = setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)) ||
                 setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout));
    if (!failed) {
        /* First use may still be probing the SLAAC address. */
        for (unsigned tries = 0;; tries++) {
            failed = connect(fd, info->ai_addr, info->ai_addrlen);
            if (!failed || family != AF_INET6 || errno != ENETUNREACH || tries == 25 ||
                usleep(100000))
                break;
        }
    }
    freeaddrinfo(info);
    if (!failed)
        return fd;
    close(fd);
    return CIEL_ERR_UNREACHABLE;
}

int ciel_stream_dial(const char *endpoint)
{
    char name[128];
    if (strlcpy(name, endpoint, sizeof(name)) >= sizeof(name))
        return CIEL_ERR_INVALID;
    char *port = strrchr(name, ':');
    if (!port || port == name || !port[1])
        return CIEL_ERR_INVALID;
    *port++ = 0;
    if (name[0] == '[') {
        if (port[-2] != ']')
            return CIEL_ERR_INVALID;
        port[-2] = 0;
        return dial(name + 1, port, AF_INET6, AI_NUMERICHOST);
    }
    if (strchr(name, ':'))
        return CIEL_ERR_INVALID;
    struct in_addr numeric;
    if (inet_pton(AF_INET, name, &numeric) == 1)
        return dial(name, port, AF_INET, AI_NUMERICHOST);
    int fd = dial(name, port, AF_INET, 0);
    return fd == CIEL_ERR_UNREACHABLE ? dial(name, port, AF_INET6, 0) : fd;
}

int ciel_stream_receive(int fd, void *data, unsigned size) { return recv(fd, data, size, 0); }
int ciel_stream_transmit(int fd, const void *data, unsigned size) { return send(fd, data, size, MSG_NOSIGNAL); }
void ciel_stream_disconnect(int fd) { close(fd); }
