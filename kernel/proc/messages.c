#include "internal.h"
#include <ciel/mm/heap.h>

typedef struct packet {
    struct packet *next;
    file_t *attachment;
    unsigned pid, uid, size;
    unsigned char data[];
} packet_t;

/* file_close frees the enclosing endpoint after its release hook runs. */
typedef struct endpoint {
    file_t file;
    struct endpoint *peer;
    packet_t *first, *last;
    unsigned count;
} endpoint_t;

static void disconnect(file_t *file)
{
    endpoint_t *end = (endpoint_t *)file;
    if (end->peer) {
        end->peer->peer = NULL;
        proc_file_changed(&end->peer->file, NULL);
    }
    while (end->first) {
        packet_t *msg = end->first;
        end->first = msg->next;
        file_close(msg->attachment);
        kfree(msg);
    }
}

static endpoint_t *endpoint(file_t *file)
{
    return file && file->release == disconnect ? (endpoint_t *)file : NULL;
}

bool proc_message_pair(file_t **a, file_t **b)
{
    endpoint_t *left = kcalloc(1, sizeof(*left));
    endpoint_t *right = kcalloc(1, sizeof(*right));
    if (!left || !right) {
        kfree(left);
        kfree(right);
        return false;
    }
    left->file = right->file = (file_t){ .refs = 1, .release = disconnect };
    left->peer = right;
    right->peer = left;
    *a = &left->file;
    *b = &right->file;
    return true;
}

int proc_message_ready(file_t *file, unsigned events)
{
    endpoint_t *end = endpoint(file);
    if (!end)
        return CIEL_ERR_UNSUPPORTED;
    unsigned ready = end->peer ? 0 : CIEL_HANGUP;
    if (end->first || !end->peer)
        ready |= events & CIEL_READABLE;
    if (end->peer && end->peer->count < CIEL_MESSAGE_DEPTH)
        ready |= events & CIEL_WRITABLE;
    return ready;
}

int process_message_send(int fd, const ciel_message_t *message)
{
    endpoint_t *end = endpoint(proc_descriptor(fd));
    if (!end)
        return CIEL_ERR_BAD_DESCRIPTOR;
    if (message->size > CIEL_MESSAGE_MAX)
        return CIEL_ERR_INVALID;
    endpoint_t *dest = end->peer;
    if (!dest)
        return CIEL_BROKEN_PIPE;
    if (dest->count == CIEL_MESSAGE_DEPTH)
        return CIEL_AGAIN;
    file_t *attachment = NULL;
    if (message->descriptor != -1) {
        attachment = proc_descriptor(message->descriptor);
        if (!attachment)
            return CIEL_ERR_BAD_DESCRIPTOR;
        /* Never enqueue an endpoint: queued references must be acyclic. */
        if (endpoint(attachment))
            return CIEL_ERR_UNSUPPORTED;
    }
    packet_t *packet = kmalloc(sizeof(*packet) + message->size);
    if (!packet)
        return CIEL_ERR_NO_MEMORY;
    packet->attachment = file_share(attachment);
    if (attachment && !packet->attachment) {
        kfree(packet);
        return CIEL_ERR_NO_DESCRIPTORS;
    }
    packet->pid = proc_current->pid;
    packet->uid = proc_current->user->uid;
    packet->size = message->size;
    memcpy(packet->data, message->data, packet->size);
    packet->next = NULL;
    if (dest->last)
        dest->last->next = packet;
    else
        dest->first = packet;
    dest->last = packet;
    dest->count++;
    proc_file_changed_events(&dest->file, NULL, CIEL_READABLE);
    return 0;
}

int process_message_receive(int fd, ciel_message_t *message)
{
    endpoint_t *end = endpoint(proc_descriptor(fd));
    if (!end)
        return CIEL_ERR_BAD_DESCRIPTOR;
    packet_t *packet = end->first;
    if (!packet)
        return end->peer ? CIEL_AGAIN : 0;
    if (packet->attachment) {
        int slot = proc_free_fd();
        if (slot < 0)
            return slot;
        proc_current->files[slot] = packet->attachment;
        message->descriptor = slot;
    }
    message->size = packet->size;
    message->sender_pid = packet->pid;
    message->sender_uid = packet->uid;
    memcpy(message->data, packet->data, packet->size);
    end->first = packet->next;
    if (!end->first)
        end->last = NULL;
    end->count--;
    kfree(packet);
    if (end->peer && end->count == CIEL_MESSAGE_DEPTH - 1)
        proc_file_changed_events(&end->peer->file, NULL, CIEL_WRITABLE);
    return 1;
}
