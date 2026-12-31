#include "internal.h"
#include <ciel/fs/catalog.h>

static int spawn_user_process(const regs_t *frame)
{
    uint32_t addresses[16];
    if (frame->edx == 0 || frame->edx > ARRAY_SIZE(addresses) ||
        !copy_from_user(addresses, frame->esi, frame->edx * sizeof(uint32_t)))
        return -1;

    char path[FS_PATH_MAX];
    ciel_spawn_io_t io, *actions = NULL;
    if (frame->eax == CIEL_SYS_SPAWN_IO) {
        if (!copy_from_user(&io, frame->ecx, sizeof(io)) ||
            !copy_string(frame->ebx, path, sizeof(path)))
            return -1;
        actions = &io;
    } else if (!copy_user_name(frame->ebx, frame->ecx, path))
        return -1;

    char args[4096];
    size_t used = 0;
    const char *argv[16];
    for (size_t i = 0; i < frame->edx; i++) {
        if (!copy_string(addresses[i], args + used, MIN(FS_PATH_MAX, sizeof(args) - used)))
            return -1;
        argv[i] = args + used;
        used += strlen(argv[i]) + 1;
    }

    if (frame->eax == CIEL_SYS_APP_LAUNCH)
        return frame->edx > 2 ? -1 : process_launch(path, process_cwd(),
                                                     frame->edx == 2 ? argv[1] : NULL);
    int error;
    fs_node_t *file = process_command(path, &error);
    return file ? process_spawn_io(file, process_cwd(), frame->edx, argv, actions) : error;
}

void sys_exit(regs_t *frame)
{
    arch_leave_user((int)frame->ebx);
}

void sys_arena(regs_t *frame)
{
    frame->eax = process_arena(frame->ebx);
}

void sys_map(regs_t *frame)
{
    frame->eax = process_map(frame->ebx, frame->ecx);
}

void sys_mprotect(regs_t *frame)
{
    frame->eax = process_mprotect(frame->ebx, frame->ecx, frame->edx);
}

void sys_file_map(regs_t *frame)
{
    ciel_view_t view;
    frame->eax = copy_from_user(&view, frame->ecx, sizeof(view)) ?
                 process_file_map(frame->ebx, view) : CIEL_ERR_INVALID;
}

void sys_mapping_limit(regs_t *frame)
{
    frame->eax = process_mapping_limit(frame->ebx);
}

void sys_memory_budget(regs_t *frame)
{
    ciel_budget_t *out = (void *)frame->edx;
    if (out && !process_user_buffer(frame->edx, sizeof(*out), true)) {
        frame->eax = CIEL_ERR_INVALID;
        return;
    }
    frame->eax = process_memory_budget(frame->ebx, frame->ecx, out);
}

void sys_msync(regs_t *frame)
{
    frame->eax = process_msync(frame->ebx, frame->ecx, frame->edx);
}

void sys_shm(regs_t *frame)
{
    char name[FS_NAME_MAX];
    frame->eax = copy_string(frame->ebx, name, sizeof(name)) ?
                 process_shm(name, frame->ecx, frame->eax == CIEL_SYS_SHM_UNLINK) : CIEL_ERR_INVALID;
}

void sys_thread(regs_t *frame)
{
    frame->eax = process_thread_call(frame);
}

void sys_signal(regs_t *frame)
{
    frame->eax = process_signal_call(frame);
}

void sys_unmap(regs_t *frame)
{
    frame->eax = process_unmap(frame->ebx, frame->ecx) ? 0 : CIEL_ERR_INVALID;
}

void sys_shared_create(regs_t *frame)
{
    frame->eax = process_shared_create(frame->ebx);
}

void sys_shared_readonly(regs_t *frame)
{
    frame->eax = process_shared_readonly(frame->ebx);
}

void sys_shared_map(regs_t *frame)
{
    frame->eax = process_shared_map(frame->ebx, frame->ecx);
}

void sys_shared_unmap(regs_t *frame)
{
    frame->eax = process_shared_unmap(frame->ebx);
}

