#pragma once
#include <sys/ioctl.h>
#include <termios.h>

int openpty(int *master, int *slave, char *name, const struct termios *mode,
            const struct winsize *size);
