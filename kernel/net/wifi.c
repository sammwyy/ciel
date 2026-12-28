/* Only the pinned network worker touches station state or the radio. */
#include <arch/io.h>
#include <ciel/core/bus.h>
#include <ciel/core/digest.h>
#include <ciel/lib/string.h>
#include <ciel/net/wifi.h>
#include "endpoint.h"

static const wifi_driver_t *wifi;
static ciel_wifi_status_t snapshot;
static ciel_wifi_join_t pending;
static bool queued, scan_pending;

bool wifi_attach(const wifi_driver_t *driver)
{
    if (wifi || ethernet_available())
        return false;
    wifi = driver;
    snapshot = *driver->status;
    ethernet_attach(&driver->link);
    return true;
}

bool wifi_present(void) { return wifi != NULL; }

bool wifi_status(ciel_wifi_status_t *out)
{
    if (!wifi)
        return false;
    bool saved = irq_save();
    *out = snapshot;
    if (queued && (pending.length || scan_pending)) {
        memcpy(out->ssid, pending.ssid, sizeof(out->ssid));
        out->length = pending.length;
        out->security = pending.security;
        out->state = WIFI_FINDING;
    }
    irq_restore(saved);
    return true;
}

static bool submit_request(const ciel_wifi_join_t *join, bool scan)
{
    if (!wifi || (join && (!join->length || join->length > 32 || join->security > WIFI_WPA ||
                           (join->security == WIFI_WEP ? join->wep_bytes != 5 &&
                            join->wep_bytes != 13 : join->wep_bytes != 0))) || !net_async_init())
        return false;
    bool saved = irq_save();
    bool discovering = snapshot.state == WIFI_FINDING && !snapshot.length;
    bool ok = (!join && !scan) || (!queued && (snapshot.state == WIFI_IDLE ||
              snapshot.state > WIFI_UP || (join && discovering)));
    if (ok) {
        secret_clear(&pending, sizeof(pending));
        if (join)
            pending = *join;
        scan_pending = scan;
        queued = true;
        net_worker_wake();
    }
    irq_restore(saved);
    return ok;
}

bool wifi_request(const ciel_wifi_join_t *join) { return submit_request(join, false); }
bool wifi_scan(void) { return wifi && wifi->scan && submit_request(NULL, true); }

bool wifi_result(unsigned index, wifi_ap_t *ap)
{
    if (!wifi || !wifi->result)
        return false;
    bool saved = irq_save();
    const wifi_ap_t *row = queued && scan_pending ? NULL : wifi->result(index);
    if (row)
        *ap = *row;
    irq_restore(saved);
    return row != NULL;
}

unsigned wifi_service(void)
{
    if (!wifi)
        return 0;
    bool saved = irq_save();
    bool submit = queued, scan = scan_pending;
    ciel_wifi_join_t work;
    if (submit) {
        work = pending;
        secret_clear(&pending, sizeof(pending));
        queued = scan_pending = false;
        if (work.length || scan) {
            snapshot.length = work.length;
            snapshot.state = WIFI_FINDING;
        }
    }
    irq_restore(saved);
    if (submit) {
        if (scan)
            wifi->scan();
        else
            wifi->request(work.length ? &work : NULL);
        secret_clear(&work, sizeof(work));
    }
    wifi->poll();
    if (wifi->link.available())
        net_poll();
    saved = irq_save();
    bool was_up = snapshot.state == WIFI_UP;
    snapshot = *wifi->status;
    bool up = snapshot.state == WIFI_UP;
    if (was_up && !up) {
        net.config = (net_config_t){0};
        net.arp_valid = false;
    }
    irq_restore(saved);
    if (was_up && !up)
        bus_publish(&(bus_event_t){ BUS_NETWORK_CHANGED, 0, 0, 0 });
    if (!was_up && up)
        net_request_dhcp();
    return up ? 10 : snapshot.state > WIFI_IDLE && snapshot.state < WIFI_UP ? 5 : 0;
}
