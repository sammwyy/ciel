#pragma once
#include <ciel/fs/vfs.h>
#include <uapi/ciel/session.h>

typedef struct channel channel_t;
typedef struct {
    uint64_t deadline;
    unsigned count;
} channel_timer_t;
bool channel_pair(file_t **a, file_t **b, bool terminal);
file_t *channel_console(bool video);
bool channel_is_pipe(const file_t *file);
int channel_transfer(file_t *file, void *buf, unsigned n, bool write, uint32_t group,
                     channel_timer_t *timer);
int channel_ready(const file_t *file, unsigned events, unsigned group);
int channel_control(file_t *file, unsigned op, unsigned value);
void channel_input(channel_t *ch, char c);
void channel_foreground(channel_t *ch, unsigned group);
bool channel_attach(file_t *file, unsigned session);
void channel_detach(channel_t *ch);
void process_channel_wake(channel_t *ch);
void process_signal(unsigned session, unsigned group, unsigned sig); /* zero stops the job */
void process_hangup(unsigned session);
