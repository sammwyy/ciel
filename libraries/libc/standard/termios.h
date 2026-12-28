#pragma once

typedef unsigned tcflag_t;
typedef unsigned char cc_t;
typedef unsigned speed_t;
enum { VMIN, VTIME, VINTR, VEOF, VERASE, VSUSP, VKILL, NCCS };
enum { B0, B50, B75, B110, B134, B150, B200, B300, B600, B1200, B1800,
       B2400, B4800, B9600, B19200, B38400 };
struct termios {
    tcflag_t c_iflag, c_oflag, c_cflag, c_lflag;
    cc_t c_cc[NCCS];
};

#define ICANON 1
#define ECHO 2
#define ISIG 4
#define ECHONL 8
#define NOFLSH 16
#define IEXTEN 32
#define ICRNL 1
#define INLCR 2
#define IGNCR 4
#define ISTRIP 8
#define BRKINT 16
#define PARMRK 32
#define IXON 64
#define INPCK 128
#define OPOST 1
#define CSIZE 0x30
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
speed_t cfgetispeed(const struct termios *mode);
speed_t cfgetospeed(const struct termios *mode);
