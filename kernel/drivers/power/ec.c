/* Private ACPI EC, polled. Never guess ports or take a shared EC from SMM. */
#include <arch/io.h>
#include <arch/platform.h>
#include <uacpi/opregion.h>
#include <uacpi/resources.h>
#include <uacpi/utilities.h>
#include "ec.h"

static uint16_t data_port, command_port;
static uacpi_namespace_node *controller;
static uint8_t smb;

static bool ready(uint8_t mask, uint8_t value)
{
    uint64_t limit = timer_ticks() + 20;
    do {
        if ((inb(command_port) & mask) == value)
            return true;
        io_wait();
    } while (timer_ticks() < limit);
    return false;
}

static bool transfer(uint8_t address, uint8_t *value, bool write)
{
    if (!ready(3, 0)) /* input and output buffers empty */
        return false;
    outb(command_port, write ? 0x81 : 0x80);
    if (!ready(2, 0))
        return false;
    outb(data_port, address);
    if (write) {
        if (!ready(2, 0))
            return false;
        outb(data_port, *value);
        return ready(2, 0);
    }
    if (!ready(1, 1))
        return false;
    *value = inb(data_port);
    return true;
}

static uacpi_status region(uacpi_region_op op, void *arg)
{
    if (op == UACPI_REGION_OP_ATTACH || op == UACPI_REGION_OP_DETACH)
        return UACPI_STATUS_OK;
    uacpi_region_rw_data *r = arg;
    if ((op != UACPI_REGION_OP_READ && op != UACPI_REGION_OP_WRITE) ||
        r->byte_width != 1 || r->offset > 255)
        return UACPI_STATUS_INVALID_ARGUMENT;
    uint8_t byte = r->value;
    if (!transfer(r->offset, &byte, op == UACPI_REGION_OP_WRITE))
        return UACPI_STATUS_HARDWARE_TIMEOUT;
    r->value = byte;
    return UACPI_STATUS_OK;
}

static uacpi_iteration_decision probe(void *ctx, uacpi_namespace_node *node, uint32_t depth)
{
    uint64_t shared;
    uacpi_status status = uacpi_eval_simple_integer(node, "_GLK", &shared);
    if (status != UACPI_STATUS_NOT_FOUND && (status || shared))
        return UACPI_ITERATION_DECISION_CONTINUE;
    uacpi_resources *list;
    if (uacpi_get_current_resources(node, &list))
        return UACPI_ITERATION_DECISION_CONTINUE;
    uint16_t ports[2] = {0};
    unsigned n = 0;
    for (uacpi_resource *r = list->entries; n < 2 && r->type != UACPI_RESOURCE_TYPE_END_TAG;
         r = UACPI_NEXT_RESOURCE(r)) {
        if (r->type == UACPI_RESOURCE_TYPE_IO && r->io.length == 1 &&
            r->io.minimum == r->io.maximum)
            ports[n++] = r->io.minimum;
        else if (r->type == UACPI_RESOURCE_TYPE_FIXED_IO && r->fixed_io.length == 1)
            ports[n++] = r->fixed_io.address;
    }
    uacpi_free_resources(list);
    if (!ports[0] || !ports[1] || ports[0] == ports[1])
        return UACPI_ITERATION_DECISION_CONTINUE;
    data_port = ports[0];
    command_port = ports[1];
    if (!uacpi_install_address_space_handler(node, UACPI_ADDRESS_SPACE_EMBEDDED_CONTROLLER,
                                             region, NULL))
        controller = node;
    return UACPI_ITERATION_DECISION_BREAK;
}

void ec_probe(void)
{
    uacpi_find_devices("PNP0C09", probe, NULL);
}

/* ACPI EC-SMB-HC, Smart Battery System. Only the default pack at 0x0b.
 * Write the controller registers to issue Read Word, never a charger command. */
static uacpi_iteration_decision find_host(void *ctx, uacpi_namespace_node *node, uint32_t depth)
{
    uint64_t info;
    if (!uacpi_eval_simple_integer(node, "_EC", &info) && (info >> 8) <= 0xda) {
        smb = info >> 8;
        *(bool *)ctx = true;
        return UACPI_ITERATION_DECISION_BREAK;
    }
    return UACPI_ITERATION_DECISION_CONTINUE;
}

bool sbs_probe(void)
{
    const char *ids[] = {"ACPI0001", NULL};
    bool found = false;
    if (controller)
        uacpi_find_devices_at(controller, ids, find_host, &found);
    return found;
}

static bool word(uint8_t command, uint16_t *out)
{
    uint8_t protocol, addr = 0x0b << 1, status, lo, hi;
    if (!transfer(smb, &protocol, false) || protocol ||
        !transfer(smb + 2, &addr, true) || !transfer(smb + 3, &command, true))
        return false;
    protocol = 9;
    if (!transfer(smb, &protocol, true))
        return false;
    uint64_t limit = timer_ticks() + 50;
    do {
        if (!transfer(smb, &protocol, false))
            return false;
        if (!protocol)
            break;
    } while (timer_ticks() < limit);
    if (protocol || !transfer(smb + 1, &status, false) || (status & 0x9f) != 0x80 ||
        !transfer(smb + 4, &lo, false) || !transfer(smb + 5, &hi, false))
        return false;
    *out = lo | hi << 8;
    return true;
}

void sbs_read(ciel_battery_t *b)
{
    b->source = CIEL_BATTERY_SBS;
    uint16_t percent, current, status;
    if (!word(0x16, &status) || !(status & 0x80) || status == 0xffff ||
        !word(0x0d, &percent) || percent > 100 || !word(0x0a, &current))
        return;
    b->packs = 1;
    b->percent = percent;
    b->flags |= CIEL_BATTERY_LEVEL;
    if ((int16_t)current < 0 && (status & 0x40))
        b->flags |= CIEL_BATTERY_DISCHARGING;
    else if ((int16_t)current > 0 && !(status & 0x40))
        b->flags |= CIEL_BATTERY_CHARGING;
}
