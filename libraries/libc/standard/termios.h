#pragma once

typedef unsigned tcflag_t;
typedef unsigned char cc_t;
enum { VMIN, VTIME, VINTR, VEOF, VERASE, VSUSP, NCCS };
struct termios {
    tcflag_t c_iflag, c_oflag, c_cflag, c_lflag;
    cc_t c_cc[NCCS];
};

#define ICANON 1
#define ECHO 2
#define ISIG 4
#define CS8 0x30
#define TCSANOW 0
#define TCSADRAIN 1
#define TCSAFLUSH 2
#define TCIFLUSH 0
#define TCOFLUSH 1
#define TCIOFLUSH 2

int tcgetattr(int fd, struct termios *mode);
int tcsetattr(int fd, int action, const struct termios *mode);
int tcflush(int fd, int queue);
int tcdrain(int fd);
void cfmakeraw(struct termios *mode);
