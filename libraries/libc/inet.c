#include <arpa/inet.h>
#include <ctype.h>
#include <netdb.h>
#include <stdlib.h>
#include <string.h>
#include <ciel/settings.h>
#include "internal.h"

const struct in6_addr in6addr_any = IN6ADDR_ANY_INIT;
const struct in6_addr in6addr_loopback = IN6ADDR_LOOPBACK_INIT;

uint16_t htons(uint16_t n) { return __builtin_bswap16(n); }
uint16_t ntohs(uint16_t n) { return htons(n); }
uint32_t htonl(uint32_t n) { return __builtin_bswap32(n); }
uint32_t ntohl(uint32_t n) { return htonl(n); }

static int parse6(const char *s, void *dst)
{
    uint8_t bytes[16] = {0};
    unsigned used = 0, gap = 17;
    if (*s == ':') {
        if (*++s != ':')
            return 0;
        gap = 0;
        s++;
    }
    while (*s) {
        if (used >= 16 || !isxdigit(*s))
            return 0;
        const char *start = s;
        unsigned part = 0;
        while (isxdigit(*s)) {
            if (s - start == 4)
                return 0;
            part = part * 16 + (isdigit(*s) ? *s - '0' : tolower(*s) - 'a' + 10);
            s++;
        }
        if (*s == '.') {
            if (used > 12 || !inet_pton(AF_INET, start, bytes + used))
                return 0;
            used += 4;
            break;
        }
        bytes[used++] = part >> 8;
        bytes[used++] = part;
        if (!*s)
            break;
        if (*s++ != ':' || !*s)
            return 0;
        if (*s == ':') {
            if (gap != 17)
                return 0;
            gap = used;
            s++;
        }
    }
    if (gap != 17 && used < 16) {
        memmove(bytes + gap + 16 - used, bytes + gap, used - gap);
        memset(bytes + gap, 0, 16 - used);
    } else if (used != 16 || gap != 17)
        return 0;
    memcpy(dst, bytes, sizeof(bytes));
    return 1;
}

int inet_pton(int family, const char *src, void *dst)
{
    if (family == AF_INET6)
        return parse6(src, dst);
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

static const char *format6(const uint8_t *bytes, char *dst, socklen_t size)
{
    char text[INET6_ADDRSTRLEN], *out = text;
    unsigned start = 8, length = 1, run = 0;
    for (unsigned i = 0; i < 8; i++) {
        run = bytes[2*i] || bytes[2*i+1] ? 0 : run + 1;
        if (run > length) {
            length = run;
            start = i + 1 - run;
        }
    }
    for (unsigned i = 0; i < 8;) {
        if (i == start) {
            *out++ = ':';
            *out++ = ':';
            i += length;
            continue;
        }
        if (out != text && out[-1] != ':')
            *out++ = ':';
        if (i == 6 && !start && length == 5 && bytes[10] == 255 && bytes[11] == 255) {
            inet_ntop(AF_INET, bytes + 12, out, INET_ADDRSTRLEN);
            out += strlen(out);
            break;
        }
        unsigned value = bytes[2*i] * 256u + bytes[2*i+1];
        for (int shift = 12; shift >= 0; shift -= 4)
            if (!shift || (value >> shift))
                *out++ = "0123456789abcdef"[(value >> shift) & 15];
        i++;
    }
    if ((size_t)(out - text) >= size) {
        errno = ENOSPC;
        return NULL;
    }
    *out = 0;
    return memcpy(dst, text, out - text + 1);
}

const char *inet_ntop(int family, const void *src, char *dst, socklen_t size)
{
    if (family == AF_INET6)
        return format6(src, dst, size);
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
    int family = hints ? hints->ai_family : AF_UNSPEC;
    if (family && family != AF_INET && family != AF_INET6)
        return EAI_FAMILY;
    if (!family)
        family = host && strchr(host, ':') ? AF_INET6 : AF_INET;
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
    union { struct sockaddr_in v4; struct sockaddr_in6 v6; } address = {0};
    size_t bytes = family == AF_INET ? sizeof(address.v4) : sizeof(address.v6);
    if (family == AF_INET6) {
        address.v6.sin6_family = family;
        address.v6.sin6_port = htons(port);
        if (!host)
            address.v6.sin6_addr = flags & AI_PASSIVE ? in6addr_any : in6addr_loopback;
        else if (!(flags & AI_NUMERICHOST) && !strcmp(host, "localhost"))
            address.v6.sin6_addr = in6addr_loopback;
        else if (!parse6(host, &address.v6.sin6_addr)) {
            ciel_dns6_probe_t probe;
            if ((flags & AI_NUMERICHOST) || !*host || strchr(host, ':') ||
                strlcpy(probe.host, host, sizeof(probe.host)) >= sizeof(probe.host))
                return EAI_NONAME;
            if (invoke(CIEL_SYS_IOCTL, 0, CIEL_IOCTL_NET_DNS6, (uintptr_t)&probe))
                return EAI_AGAIN;
            memcpy(address.v6.sin6_addr.s6_addr, probe.address, 16);
        }
    } else {
        address.v4.sin_family = family;
        address.v4.sin_port = htons(port);
        int error = resolve(host, flags, &address.v4.sin_addr);
        if (error)
            return error;
    }
    struct addrinfo **tail = out;
    for (int kind = SOCK_STREAM; kind <= SOCK_DGRAM; kind++) {
        int proto = kind == SOCK_STREAM ? IPPROTO_TCP : IPPROTO_UDP;
        if ((type && kind != type) || (protocol && protocol != proto))
            continue;
        struct addrinfo *info = calloc(1, sizeof(*info) + bytes);
        if (!info) {
            freeaddrinfo(*out);
            *out = NULL;
            return EAI_MEMORY;
        }
        info->ai_family = family;
        info->ai_socktype = kind;
        info->ai_protocol = proto;
        info->ai_addrlen = bytes;
        info->ai_addr = (struct sockaddr *)(info + 1);
        memcpy(info->ai_addr, &address, bytes);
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
