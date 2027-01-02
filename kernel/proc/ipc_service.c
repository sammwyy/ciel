#include "internal.h"
#include <ciel/mm/heap.h>

#define IPC_NAME_MAX 48u
#define IPC_BACKLOG 8u
#define IPC_MAX_SERVICES 16u

typedef struct ipc_listener {
    file_t file;
    struct ipc_listener *next;
    file_t *pending[IPC_BACKLOG];
    unsigned head, count;
    char name[IPC_NAME_MAX];
} ipc_listener_t;

static ipc_listener_t *services;
static unsigned service_count;

static void ipc_listener_release(file_t *file)
{
    ipc_listener_t *l = (ipc_listener_t *)file;
    for (ipc_listener_t **pp = &services; *pp; pp = &(*pp)->next) {
        if (*pp == l) {
            *pp = l->next;
            if (service_count)
                service_count--;
            break;
        }
    }
    while (l->count) {
        file_t *end = l->pending[l->head];
        l->head = (l->head + 1) % IPC_BACKLOG;
        l->count--;
        file_close(end);
    }
}

static ipc_listener_t *as_listener(file_t *file)
{
    return file && file->release == ipc_listener_release ? (ipc_listener_t *)file : NULL;
}

bool proc_ipc_is_listener(file_t *file)
{
    return as_listener(file) != NULL;
}

int proc_ipc_listener_ready(file_t *file, unsigned events)
{
    ipc_listener_t *l = as_listener(file);
    if (!l)
        return CIEL_ERR_UNSUPPORTED;
    return l->count ? (int)(events & CIEL_READABLE) : 0;
}

void proc_ipc_clear(void)
{
    services = NULL;
    service_count = 0;
}

static bool valid_name(const char *name)
{
    if (!name || !name[0])
        return false;
    size_t len = 0;
    while (name[len]) {
        unsigned char c = (unsigned char)name[len];
        if (len + 1 >= IPC_NAME_MAX || c < 0x21 || c > 0x7e)
            return false;
        len++;
    }
    return true;
}

int process_ipc_bind(const char *name)
{
    if (!proc_current || !valid_name(name))
        return CIEL_ERR_INVALID;
    for (ipc_listener_t *l = services; l; l = l->next)
        if (!strcmp(l->name, name))
            return CIEL_ERR_EXISTS;
    if (service_count >= IPC_MAX_SERVICES)
        return CIEL_ERR_NO_DESCRIPTORS;
    int fd = proc_free_fd();
    if (fd < 0)
        return CIEL_ERR_NO_DESCRIPTORS;
    ipc_listener_t *l = kcalloc(1, sizeof(*l));
    if (!l)
        return CIEL_ERR_NO_MEMORY;
    l->file = (file_t){ .refs = 1, .release = ipc_listener_release };
    strncpy(l->name, name, sizeof(l->name) - 1);
    l->next = services;
    services = l;
    service_count++;
    proc_current->files[fd] = &l->file;
    return fd;
}

int process_ipc_accept(int listen_fd)
{
    ipc_listener_t *l = as_listener(proc_descriptor(listen_fd));
    if (!l)
        return CIEL_ERR_BAD_DESCRIPTOR;
    if (!l->count)
        return CIEL_AGAIN;
    int fd = proc_free_fd();
    if (fd < 0)
        return CIEL_ERR_NO_DESCRIPTORS;
    file_t *end = l->pending[l->head];
    l->pending[l->head] = NULL;
    l->head = (l->head + 1) % IPC_BACKLOG;
    l->count--;
    proc_current->files[fd] = end;
    return fd;
}

int process_ipc_connect(const char *name)
{
    if (!proc_current || !valid_name(name))
        return CIEL_ERR_INVALID;
    ipc_listener_t *l = NULL;
    for (ipc_listener_t *it = services; it; it = it->next) {
        if (!strcmp(it->name, name)) {
            l = it;
            break;
        }
    }
    if (!l)
        return CIEL_ERR_NOT_FOUND;
    if (l->count >= IPC_BACKLOG)
        return CIEL_AGAIN;
    int fd = proc_free_fd();
    if (fd < 0)
        return CIEL_ERR_NO_DESCRIPTORS;
    file_t *server_end = NULL, *client_end = NULL;
    if (!proc_message_pair(&server_end, &client_end))
        return CIEL_ERR_NO_MEMORY;
    unsigned tail = (l->head + l->count) % IPC_BACKLOG;
    l->pending[tail] = server_end;
    l->count++;
    proc_current->files[fd] = client_end;
    proc_file_changed(&l->file, NULL);
    return fd;
}
