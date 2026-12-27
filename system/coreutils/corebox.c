#include "box.h"

static const struct {
    command_help_t help;
    int (*run)(int, char **);
} commands[] = {
#define LOCAL(name, entry, group, usage, desc) {{ #name, usage, desc }, cmd_##entry },
#define NET(...)
#include "../commands.def"
};

int main(int argc, char **argv)
{
    const char *name = leaf(argv[0]);
    if (eq(name, "corebox") || eq(name, "corebox.elf")) {
        if (argc == 1 || help_flag(argv[1])) {
            out("Usage: corebox COMMAND [ARG]...\n\n");
            for (unsigned i = 0; i < sizeof(commands) / sizeof(*commands); i++) {
                out(commands[i].help.name);
                out(" ");
                out(commands[i].help.args);
                out("\n");
            }
            return 0;
        }
        argc--;
        name = *++argv;
    }
    for (unsigned i = 0; i < sizeof(commands) / sizeof(*commands); i++) {
        const command_help_t *help = &commands[i].help;
        unsigned n = strlen(help->name);
        if (strncmp(name, help->name, n) || (name[n] && !eq(name + n, ".elf")))
            continue;
        if (argc == 2 && (eq(argv[1], "--help") ||
                          (eq(argv[1], "-h") && !eq(help->name, "ls") && !eq(help->name, "echo"))))
            return command_help(help, 1);
        int status = commands[i].run(argc, argv);
        return status == 2 ? command_help(help, 2) : status;
    }
    return error("corebox: unknown command", name);
}
