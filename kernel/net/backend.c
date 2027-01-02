#include <ciel/net/ethernet.h>
#include <ciel/net/net.h>
#include <ciel/lib/string.h>

static const ethernet_backend_t *active;
static uint64_t rx_bytes, tx_bytes;
static uint32_t rx_packets, tx_packets, tx_errors;

void ethernet_attach(const ethernet_backend_t *backend) { active = backend; }
bool ethernet_available(void) { return active && active->available(); }
const uint8_t *ethernet_mac(void) { return active ? active->mac() : NULL; }

bool ethernet_send(const void *p, size_t n)
{
    if (!active)
        return false;
    bool ok = active->send(p, n);
    if (ok) {
        tx_bytes += n;
        tx_packets++;
    } else {
        tx_errors++;
    }
    return ok;
}

size_t ethernet_receive(void *p, size_t n)
{
    if (!active)
        return 0;
    size_t got = active->receive(p, n);
    if (got) {
        rx_bytes += got;
        rx_packets++;
    }
    return got;
}

void ethernet_io_stats(ciel_io_stats_t *out)
{
    out->net_rx_bytes = rx_bytes;
    out->net_tx_bytes = tx_bytes;
    out->net_rx_packets = rx_packets;
    out->net_tx_packets = tx_packets;
    out->net_tx_errors = tx_errors;
    out->net_available = ethernet_available() ? 1u : 0u;
    const uint8_t *mac = ethernet_mac();
    if (mac)
        memcpy(out->net_mac, mac, 6);
    const net_config_t *cfg = net_config();
    if (cfg && cfg->configured) {
        out->net_configured = 1u;
        out->net_ipv4 = cfg->address;
    }
}
