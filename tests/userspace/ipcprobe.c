#include <ciel/api.h>
#include <ciel/string.h>

static int receive(int fd, ciel_message_t *msg)
{
    ciel_wait_item_t item = { CIEL_WAIT_FD, fd, CIEL_READABLE, 0 };
    if (ciel_wait_many(&item, 1, 2000) != 1 || !(item.ready & CIEL_READABLE))
        return -1;
    return ciel_message_receive(fd, msg);
}

static int child(void)
{
    ciel_message_t msg;
    if (receive(0, &msg) != 1 || msg.size != 3 || memcmp(msg.data, "a\0b", 3) ||
        msg.descriptor < 3 || msg.sender_pid == 0)
        return 21;
    if (ciel_write(msg.descriptor, "ok", 2) != 2 || ciel_close(msg.descriptor))
        return 22;
    if (receive(0, &msg) != 1 || ciel_shared_size(msg.descriptor) != 4097 ||
        ciel_shared_map(msg.descriptor, CIEL_MAP_READ | CIEL_MAP_WRITE))
        return 24;
    const volatile unsigned char *view = ciel_shared_map(msg.descriptor, CIEL_MAP_READ);
    if (!view || ciel_close(msg.descriptor) || view[4096] != 41)
        return 25;
    if (receive(0, &msg) != 1)
        return 26;
    volatile unsigned char *rw = ciel_shared_map(msg.descriptor, CIEL_MAP_READ | CIEL_MAP_WRITE);
    if (!rw || ciel_close(msg.descriptor))
        return 27;
    rw[4096]++;
    if (view[4096] != 42)
        return 28;
    /* Exit with both mappings alive to exercise automatic release. */
    msg.descriptor = -1;
    msg.sender_pid = msg.sender_uid = ~0u;
    return ciel_message_send(0, &msg) ? 23 : 0;
}

static int limits(void)
{
    int pair[2];
    if (ciel_channel_create(pair))
        return 1;
    ciel_message_t msg = { .descriptor = pair[0] };
    if (ciel_message_send(pair[0], &msg) != CIEL_ERR_UNSUPPORTED)
        return 2;
    msg.descriptor = -1;
    msg.size = CIEL_MESSAGE_MAX + 1;
    if (ciel_message_send(pair[0], &msg) != CIEL_ERR_INVALID)
        return 3;
    msg.size = 1;
    for (unsigned i = 0; i < CIEL_MESSAGE_DEPTH; i++) {
        msg.data[0] = i;
        if (ciel_message_send(pair[0], &msg))
            return 4;
    }
    ciel_wait_item_t item = { CIEL_WAIT_FD, pair[0], CIEL_WRITABLE, 0 };
    if (ciel_wait_many(&item, 1, 0) || ciel_message_send(pair[0], &msg) != CIEL_AGAIN ||
        ciel_message_receive(pair[1], (void *)0x100000) != CIEL_ERR_INVALID)
        return 5;
    for (unsigned i = 0; i < CIEL_MESSAGE_DEPTH; i++)
        if (ciel_message_receive(pair[1], &msg) != 1 || msg.data[0] != i ||
            msg.data[1] || msg.descriptor != -1)
            return 6;
    if (ciel_wait_many(&item, 1, 0) != 1 || ciel_message_receive(pair[1], &msg) != CIEL_AGAIN ||
        ciel_close(pair[1]) || ciel_message_send(pair[0], &msg) != CIEL_BROKEN_PIPE ||
        ciel_message_receive(pair[0], &msg) || ciel_close(pair[0]))
        return 7;
    return 0;
}

int main(int argc, char **argv)
{
    if (argc == 2 && !strcmp(argv[1], "child"))
        return child();
    int error = limits();
    if (error)
        return error;
    int pair[2], pipe[2], status;
    if (ciel_channel_create(pair) || ciel_pipe(pipe))
        return 8;
    ciel_spawn_io_t io = {{pair[1], 1, 2}, -1};
    const char *args[] = {"/tests/ipcprobe.elf", "child"};
    int pid = ciel_spawn_io(args[0], 2, args, &io);
    ciel_message_t msg = { .size = 3, .descriptor = pipe[1], .data = {'a', 0, 'b'} };
    ciel_user_t user;
    if (pid < 1 || ciel_close(pair[1]) || ciel_message_send(pair[0], &msg) ||
        ciel_close(pipe[1]))
        return 11;
    int fd = ciel_shared_create(4097);
    ciel_memory_info_t before, after;
    if (fd < 3 || ciel_shared_create(CIEL_SHARED_MAX + 1) != CIEL_ERR_INVALID ||
        ciel_process_memory(ciel_getpid(), &before))
        return 12;
    unsigned char *region = ciel_shared_map(fd, CIEL_MAP_READ | CIEL_MAP_WRITE);
    if (!region || region[0] || region[4096] ||
        ciel_process_memory(ciel_getpid(), &after) || after.shared_kib != before.shared_kib + 8)
        return 13;
    region[4096] = 41;
    msg.descriptor = ciel_shared_readonly(fd);
    if (msg.descriptor < 3 || ciel_message_send(pair[0], &msg) || ciel_close(msg.descriptor))
        return 14;
    msg.descriptor = fd;
    if (ciel_message_send(pair[0], &msg) || ciel_close(fd) ||
        receive(pair[0], &msg) != 1 ||
        ciel_account(CIEL_CURRENT_USER, &user) != 1 || msg.sender_uid != user.uid ||
        msg.sender_pid != (unsigned)pid || msg.descriptor != -1 ||
        msg.size != 3 || memcmp(msg.data, "a\0b", 3))
        return 9;
    char buf[2];
    if (ciel_wait(pid, &status) != pid || status || receive(pair[0], &msg) ||
        ciel_read(pipe[0], buf, 2) != 2 || memcmp(buf, "ok", 2) ||
        ciel_read(pipe[0], buf, 1) || ciel_close(pipe[0]) || ciel_close(pair[0]))
        return 10;
    if (region[4096] != 42 || ciel_shared_unmap(region + 4096) != CIEL_ERR_INVALID ||
        ciel_shared_unmap(region) || ciel_shared_unmap(region) != CIEL_ERR_INVALID ||
        ciel_process_memory(ciel_getpid(), &after) || after.shared_kib != before.shared_kib)
        return 15;
    return 67;
}
