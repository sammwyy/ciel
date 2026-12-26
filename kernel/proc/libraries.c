#include "internal.h"

int process_library_open(const char *name, unsigned origin)
{
    if (!proc_current)
        return -1;
    if (origin > 2)
        return -1;
    proc_current->libraries->required_origin = origin;
    int handle = dynlink_open(name, &proc_current->space, proc_current->libraries);
    proc_current->libraries->required_origin = 0;
    return handle;
}

int process_library_close(int handle)
{
    if (!proc_current)
        return -1;
    return dynlink_close(handle, &proc_current->space, proc_current->libraries);
}

int process_library_prepare_close(int handle)
{
    return proc_current ? dynlink_prepare_close(handle, proc_current->libraries) : -1;
}

uintptr_t process_library_symbol(int handle, const char *name)
{
    if (!proc_current)
        return 0;
    return dynlink_symbol(handle, name, &proc_current->space,
                          proc_current->libraries, NULL);
}

uintptr_t process_library_versioned_symbol(int handle, const char *name,
                                           const char *version)
{
    return proc_current ? dynlink_symbol(handle, name, &proc_current->space,
                                    proc_current->libraries, version) : 0;
}

uintptr_t process_library_initializer(void)
{
    return proc_current ? dynlink_next_initializer(proc_current->libraries) : 0;
}

uintptr_t process_library_finalizer(void)
{
    return proc_current ? dynlink_next_finalizer(proc_current->libraries) : 0;
}

uintptr_t process_library_close_finalizer(void)
{
    return proc_current ? dynlink_close_next_finalizer(proc_current->libraries) : 0;
}
