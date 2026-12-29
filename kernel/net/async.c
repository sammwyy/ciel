/* Asynchronous network requests.
 *
 * Protocol code remains single-owner: this worker is the only context that
 * performs DNS, ICMP and TCP transactions after boot.  The desktop only
 * submits jobs and drains completed results, so a slow network peer cannot
 * stall input or rendering.
 */

#include <arch/platform.h>
#include <arch/io.h>
#include <ciel/net/net.h>
#include <ciel/net/ethernet.h>
#include <ciel/core/bus.h>
#include <ciel/net/wifi.h>
#include <ciel/lib/printf.h>
#include <ciel/lib/string.h>
#include <ciel/sched/thread.h>
#include "endpoint.h"

#define NET_JOB_QUEUE 16
#define NET_JOB_TEXT  128
#define NET_JOB_PATH  256

typedef struct {
    uint32_t id, pid, channel;
    net_job_kind_t kind;
    char target[NET_JOB_TEXT];
    char path[NET_JOB_PATH];
    char agent[CIEL_HTTP_AGENT_MAX];
    unsigned bytes;
} net_job_t;

static net_job_t jobs[NET_JOB_QUEUE];
static net_job_result_t result;
static uint32_t job_head, job_tail, next_id, owner;
static bool cancelled;
static kernel_thread_t *worker;
static bool socket_kick;
static bool link_changed;

void net_link_changed(void)
{
    if (net_async_init()) {
        link_changed = true;
        net_worker_wake();
    }
}

void net_worker_wake(void)
{
    socket_kick = true;
    thread_wake(worker);
}

static bool ring_full(uint32_t head, uint32_t tail)
{
    return head - tail >= NET_JOB_QUEUE;
}

bool net_cancelled(void)
{
    return owner && cancelled;
}

bool net_async_busy(void)
{
    return link_changed || owner || net.dhcp_waiting || job_tail != job_head;
}

bool net_pause(void)
{
    /* Only boot runs without a scheduler. HLT in the worker prevents
     * the BSP from reaching process_schedule and the desktop tick. */
    if (!worker)
        arch_idle();
    else
        thread_sleep(1);
    return !link_changed && !net_cancelled();
}

void net_async_cancel(uint32_t pid)
{
    if (!pid)
        return;
    for (uint32_t i = job_tail; i != job_head; i++)
        if (jobs[i % NET_JOB_QUEUE].pid == pid)
            jobs[i % NET_JOB_QUEUE].pid = 0;
    if (owner == pid)
        cancelled = true;
    else {
        net_http_release(pid);
        if (worker)
            thread_wake(worker);
    }
}

static void process_job(const net_job_t *job)
{
    char *text = result.text;
    uint32_t address = 0, elapsed = 0;
    char formatted[20];
    bool success = false;

    result.value = 0;
    text[0] = 0;
    if (job->kind == NET_JOB_DHCP) {
        success = net_request_dhcp();
        if (success) {
            net_format_address(net_config()->address, formatted, sizeof(formatted));
            ksnprintf(text, CIEL_NET_BLOCK, "%s: leased %s\n", wifi_present() ? "wlan0" : "eth0", formatted);
        } else
            strlcpy(text, "dhcp: no lease acquired\n", CIEL_NET_BLOCK);
    } else if (job->kind == NET_JOB_CHECK) {
        bool dns = net_dns_lookup("example.com", &address, 1000);
        uint32_t gateway = net_config()->gateway;
        bool ping = !net_cancelled() && gateway && net_ping(gateway, 500, &elapsed);
        result.value = (dns ? 1 : 0) | (ping ? 2 : 0);
        success = true;
    } else if (job->kind == NET_JOB_PING) {
        if (!net_parse_address(job->target, &address))
            success = net_dns_lookup(job->target, &address, 3000);
        else
            success = true;
        if (success && !net_cancelled())
            success = net_ping(address, 1000, &elapsed);
        result.value = elapsed;
        if (success) {
            net_format_address(address, formatted, sizeof(formatted));
            ksnprintf(text, CIEL_NET_BLOCK, "reply from %s (%s): time=%u ms\n",
                      job->target, formatted, elapsed);
        } else {
            ksnprintf(text, CIEL_NET_BLOCK, "ping: timeout or resolution failure for %s\n",
                      job->target);
        }
    } else if (job->kind == NET_JOB_DNS6) {
        success = net_dns_lookup6(job->target, text, 3000);
    } else if (job->kind == NET_JOB_DNS) {
        success = net_dns_lookup(job->target, &address, 3000);
        result.value = address;
        if (success) {
            net_format_address(address, formatted, sizeof(formatted));
            ksnprintf(text, CIEL_NET_BLOCK, "Name: %s\nAddress: %s\n",
                      job->target, formatted);
        } else {
            ksnprintf(text, CIEL_NET_BLOCK, "nslookup: %s: no address found\n",
                      job->target);
        }
    } else if (job->kind == NET_JOB_SEND) {
        result.value = net_stream_send(job->pid, job->channel, job->path, job->bytes);
        success = result.value >= 0;
    } else {
        result.value = net_http_read(job->pid, job->channel, job->kind, job->target,
                                     job->path, job->agent, text);
        success = result.value >= 0;
        if (job->kind == NET_JOB_HTTP && !success)
            strlcpy(text, "HTTP: request failed or response too large\n", CIEL_NET_BLOCK);
    }
    result.success = success;
}

