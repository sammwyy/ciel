#include <ciel/tty/channel.h>
#include <ciel/tty/console.h>
#include <ciel/mm/heap.h>
#include <ciel/proc/process.h>
#include <ciel/lib/string.h>
#include <ciel/user_window.h>
#include <uapi/ciel/errors.h>
#include <uapi/ciel/signal.h>
#include <uapi/ciel/syscall.h>

/* One reference per open description, not per dup. Only the BSP touches
 * queues. Pipe and PTY output share the same blocking/wakeup protocol. */
enum { READER, WRITER, MASTER, SLAVE, VGA, SERIAL };

/* The low bits are public open-description flags, shared by dup aliases. */
static unsigned side(const file_t *file)
{
    return file->flags >> 16;
}

bool channel_is_pipe(const file_t *file)
{
    return file->channel && (side(file) == READER || side(file) == WRITER);
}

typedef struct {
    unsigned head, count;
    char bytes[4096];
} ring_t;

struct channel {
    ring_t *out, *in;
    unsigned refs, session, foreground, master, size;
    unsigned pending, eof;
    uint8_t minimum, timeout, input_flags;
    bool raw, echo, signals, closed, console;
};

static unsigned push(ring_t *q, const char *s, unsigned n)
{
    n = MIN(n, sizeof(q->bytes) - q->count);
    unsigned at = (q->head + q->count) % sizeof(q->bytes);
    unsigned part = MIN(n, sizeof(q->bytes) - at);
    memcpy(q->bytes + at, s, part);
    memcpy(q->bytes, s + part, n - part);
    q->count += n;
    return n;
}

static unsigned pop(ring_t *q, char *s, unsigned n)
{
    unsigned part = MIN(n, sizeof(q->bytes) - q->head);
    memcpy(s, q->bytes + q->head, part);
    memcpy(s + part, q->bytes, n - part);
    q->count -= n;
    q->head = (q->head + n) % sizeof(q->bytes);
    return n;
}

static void release(file_t *f)
{
    channel_t *ch = f->channel;
    ch->closed = true;
    if (side(f) == MASTER && ch->session)
        process_hangup(ch->session);
    if (side(f) == SLAVE && ch->master)
        desktop_pty_ready(ch->master);
    process_channel_wake(ch);
    if (!--ch->refs) {
        kfree(ch->in);
        kfree(ch->out);
        kfree(ch);
    }
}

static file_t *endpoint(channel_t *ch, unsigned kind)
{
    file_t *f = kcalloc(1, sizeof(*f));
    if (f) {
        ch->refs++;
        f->channel = ch;
        f->flags = (kind << 16) | (kind == READER ? CIEL_O_RDONLY :
                   kind == WRITER ? CIEL_O_WRONLY : CIEL_O_RDWR);
        if (kind == MASTER)
            f->flags |= CIEL_O_NONBLOCK;
        f->refs = 1;
        f->release = release;
    }
    return f;
}

bool channel_pair(file_t **a, file_t **b, bool terminal)
{
    channel_t *ch = kcalloc(1, sizeof(*ch));
    if (!ch)
        return false;
    ch->size = 25 << 16 | 80;
    ch->master = terminal ? process_current_pid() : 0;
    ch->echo = ch->signals = terminal;
    ch->minimum = 1;
    ch->out = kcalloc(1, sizeof(ring_t));
    if (terminal)
        ch->in = kcalloc(1, sizeof(ring_t));
    if (!ch->out || (terminal && !ch->in) || !(*a = endpoint(ch, terminal ? MASTER : READER))) {
        kfree(ch->in);
        kfree(ch->out);
        kfree(ch);
        return false;
    }
    if (!(*b = endpoint(ch, terminal ? SLAVE : WRITER))) {
        file_close(*a);
        *a = NULL;
        return false;
    }
    return true;
}

file_t *channel_console(bool video)
{
    channel_t *ch = kcalloc(1, sizeof(*ch));
    if (!ch)
        return NULL;
    ch->console = video;
    ch->raw = video;
    ch->minimum = 1;
    ch->signals = true;
    ch->size = 25 << 16 | 80;
    if (video)
        ch->in = kcalloc(1, sizeof(ring_t));
    file_t *f = video && !ch->in ? NULL : endpoint(ch, video ? VGA : SERIAL);
    if (!f) {
        kfree(ch->in);
        kfree(ch);
    }
    return f;
}

static int output(channel_t *ch, const char *s, unsigned n)
{
    if (!ch->out) {
        for (unsigned i = 0; i < n; i++) {
            console_debug_putc(s[i]);
            if (ch->console)
                console_putc(s[i]);
        }
        return n;
    }
    if (ch->closed)
        return CIEL_BROKEN_PIPE;
    bool empty = !ch->out->count;
    unsigned sent = push(ch->out, s, n);
    if (!sent)
        return CIEL_AGAIN;
    if (empty && ch->master)
        desktop_pty_ready(ch->master);
    process_channel_wake(ch);
    return sent;
}

