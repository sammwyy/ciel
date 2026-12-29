/* One namespace, EC handler and interpreter for all firmware consumers. */
#include <arch/io.h>
#include <ciel/core/module.h>
#include <ciel/device/aml.h>
#include <uacpi/acpi.h>
#include <uacpi/namespace.h>
#include <uacpi/tables.h>
#include <uacpi/utilities.h>
#include "ec.h"

static aml_services_t services;

static uacpi_iteration_decision collect(void *ctx, uacpi_namespace_node *node, uint32_t depth)
{
    aml_nodes_t *d = ctx;
    if (d->count < ARRAY_SIZE(d->node))
        d->node[d->count++] = node;
    else
        d->overflow = true;
    return UACPI_ITERATION_DECISION_CONTINUE;
}

/* uacpi_find_devices filters by the initial _STA. Keep empty bays too:
 * their first pack may be inserted after the boot-time namespace walk. */
static uacpi_iteration_decision device(void *ctx, uacpi_namespace_node *node, uint32_t depth)
{
    static const char *const ids[] = {"PNP0C0A", NULL};
    if (uacpi_device_matches_pnp_id(node, ids))
        return collect(&services.batteries, node, depth);
    uacpi_namespace_node *method;
    if (!uacpi_namespace_node_find(node, "_BCL", &method) &&
        !uacpi_namespace_node_find(node, "_BCM", &method) &&
        !uacpi_namespace_node_find(node, "_BQC", &method))
        return collect(&services.panels, node, depth);
    return UACPI_ITERATION_DECISION_CONTINUE;
}

static bool status(void *node, uint32_t *value)
{
    return !uacpi_eval_sta(node, value);
}

static bool integer(void *node, const char *method, uint32_t *v)
{
    uint64_t value;
    if (uacpi_eval_simple_integer(node, method, &value) || value > UINT32_MAX)
        return false;
    *v = value;
    return true;
}

/* Batteries have a fixed integer prefix followed by strings. For level
 * lists require the complete package to fit, never truncate it. */
static unsigned package(void *node, const char *method, uint32_t *v, unsigned n, bool prefix)
{
    uacpi_object *obj;
    if (uacpi_eval_simple_package(node, method, &obj))
        return 0;
    uacpi_object_array a;
    bool ok = !uacpi_object_get_package(obj, &a) && (prefix ? a.count >= n : a.count <= n);
    if (ok && !prefix)
        n = a.count;
    for (unsigned i = 0; ok && i < n; i++) {
        uint64_t value;
        ok = !uacpi_object_get_integer(a.objects[i], &value) && value <= UINT32_MAX;
        if (ok)
            v[i] = value;
    }
    uacpi_object_unref(obj);
    return ok ? n : 0;
}

static bool brightness(void *node, unsigned level)
{
    uacpi_object *arg = uacpi_object_create_integer(level);
    if (!arg)
        return false;
    uacpi_object_array args = {&arg, 1};
    bool ok = !uacpi_execute(node, "_BCM", &args);
    uacpi_object_unref(arg);
    return ok;
}

static bool panel(void *node)
{
    /* ACPI Appendix B, table B-2. Never change an external output. */
    uint32_t id, outputs[32];
    void *parent = uacpi_namespace_node_parent(node);
    if (!parent || !integer(node, "_ADR", &id))
        return false;
    unsigned n = package(parent, "_DOD", outputs, ARRAY_SIZE(outputs), false);
    for (unsigned i = 0; i < n; i++)
        if ((outputs[i] & 0xffff) == (id & 0xffff) &&
            ((outputs[i] & 0x80000f00u) == 0x80000400u || outputs[i] == 0x110))
            return true;
    return false;
}

static uint32_t type[2];
static uint16_t pm1a, pm1b;

static void prepare_poweroff(void)
{
    struct acpi_fadt *fadt;
    if (uacpi_table_fadt(&fadt) || fadt->pm1_cnt_len < 2 ||
        !package(NULL, "\\_S5_", type, 2, true) || type[0] > 7 || type[1] > 7)
        return;
    uint32_t a = fadt->pm1a_cnt_blk, b = fadt->pm1b_cnt_blk;
    if (!a || a > 0xfffe || b > 0xfffe)
        return;
    pm1a = a;
    pm1b = b;
}

static void poweroff(void)
{
    if (!pm1a)
        return;
    /* Preserve SCI_EN and the other fixed control bits. */
    outw(pm1a, (inw(pm1a) & ~0x3c00) | type[0] << 10 | 0x2000);
    if (pm1b)
        outw(pm1b, (inw(pm1b) & ~0x3c00) | type[1] << 10 | 0x2000);
}

static bool start(void)
{
    if (uacpi_initialize(UACPI_FLAG_NO_ACPI_MODE | UACPI_FLAG_BAD_CSUM_FATAL) ||
        uacpi_namespace_load())
        return false;
    ec_probe();
    if (uacpi_namespace_for_each_child(uacpi_namespace_root(), device, NULL,
            UACPI_OBJECT_DEVICE_BIT, UACPI_MAX_DEPTH_ANY, NULL) ||
        uacpi_namespace_for_each_child(uacpi_namespace_root(), collect, NULL,
            UACPI_OBJECT_THERMAL_ZONE_BIT, UACPI_MAX_DEPTH_ANY, &services.zones))
        return false;
    aml_nodes_t smart = {0};
    uacpi_find_devices("ACPI0002", collect, &smart);
    uacpi_find_devices("ACPI0003", collect, &services.adapters);
    uacpi_find_devices("PNP0C0D", collect, &services.lids);
    if (smart.count && sbs_probe())
        services.smart_read = sbs_read;
    aml_nodes_t *p = &services.panels;
    unsigned used = 0;
    for (unsigned i = 0; i < p->count; i++)
        if (panel(p->node[i]))
            p->node[used++] = p->node[i];
    p->count = used;
    if (!services.batteries.count && !services.smart_read && !services.lids.count &&
        !services.zones.count && !p->count)
        return false;
    prepare_poweroff();
    services.status = status;
    services.integer = integer;
    services.package = package;
    services.brightness = brightness;
    services.poweroff = poweroff;
    return aml_publish(&services);
}

const module_entry_t ciel_module = {MODULE_ABI, MODULE_BUILD, start, uacpi_state_reset};
