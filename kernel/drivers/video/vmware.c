/* VMware GuestRPC: advertise only single-screen Resolution_Set. No
 * clipboard, file, guest execution or power management RPCs. */
#include "vmware.h"
#include <ciel/kernel.h>
#include <ciel/lib/string.h>

enum {
    MAGIC = 0x564d5868, PORT = 0x5658, VERSION = 10, MESSAGE = 30,
    TCLO = 0x4f4c4354, RPCI = 0x49435052, COOKIE = 0x80000000u,
    SUCCESS = 1, AVAILABLE = 2, BULK = 128, LIMIT = 256
};
enum { OPEN, SEND_SIZE, SEND_DATA, RECV_SIZE, RECV_DATA, RECV_ACK, CLOSE };

typedef struct { unsigned id, high, low; } channel_t;
typedef struct { unsigned data, cmd, port, high, low; } regs_rpc_t;
static channel_t toolbox;
static bool connected;

#ifdef CIEL_HOST
static void exchange(regs_rpc_t *r);
static bool bulk(channel_t c, void *buffer, unsigned bytes, bool send);
#else
static void exchange(regs_rpc_t *r)
{
    unsigned magic = MAGIC;
    __asm__ volatile("inl %%dx, %%eax"
        : "+a"(magic), "+b"(r->data), "+c"(r->cmd), "+d"(r->port),
          "+S"(r->high), "+D"(r->low) : : "memory");
}

/* The high-bandwidth port uses EBP for one half of the channel cookie.
 * Save it explicitly so this also works with a compiler frame pointer. */
static bool bulk(channel_t c, void *buffer, unsigned bytes, bool send)
{
    unsigned magic = MAGIC, status = SUCCESS << 16, port = c.id | (PORT + 1);
    unsigned src = send ? (uintptr_t)buffer : c.high;
    unsigned dst = send ? c.low : (uintptr_t)buffer;
    unsigned cookie = send ? c.high : c.low;
#define TRANSFER(op) __asm__ volatile("pushl %6; xchgl %%ebp, (%%esp); cld; rep " op "; popl %%ebp" \
        : "+a"(magic), "+b"(status), "+c"(bytes), "+d"(port), "+S"(src), "+D"(dst) \
        : "m"(cookie) : "memory", "cc")
    if (send)
        TRANSFER("outsb");
    else
        TRANSFER("insb");
#undef TRANSFER
    return (status >> 16) & SUCCESS;
}
#endif

static unsigned message(channel_t *c, unsigned op, unsigned data, unsigned *out)
{
    regs_rpc_t r = {data, MESSAGE | (op << 16), PORT | c->id, c->high, c->low};
    exchange(&r);
    unsigned status = r.cmd >> 16;
    if (!(status & SUCCESS))
        return 0;
    if ((op == RECV_SIZE && (status & AVAILABLE) && r.port >> 16 != SEND_SIZE) ||
        (op == RECV_DATA && r.port >> 16 != SEND_DATA))
        return 0;
    if (op == OPEN)
        *c = (channel_t){r.port & 0xffff0000u, r.high, r.low};
    if (out)
        *out = r.data;
    return status;
}

static bool send_text(channel_t *c, const char *text)
{
    unsigned n = strlen(text);
    unsigned status = message(c, SEND_SIZE, n, NULL);
    if (!status || !n)
        return status != 0;
    if (status & BULK)
        return bulk(*c, (void *)text, n, true);
    for (unsigned i = 0; i < n; i += 4) {
        unsigned word = 0;
        memcpy(&word, text + i, MIN(4u, n - i));
        if (!message(c, SEND_DATA, word, NULL))
            return false;
    }
    return true;
}

static bool receive(channel_t *c, char text[LIMIT])
{
    unsigned n;
    unsigned status = message(c, RECV_SIZE, 0, &n);
    text[0] = 0;
    if (!(status & AVAILABLE))
        return status != 0;
    if (n >= LIMIT)
        return false;
    if (n && (status & BULK)) {
        if (!bulk(*c, text, n, false))
            return false;
    } else {
        for (unsigned i = 0; i < n; i += 4) {
            unsigned word;
            if (!message(c, RECV_DATA, SUCCESS, &word))
                return false;
            memcpy(text + i, &word, MIN(4u, n - i));
        }
    }
    text[n] = 0;
    return message(c, RECV_ACK, SUCCESS, NULL) != 0;
}

static bool advertise(const char *request)
{
    channel_t c = {0};
    char reply[LIMIT];
    if (!message(&c, OPEN, RPCI | COOKIE, NULL))
        return false;
    bool ok = send_text(&c, request) && receive(&c, reply) && reply[0] == '1';
    message(&c, CLOSE, 0, NULL);
    return ok;
}

static bool capabilities(void)
{
    return advertise("tools.capability.resolution_server toolbox 1") &&
           advertise("tools.capability.resolution_set 1");
}

static bool connect_tools(void)
{
    toolbox = (channel_t){0};
    if (!message(&toolbox, OPEN, TCLO | COOKIE, NULL))
        return false;
    connected = send_text(&toolbox, "") && capabilities();
    if (!connected)
        message(&toolbox, CLOSE, 0, NULL);
    return connected;
}

static bool dimension(const char **p, unsigned *value)
{
    while (**p == ' ')
        (*p)++;
    unsigned n = 0;
    while (**p >= '0' && **p <= '9') {
        n = n * 10 + (**p - '0');
        (*p)++;
        if (n > 4096)
            return false;
    }
    *value = n;
    return n != 0;
}

static bool vmware_hint(unsigned *width, unsigned *height)
{
    char text[LIMIT];
    if (!connected && !connect_tools())
        return false;
    bool resize = false;
    if (receive(&toolbox, text)) {
        const char *reply = "ERROR Unknown command";
        if (!text[0])
            reply = "";
        else if (!strcmp(text, "reset"))
            reply = "OK ATR toolbox";
        else if (!strcmp(text, "ping"))
            reply = "OK ";
        else if (!strcmp(text, "Capabilities_Register"))
            reply = capabilities() ? "OK " : "ERROR Capabilities";
        else if (!strncmp(text, "Resolution_Set ", 15)) {
            const char *p = text + 15;
            resize = dimension(&p, width) && *p == ' ' && dimension(&p, height) &&
                     !*p && *width >= 640 && *height >= 480;
            reply = resize ? "OK " : "ERROR Invalid resolution";
        }
        if (send_text(&toolbox, reply))
            return resize;
    }
    message(&toolbox, CLOSE, 0, NULL);
    connected = false;
    return false;
}

display_hint_fn vmware_display_init(void)
{
    regs_rpc_t r = {.data = ~MAGIC, .cmd = VERSION, .port = PORT};
    exchange(&r);
    if (r.data != MAGIC || !connect_tools())
        return NULL;
    klog("[gfx ] VMware window hints enabled\n");
    return vmware_hint;
}
