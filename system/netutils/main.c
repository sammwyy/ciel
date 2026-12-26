#include "../cli.h"

static void address(const char *label, unsigned ip)
{
    out(label);
    for (int i = 24; i >= 0; i -= 8) {
        number((ip >> i) & 255);
        out(i ? "." : "\n");
    }
}

int main(int argc, char **argv)
{
    static const struct { const char *name; unsigned action; } commands[] = {
#define LOCAL(...)
#define NET(cmd, action, usage) { #cmd, action },
#include "../commands.def"
    };
    const char *name = leaf(argv[0]);
    if (argc > 1 && (eq(name, "netutils") || eq(name, "netutils.elf"))) {
        name = *++argv;
        argc--;
    }
    for (unsigned i = 0; i < sizeof(commands) / sizeof(*commands); i++) {
        if (!eq(name, commands[i].name))
            continue;
        unsigned op = commands[i].action;
        if (op == 3) {
            ciel_net_settings_t s;
            if (argc != 1 || ciel_ioctl(0, CIEL_IOCTL_NET_GET, (unsigned)&s) || !s.available)
                return error(name, "interface unavailable");
            out(s.configured ? "eth0: up\n" : "eth0: down\n");
            address("  ip ", s.address);
            address("  mask ", s.netmask);
            address("  gateway ", s.gateway);
            address("  dns ", s.dns);
            return !s.configured;
        }
        if (argc != 2 && !(op == 2 && argc == 3))
            return error(name, "expected host and optional HTTP path");
        char response[2048] = {0};
        int result = ciel_network(op, argv[1], argc == 3 ? argv[2] : "/", response);
        if (result < 0)
            return error(name, "cannot submit network request");
        return !text(result ? 2 : 1, response) || result;
    }
    return error("netutils", "expected ping, nslookup, httpget or ifconfig");
}
