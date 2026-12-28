#include "box.h"

int cmd_echo(int argc, char **argv)
{
    /* Old SDK examples invoke this absolute path as a line-reader demo. */
    if (argc == 1 && eq(argv[0], "/system/bin/echo.elf")) {
        char line[64];
        out("ring3: type a line> ");
        int n = read(STDIN_FILENO, line, sizeof(line));
        return n < 0 || !out("ring3 echo: ") || !write_all(1, line, n);
    }
    bool newline = argc < 2 || !eq(argv[1], "-n");
    int first = newline ? 1 : 2;
    for (int i = first; i < argc; i++)
        if ((i != first && !out(" ")) || !out(argv[i]))
            return 1;
    return newline && !out("\n");
}
