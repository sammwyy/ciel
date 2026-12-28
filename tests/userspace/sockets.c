#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>
#include <ciel/api.h>

static const char bytes[] = "one\0two";
static int family = AF_INET;

static int ready(int fd)
{
    struct pollfd p = {fd, POLLIN, 0};
    return poll(&p, 1, 4000) == 1 && (p.revents & POLLIN);
}

static int option(int fd, int name)
{
    int value = -1;
    socklen_t size = sizeof(value);
    return getsockopt(fd, SOL_SOCKET, name, &value, &size) || size != sizeof(value) ? -1 : value;
}

static int connect_async(int fd, const struct addrinfo *address, int expected)
{
    struct pollfd p = {fd, POLLOUT, 0};
    if (connect(fd, address->ai_addr, address->ai_addrlen) != -1 || errno != EINPROGRESS ||
        poll(&p, 1, 4000) != 1 || !(p.revents & (expected ? POLLERR : POLLOUT)) ||
        option(fd, SO_ERROR) != expected || option(fd, SO_ERROR))
        return -1;
    return 0;
}

static int routed(int only6)
{
    ciel_net_settings_t config = {.address = 0xc0000202, .netmask = 0xffffff00, .dns = 0xc0000201};
    int fd = socket(AF_INET6, SOCK_DGRAM, 0);
    if (fd < 0 || (!only6 && ciel_ioctl(0, CIEL_IOCTL_NET_MANUAL, (uintptr_t)&config)))
        return 60;
    struct addrinfo hints = {.ai_family = AF_INET6, .ai_socktype = SOCK_DGRAM}, *info;
    if (getaddrinfo("echo.test", "4268", &hints, &info))
        return 61;
    int rc;
    for (unsigned i = 0; (rc = connect(fd, info->ai_addr, info->ai_addrlen)) && i < 80; i++) {
        if (errno != ENETUNREACH)
            return 62;
        usleep(50000);
    }
    char reply[8];
    if (rc || send(fd, bytes, sizeof(bytes), 0) != sizeof(bytes) || !ready(fd) ||
        recv(fd, reply, sizeof(reply), 0) != sizeof(reply) || memcmp(bytes, reply, sizeof(reply)))
        return 63;
    close(fd);
    fd = socket(AF_INET6, SOCK_STREAM, 0);
    if (fd < 0 || connect(fd, info->ai_addr, info->ai_addrlen))
        return 64;
    freeaddrinfo(info);
    char block[4096];
    for (unsigned i = 0; i < sizeof(block); i++)
        block[i] = i % 251;
    if (write(fd, block, sizeof(block)) != sizeof(block) || shutdown(fd, SHUT_WR) ||
        !ready(fd) || read(fd, reply, sizeof(reply)) != sizeof(reply) ||
        memcmp(reply, "abcdefgh", 8) || read(fd, reply, 1) != 0)
        return 65;
    return close(fd);
}

static int pressure(void)
{
    struct sockaddr_in addr = {.sin_family = AF_INET, .sin_addr = {htonl(INADDR_LOOPBACK)}};
    struct sockaddr *sa = (struct sockaddr *)&addr;
    socklen_t len = sizeof(addr);
    int server = socket(AF_INET, SOCK_STREAM, 0), client = socket(AF_INET, SOCK_STREAM, 0);
    int one = 1;
    struct timeval tv = {0, 200000}, actual;
    if (setsockopt(server, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one)) ||
        setsockopt(server, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv)) ||
        bind(server, sa, len) || getsockname(server, sa, &len) || listen(server, 1) ||
        connect(client, sa, len))
        return 40;
    int peer = accept(server, NULL, NULL);
    int replacement = socket(AF_INET, SOCK_STREAM, 0);
    if (peer < 0 || setsockopt(replacement, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one)) ||
        bind(replacement, sa, len) != -1 || errno != EADDRINUSE || close(server) ||
        bind(replacement, sa, len) || listen(replacement, 1))
        return 41;
    char block[1024];
    struct timespec before, after;
    len = sizeof(actual);
    if (getsockopt(peer, SOL_SOCKET, SO_RCVTIMEO, &actual, &len) || actual.tv_usec != tv.tv_usec ||
        clock_gettime(CLOCK_MONOTONIC, &before) || read(peer, block, 1) != -1 || errno != EAGAIN ||
        clock_gettime(CLOCK_MONOTONIC, &after) ||
        (after.tv_sec - before.tv_sec) * 1000000000LL + after.tv_nsec - before.tv_nsec < 190000000)
        return 42;
    if (setsockopt(client, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv)))
        return 43;
    unsigned sent = 0;
    for (; sent < 32; sent++) {
        memset(block, sent, sizeof(block));
        int n = write(client, block, sizeof(block));
        if (n < 0 && errno == EAGAIN)
            break;
        if (n != sizeof(block))
            return 44;
    }
    if (!sent || sent == 32 || shutdown(client, SHUT_WR))
        return 45;
    for (unsigned i = 0; i < sent * sizeof(block);) {
        int n = recv(peer, block, 317, 0);
        if (n <= 0)
            return 46;
        for (int j = 0; j < n; j++, i++)
            if (block[j] != (char)(i / sizeof(block)))
                return 47;
    }
    if (read(peer, block, 1))
        return 48;
    return close(client) || close(peer) || close(replacement);
}

