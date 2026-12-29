/* ACPI control-method batteries and Smart Battery fallback. */
#include <ciel/core/module.h>
#include <ciel/device/aml.h>

static const aml_services_t *aml;

static void read_packs(ciel_battery_t *b)
{
    const aml_nodes_t *bays = &aml->batteries;
    uint64_t remaining = 0, full = 0;
    uint32_t units = 0;
    bool valid = !bays->overflow, critical = true;
    b->source = CIEL_BATTERY_ACPI;
    for (unsigned i = 0; i < bays->count; i++) {
        void *node = bays->node[i];
        uint32_t sta, bst[4], info[4];
        if (!aml->status(node, &sta)) {
            valid = false;
            continue;
        }
        if ((sta & 0x11) != 0x11)
            continue;
        b->packs++;
        if (!aml->package(node, "_BST", bst, 4, true) || bst[0] > 15 || (bst[0] & 3) == 3) {
            valid = false;
            continue;
        }
        b->flags |= bst[0] & 3;
        critical &= !!(bst[0] & 4);
        unsigned start = aml->package(node, "_BIX", info, 4, true) ? 1 : 0;
        if (!start && !aml->package(node, "_BIF", info, 3, true)) {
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
    if (aml->batteries.count)
        read_packs(b);
    if (!b->packs && aml->smart_read)
        aml->smart_read(b);
    const aml_nodes_t *ac = &aml->adapters;
    bool known = ac->count && !ac->overflow;
    for (unsigned i = 0; i < ac->count; i++) {
        uint32_t online;
        if (!aml->integer(ac->node[i], "_PSR", &online) || online > 1)
            known = false;
        else if (online) {
            b->flags |= CIEL_AC_ONLINE | CIEL_AC_KNOWN;
            return;
        }
    }
    if (known)
        b->flags |= CIEL_AC_KNOWN;
    else if (ac->count)
        b->flags &= ~CIEL_BATTERY_DISCHARGING;
}

static bool start(void)
{
    aml = aml_services();
    if (!aml || (!aml->batteries.count && !aml->smart_read))
        return false;
    battery_attach(read_battery, aml->poweroff);
    return true;
}

static void cleanup(void) {}
const module_entry_t ciel_module = {MODULE_ABI, MODULE_BUILD, start, cleanup};
