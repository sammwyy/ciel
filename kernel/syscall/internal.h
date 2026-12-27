#ifndef CIEL_SYSCALL_INTERNAL_H
#define CIEL_SYSCALL_INTERNAL_H

#include <ciel/proc/process.h>
#include <ciel/lib/string.h>
#include <uapi/ciel/syscall.h>

bool copy_from_user(void *out, uintptr_t address, size_t bytes);
bool copy_to_user(uintptr_t address, const void *in, size_t bytes);
bool copy_string(uintptr_t address, char *value, size_t capacity);
bool copy_user_name(uintptr_t address, size_t length, char path[FS_PATH_MAX]);
bool copy_user_path(uintptr_t address, size_t length, char path[FS_PATH_MAX]);
bool copy_user_symbol(uintptr_t address, char value[64]);
uint32_t network_settings(unsigned request, uintptr_t arg);

#define SYSCALL(number, handler) void handler(regs_t *frame);
#include "handlers.def"
#undef SYSCALL

#endif
