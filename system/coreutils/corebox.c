#include "box.h"

static const struct {
    const char *name, *usage;
    int (*run)(int, char **);
} commands[] = {
#define LOCAL(name, entry, usage) { #name, usage, cmd_##entry },
#define NET(...)
#include "../commands.def"
};

int main(int argc, char **argv)
{
    const char *name = leaf(argv[0]);
    if (eq(name, "corebox") || eq(name, "corebox.elf")) {
        if (argc == 1 || eq(argv[1], "--help")) {
            for (unsigned i = 0; i < sizeof(commands) / sizeof(*commands); i++) {
                out(commands[i].name);
                out(" ");
                out(commands[i].usage);
                out("\n");
            }
            return 0;
        }
        argc--;
        name = *++argv;
    }
    for (unsigned i = 0; i < sizeof(commands) / sizeof(*commands); i++) {
        unsigned n = strlen(commands[i].name);
        if (strncmp(name, commands[i].name, n) || (name[n] && !eq(name + n, ".elf")))
            continue;
        int status = commands[i].run(argc, argv);
        if (status == 2) {
            text(2, "usage: ");
            text(2, name);
            text(2, " ");
            text(2, commands[i].usage);
            text(2, "\n");
        }
        return status;
    }
    return error("corebox: unknown command", name);
}
