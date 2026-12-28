#pragma once
#include <netinet/in.h>

struct addrinfo {
    int ai_flags, ai_family, ai_socktype, ai_protocol;
    socklen_t ai_addrlen;
    struct sockaddr *ai_addr;
    char *ai_canonname;
    struct addrinfo *ai_next;
};

#define AI_PASSIVE 1
#define AI_NUMERICHOST 2
#define AI_NUMERICSERV 4
#define EAI_BADFLAGS 1
#define EAI_FAMILY 2
#define EAI_SOCKTYPE 3
#define EAI_SERVICE 4
#define EAI_NONAME 5
#define EAI_AGAIN 6
#define EAI_MEMORY 7

int getaddrinfo(const char *host, const char *service, const struct addrinfo *hints,
                struct addrinfo **out);
void freeaddrinfo(struct addrinfo *list);
const char *gai_strerror(int error);
