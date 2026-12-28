#pragma once

int tls_dial(const char *endpoint);
int tls_receive(int fd, void *data, unsigned size);
int tls_transmit(int fd, const void *data, unsigned size);
void tls_disconnect(int fd);
