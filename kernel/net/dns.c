/* One bounded cache shared by A and AAAA questions. */

#include <arch/platform.h>
#include <ciel/lib/string.h>
#include <ciel/sched/timer.h>

#include "net_internal.h"

typedef struct {
    char name[128];
    uint8_t server[16];
    uint8_t address[16], type;
    uint64_t expires;
} cached_t;

static cached_t cache[CIEL_DNS_CACHE_MAX];
static unsigned victim;
static uint32_t answer_ttl, dns_hits, dns_misses;
static const uint8_t *question;
static size_t question_size;
static unsigned query_type;

static uint16_t word(const uint8_t *p)
{
    return ((unsigned)p[0] << 8) | p[1];
}

/* Decode only the name needed for the current answer chain. Pointers
 * must refer backwards and each name has a bounded traversal budget. */
static size_t name_at(const uint8_t *packet, size_t size, size_t at, char name[256])
{
    size_t next = 0, out = 0;
    for (unsigned hops = 0; at < size && hops < 128; hops++) {
        unsigned n = packet[at++];
        if (!n) {
            name[out] = 0;
            return next ? next : at;
        }
        if ((n & 0xc0) == 0xc0) {
            if (at == size)
                return 0;
            size_t target = ((n & 63) << 8) | packet[at];
            if (target >= at - 1 || target < 12)
                return 0;
            if (!next)
                next = at + 1;
            at = target;
            continue;
        }
        if (n > 63 || n > size - at || out + n + 1 >= 256)
            return 0;
        if (out)
            name[out++] = '.';
        while (n--) {
            uint8_t c = packet[at++];
            if (!c || c == '.')
                return 0;
            name[out++] = c;
        }
    }
    return 0;
}

void net_dns_receive(const uint8_t *payload, size_t length)
{
    if (!net.dns_waiting || net.dns_received || length < 12 + question_size ||
        word(payload) != net.dns_id || (payload[2] & 0xfa) != 0x80 ||
        word(payload + 4) != 1 || memcmp(payload + 12, question, question_size))
        return;
    unsigned answers = word(payload + 6);
    if (!answers || (payload[3] & 15)) {
        net.dns_waiting = false;
        return;
    }
    char wanted[256], owner[256];
    if (!name_at(payload, length, 12, wanted))
        return;
    size_t at = 12 + question_size;
    uint32_t ttl = 300;
    for (unsigned i = 0; i < answers; i++) {
        at = name_at(payload, length, at, owner);
        if (!at || length - at < 10)
            return;
        const uint8_t *p = payload + at;
        unsigned type = word(p), rdlength = word(p + 8);
        at += 10;
        if (rdlength > length - at)
            return;
        at += rdlength;
        if (word(p + 2) != 1 || kstrcasecmp(owner, wanted))
            continue;
        uint32_t seconds = ((uint32_t)word(p + 4) << 16) | word(p + 6);
        ttl = MIN(ttl, seconds);
        if (type == 5) {
            if (name_at(payload, length, at - rdlength, wanted) != at)
                return;
        } else if (type == query_type && rdlength == (type == 1 ? 4 : 16)) {
            memcpy(net.dns_answer, p + 10, rdlength);
            answer_ttl = ttl;
            net.dns_received = true;
            return;
        }
    }
}

