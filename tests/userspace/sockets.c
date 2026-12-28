#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static const char bytes[] = "one\0two";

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

static int serve(int fd, int stream, int wait_eof)
{
    struct sockaddr_in peer;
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
        len != sizeof(peer) || peer.sin_family != AF_INET || !peer.sin_port)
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
    struct addrinfo *info, hints = {.ai_family = AF_INET, .ai_flags = AI_NUMERICHOST};
    struct in_addr ip;
    char buf[32];
    if (inet_pton(AF_INET, "10..0.1", &ip) || inet_pton(AF_INET, "1.1.1.256", &ip) ||
        inet_pton(AF_INET, "192.0.2.1", &ip) != 1 || ntohl(ip.s_addr) != 0xc0000201u ||
        !inet_ntop(AF_INET, &ip, buf, sizeof(buf)) || strcmp(buf, "192.0.2.1") ||
        getaddrinfo("localhost", "80", &hints, &info) != EAI_NONAME)
        return 1;
    int stream = argc > 1 && !strcmp(argv[1], "tcp");
    int type = stream ? SOCK_STREAM : SOCK_DGRAM;
    int external = argc > 2;
    if (external && strcmp(argv[2], "lan")) {
        hints.ai_socktype = type;
        if (getaddrinfo("10.0.2.2", argv[2], &hints, &info))
            return 30;
        int s = socket(AF_INET, type, 0);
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
    int client = socket(AF_INET, type, 0);
    struct stat st;
    if (fd < 0 || client < 0 || fstat(fd, &st) || !S_ISSOCK(st.st_mode) ||
        bind(fd, info->ai_addr, info->ai_addrlen) ||
        getsockname(fd, info->ai_addr, &info->ai_addrlen) ||
        !bind(client, info->ai_addr, info->ai_addrlen) || errno != EADDRINUSE)
        return 3;
    if (stream && !external) {
        int refused = socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK, 0);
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
