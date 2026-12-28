#include <pty.h>
#include <stdarg.h>
#include <string.h>
#include <unistd.h>
#include "internal.h"

static int control(int fd, unsigned op, unsigned value)
{
    int rc = invoke(CIEL_SYS_TTY, fd, op, value);
    if (rc != CIEL_ERR_INVALID)
        return __result(rc);
    errno = ENOTTY;
    return -1;
}

int isatty(int fd)
{
    return control(fd, CIEL_TTY_GET_MODE, 0) >= 0;
}

static const struct termios defaults = {
    .c_cflag = CS8,
    .c_cc = {[VMIN] = 1, [VINTR] = 3, [VEOF] = 4, [VERASE] = 127, [VSUSP] = 26, [VKILL] = 21}
};

/* PTYs and the local console have no physical serial rate. */
speed_t cfgetispeed(const struct termios *mode) { (void)mode; return B38400; }
speed_t cfgetospeed(const struct termios *mode) { return cfgetispeed(mode); }

int tcgetattr(int fd, struct termios *mode)
{
    int flags = control(fd, CIEL_TTY_GET_ATTR, 0);
    if (flags < 0)
        return -1;
    *mode = defaults;
    mode->c_cc[VMIN] = flags >> CIEL_TTY_MIN_SHIFT;
    mode->c_cc[VTIME] = flags >> CIEL_TTY_TIME_SHIFT;
    mode->c_iflag = (flags >> CIEL_TTY_INPUT_SHIFT) & 15;
    mode->c_lflag = (flags & CIEL_TTY_LINE ? ICANON : 0) | (flags & CIEL_TTY_ECHO ? ECHO : 0) |
                    (flags & CIEL_TTY_SIGNALS ? ISIG : 0) |
                    (flags & CIEL_TTY_ECHONL ? ECHONL : 0) | (flags & CIEL_TTY_NOFLSH ? NOFLSH : 0);
    return 0;
}

void cfmakeraw(struct termios *mode)
{
    *mode = defaults;
}

int tcflush(int fd, int queue)
{
    switch (queue) {
    case TCIFLUSH: return control(fd, CIEL_TTY_FLUSH_INPUT, 0);
    case TCOFLUSH: return control(fd, CIEL_TTY_FLUSH_OUTPUT, 0);
    case TCIOFLUSH: return control(fd, CIEL_TTY_FLUSH_BOTH, 0);
    default: return __result(CIEL_ERR_INVALID);
    }
}

int tcdrain(int fd)
{
    return control(fd, CIEL_TTY_DRAIN, 0);
}

int tcsetattr(int fd, int action, const struct termios *mode)
{
    if (action != TCSANOW && action != TCSADRAIN && action != TCSAFLUSH)
        return __result(CIEL_ERR_INVALID);
    unsigned flags = mode->c_lflag;
    if (flags & ~(ICANON | ECHO | ISIG | ECHONL | NOFLSH) ||
        mode->c_iflag & ~(ICRNL | INLCR | IGNCR | ISTRIP) || mode->c_oflag ||
        mode->c_cflag != CS8 || memcmp(mode->c_cc + VINTR, defaults.c_cc + VINTR, NCCS - VINTR))
        return __result(CIEL_ERR_UNSUPPORTED);
    return control(fd, CIEL_TTY_SET_ATTR, (flags & ICANON ? CIEL_TTY_LINE : 0) |
                   (mode->c_iflag << CIEL_TTY_INPUT_SHIFT) |
                   (flags & ECHONL ? CIEL_TTY_ECHONL : 0) | (flags & NOFLSH ? CIEL_TTY_NOFLSH : 0) |
                   (mode->c_cc[VMIN] << CIEL_TTY_MIN_SHIFT) |
                   (mode->c_cc[VTIME] << CIEL_TTY_TIME_SHIFT) |
                   (action == TCSANOW ? 0 : CIEL_TTY_WAIT_OUTPUT) |
                   (action == TCSAFLUSH ? CIEL_TTY_DISCARD_INPUT : 0) |
                   (flags & ECHO ? CIEL_TTY_ECHO : 0) | (flags & ISIG ? CIEL_TTY_SIGNALS : 0));
}

static int resize(int fd, const struct winsize *size)
{
    if (!size->ws_row || size->ws_row > 32767 || !size->ws_col)
        return __result(CIEL_ERR_INVALID);
    return control(fd, CIEL_TTY_RESIZE, (unsigned)size->ws_row << 16 | size->ws_col);
}

int ioctl(int fd, unsigned long request, ...)
{
    if (request != TIOCGWINSZ && request != TIOCSWINSZ)
        return __result(CIEL_ERR_UNSUPPORTED);
    va_list args;
    va_start(args, request);
    struct winsize *size = va_arg(args, struct winsize *);
    va_end(args);
    if (!size) {
        errno = EFAULT;
        return -1;
    }
    if (request == TIOCSWINSZ)
        return resize(fd, size);
    int value = control(fd, CIEL_TTY_SIZE, 0);
    if (value < 0)
        return -1;
    *size = (struct winsize){.ws_row = value >> 16, .ws_col = value & 65535};
    return 0;
}

int openpty(int *master, int *slave, char *name, const struct termios *mode,
            const struct winsize *size)
{
    if (name)
        return __result(CIEL_ERR_UNSUPPORTED);
    int pair[2];
    if (__result(invoke(CIEL_SYS_PAIR, (uintptr_t)pair, CIEL_PAIR_PTY, 0)) < 0)
        return -1;
    if ((mode && tcsetattr(pair[1], TCSANOW, mode)) || (size && resize(pair[0], size))) {
        close(pair[0]);
        close(pair[1]);
        return -1;
    }
    *master = pair[0];
    *slave = pair[1];
    return 0;
}
