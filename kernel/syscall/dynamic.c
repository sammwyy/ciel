#include "internal.h"

void sys_missing_library(regs_t *frame)
{
    if (!*process_missing() || !process_user_buffer(frame->ebx, FS_NAME_MAX, true)) {
        frame->eax = -1;
        return;
    }
    strcpy((char *)frame->ebx, process_missing());
    frame->eax = 0;
}

void sys_dlopen(regs_t *frame)
{
    char name[FS_PATH_MAX];
    if (!copy_user_name(frame->ebx, frame->ecx, name)) {
        frame->eax = (uint32_t)-1;
        return;
    }
    frame->eax = (uint32_t)process_library_open(name, frame->edx);
}

void sys_dlsym(regs_t *frame)
{
    char name[FS_PATH_MAX];
    if (!copy_user_name(frame->ecx, frame->edx, name)) {
        frame->eax = 0;
        return;
    }
    frame->eax = (uint32_t)process_library_symbol((int)frame->ebx, name);
}

void sys_dlvsym(regs_t *frame)
{
    char name[64], version[64];
    frame->eax = copy_user_symbol(frame->ecx, name) &&
                 copy_user_symbol(frame->edx, version) ?
                 (uint32_t)process_library_versioned_symbol(
                     (int)frame->ebx, name, version) : 0;
}

void sys_dlclose(regs_t *frame)
{
    frame->eax = (uint32_t)process_library_close((int)frame->ebx);
}

void sys_dl_close_prepare(regs_t *frame)
{
    frame->eax = (uint32_t)process_library_prepare_close((int)frame->ebx);
}

void sys_dl_close_fini_next(regs_t *frame)
{
    frame->eax = (uint32_t)process_library_close_finalizer();
}

void sys_dl_init_next(regs_t *frame)
{
    frame->eax = (uint32_t)process_library_initializer();
}

void sys_dl_fini_next(regs_t *frame)
{
    frame->eax = (uint32_t)process_library_finalizer();
}