void sys_shared_size(regs_t *frame)
{
    frame->eax = process_shared_size(frame->ebx);
}

void sys_process_memory(regs_t *frame)
{
    ciel_memory_info_t info = {0};
    if (!process_memory(frame->ebx, &info)) {
        frame->eax = CIEL_ERR_NOT_FOUND;
        return;
    }
    frame->eax = copy_to_user(frame->ecx, &info, sizeof(info)) ? 0 : CIEL_ERR_INVALID;
}

void sys_getpid(regs_t *frame)
{
    frame->eax = process_current_pid();
}

void sys_message_send(regs_t *frame)
{
    ciel_message_t message;
    frame->eax = copy_from_user(&message, frame->ecx, sizeof(message)) ?
                 process_message_send(frame->ebx, &message) : CIEL_ERR_INVALID;
}

void sys_message_receive(regs_t *frame)
{
    ciel_message_t message = { .descriptor = -1 };
    if (!process_user_buffer(frame->ecx, sizeof(message), true)) {
        frame->eax = CIEL_ERR_INVALID;
        return;
    }
    frame->eax = process_message_receive(frame->ebx, &message);
    if (frame->eax == 1)
        copy_to_user(frame->ecx, &message, sizeof(message));
}

void sys_proclist(regs_t *frame)
{
    process_info_t task;
    if (!process_user_buffer(frame->ecx, sizeof(ciel_process_info_t),
                             true)) {
        frame->eax = (uint32_t)-1;
        return;
    }
    if (!process_info(frame->ebx, &task)) {
        frame->eax = 0;
        return;
    }
    ciel_process_info_t info = {
        .pid = task.pid, .parent_pid = task.parent_pid, .state = task.state,
        .status = task.status, .pages = task.pages,
        .cpu_ms = task.cpu_ticks * (1000u / TIMER_HZ),
    };
    strlcpy(info.executable, task.executable, sizeof(info.executable));
    strlcpy(info.app_id, task.app_id, sizeof(info.app_id));
    frame->eax = copy_to_user(frame->ecx, &info, sizeof(info)) ? 1 : -1;
}

void sys_task_info(regs_t *frame)
{
    ciel_task_info_t info = {0};
    frame->eax = process_task_info(frame->ebx, &info) &&
                 copy_to_user(frame->ecx, &info, sizeof(info)) ? 0 : -1;
}

void sys_terminate(regs_t *frame)
{
    frame->eax = frame->ebx && frame->ebx != process_current_pid() &&
                 process_kill(frame->ebx) ? 0 : (uint32_t)-1;
}

void sys_kill(regs_t *frame)
{
    frame->eax = (uint32_t)process_kill_child(frame->ebx);
}

void sys_spawn(regs_t *frame)
{
    frame->eax = (uint32_t)spawn_user_process(frame);
}

void sys_wait(regs_t *frame)
{
    if (frame->ecx &&
        !process_user_buffer(frame->ecx, sizeof(int), true)) {
        frame->eax = (uint32_t)-1;
        return;
    }
    frame->eax = process_wait(frame->ebx, frame->ecx,
                              frame->eax == CIEL_SYS_WAIT ? frame : NULL);
}

void sys_wait_many(regs_t *frame)
{
    ciel_wait_item_t items[CIEL_WAIT_MAX];
    unsigned count = frame->ecx;
    int timeout = (int)frame->edx;
    unsigned bytes = count * sizeof(*items);
    if (count > CIEL_WAIT_MAX || timeout < CIEL_WAIT_FOREVER ||
        (!count && timeout == CIEL_WAIT_FOREVER) ||
        (count && (!process_user_buffer(frame->ebx, bytes, true) ||
                   !copy_from_user(items, frame->ebx, bytes)))) {
        frame->eax = CIEL_ERR_INVALID;
        return;
    }
    int result = process_wait_many(frame, items, count, timeout);
    if (result >= 0 && count && !copy_to_user(frame->ebx, items, bytes))
        result = CIEL_ERR_INVALID;
    frame->eax = result;
}