static int serve(int fd, int stream, int wait_eof)
{
    union { struct sockaddr_in v4; struct sockaddr_in6 v6; } peer;
    socklen_t len = sizeof(peer);
    struct sockaddr *addr = (struct sockaddr *)&peer;
    char buf[32];
    if (!ready(fd))
        return 20;
    if (stream) {
        fd = accept(fd, addr, &len);
        if (fd < 0 || !ready(fd))
            return 21;
    }
    if (recvfrom(fd, buf, 3, MSG_PEEK, addr, &len) != 3 || memcmp(bytes, buf, 3) ||
        addr->sa_family != family || (family == AF_INET ?
        len != sizeof(peer.v4) || !peer.v4.sin_port :
        len != sizeof(peer.v6) || !peer.v6.sin6_port || memcmp(&peer.v6.sin6_addr, &in6addr_loopback, 16)))
        return 22;
    if (read(fd, buf, sizeof(buf)) != sizeof(bytes) || memcmp(buf, bytes, sizeof(bytes)))
        return 23;
    if (stream) {
        if (wait_eof && read(fd, buf + sizeof(bytes), 1) != 0)
            return 26;
        if (write(fd, buf, sizeof(bytes)) != sizeof(bytes) || close(fd))
            return 24;
    } else if (sendto(fd, buf, sizeof(bytes), 0, addr, len) != sizeof(bytes))
        return 25;
    return 0;
}

static void *worker(void *arg)
{
    return (void *)(uintptr_t)serve(*(int *)arg, 1, 1);
}

