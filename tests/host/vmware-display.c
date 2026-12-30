/* Exercise the GuestRPC state machine without issuing privileged port I/O. */
#include <assert.h>
#include <stdio.h>
#include "../../kernel/drivers/video/vmware.c"

static const char *incoming;
static char outgoing[256];
static unsigned pos, length, flags, caps;
static bool disconnected;

void klog(const char *fmt, ...) {}

static void exchange(regs_rpc_t *r)
{
    if (r->cmd == 10) {
        r->data = 0x564d5868;
        return;
    }
    assert((r->cmd & 65535) == 30 && (r->port & 65535) == 0x5658);
    unsigned op = r->cmd >> 16, channel = r->port >> 16;
    r->cmd = (1 | flags) << 16;
    if (!op) {
        r->port = (r->data == (0x4f4c4354u | COOKIE) ? 7 : 8) << 16;
        r->high = 23;
        r->low = 27;
        return;
    }
    assert((channel == 7 || channel == 8) && r->high == 23 && r->low == 27);
    switch (op) {
    case 1:
        pos = 0;
        length = r->data;
        assert(length < sizeof(outgoing));
        outgoing[length] = 0;
        break;
    case 2:
        assert(!flags && pos < length);
        memcpy(outgoing + pos, &r->data, MIN(length - pos, 4u));
        pos += 4;
        break;
    case 3:
        if (disconnected) {
            r->cmd = 0;
            disconnected = false;
            return;
        }
        if (channel == 8) {
            if (!strcmp(outgoing, "tools.capability.resolution_set 1"))
                caps |= 1;
            if (!strcmp(outgoing, "tools.capability.resolution_server toolbox 1"))
                caps |= 2;
        } else if (!incoming)
            return;
        pos = 0;
        r->cmd |= 2 << 16;
        r->port = 1 << 16;
        r->data = channel == 8 ? 2 : strlen(incoming);
        break;
    case 4: {
        const char *msg = channel == 8 ? "1 " : incoming;
        assert(!flags && pos < strlen(msg));
        memcpy(&r->data, msg + pos, MIN(4u, strlen(msg) - pos));
        pos += 4;
        r->port = 2 << 16;
        break;
    }
    case 5:
        if (channel == 7)
            incoming = NULL;
        break;
    case 6:
        break;
    default:
        assert(0);
    }
}

static bool bulk(channel_t c, void *buffer, unsigned bytes, bool send)
{
    assert(flags && c.high == 23 && c.low == 27);
    if (send)
        memcpy(outgoing, buffer, bytes);
    else
        memcpy(buffer, c.id == (8 << 16) ? "1 " : incoming, bytes);
    return true;
}

int main(void)
{
    unsigned w, h;
    display_hint_fn poll = vmware_display_init();
    assert(poll && caps == 3 && !poll(&w, &h));
    incoming = "reset";
    assert(!poll(&w, &h) && !strcmp(outgoing, "OK ATR toolbox"));
    incoming = "Resolution_Set 1173 731";
    assert(poll(&w, &h) && w == 1173 && h == 731 && !strcmp(outgoing, "OK "));
    flags = 128;
    disconnected = true;
    assert(!poll(&w, &h));
    caps = 0;
    assert(!poll(&w, &h) && caps == 3);
    incoming = "Resolution_Set 1600 900";
    assert(poll(&w, &h) && w == 1600 && h == 900);
    incoming = "Resolution_Set 99999999999 900";
    assert(!poll(&w, &h) && !strncmp(outgoing, "ERROR", 5));
    incoming = "Resolution_Set 800 600 trailing";
    assert(!poll(&w, &h));
    incoming = "OS_Reboot";
    assert(!poll(&w, &h) && !strncmp(outgoing, "ERROR", 5));
    puts("VMware guest resize: capability registration, channels, reconnect and invalid hints: OK");
    return 0;
}
