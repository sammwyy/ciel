/* ACPI control-method batteries, AC adapters and legacy S5. */
#include <arch/io.h>
#include <ciel/core/module.h>
#include <uacpi/acpi.h>
#include <uacpi/namespace.h>
#include <uacpi/tables.h>
#include <uacpi/utilities.h>
#include "ec.h"

typedef struct {
    uacpi_namespace_node *node[4];
    unsigned count;
    bool overflow;
} devices_t;

static devices_t batteries, adapters, smart;
static bool have_sbs;

static uacpi_iteration_decision collect(void *ctx, uacpi_namespace_node *node, uint32_t depth)
{
    devices_t *d = ctx;
    if (d->count < ARRAY_SIZE(d->node))
        d->node[d->count++] = node;
    else
        d->overflow = true;
    return UACPI_ITERATION_DECISION_CONTINUE;
}

/* uacpi_find_devices filters by the initial _STA. Keep empty bays too:
 * their first pack may be inserted after the boot-time namespace walk. */
static uacpi_iteration_decision bay(void *ctx, uacpi_namespace_node *node, uint32_t depth)
{
    static const char *const ids[] = {"PNP0C0A", NULL};
    if (uacpi_device_matches_pnp_id(node, ids))
        return collect(ctx, node, depth);
    return UACPI_ITERATION_DECISION_CONTINUE;
}

/* Read just the integer prefix. Firmware owns the rest of the package. */
static bool integers(uacpi_namespace_node *node, const char *method, uint32_t *v, unsigned n)
{
    uacpi_object *obj;
    if (uacpi_eval_simple_package(node, method, &obj))
        return false;
    uacpi_object_array a;
    bool ok = !uacpi_object_get_package(obj, &a) && a.count >= n;
    for (unsigned i = 0; ok && i < n; i++) {
        uint64_t value;
        ok = !uacpi_object_get_integer(a.objects[i], &value) && value <= UINT32_MAX;
        if (ok)
            v[i] = value;
    }
    uacpi_object_unref(obj);
    return ok;
}

static void read_packs(ciel_battery_t *b)
{
    uint64_t remaining = 0, full = 0;
    uint32_t units = 0;
    bool valid = !batteries.overflow, critical = true;
    b->source = CIEL_BATTERY_ACPI;
    for (unsigned i = 0; i < batteries.count; i++) {
        uacpi_namespace_node *node = batteries.node[i];
        uint32_t sta, bst[4], info[4];
        if (uacpi_eval_sta(node, &sta)) {
            valid = false;
            continue;
        }
        if ((sta & 0x11) != 0x11)
            continue;
        b->packs++;
        if (!integers(node, "_BST", bst, 4) || bst[0] > 15 || (bst[0] & 3) == 3) {
            valid = false;
            continue;
        }
        b->flags |= bst[0] & 3;
        critical &= !!(bst[0] & 4);
        unsigned start = integers(node, "_BIX", info, 4) ? 1 : 0;
        if (!start && !integers(node, "_BIF", info, 3)) {
            valid = false;
            continue;
        }
        uint32_t capacity = info[start + 2];
        if (!capacity || capacity > INT32_MAX || bst[2] > INT32_MAX ||
            info[start] > 1 || (full && units != info[start])) {
            valid = false;
            continue;
        }
        units = info[start];
        full += capacity;
        remaining += MIN(bst[2], capacity);
    }
    if (valid && full) {
        b->percent = (remaining * 100 + full / 2) / full;
        b->flags |= CIEL_BATTERY_LEVEL;
        if (critical)
            b->flags |= CIEL_BATTERY_CRITICAL;
    }
}

static void read_battery(ciel_battery_t *b)
{
    if (batteries.count)
        read_packs(b);
    if (!b->packs && have_sbs)
        sbs_read(b);
    bool known = adapters.count && !adapters.overflow;
    for (unsigned i = 0; i < adapters.count; i++) {
        uint64_t online;
        if (uacpi_eval_simple_integer(adapters.node[i], "_PSR", &online) || online > 1)
            known = false;
        else if (online) {
            b->flags |= CIEL_AC_ONLINE | CIEL_AC_KNOWN;
            return;
        }
    }
    if (known)
        b->flags |= CIEL_AC_KNOWN;
    else if (adapters.count)
        b->flags &= ~CIEL_BATTERY_DISCHARGING;
}

static uint32_t type[2];
static uint16_t pm1a, pm1b;

static void prepare_poweroff(void)
{
    struct acpi_fadt *fadt;
    if (uacpi_table_fadt(&fadt) || fadt->pm1_cnt_len < 2 ||
        !integers(NULL, "\\_S5_", type, 2) || type[0] > 7 || type[1] > 7)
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
    if (uacpi_namespace_for_each_child(uacpi_namespace_root(), bay, NULL,
            UACPI_OBJECT_DEVICE_BIT, UACPI_MAX_DEPTH_ANY, &batteries))
        return false;
    uacpi_find_devices("ACPI0002", collect, &smart);
    uacpi_find_devices("ACPI0003", collect, &adapters);
    have_sbs = smart.count && sbs_probe();
    if (!batteries.count && !have_sbs)
        return false;
    prepare_poweroff();
    battery_attach(read_battery, poweroff);
    return true;
}

const module_entry_t ciel_module = {MODULE_ABI, MODULE_BUILD, start, uacpi_state_reset};
