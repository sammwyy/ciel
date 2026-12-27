#include "box.h"

int cmd_clear(int argc, char **argv)
{
    (void)argv;
    return argc == 1 ? !out("\033[2J\033[H") : 2;
}

int cmd_uname(int argc, char **argv)
{
    if (argc == 1)
        return !out("Ciel\n");
    if (argc != 2 || (!eq(argv[1], "-a") && !eq(argv[1], "--all")))
        return 2;
    ciel_system_info_t s;
    return ciel_sysinfo(&s) || !out("Ciel " CIEL_VERSION " ") ||
           !out(s.platform) || !out(" ") || !out(s.cpu) || !out("\n");
}

int cmd_free(int argc, char **argv)
{
    (void)argv;
    if (argc != 1)
        return 2;
    ciel_system_info_t s;
    return ciel_sysinfo(&s) || !number(s.memory_free_kib) || !out(" KiB free of ") ||
           !number(s.memory_total_kib) || !out(" KiB, ") || !number(s.fs_nodes) || !out(" nodes\n");
}

int cmd_date(int argc, char **argv)
{
    (void)argv;
    ciel_system_info_t s;
    return argc == 1 ? ciel_sysinfo(&s) || !out(s.clock) || !out("\n") : 2;
}

int cmd_uptime(int argc, char **argv)
{
    (void)argv;
    ciel_system_info_t s;
    if (argc != 1)
        return 2;
    if (ciel_sysinfo(&s))
        return 1;
    unsigned sec = s.uptime_ms / 1000;
    return !number(sec / 3600) || !out("h ") || !number(sec / 60 % 60) ||
           !out("m ") || !number(sec % 60) || !out("s\n");
}
