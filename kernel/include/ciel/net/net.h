/* Small IPv4 network stack over one Ethernet interface. */
#ifndef CIEL_NET_H
#define CIEL_NET_H

#include <ciel/types.h>
#include <uapi/ciel/session.h>
#include <uapi/ciel/settings.h>

typedef struct {
    uint32_t address;
    uint32_t netmask;
    uint32_t gateway;
    uint32_t dns;
    uint32_t dns2;
    bool configured;
} net_config_t;

typedef enum {
    NET_JOB_PING = CIEL_NET_PING,
    NET_JOB_DNS = CIEL_NET_DNS,
    NET_JOB_HTTP = CIEL_NET_HTTP,
    NET_JOB_DHCP = CIEL_NET_DHCP,
    NET_JOB_GET = CIEL_NET_GET,
    NET_JOB_HEAD = CIEL_NET_HEAD,
    NET_JOB_READ = CIEL_NET_READ,
    NET_JOB_CLOSE = CIEL_NET_CLOSE,
    NET_JOB_CONNECT = CIEL_NET_CONNECT,
    NET_JOB_SEND = CIEL_NET_SEND,
    NET_JOB_CHECK,
    NET_JOB_DNS6,
} net_job_kind_t;

typedef struct {
    uint32_t id;
    bool success;
    int value;
    char text[CIEL_NET_BLOCK];
} net_job_result_t;

bool net_init(void);
void net_link_changed(void);
void net_poll(void);
bool net_available(void);
const net_config_t *net_config(void);
bool net_request_dhcp(void);
bool net_configure_manual(uint32_t address, uint32_t netmask,
                          uint32_t gateway, uint32_t dns);
bool net_set_dns(uint32_t dns1, uint32_t dns2);
void net_dns_cache_get(ciel_dns_cache_t *out);
unsigned net_dns_cache_flush(void);
void net_format_address(uint32_t address, char *out, size_t size);
bool net_parse_address(const char *text, uint32_t *out);
bool net_ping(uint32_t address, uint32_t timeout_ms, uint32_t *elapsed_ms);
bool net_dns_lookup(const char *name, uint32_t *address, uint32_t timeout_ms);
bool net_async_init(void);
uint32_t net_async_submit(uint32_t pid, unsigned channel, net_job_kind_t kind, const char *target,
                          const char *path, const char *agent, unsigned bytes);
void net_async_cancel(uint32_t pid);
bool net_async_busy(void);
unsigned net_stream_buffered(uint32_t pid, unsigned channel, void *out);
bool net_async_take_result(net_job_result_t *result);

#endif /* CIEL_NET_H */
