#pragma once

#ifdef __cplusplus
extern "C" {
#endif
/* host:port or [IPv6]:port; returns a socket descriptor or a Ciel error.
 * Transfers can be short and return -1 with errno on failure. */
int ciel_stream_dial(const char *endpoint);
int ciel_stream_receive(int fd, void *data, unsigned size);
int ciel_stream_transmit(int fd, const void *data, unsigned size);
void ciel_stream_disconnect(int fd);
#ifdef __cplusplus
}
#endif