void channel_input(channel_t *ch, char c)
{
    ring_t *q = ch->in;
    if (ch->input_flags & CIEL_TTY_ISTRIP)
        c &= 127;
    if (c == '\r') {
        if (ch->input_flags & CIEL_TTY_IGNCR)
            return;
        if (ch->input_flags & CIEL_TTY_ICRNL)
            c = '\n';
    } else if (c == '\n' && (ch->input_flags & CIEL_TTY_INLCR))
        c = '\r';
    if (ch->signals && (c == 3 || c == 26) && ch->foreground) {
        if (!(ch->input_flags & (CIEL_TTY_NOFLSH >> CIEL_TTY_INPUT_SHIFT)))
            q->count = ch->pending = ch->eof = 0;
        if (ch->echo)
            output(ch, c == 3 ? "^C\n" : "^Z\n", 3);
        process_signal(ch->session, ch->foreground, c == 26 ? 0 : CIEL_SIGINT);
        return;
    }
    if (!ch->raw && (c == 8 || c == 127 || c == 21)) {
        while (ch->pending) {
            q->count--;
            ch->pending--;
            if (ch->echo)
                output(ch, "\b", 1);
            if (c != 21)
                break;
        }
        return;
    }
    if (!ch->raw && c == 4) {
        if (!ch->pending)
            ch->eof++;
        ch->pending = 0;
    } else {
        if (!ch->raw && c != '\n' && q->count >= sizeof(q->bytes) - 1)
            return;
        if (!push(q, &c, 1))
            return;
        if (ch->echo || (c == '\n' && !ch->raw &&
                         (ch->input_flags & (CIEL_TTY_ECHONL >> CIEL_TTY_INPUT_SHIFT))))
            output(ch, &c, 1);
        if (!ch->raw)
            ch->pending = c == '\n' ? 0 : ch->pending + 1;
    }
    if (q->count != ch->pending || ch->eof)
        process_channel_wake(ch);
}

int channel_ready(const file_t *f, unsigned events, unsigned group)
{
    const channel_t *ch = f->channel;
    unsigned kind = side(f);
    if ((kind == WRITER && (events & CIEL_READABLE)) ||
        (kind == READER && (events & CIEL_WRITABLE)))
        return CIEL_ERR_ACCESS;
    unsigned ready = ch->closed ? CIEL_HANGUP : 0;
    if (events & CIEL_READABLE) {
        bool input = kind == SLAVE || kind == VGA;
        const ring_t *q = input ? ch->in : ch->out;
        bool allowed = !input || !ch->session || group == ch->foreground;
        unsigned needed = input && ch->raw && !ch->timeout && ch->minimum ? ch->minimum : 1;
        if (ch->closed || !q || (allowed && (q->count >= (input ? ch->pending : 0) + needed ||
                                              (input && ch->eof))))
            ready |= CIEL_READABLE;
    }
    if ((events & CIEL_WRITABLE) && !ch->closed) {
        const ring_t *q = kind == MASTER ? ch->in : ch->out;
        if (!q || q->count < sizeof(q->bytes))
            ready |= CIEL_WRITABLE;
    }
    return ready;
}

int channel_transfer(file_t *f, void *buf, unsigned n, bool write, uint32_t group,
                     channel_timer_t *timer)
{
    channel_t *ch = f->channel;
    unsigned kind = side(f);
    if ((write && kind == READER) || (!write && kind == WRITER))
        return -1;
    if (!n)
        return 0;
    if (write && kind != MASTER)
        return output(ch, buf, n);
    if (write) {
        if (ch->closed)
            return CIEL_BROKEN_PIPE;
        unsigned i = 0;
        for (; i < n; i++) {
            char c = ((char *)buf)[i];
            if (ch->in->count == sizeof(ch->in->bytes) &&
                !(ch->signals && ch->foreground && (c == 3 || c == 26)))
                break;
            channel_input(ch, c);
        }
        return i ? (int)i : CIEL_AGAIN;
    }
    bool input = kind == SLAVE || kind == VGA;
    if (!input || !ch->raw || !ch->timeout)
        timer->deadline = 0;
    if (input && ch->session && group != ch->foreground && !ch->closed)
        return CIEL_AGAIN;
    ring_t *q = input ? ch->in : ch->out;
    if (!q)
        return 0;
    unsigned available = q->count - (input ? ch->pending : 0);
    if (input && ch->raw && !ch->closed && !(f->flags & CIEL_O_NONBLOCK)) {
        unsigned needed = MIN(n, ch->minimum);
        if (!needed && !ch->timeout && !available)
            return 0;
        if (available < needed || (!needed && !available)) {
            if (!ch->timeout || (needed && !available)) {
                timer->deadline = 0;
                return CIEL_AGAIN;
            }
            /* VMIN=0 starts a read timer. Otherwise start with the first
             * byte and restart only for more input, not unrelated wakeups. */
            uint64_t now = timer_ticks();
            if (!timer->deadline || timer->count != available) {
                timer->count = available;
                timer->deadline = now + 100u * ch->timeout;
            }
            if (now < timer->deadline)
                return CIEL_AGAIN;
            if (!available)
                return 0;
        }
    }
    if (!available) {
        if (input && ch->eof) {
            ch->eof--;
            return 0;
        }
        return ch->closed ? 0 : CIEL_AGAIN;
    }
    bool full = q->count == sizeof(q->bytes);
    n = MIN(n, available);
    if (input && !ch->raw)
        for (unsigned i = 0; i < n; i++)
            if (q->bytes[(q->head + i) % sizeof(q->bytes)] == '\n') {
                n = i + 1;
                break;
            }
    n = pop(q, buf, n);
    process_channel_wake(ch);
    if (input && full && ch->master)
        desktop_pty_ready(ch->master);
    return n;
}

