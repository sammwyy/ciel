#pragma once
#include <netinet/in.h>

int inet_pton(int family, const char *src, void *dst);
const char *inet_ntop(int family, const void *src, char *dst, socklen_t size);
in_addr_t inet_addr(const char *src);
