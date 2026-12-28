#include "../cli.h"
#include <ciel/crypto.h>
#include <ciel/wifi.h>
#include <crypto.h>

static int show(const ciel_wifi_status_t *s)
{
    static const char *const states[] = {
        "disconnected", "looking for network", "authenticating", "associating",
        "negotiating keys", "connected", "SSID not found", "security mismatch",
        "association refused", "connection timed out", "random source unavailable",
        "link lost"
    };
    static const char *const security[] = {
        "open", "WPA2-PSK/CCMP", "WEP", "WPA-PSK/TKIP", "unsupported security"
    };
    out("wlan0: RTL8821CE, ");
    out(states[s->state]);
    if (s->length) {
        out(" to ");
        for (unsigned i = 0; i < s->length; i++) {
            char c = s->ssid[i];
            write_all(1, c >= 32 && c < 127 ? &c : "?", 1);
        }
        out(", channel ");
        number(s->channel);
    }
    if (s->length || s->state == WIFI_MISMATCH) {
        out(", ");
        out(security[s->security]);
    }
    out("\n");
    return s->state > WIFI_UP;
}

static int digit(char c)
{
    if (c >= '0' && c <= '9')
        return c-'0';
    if (c >= 'A' && c <= 'F')
        return c-'A'+10;
    return c >= 'a' && c <= 'f' ? c-'a'+10 : -1;
}

static bool password(ciel_wifi_join_t *join)
{
    int mode = ciel_tty(0, CIEL_TTY_GET_ATTR, 0);
    if (mode < 0 || ciel_tty(0, CIEL_TTY_SET_ATTR,
            (mode | CIEL_TTY_LINE) & ~(CIEL_TTY_ECHO | CIEL_TTY_SIGNALS)) < 0)
        return false;
    bool wep = join->security == WIFI_WEP;
    if (wep || join->security == WIFI_WPA)
        text(2, "Warning: WEP and WPA/TKIP are obsolete and insecure.\n");
    text(2, wep ? "WEP key 0 (10 or 26 hex digits): " : "Passphrase: ");
    char pass[65];
    int n = read(0, pass, sizeof(pass));
    bool valid = n >= 9 && n <= 64 && pass[n-1] == '\n';
    if (!valid)
        ciel_tty(0, CIEL_TTY_FLUSH_INPUT, 0);
    ciel_tty(0, CIEL_TTY_SET_ATTR, mode);
    text(2, "\n");
    if (wep) {
        valid = valid && (n == 11 || n == 27);
        for (int i = 0; valid && i < n-1; i += 2) {
            int hi = digit(pass[i]), lo = digit(pass[i+1]);
            valid = hi >= 0 && lo >= 0;
            if (valid)
                join->pmk[join->wep_bytes++] = hi*16 + lo;
        }
    } else if (valid)
        valid = !pbkdf2_sha1(pass, n-1, join->ssid, join->length, 4096, join->pmk, 32);
    ciel_secret_clear(pass, sizeof(pass));
    return valid;
}

int wireless(int argc, char **argv)
{
    ciel_wifi_status_t s;
    if (ciel_ioctl(0, CIEL_IOCTL_WIFI_STATUS, (unsigned)&s))
        return error("wifi", "no active wireless adapter");
    if (argc == 1 || (argc == 2 && eq(argv[1], "status")))
        return show(&s);
    if (argc == 2 && eq(argv[1], "disconnect"))
        return ciel_ioctl(0, CIEL_IOCTL_WIFI_LEAVE, 0) != 0;
    if (argc != 3 || !argv[2][0] || strlen(argv[2]) > 32)
        return 2;
    if (s.state >= WIFI_FINDING && s.state <= WIFI_UP)
        return error("wifi", "disconnect first");
    ciel_wifi_join_t join = {.length = strlen(argv[2])};
    memcpy(join.ssid, argv[2], join.length);
    if (eq(argv[1], "connect"))
        join.security = WIFI_WPA2_PSK;
    else if (eq(argv[1], "wpa"))
        join.security = WIFI_WPA;
    else if (eq(argv[1], "wep"))
        join.security = WIFI_WEP;
    else if (!eq(argv[1], "open"))
        return 2;
    bool ready = join.security == WIFI_OPEN || password(&join);
    int result = ready ? ciel_ioctl(0, CIEL_IOCTL_WIFI_JOIN, (unsigned)&join) : -1;
    ciel_secret_clear(&join, sizeof(join));
    if (result)
        return error("wifi", ready ? "join failed" : "invalid key or no interactive terminal");
    for (unsigned i = 0; i < 200; i++) {
        ciel_wait_many(NULL, 0, 100);
        if (ciel_ioctl(0, CIEL_IOCTL_WIFI_STATUS, (unsigned)&s))
            return 1;
        if (s.state > WIFI_UP)
            return show(&s);
        if (s.state == WIFI_UP) {
            ciel_net_settings_t net;
            if (!ciel_ioctl(0, CIEL_IOCTL_NET_GET, (unsigned)&net) && net.configured)
                return show(&s);
        }
    }
    show(&s);
    return error("wifi", s.state == WIFI_UP ? "no DHCP lease; try dhcp wlan0" : "join timed out");
}
