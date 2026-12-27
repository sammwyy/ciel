#include <ciel/api.h>
#include "invoke.h"

int ciel_pipe(int pair[2]) { return invoke(CIEL_SYS_PAIR, (unsigned)pair, CIEL_PAIR_PIPE, 0); }
int ciel_pty(int pair[2]) { return invoke(CIEL_SYS_PAIR, (unsigned)pair, CIEL_PAIR_PTY, 0); }
int ciel_channel_create(int pair[2])
{
    return invoke(CIEL_SYS_PAIR, (unsigned)pair, CIEL_PAIR_MESSAGES, 0);
}
int ciel_message_send(int endpoint, const ciel_message_t *message)
{
    return invoke(CIEL_SYS_MESSAGE_SEND, endpoint, (unsigned)message, 0);
}
int ciel_message_receive(int endpoint, ciel_message_t *message)
{
    return invoke(CIEL_SYS_MESSAGE_RECEIVE, endpoint, (unsigned)message, 0);
}
int ciel_shared_create(unsigned bytes)
{
    return invoke(CIEL_SYS_SHARED_CREATE, bytes, 0, 0);
}
int ciel_shared_readonly(int fd)
{
    return invoke(CIEL_SYS_SHARED_READONLY, fd, 0, 0);
}
int ciel_shared_size(int fd)
{
    return invoke(CIEL_SYS_SHARED_SIZE, fd, 0, 0);
}
int ciel_process_memory(unsigned pid, ciel_memory_info_t *info)
{
    return invoke(CIEL_SYS_PROCESS_MEMORY, pid, (unsigned)info, 0);
}
void *ciel_shared_map(int fd, unsigned access)
{
    return (void *)invoke(CIEL_SYS_SHARED_MAP, fd, access, 0);
}
int ciel_shared_unmap(void *base)
{
    return invoke(CIEL_SYS_SHARED_UNMAP, (unsigned)base, 0, 0);
}
int ciel_dup(int from, int to) { return invoke(CIEL_SYS_DUP, from, to, 0); }
int ciel_tty(int fd, unsigned op, unsigned value) { return invoke(CIEL_SYS_TTY, fd, op, value); }
int ciel_job(unsigned op, int group) { return invoke(CIEL_SYS_JOB, op, group, 0); }
int ciel_wait_poll(int pid, int *status)
{
    return invoke(CIEL_SYS_WAIT_POLL, pid, (unsigned)status, 0);
}
int ciel_wait_many(ciel_wait_item_t *items, unsigned count, int timeout_ms)
{
    return invoke(CIEL_SYS_WAIT_MANY, (unsigned)items, count, timeout_ms);
}
int ciel_environment(char *block, unsigned length, int set)
{
    return invoke(CIEL_SYS_ENV, (unsigned)block, length, set);
}
int ciel_session(unsigned action, unsigned value)
{
    return invoke(CIEL_SYS_SESSION, action, value, 0);
}
int ciel_account(unsigned index, ciel_user_t *user)
{
    return invoke(CIEL_SYS_ACCOUNT, index, (unsigned)user, 0);
}

int ciel_fs_action(unsigned action, const char *path, const char *other)
{
    return invoke(CIEL_SYS_FS_ACTION, action, (unsigned)path, (unsigned)other);
}
int ciel_symlink(const char *target, const char *path)
{
    return ciel_fs_action(CIEL_FS_SYMLINK, path, target);
}
int ciel_readlink(const char *path, char *target, unsigned capacity)
{
    return invoke4(CIEL_SYS_FS_ACTION, CIEL_FS_READLINK, (unsigned)path, (unsigned)target, capacity);
}
int ciel_network(unsigned action, const char *host, const char *path, char response[2048])
{
    return invoke4(CIEL_SYS_NETWORK, action, (unsigned)host, (unsigned)path, (unsigned)response);
}
int ciel_tcp_connect(const char *host_port)
{
    return ciel_tcp_dial(0, host_port);
}
int ciel_tcp_send(const void *bytes, unsigned length)
{
    return ciel_tcp_write(0, bytes, length);
}
int ciel_tcp_dial(unsigned channel, const char *host_port)
{
    if (channel >= CIEL_TCP_CHANNELS)
        return CIEL_ERR_INVALID;
    return invoke(CIEL_SYS_NETWORK, CIEL_NET_CONNECT | (channel << CIEL_NET_CHANNEL_SHIFT),
                  (unsigned)host_port, 0);
}
int ciel_tcp_write(unsigned channel, const void *bytes, unsigned length)
{
    if (channel >= CIEL_TCP_CHANNELS)
        return CIEL_ERR_INVALID;
    return invoke(CIEL_SYS_NETWORK, CIEL_NET_SEND | (channel << CIEL_NET_CHANNEL_SHIFT), (unsigned)bytes,
                  length > CIEL_TCP_CHUNK ? CIEL_TCP_CHUNK : length);
}
int ciel_tcp_read(unsigned channel, void *block)
{
    if (channel >= CIEL_TCP_CHANNELS)
        return CIEL_ERR_INVALID;
    return ciel_network(CIEL_NET_READ | (channel << CIEL_NET_CHANNEL_SHIFT), "tcp", "/", block);
}
int ciel_tcp_close(unsigned channel)
{
    if (channel >= CIEL_TCP_CHANNELS)
        return CIEL_ERR_INVALID;
    return invoke(CIEL_SYS_NETWORK, CIEL_NET_CLOSE | (channel << CIEL_NET_CHANNEL_SHIFT), 0, 0);
}
int ciel_http_request(unsigned method, const char *host, const char *path, const char *agent,
                      char response[CIEL_NET_BLOCK])
{
    ciel_http_request_t request = {path, agent, method};
    return invoke4(CIEL_SYS_NETWORK, CIEL_NET_REQUEST, (unsigned)host, (unsigned)&request,
                   (unsigned)response);
}
int ciel_gui_cells(int handle, const char *cells, const unsigned char *colors,
                   unsigned columns, unsigned rows)
{
    if (columns > CIEL_GUI_COLS || rows > CIEL_GUI_ROWS)
        return -1;
    return invoke4(CIEL_SYS_GUI_CELLS, handle, (unsigned)cells, (unsigned)colors,
                   columns | (rows << 16));
}
int ciel_spawn_io(const char *path, unsigned argc, const char *const argv[],
                  const ciel_spawn_io_t *io)
{
    if (!io)
        return -1;
    return invoke4(CIEL_SYS_SPAWN_IO, (unsigned)path, (unsigned)io, argc, (unsigned)argv);
}
