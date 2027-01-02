#ifndef CIEL_R3_PROCESS_H
#define CIEL_R3_PROCESS_H

#include <ciel/types.h>
#include <ciel/fs/vfs.h>
#include <uapi/ciel/desktop.h>
#include <uapi/ciel/session.h>

typedef enum {
    PROCESS_UNUSED,
    PROCESS_READY,
    PROCESS_RUNNING,
    PROCESS_BLOCKED,
    PROCESS_EXITED,
} process_state_t;

typedef struct {
    uint32_t pid;
    uint32_t parent_pid;
    process_state_t state;
    int status;
    uint32_t pages;
    uint32_t cpu_ticks;
    const char *executable, *app_id;
} process_info_t;

int         process_launch(const char *id, const char *cwd, const char *argument);
int         process_open(const char *cwd, unsigned kind, const char *key,
                         const char *id, const char *argument);
const char *process_missing(void);
const char *process_app_id(uint32_t pid);
bool        process_kill(uint32_t pid);
bool        process_info(size_t index, process_info_t *out);
void        process_gui_wake(uint32_t pid);
bool        process_activation_event(uint32_t pid);
size_t      process_graphics_room(unsigned pid);
void        process_graphics_update(unsigned pid, size_t bytes);
bool        process_foreground_terminal(unsigned pid, unsigned *terminal);

size_t      clipboard_history_count(void);
const char *clipboard_history_at(size_t index, size_t *len);
bool        clipboard_history_select(size_t index);

#endif
