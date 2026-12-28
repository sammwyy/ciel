#pragma once

typedef unsigned long nfds_t;
struct pollfd {
    int fd;
    short events, revents;
};
#define POLLIN 1
#define POLLOUT 2
#define POLLHUP 4
#define POLLNVAL 64
#define POLLERR 128
int poll(struct pollfd *fds, nfds_t count, int timeout);
