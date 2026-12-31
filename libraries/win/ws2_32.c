#include <arpa/inet.h>
#include <errno.h>
#include <netdb.h>
#include <unistd.h>
#include "bridge.h"

typedef struct {
    uint16_t version, high;
    char description[257], status[129];
    uint16_t sockets, datagram;
    char *vendor;
} startup_t;
_Static_assert(sizeof(startup_t) == 400, "Win32 WSADATA");
static int error;
static unsigned users;

static int WINAPI WSAStartup(unsigned version, startup_t *out)
{
    if (!out) return 10014;
    if (version != 1 && version != 0x101 && version != 2 && version != 0x102 && version != 0x202)
        return 10092;
    *out = (startup_t){version, 0x202, "Ciel IPv4", "Running", 16, 1472, NULL};
    users++;
    return 0;
}
static int WINAPI WSACleanup(void)
{
    if (!users) { error = 10093; return -1; }
    users--;
    return 0;
}
static int WINAPI WSAGetLastError(void) { return error; }
static void WINAPI WSASetLastError(int value) { error = value; }

static int result(int rc)
{
    if (rc >= 0) return rc;
    switch (errno) {
    case EAGAIN: error = 10035; break;
    case ENOTSOCK: case EBADF: error = 10038; break;
    case EMSGSIZE: error = 10040; break;
    case EPROTONOSUPPORT: error = 10043; break;
    case EAFNOSUPPORT: error = 10047; break;
    case EADDRINUSE: error = 10048; break;
    case EADDRNOTAVAIL: error = 10049; break;
    case ENETUNREACH: error = 10051; break;
    case ECONNRESET: error = 10054; break;
    case ENOTCONN: error = 10057; break;
    case ETIMEDOUT: error = 10060; break;
    case ECONNREFUSED: error = 10061; break;
    default: error = 10022; break;
    }
    return -1;
}

static int WINAPI ws_socket(int family, int type, int protocol)
{
    if (!users) { error = 10093; return -1; }
    if (family != AF_INET) { error = 10047; return -1; }
    return result(socket(family, type, protocol));
}
static int WINAPI closesocket(int s) { return result(close(s)); }
static int WINAPI ws_bind(int s, struct sockaddr *a, int n) { return result(bind(s, a, n)); }
static int WINAPI ws_connect(int s, struct sockaddr *a, int n) { return result(connect(s, a, n)); }
static int WINAPI ws_listen(int s, int backlog) { return result(listen(s, backlog)); }
static int WINAPI ws_accept(int s, struct sockaddr *a, unsigned *n) { return result(accept(s, a, n)); }
static int WINAPI ws_getsockname(int s, struct sockaddr *a, unsigned *n) { return result(getsockname(s, a, n)); }
static int WINAPI ws_getpeername(int s, struct sockaddr *a, unsigned *n) { return result(getpeername(s, a, n)); }
static int WINAPI ws_shutdown(int s, int how) { return result(shutdown(s, how)); }
static int WINAPI ws_send(int s, const void *p, int n, int flags)
{
    if (n < 0 || flags) { error = 10022; return -1; }
    return result(send(s, p, n, 0));
}
static int WINAPI ws_recv(int s, void *p, int n, int flags)
{
    if (n < 0 || (flags & ~2)) { error = 10022; return -1; }
    return result(recv(s, p, n, flags));
}
static int WINAPI ws_sendto(int s, const void *p, int n, int flags, struct sockaddr *a, int len)
{
    if (n < 0 || flags) { error = 10022; return -1; }
    return result(sendto(s, p, n, 0, a, len));
}
static int WINAPI ws_recvfrom(int s, void *p, int n, int flags, struct sockaddr *a, unsigned *len)
{
    if (n < 0 || (flags & ~2)) { error = 10022; return -1; }
    return result(recvfrom(s, p, n, flags, a, len));
}
static unsigned WINAPI ws_htonl(unsigned n) { return htonl(n); }
static uint16_t WINAPI ws_htons(uint16_t n) { return htons(n); }
static unsigned WINAPI ws_inet_addr(const char *s) { return inet_addr(s); }
static const char *WINAPI ws_inet_ntoa(unsigned ip)
{
    static char text[16];
    return inet_ntop(AF_INET, &ip, text, sizeof(text));
}

static void *WINAPI ws_gethostbyname(const char *name)
{
    static struct {
        char *name, **aliases;
        uint16_t type, length;
        char **list;
    } host;
    static char canonical[256], *aliases[1], *addresses[2];
    static struct in_addr ip;
    struct addrinfo *answer, hints = {.ai_family = AF_INET, .ai_socktype = SOCK_STREAM};
    if (!name || strlen(name) >= sizeof(canonical) || getaddrinfo(name, NULL, &hints, &answer)) {
        error = 11001;
        return NULL;
    }
    ip = ((struct sockaddr_in *)answer->ai_addr)->sin_addr;
    freeaddrinfo(answer);
    strcpy(canonical, name);
    addresses[0] = (char *)&ip;
    host = (__typeof__(host)){canonical, aliases, AF_INET, 4, addresses};
    return &host;
}

void *ciel_win_resolve(const char *symbol, uint16_t ordinal)
{
    /* Original Winsock 1.1 ordinals are retained by WS2_32. */
#define WSA(id, name, fn) if (symbol ? !strcmp(symbol, #name) : ordinal == id) return fn
    WSA(1, accept, ws_accept); WSA(2, bind, ws_bind); WSA(3, closesocket, closesocket);
    WSA(4, connect, ws_connect); WSA(5, getpeername, ws_getpeername);
    WSA(6, getsockname, ws_getsockname); WSA(8, htonl, ws_htonl); WSA(9, htons, ws_htons);
    WSA(10, inet_addr, ws_inet_addr); WSA(11, inet_ntoa, ws_inet_ntoa);
    WSA(13, listen, ws_listen); WSA(14, ntohl, ws_htonl); WSA(15, ntohs, ws_htons);
    WSA(16, recv, ws_recv); WSA(17, recvfrom, ws_recvfrom);
    WSA(19, send, ws_send); WSA(20, sendto, ws_sendto);
    WSA(22, shutdown, ws_shutdown); WSA(23, socket, ws_socket);
    WSA(52, gethostbyname, ws_gethostbyname);
    WSA(111, WSAGetLastError, WSAGetLastError); WSA(112, WSASetLastError, WSASetLastError);
    WSA(115, WSAStartup, WSAStartup); WSA(116, WSACleanup, WSACleanup);
    return NULL;
}
