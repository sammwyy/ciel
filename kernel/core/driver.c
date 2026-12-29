/* Driver registry and deterministic device binding. */

#include <ciel/device/driver.h>
#include <ciel/kernel.h>
#include <ciel/lib/printf.h>
#include <ciel/lib/string.h>
#include <ciel/mm/heap.h>

/* Drivers retain both pointers. Grow in small, non-moving chunks so a
 * seven-device PC never has to reserve a full registry. */
enum { DEVICE_CHUNK = 16 };
typedef struct {
    kernel_device_t device;
    pci_device_t pci;
} slot_t;

static kernel_driver_t *drivers[DRIVER_MAX];
static slot_t *chunks[DEVICE_MAX / DEVICE_CHUNK];
static size_t device_total;
static bool enumerated;

static slot_t *slot_at(size_t index)
{
    return &chunks[index / DEVICE_CHUNK][index % DEVICE_CHUNK];
}

void driver_init_phase(init_phase_t phase)
{
    extern const initcall_t __initcalls_start[], __initcalls_end[];
    for (const initcall_t *call = __initcalls_start; call < __initcalls_end; call++)
        if (call->phase == phase)
            call->run();
}

static size_t bind_devices(kernel_driver_t *only);

void driver_model_init(void)
{
    memset(drivers, 0, sizeof(drivers));
    device_total = 0;
    enumerated = false;
}

bool driver_register(kernel_driver_t *driver)
{
    if (!driver || !driver->name || !driver->match || !driver->probe ||
        driver->registered)
        return false;
    for (size_t i = 0; i < ARRAY_SIZE(drivers); i++) {
        if (drivers[i])
            continue;
        drivers[i] = driver;
        driver->registered = true;
        if (enumerated)
            bind_devices(driver);
        klog("[drv ] registered %s\n", driver->name);
        return true;
    }
    return false;
}

bool driver_unregister(kernel_driver_t *driver)
{
    if (!driver || !driver->registered)
        return false;
    for (size_t i = 0; i < device_total; i++) {
        kernel_device_t *device = device_at(i);
        if (device->bound && device->driver == driver) {
            if (driver->remove)
                driver->remove(device);
            device->driver = NULL;
            device->bound = false;
        }
    }
    for (size_t i = 0; i < ARRAY_SIZE(drivers); i++)
        if (drivers[i] == driver)
            drivers[i] = NULL;
    driver->registered = false;
    return true;
}

size_t driver_count(void)
{
    size_t count = 0;
    for (size_t i = 0; i < ARRAY_SIZE(drivers); i++)
        if (drivers[i])
            count++;
    return count;
}

size_t device_count(void)
{
    return device_total;
}

static slot_t *new_slot(void)
{
    if (device_total >= DEVICE_MAX)
        return NULL;
    size_t chunk = device_total / DEVICE_CHUNK;
    if (!chunks[chunk]) {
        chunks[chunk] = kmalloc(DEVICE_CHUNK * sizeof(slot_t));
        if (!chunks[chunk])
            return NULL;
    }
    slot_t *slot = slot_at(device_total++);
    memset(slot, 0, sizeof(*slot));
    return slot;
}

kernel_device_t *device_register(const char *name, device_bus_t bus, void *bus_data)
{
    slot_t *slot = bus_data ? new_slot() : NULL;
    if (!slot)
        return NULL;
    kernel_device_t *device = &slot->device;
    ksnprintf(device->name, sizeof(device->name), "%s", name ? name :
              "device");
    device->bus = bus;
    device->bus_data = bus_data;
    return device;
}

void device_unregister(kernel_device_t *device)
{
    if (!device || (!device->bound && !device->bus_data))
        return;
    if (device->bound && device->driver && device->driver->remove)
        device->driver->remove(device);
    device->bound = false;
    device->driver = NULL;
    device->bus_data = NULL;
}

kernel_device_t *device_at(size_t index)
{
    return index < device_total ? &slot_at(index)->device : NULL;
}

size_t driver_bind_all(void)
{
    enumerated = true;
    return bind_devices(NULL);
}

static size_t bind_devices(kernel_driver_t *only)
{
    size_t bound = 0;
    for (size_t d = 0; d < device_total; d++) {
        kernel_device_t *device = device_at(d);
        if (device->bound || !device->bus_data)
            continue;
        for (size_t i = 0; i < ARRAY_SIZE(drivers); i++) {
            kernel_driver_t *driver = drivers[i];
            if (!driver || (only && driver != only) || driver->bus != device->bus ||
                !driver->match(device))
                continue;
            if (!driver->probe(device))
                continue;
            device->driver = driver;
            device->bound = true;
            bound++;
            klog("[drv ] %s bound to %s\n", driver->name, device->name);
            break;
        }
    }
    return bound;
}

kernel_device_t *driver_model_add_pci(const pci_device_t *pci)
{
    slot_t *slot = pci ? new_slot() : NULL;
    if (!slot)
        return NULL;
    slot->pci = *pci;
    slot->device.bus = DEVICE_BUS_PCI;
    slot->device.bus_data = &slot->pci;
    ksnprintf(slot->device.name, sizeof(slot->device.name), "pci:%02x:%02x.%u",
              pci->bus, pci->slot, pci->func);
    return &slot->device;
}
