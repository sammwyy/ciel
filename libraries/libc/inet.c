#include <arpa/inet.h>
#include <ctype.h>
#include <netdb.h>
#include <stdlib.h>
#include <string.h>
#include <ciel/settings.h>
#include "internal.h"

uint16_t htons(uint16_t n) { return __builtin_bswap16(n); }
uint16_t ntohs(uint16_t n) { return htons(n); }
uint32_t htonl(uint32_t n) { return __builtin_bswap32(n); }
uint32_t ntohl(uint32_t n) { return htonl(n); }

int inet_pton(int family, const char *src, void *dst)
{
    if (family != AF_INET) {
        errno = EAFNOSUPPORT;
        return -1;
    }
    uint8_t bytes[4];
    for (int i = 0; i < 4; i++) {
        if (!isdigit(*src) || (*src == '0' && isdigit(src[1])))
            return 0;
        unsigned n = 0;
        while (isdigit(*src)) {
            n = n * 10 + *src++ - '0';
            if (n > 255)
                return 0;
        }
        bytes[i] = n;
        if (*src++ != (i < 3 ? '.' : 0))
            return 0;
    }
    memcpy(dst, bytes, sizeof(bytes));
    return 1;
}

in_addr_t inet_addr(const char *src)
{
    in_addr_t address;
    return inet_pton(AF_INET, src, &address) == 1 ? address : INADDR_NONE;
}

const char *inet_ntop(int family, const void *src, char *dst, socklen_t size)
{
    if (family != AF_INET) {
        errno = EAFNOSUPPORT;
        return NULL;
    }
    const uint8_t *bytes = src;
    char buf[INET_ADDRSTRLEN];
    unsigned n = 0;
    for (int i = 0; i < 4; i++) {
        unsigned v = bytes[i];
        if (i)
            buf[n++] = '.';
        if (v >= 100)
            buf[n++] = '0' + v / 100;
        if (v >= 10)
            buf[n++] = '0' + v / 10 % 10;
        buf[n++] = '0' + v % 10;
    }
    if (n >= size) {
        errno = ENOSPC;
        return NULL;
    }
    buf[n] = 0;
    return memcpy(dst, buf, n + 1);
}

static int resolve(const char *host, int flags, struct in_addr *out)
{
    if (!host) {
        out->s_addr = htonl(flags & AI_PASSIVE ? INADDR_ANY : INADDR_LOOPBACK);
        return 0;
    }
    if (inet_pton(AF_INET, host, out))
        return 0;
    if (!*host || (flags & AI_NUMERICHOST))
        return EAI_NONAME;
    if (!strcmp(host, "localhost")) {
        out->s_addr = htonl(INADDR_LOOPBACK);
        return 0;
    }
    ciel_dns_probe_t probe;
    if (strlcpy(probe.host, host, sizeof(probe.host)) >= sizeof(probe.host))
        return EAI_NONAME;
    if (invoke(CIEL_SYS_IOCTL, 0, CIEL_IOCTL_NET_DNS, (uintptr_t)&probe))
        return EAI_AGAIN;
    out->s_addr = htonl(probe.address);
    return 0;
}

void freeaddrinfo(struct addrinfo *list)
{
    while (list) {
        struct addrinfo *next = list->ai_next;
        free(list);
        list = next;
    }
}

int getaddrinfo(const char *host, const char *service, const struct addrinfo *hints,
                struct addrinfo **out)
{
    *out = NULL;
    if (!host && !service)
        return EAI_NONAME;
    int flags = hints ? hints->ai_flags : 0;
    int type = hints ? hints->ai_socktype : 0;
    int protocol = hints ? hints->ai_protocol : 0;
    if (flags & ~(AI_PASSIVE | AI_NUMERICHOST | AI_NUMERICSERV))
        return EAI_BADFLAGS;
    if (hints && hints->ai_family && hints->ai_family != AF_INET)
        return EAI_FAMILY;
    if (type && type != SOCK_STREAM && type != SOCK_DGRAM)
        return EAI_SOCKTYPE;
    unsigned port = 0;
    if (service) {
        if (!(flags & AI_NUMERICSERV) && (!strcmp(service, "http") || !strcmp(service, "https"))) {
            if (type == SOCK_DGRAM)
                return EAI_SERVICE;
            type = SOCK_STREAM;
            port = service[4] ? 443 : 80;
        } else {
            if (!*service)
                return EAI_SERVICE;
            for (; *service; service++)
                if (!isdigit(*service) || (port = port * 10 + *service - '0') > 65535)
                    return flags & AI_NUMERICSERV ? EAI_NONAME : EAI_SERVICE;
        }
    }
    struct sockaddr_in address = {.sin_family = AF_INET, .sin_port = htons(port)};
    int error = resolve(host, flags, &address.sin_addr);
    if (error)
        return error;
    struct addrinfo **tail = out;
    for (int kind = SOCK_STREAM; kind <= SOCK_DGRAM; kind++) {
        int proto = kind == SOCK_STREAM ? IPPROTO_TCP : IPPROTO_UDP;
        if ((type && kind != type) || (protocol && protocol != proto))
            continue;
        struct addrinfo *info = calloc(1, sizeof(*info) + sizeof(address));
        if (!info) {
            freeaddrinfo(*out);
            *out = NULL;
            return EAI_MEMORY;
        }
        info->ai_family = AF_INET;
        info->ai_socktype = kind;
        info->ai_protocol = proto;
        info->ai_addrlen = sizeof(address);
        info->ai_addr = (struct sockaddr *)(info + 1);
        memcpy(info->ai_addr, &address, sizeof(address));
        *tail = info;
        tail = &info->ai_next;
    }
    return *out ? 0 : EAI_SERVICE;
}

const char *gai_strerror(int error)
{
    switch (error) {
    case 0: return "Success";
    case EAI_BADFLAGS: return "Invalid address flags";
    case EAI_FAMILY: return "Unsupported address family";
    case EAI_SOCKTYPE: return "Unsupported socket type";
    case EAI_SERVICE: return "Unknown or incompatible service";
    case EAI_NONAME: return "Unknown host or service";
    case EAI_AGAIN: return "Name resolution failed";
    case EAI_MEMORY: return "Out of memory";
    default: return "Unknown resolver error";
    }
}
