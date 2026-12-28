#include "../cli.h"
#include <ciel/wifi.h>

int http(int argc, char **argv);
int wireless(int argc, char **argv);

static const char *device(void)
{
    ciel_wifi_status_t status;
    return ciel_ioctl(0, CIEL_IOCTL_WIFI_STATUS, (unsigned)&status) ? "eth0" : "wlan0";
}

static void address(const char *label, unsigned ip)
{
    out(label);
    for (int i = 24; i >= 0; i -= 8) {
        number((ip >> i) & 255);
        out(i ? "." : "\n");
    }
}

static int interface(int argc, char **argv)
{
    int i = argc > 1 && (eq(argv[1], "-a") || eq(argv[1], "--all")) ? 2 : 1;
    const char *dev = device();
    if (argc != i && (argc != i + 1 || !eq(argv[i], dev)))
        return 2;
    ciel_net_settings_t s;
    if (ciel_ioctl(0, CIEL_IOCTL_NET_GET, (unsigned)&s) || !s.available)
        return error(argv[0], "interface unavailable");
    out(dev);
    out(s.configured ? ": up\n" : ": down\n");
    address("  ip ", s.address);
    address("  mask ", s.netmask);
    address("  gateway ", s.gateway);
    address("  dns ", s.dns);
    return !s.configured;
}

static int query(unsigned op, const char *host, bool quiet, bool numeric)
{
    char response[CIEL_NET_BLOCK];
    int result = ciel_network(op, host, "/", response);
    if (result < 0)
        return error("network", "interface unavailable or not configured");
    if (quiet)
        return result;
    if (numeric && !result) {
        const char *p = response;
        while (*p && *p != '(')
            p++;
        if (*p) {
            const char *start = ++p;
            while (*p && *p != ')')
                p++;
            if (*p)
                return !out("reply from ") || !write_all(1, start, p - start) || !out(p + 1);
        }
    }
    return !text(result ? 2 : 1, response) || result;
}

static int lease(int argc, char **argv)
{
    const char *dev = device();
    if (argc != 1 && (argc != 2 || !eq(argv[1], dev)))
        return 2;
    if (ciel_tty(2, CIEL_TTY_SIZE, 0) > 0) {
        text(2, dev);
        text(2, ": requesting DHCP lease...\n");
    }
    return query(CIEL_NET_DHCP, dev, false, false);
}

static int lookup_host(int argc, char **argv)
{
    if (argc == 3 && (eq(argv[1], "-type=A") || eq(argv[1], "-query=A")))
        argv++, argc--;
    return argc == 2 && argv[1][0] != '-' ? query(CIEL_NET_DNS, argv[1], false, false) : 2;
}

static int ping(int argc, char **argv)
{
    int count = 1, interval = 1, received = 0;
    bool quiet = false, numeric = false;
    const char *host = NULL;
    for (int i = 1; i < argc; i++) {
        if (argv[i][0] != '-') {
            if (host)
                return 2;
            host = argv[i];
            continue;
        }
        for (const char *p = argv[i] + 1; *p; p++) {
            if (*p == 'q')
                quiet = true;
            else if (*p == 'n')
                numeric = true;
            else if (*p == 'c' || *p == 'i') {
                int n = decimal(p[1] ? p + 1 : ++i < argc ? argv[i] : NULL);
                if (n < 0 || (*p == 'c' ? !n : n > 2147483))
                    return 2;
                if (*p == 'c')
                    count = n;
                else
                    interval = n;
                break;
            } else
                return 2;
        }
    }
    if (!host)
        return 2;
    for (int i = 0; i < count; i++) {
        if (i && interval)
            ciel_wait_many(NULL, 0, interval * 1000);
        received += query(CIEL_NET_PING, host, quiet, numeric) == 0;
    }
    if (count > 1 || quiet) {
        number(count);
        out(" transmitted, ");
        number(received);
        out(" received\n");
    }
    return !received;
}

int main(int argc, char **argv)
{
    static const struct {
        command_help_t help;
        int (*run)(int, char **);
    } commands[] = {
#define LOCAL(...)
#define NET(cmd, action, group, usage, desc) {{ #cmd, usage, desc }, action },
#include "../commands.def"
    };
    const char *name = leaf(argv[0]);
    if (eq(name, "netutils") || eq(name, "netutils.elf")) {
        if (argc == 1 || help_flag(argv[1])) {
            out("Usage: netutils COMMAND [ARG]...\n\n");
            for (unsigned i = 0; i < sizeof(commands) / sizeof(*commands); i++) {
                out("  ");
                out(commands[i].help.name);
                out(" ");
                out(commands[i].help.args);
                out("\n");
            }
            return 0;
        }
        name = *++argv;
        argc--;
    }
    for (unsigned i = 0; i < sizeof(commands) / sizeof(*commands); i++) {
        const command_help_t *help = &commands[i].help;
        if (!eq(name, help->name))
            continue;
        if (argc == 2 && help_flag(argv[1]))
            return command_help(help, 1);
        int status = commands[i].run(argc, argv);
        return status == 2 ? command_help(help, 2) : status;
    }
    return error("netutils: unknown command", name);
}