int channel_control(file_t *f, unsigned op, unsigned value)
{
    channel_t *ch = f ? f->channel : NULL;
    if (!ch || !ch->in)
        return -1;
    if (op == CIEL_TTY_MASTER)
        return side(f) == MASTER;
    if (op == CIEL_TTY_COLOR)
        return !ch->console;
    if (op == CIEL_TTY_SIZE)
        return ch->size;
    if (op == CIEL_TTY_GET_MODE || op == CIEL_TTY_GET_ATTR)
        return (ch->raw ? 0 : CIEL_TTY_LINE) | (ch->echo ? CIEL_TTY_ECHO : 0) |
               (ch->signals ? CIEL_TTY_SIGNALS : 0) |
               (op == CIEL_TTY_GET_MODE ? 0 : (ch->minimum << CIEL_TTY_MIN_SHIFT) |
                                               (ch->timeout << CIEL_TTY_TIME_SHIFT) |
                                               (ch->input_flags << CIEL_TTY_INPUT_SHIFT));
    if (op == CIEL_TTY_DRAIN || (op == CIEL_TTY_SET_ATTR && (value & CIEL_TTY_WAIT_OUTPUT))) {
        if (ch->closed)
            return CIEL_ERR_IO;
        if (ch->out && ch->out->count)
            return CIEL_AGAIN;
        if (op == CIEL_TTY_DRAIN)
            return 0;
    }
    if (op == CIEL_TTY_RESIZE && side(f) == MASTER && (value >> 16) && (value & 65535)) {
        if (ch->size != value) {
            ch->size = value;
            process_signal(ch->session, ch->foreground, CIEL_SIGWINCH);
        }
    } else if (op == CIEL_TTY_FLUSH_INPUT || op == CIEL_TTY_FLUSH_OUTPUT || op == CIEL_TTY_FLUSH_BOTH) {
        if (op != CIEL_TTY_FLUSH_OUTPUT)
            ch->in->count = ch->pending = ch->eof = 0;
        if (op != CIEL_TTY_FLUSH_INPUT && ch->out)
            ch->out->count = 0;
    } else if (op == CIEL_TTY_RAW || op == CIEL_TTY_COOKED ||
               op == CIEL_TTY_SET_MODE || op == CIEL_TTY_SET_ATTR) {
        if (op == CIEL_TTY_RAW || op == CIEL_TTY_COOKED)
            value = CIEL_TTY_SIGNALS | (op == CIEL_TTY_RAW ? 0 : CIEL_TTY_LINE | CIEL_TTY_ECHO);
        unsigned allowed = CIEL_TTY_LINE | CIEL_TTY_ECHO | CIEL_TTY_SIGNALS;
        if (op == CIEL_TTY_SET_ATTR)
            allowed |= 0x3fffff00u | CIEL_TTY_WAIT_OUTPUT | CIEL_TTY_DISCARD_INPUT;
        if (value & ~allowed)
            return -1;
        if (value & CIEL_TTY_DISCARD_INPUT)
            ch->in->count = ch->pending = ch->eof = 0;
        ch->minimum = op == CIEL_TTY_SET_ATTR ? value >> CIEL_TTY_MIN_SHIFT : 1;
        ch->timeout = value >> CIEL_TTY_TIME_SHIFT;
        ch->input_flags = value >> CIEL_TTY_INPUT_SHIFT;
        ch->raw = !(value & CIEL_TTY_LINE);
        ch->echo = value & CIEL_TTY_ECHO;
        ch->signals = value & CIEL_TTY_SIGNALS;
        if (ch->raw)
            ch->pending = 0;
    } else
        return -1;
    process_channel_wake(ch);
    return 0;
}

bool channel_attach(file_t *f, unsigned session)
{
    if (!f || !f->channel || (side(f) != SLAVE && side(f) != VGA) ||
        f->channel->session || f->channel->closed)
        return false;
    f->channel->session = session;
    return true;
}

void channel_detach(channel_t *ch)
{
    ch->session = 0;
}

void channel_foreground(channel_t *ch, unsigned group)
{
    ch->foreground = group;
    ch->raw = !group;
    ch->minimum = 1;
    ch->timeout = 0;
    ch->input_flags = 0;
    ch->echo = group != 0;
    ch->signals = true;
    ch->pending = 0;
    process_channel_wake(ch);
}
