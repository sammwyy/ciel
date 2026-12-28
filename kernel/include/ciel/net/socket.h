#pragma once
#include <ciel/fs/vfs.h>
#include <uapi/ciel/socket.h>

bool net_is_socket(const file_t *file);
unsigned net_socket_bytes(file_t *file, unsigned op, unsigned size);
unsigned net_socket_timeout(file_t *file, unsigned op);
int net_socket_open(file_t **out, bool datagram, bool ipv6);
int net_socket_ready(file_t *file, unsigned events);
int net_socket_request(file_t *file, unsigned op, ciel_socket_io_t *io, file_t **accepted);
void process_socket_changed(file_t *file);
