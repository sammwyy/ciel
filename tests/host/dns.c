#include <string.h>
#include "../../kernel/net/net_internal.h"

net_state_t net;
static uint64_t ticks;
static unsigned queries;

uint64_t timer_ticks(void) { return ticks; }
bool net_pause(void) { return false; }
bool net_cancelled(void) { return false; }
void net_poll(void) {}
bool ip6_resolver(uint8_t peer[16], uint64_t deadline) { return false; }
bool ip6_query(const uint8_t peer[16], const void *data, unsigned n) { return false; }

bool net_send_udp(uint32_t destination, uint16_t source_port, uint16_t destination_port,
                  const void *payload, size_t length)
{
    static const uint8_t records[] = {
        0xc0,12, 0,5, 0,1, 0,0,0,2, 0,8, 5,'a','l','i','a','s',0xc0,16,
        5,'a','l','i','a','s',0xc0,16, 0,1, 0,1, 0,0,0,30, 0,4, 192,0,2,7
    };
    uint8_t reply[512];
    queries++;
    memcpy(reply, payload, length);
    reply[2] = 0x81;
    reply[7] = 2;
    memcpy(reply + length, records, sizeof(records));
    size_t size = length + sizeof(records);
    if (reply[length - 3] == 28) {
        reply[size - 13] = 28;
        reply[size - 5] = 16;
        memcpy(reply + size - 4, (uint8_t[16]){0x20, 1, 0xd, 0xb8, [15] = 7}, 16);
        size += 12;
    }
    net_dns_receive(reply, size - 1);
    if (net.dns_received)
        return false;
    net_dns_receive(reply, size);
    return true;
}

bool dns_cache_test(void)
{
    uint32_t address;
    net.config = (net_config_t){.dns = 1, .configured = true};
    if (!net_dns_lookup("www.test", &address, 10) || address != 0xc0000207)
        return false;
    ticks = 1999;
    if (!net_dns_lookup("WWW.test", &address, 10) || queries != 1)
        return false;
    ticks = 2000;
    if (!net_dns_lookup("www.test", &address, 10) || queries != 2)
        return false;
    net.config.dns++;
    uint8_t v6[16];
    if (!(net_dns_lookup("www.test", &address, 10) && queries == 3 &&
          net_dns_lookup6("www.test", v6, 10) && queries == 4 &&
          !memcmp(v6, (uint8_t[16]){0x20, 1, 0xd, 0xb8, [15] = 7}, 16) &&
          net_dns_lookup6("WWW.TEST", v6, 10) && queries == 4 &&
          net_dns_lookup("www.test", &address, 10) && address == 0xc0000207 && queries == 4))
        return false;
    ciel_dns_cache_t snap;
    net_dns_cache_get(&snap);
    if (snap.count < 2 || snap.hits < 3 || snap.misses < 4 || snap.capacity < 4)
        return false;
    if (net_dns_cache_flush() < 2)
        return false;
    net_dns_cache_get(&snap);
    return snap.count == 0;
}