int main(int argc, char **argv)
{
    if (argc == 2 && !strcmp(argv[1], "routed"))
        return routed(0);
    if (argc == 2 && !strcmp(argv[1], "only6"))
        return routed(1);
    if (argc == 2 && !strcmp(argv[1], "pressure"))
        return pressure();
    struct addrinfo *info, hints = {.ai_family = AF_INET, .ai_flags = AI_NUMERICHOST};
    struct in_addr ip;
    char buf[32];
    if (inet_pton(AF_INET, "10..0.1", &ip) || inet_pton(AF_INET, "1.1.1.256", &ip) ||
        inet_pton(AF_INET, "192.0.2.1", &ip) != 1 || ntohl(ip.s_addr) != 0xc0000201u ||
        !inet_ntop(AF_INET, &ip, buf, sizeof(buf)) || strcmp(buf, "192.0.2.1") ||
        getaddrinfo("localhost", "80", &hints, &info) != EAI_NONAME)
        return 1;
    if (argc > 1 && (!strcmp(argv[1], "tcp6") || !strcmp(argv[1], "udp6"))) {
        family = hints.ai_family = AF_INET6;
        struct in6_addr address;
        char text[INET6_ADDRSTRLEN];
        if (inet_pton(AF_INET6, "1::2::3", &address) || inet_pton(AF_INET6, "1:2:3:4:5:6:7:8::", &address) ||
            inet_pton(AF_INET6, "2001:0DB8:0:0:1:0:0:1", &address) != 1 ||
            !inet_ntop(AF_INET6, &address, text, sizeof(text)) || strcmp(text, "2001:db8::1:0:0:1") ||
            inet_pton(AF_INET6, "::ffff:192.0.2.5", &address) != 1 ||
            !inet_ntop(AF_INET6, &address, text, sizeof(text)) || strcmp(text, "::ffff:192.0.2.5"))
            return 50;
        struct sockaddr_in6 global = {.sin6_family = AF_INET6, .sin6_port = htons(80)};
        int probe = socket(AF_INET6, SOCK_DGRAM, 0);
        if (probe < 0 || inet_pton(AF_INET6, "2001:db8::1", &global.sin6_addr) != 1 ||
            connect(probe, (struct sockaddr *)&global, sizeof(global)) != -1 ||
            errno != ENETUNREACH || close(probe))
            return 51;
    }
    int stream = argc > 1 && (!strcmp(argv[1], "tcp") || !strcmp(argv[1], "tcp6"));
    int type = stream ? SOCK_STREAM : SOCK_DGRAM;
    int external = argc > 2;
    if (external && strcmp(argv[2], "lan")) {
        hints.ai_socktype = type;
        if (getaddrinfo(family == AF_INET ? "10.0.2.2" : "fe80::1", argv[2], &hints, &info))
            return 30;
        int s = socket(family, type, 0);
        if (s < 0 || connect(s, info->ai_addr, info->ai_addrlen))
            return 31;
        freeaddrinfo(info);
        if (send(s, bytes, sizeof(bytes), 0) != sizeof(bytes) ||
            (stream && shutdown(s, SHUT_WR)) || !ready(s) ||
            recv(s, buf, sizeof(buf), 0) != sizeof(bytes) || memcmp(bytes, buf, sizeof(bytes)))
            return 32;
        return close(s);
    }
    hints.ai_flags = AI_PASSIVE;
    hints.ai_socktype = type;
    if (getaddrinfo(external ? NULL : "localhost", external ? "4268" : "0", &hints, &info))
        return 2;
    int fd = socket(info->ai_family, type, info->ai_protocol);
    int client = socket(family, type, 0);
    struct stat st;
    if (fd < 0 || client < 0 || fstat(fd, &st) || !S_ISSOCK(st.st_mode) ||
        bind(fd, info->ai_addr, info->ai_addrlen) ||
        getsockname(fd, info->ai_addr, &info->ai_addrlen) ||
        !bind(client, info->ai_addr, info->ai_addrlen) || errno != EADDRINUSE)
        return 3;
    if (stream && !external) {
        int refused = socket(family, SOCK_STREAM | SOCK_NONBLOCK, 0);
        if (refused < 0 || option(refused, SO_TYPE) != SOCK_STREAM ||
            connect_async(refused, info, ECONNREFUSED) || close(refused))
            return 12;
    }
    if (stream && (listen(fd, 2) || option(fd, SO_ACCEPTCONN) != 1))
        return 4;
    if (external) {
        puts("socket ready");
        return serve(fd, stream, 0);
    }
    int alias = dup(client);
    if (alias < 0 || fcntl(alias, F_SETFL, O_NONBLOCK) ||
        fcntl(client, F_GETFL) != (O_RDWR | O_NONBLOCK) || fcntl(fd, F_SETFL, O_NONBLOCK))
        return 13;
    if (stream && (accept(fd, NULL, NULL) != -1 || errno != EAGAIN))
        return 14;
    if (!stream && (read(fd, buf, 1) != -1 || errno != EAGAIN))
        return 15;
    pthread_t thread;
    if (stream && pthread_create(&thread, NULL, worker, &fd))
        return 5;
    if (stream ? connect_async(client, info, 0) : connect(client, info->ai_addr, info->ai_addrlen))
        return 6;
    freeaddrinfo(info);
    if (recv(client, buf, 1, 0) != -1 || errno != EAGAIN || fcntl(client, F_SETFL, 0) ||
        close(client) || recv(alias, buf, 1, MSG_DONTWAIT) != -1 || errno != EAGAIN ||
        send(alias, bytes, sizeof(bytes), 0) != sizeof(bytes))
        return 7;
    if (stream) {
        if (shutdown(alias, SHUT_WR) || send(alias, bytes, 1, MSG_NOSIGNAL) != -1 || errno != EPIPE)
            return 16;
        void *result;
        if (pthread_join(thread, &result) || result)
            return 8;
    } else {
        int rc = serve(fd, 0, 0);
        if (rc)
            return rc;
    }
    if (!ready(alias) || recv(alias, buf, sizeof(buf), 0) != sizeof(bytes) ||
        memcmp(buf, bytes, sizeof(bytes)))
        return 9;
    if (stream && read(alias, buf, 1) != 0)
        return 10;
    if (!stream && (send(alias, NULL, 0, 0) || !ready(fd) || read(fd, buf, 1)))
        return 11;
    return close(fd) || close(alias);
}