static void net_worker(void *arg)
{
    UNUSED(arg);
    bool acquire = net_available() && !net_config()->configured;
    for (;;) {
        /* Finish any outstanding job before replacing its MAC and lease. */
        if (link_changed) {
            link_changed = false;
            net.config = (net_config_t){0};
            net.arp_valid = false;
            net_ipv6_reset_link();
            acquire = net.initialized = ethernet_available();
            if (acquire)
                memcpy(net.mac, ethernet_mac(), sizeof(net.mac));
            bus_publish(&(bus_event_t){ BUS_NETWORK_CHANGED, 0, 0, 0 });
        }
        if (acquire) {
            acquire = false;
            if (net_request_dhcp()) {
                char address[16];
                net_format_address(net_config()->address, address, sizeof(address));
                klog("[net ] %s (DHCP)\n", address);
            } else
                klog("[net ] No DHCP lease\n");
        }
        net_stream_reap();
        socket_kick = false;
        unsigned wifi_ms = wifi_service();
        unsigned socket_ms = net_sockets_service();
        if (wifi_ms && (!socket_ms || socket_ms > wifi_ms))
            socket_ms = wifi_ms;
        net_job_t job;
        bool have_job = false;
        bool saved = irq_save();
        if (!result.id && job_tail != job_head) {
            job = jobs[job_tail++ % NET_JOB_QUEUE];
            owner = job.pid;
            cancelled = false;
            have_job = owner != 0;
        }
        irq_restore(saved);
        if (have_job) {
            process_job(&job);
            saved = irq_save();
            if (cancelled)
                net_http_release(owner);
            else if (result.value == CIEL_AGAIN && (job.kind == NET_JOB_GET ||
                     job.kind == NET_JOB_HEAD || job.kind == NET_JOB_READ)) {
                /* Resume the same read, never resend the request. A quiet peer
                 * must not monopolize DNS or another process's connection. */
                job.kind = NET_JOB_READ;
                jobs[job_head++ % NET_JOB_QUEUE] = job;
            } else
                result.id = job.id;
            owner = 0;
            irq_restore(saved);
        }
        /* Both submit and completion run on the BSP. Keep the empty
         * check and handoff indivisible with respect to preemption. */
        saved = irq_save();
        if (!link_changed && !socket_kick && (result.id || job_tail == job_head)) {
            if (socket_ms)
                thread_sleep(socket_ms);
            else
                thread_block();
        }
        irq_restore(saved);
    }
}

bool net_async_init(void)
{
    if (worker) return true;
    job_head = job_tail = 0;
    next_id = 1;
    worker = thread_spawn_pinned("net-worker", net_worker, NULL);
    if (worker) thread_detach(worker);
    return worker != NULL;
}

uint32_t net_async_submit(uint32_t pid, unsigned channel, net_job_kind_t kind, const char *target,
                          const char *path, const char *agent, unsigned bytes)
{
    if (!worker || !pid || !target || !target[0] || bytes > NET_JOB_PATH) return 0;
    bool saved = irq_save();
    if (ring_full(job_head + (owner != 0), job_tail)) {
        irq_restore(saved);
        return 0;
    }
    net_job_t *job = &jobs[job_head++ % NET_JOB_QUEUE];
    memset(job, 0, sizeof(*job));
    job->id = next_id++;
    if (!job->id) job->id = next_id++;
    job->kind = kind;
    job->pid = pid;
    job->channel = channel;
    strlcpy(job->target, target, sizeof(job->target));
    if (kind == NET_JOB_SEND) {
        job->bytes = bytes;
        memcpy(job->path, path, bytes);
    } else
        strlcpy(job->path, path && path[0] ? path : "/", sizeof(job->path));
    if (agent)
        strlcpy(job->agent, agent, sizeof(job->agent));
    uint32_t id = job->id;
    irq_restore(saved);
    thread_wake(worker);
    return id;
}

bool net_async_take_result(net_job_result_t *out)
{
    if (!out) return false;
    bool saved = irq_save();
    if (!result.id) {
        irq_restore(saved);
        return false;
    }
    *out = result;
    result.id = 0;
    if (job_tail != job_head)
        thread_wake(worker);
    irq_restore(saved);
    return true;
}