static bool lookup_server(const char *name, void *address, unsigned type,
                          uint32_t dns_v4, bool use_v6, uint64_t deadline)
{
    unsigned bytes = type == 1 ? 4 : 16;
    net.dns_ipv6 = use_v6;
    if (net.dns_ipv6) {
        if (!ip6_resolver(net.dns_peer, deadline))
            return false;
    } else {
        memset(net.dns_peer, 0, 12);
        memcpy(net.dns_peer + 12, &dns_v4, 4);
    }
    for (unsigned i = 0; i < ARRAY_SIZE(cache); i++)
        if (cache[i].type == type && !memcmp(cache[i].server, net.dns_peer, 16) &&
            cache[i].expires > timer_ticks() &&
            !kstrcasecmp(cache[i].name, name)) {
            dns_hits++;
            memcpy(address, cache[i].address, bytes);
            return true;
        }
    dns_misses++;
    uint8_t query[256];
    memset(query, 0, sizeof(query));
    net.dns_id = (uint16_t)(timer_ticks() ^ 0x4E53);
    query[0] = net.dns_id >> 8;
    query[1] = net.dns_id;
    query[2] = 1;
    query[5] = 1;
    uint8_t *p = query + 12;
    const char *label = name;
    while (*label) {
        const char *dot = label;
        while (*dot && *dot != '.')
            dot++;
        size_t length = (size_t)(dot - label);
        if (!length || length > 63 || (size_t)(query + sizeof(query) - p) < length + 6)
            return false;
        *p++ = (uint8_t)length;
        memcpy(p, label, length);
        p += length;
        label = *dot ? dot + 1 : dot;
    }
    *p++ = 0;
    *p++ = 0;
    *p++ = type;
    *p++ = 0;
    *p++ = 1;
    query_type = type;
    question = query + 12;
    question_size = p - question;
    net.dns_waiting = true;
    net.dns_received = false;
    bool sent = net.dns_ipv6 ? ip6_query(net.dns_peer, query, p - query) :
                net_send_udp(dns_v4, 49152, DNS_PORT, query, p - query);
    while (sent && timer_ticks() < deadline && net.dns_waiting && !net.dns_received) {
        net_poll();
        if (!net.dns_received && !net_pause())
            break;
    }
    net.dns_waiting = false;
    question = NULL;
    if (!sent || !net.dns_received)
        return false;
    memcpy(address, net.dns_answer, bytes);
    if (answer_ttl && strlen(name) < sizeof(cache[0].name)) {
        cached_t *entry = cache + victim++ % ARRAY_SIZE(cache);
        strlcpy(entry->name, name, sizeof(entry->name));
        memcpy(entry->server, net.dns_peer, 16);
        entry->type = type;
        memcpy(entry->address, address, bytes);
        entry->expires = timer_ticks() + answer_ttl * 1000;
    }
    return true;
}

static bool lookup(const char *name, void *address, unsigned type, uint32_t timeout_ms)
{
    if (!name || !*name || !address)
        return false;
    uint64_t now = timer_ticks();
    if (!net.config.configured || (!net.config.dns && !net.config.dns2))
        return lookup_server(name, address, type, 0, true, now + timeout_ms);
    uint32_t primary = net.config.dns ? net.config.dns : net.config.dns2;
    uint32_t secondary = (net.config.dns && net.config.dns2 && net.config.dns2 != net.config.dns)
                             ? net.config.dns2 : 0;
    uint32_t slice = secondary ? timeout_ms / 2 : timeout_ms;
    if (lookup_server(name, address, type, primary, false, now + slice))
        return true;
    if (secondary && !net_cancelled())
        return lookup_server(name, address, type, secondary, false, timer_ticks() + slice);
    return false;
}

void net_dns_cache_get(ciel_dns_cache_t *out)
{
    memset(out, 0, sizeof(*out));
    out->capacity = ARRAY_SIZE(cache);
    out->hits = dns_hits;
    out->misses = dns_misses;
    out->dns1 = net.config.dns;
    out->dns2 = net.config.dns2;
    uint64_t now = timer_ticks();
    for (unsigned i = 0; i < ARRAY_SIZE(cache) && out->count < CIEL_DNS_CACHE_MAX; i++) {
        if (!cache[i].type || !cache[i].name[0] || cache[i].expires <= now)
            continue;
        ciel_dns_entry_t *e = &out->entries[out->count++];
        strlcpy(e->name, cache[i].name, sizeof(e->name));
        memcpy(e->address, cache[i].address, sizeof(e->address));
        e->type = cache[i].type;
        e->ttl_sec = (uint32_t)((cache[i].expires - now + 999) / 1000);
    }
}

unsigned net_dns_cache_flush(void)
{
    unsigned cleared = 0;
    uint64_t now = timer_ticks();
    for (unsigned i = 0; i < ARRAY_SIZE(cache); i++) {
        if (cache[i].type && cache[i].expires > now)
            cleared++;
        cache[i].type = 0;
        cache[i].name[0] = 0;
        cache[i].expires = 0;
    }
    return cleared;
}

bool net_dns_lookup(const char *name, uint32_t *address, uint32_t timeout_ms)
{
    uint8_t wire[4];
    if (!address || !lookup(name, wire, 1, timeout_ms))
        return false;
    *address = ((uint32_t)word(wire) << 16) | word(wire + 2);
    return true;
}

bool net_dns_lookup6(const char *name, void *address, uint32_t timeout_ms)
{
    return lookup(name, address, 28, timeout_ms);
}
