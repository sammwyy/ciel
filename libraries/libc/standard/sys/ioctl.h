#pragma once

struct winsize {
    unsigned short ws_row, ws_col, ws_xpixel, ws_ypixel;
};
#define TIOCGWINSZ 0x5401
#define TIOCSWINSZ 0x5402
int ioctl(int fd, unsigned long request, ...);
