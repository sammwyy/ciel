/* Test-only in-memory infrastructure peer. No PCI, radio or host traffic. */
#include <ciel/core/module.h>
#include <ciel/lib/string.h>
#include "rtl.h"
#include "security.h"

static const uint8_t ap[] = {2,0,0,0,0,1}, client[] = {2,0,0,0,0,2};
static uint8_t reply[512];
static unsigned size;

static uint8_t *response(uint8_t type, unsigned body)
{
    memset(reply, 0, sizeof(reply));
    reply[0] = type;
    memcpy(reply+4, client, 6);
    memcpy(reply+10, ap, 6);
    memcpy(reply+16, ap, 6);
    size = body + 24;
    return reply+24;
}

bool rtl_channel(unsigned channel)
{
    if (channel == 11) {
        uint8_t *b = response(0x80, 71);
        b[10] = 17;
        memcpy(b+12, "\0\40Protected station with long name\3\1\13", 37);
        memcpy(b+49, station_rsn, 22);
    } else if (channel == 6) {
        uint8_t *b = response(0x80, 20);
        b[10] = 1;
        memcpy(b+12, "\0\3lab\3\1\6", 8);
    }
    return true;
}

void rtl_peer(const uint8_t *bssid, unsigned aid) { size = 0; }

unsigned rtl_rx(uint8_t *frame, unsigned capacity)
{
    unsigned n = size;
    size = 0;
    if (capacity < n)
        return 0;
    memcpy(frame, reply, n);
    return n;
}

bool rtl_tx(const uint8_t *frame, unsigned n)
{
    if (n < 24 || memcmp(frame+4, ap, 6) || memcmp(frame+10, client, 6))
        return false;
    if (frame[0] == 0xb0 && n == 30)
        response(0xb0, 6)[2] = 2;
    else if (frame[0] == 0 && n >= 33 && !memcmp(frame+28, "\0\3lab", 5))
        response(0x10, 6)[4] = 1;
    else if (frame[0] == 8 && frame[1] == 1 && n == 360 &&
             !memcmp(frame+24, "\xaa\xaa\3\0\0\0\10\0", 8) && frame[55] == 67) {
        /* Return OFFER then ACK with the client's xid and chaddr. */
        uint8_t *llc = response(8, n-24);
        reply[1] = 2;
        memcpy(llc, frame+24, n-24);
        reply[53] = 67;
        reply[55] = 68;
        uint8_t *bootp = reply+60;
        bootp[0] = 2;
        memcpy(bootp+16, "\xc0\0\2\x19", 4);
        bootp[242] = frame[302] == 1 ? 2 : 5;
        memcpy(bootp+243, "\66\4\xc0\0\2\1\1\4\xff\xff\xff\0\xff", 13);
    }
    return true;
}

static bool start(void)
{
    station_init(client);
    return wifi_attach(&station);
}
static void stop(void) {}
const module_entry_t ciel_module = {MODULE_ABI, MODULE_BUILD, start, stop};
