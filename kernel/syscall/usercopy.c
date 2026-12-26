#include "internal.h"

bool copy_from_user(void *out, uintptr_t address, size_t bytes)
{
    if (!process_user_buffer(address, bytes, false))
        return false;
    memcpy(out, (const void *)address, bytes);
    return true;
}

bool copy_to_user(uintptr_t address, const void *in, size_t bytes)
{
    if (!process_user_buffer(address, bytes, true))
        return false;
    memcpy((void *)address, in, bytes);
    return true;
}

bool copy_user_name(uintptr_t address, size_t length, char path[FS_PATH_MAX])
{
    if (!length || length >= FS_PATH_MAX ||
        !copy_from_user(path, address, length))
        return false;
    for (size_t i = 0; i < length; i++)
        if (path[i] == '\0')
            return false;
    path[length] = '\0';
    return true;
}

bool copy_user_path(uintptr_t address, size_t length, char path[FS_PATH_MAX])
{
    char name[FS_PATH_MAX];
    return copy_user_name(address, length, name) &&
           process_location(CIEL_PATH_CWD, name, path);
}

bool copy_string(uintptr_t address, char *value, size_t capacity)
{
    for (unsigned i = 0; i < capacity; i++) {
        if (address + i < address || !process_user_buffer(address + i, 1, false))
            return false;
        value[i] = *(const char *)(address + i);
        if (!value[i])
            return true;
    }
    return false;
}

bool copy_user_symbol(uintptr_t address, char value[64])
{
    return copy_string(address, value, 64) && *value;
}
