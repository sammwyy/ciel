/* Small kernel device/driver model. */
#ifndef CIEL_DRIVER_H
#define CIEL_DRIVER_H

#include <ciel/kernel.h>
#include <ciel/core/module.h>
#include <ciel/device/pci.h>
#include <ciel/types.h>

#define DRIVER_MAX 160
#define DEVICE_MAX 256
#define DEVICE_NAME_SIZE 32

typedef enum {
    DEVICE_BUS_NONE = 0,
    DEVICE_BUS_PCI,
    DEVICE_BUS_ISA,
    DEVICE_BUS_APM,
    DEVICE_BUS_ACPI,
    DEVICE_BUS_PS2,
    DEVICE_BUS_PNP,
} device_bus_t;

typedef struct kernel_device kernel_device_t;
typedef struct kernel_driver kernel_driver_t;

typedef bool (*driver_match_fn)(const kernel_device_t *device);
typedef bool (*driver_probe_fn)(kernel_device_t *device);
typedef void (*driver_remove_fn)(kernel_device_t *device);

struct kernel_device {
    char name[DEVICE_NAME_SIZE];
    device_bus_t bus;
    void *bus_data;
    kernel_driver_t *driver;
    bool bound;
};

struct kernel_driver {
    const char *name;
    device_bus_t bus;
    driver_match_fn match;
    driver_probe_fn probe;
    driver_remove_fn remove;
    bool registered;
};

/* Only built-ins use linker records. Runtime modules use driver_register
 * directly so a rejected module can unregister before its image is freed. */
typedef enum {
    INIT_EARLY, INIT_INPUT, INIT_LEGACY, INIT_DRIVERS, INIT_BUS, INIT_HOST,
    INIT_COMPANION, INIT_FALLBACK
} init_phase_t;

typedef struct {
    init_phase_t phase;
    void (*run)(void);
} initcall_t;

#define INITCALL(stage, fn)                                                 \
    static const initcall_t init_##fn                                       \
    __attribute__((used, aligned(4), section(".ciel.init." #fn))) = {stage, fn}

#define REGISTER_DRIVER_AT(stage, drv)                                      \
    static void register_##drv(void)                                        \
    {                                                                       \
        if (!driver_register(&(drv)))                                       \
            klog("[drv ] cannot register %s\n", (drv).name);                \
    }                                                                       \
    INITCALL(stage, register_##drv)

#define REGISTER_DRIVER(drv) REGISTER_DRIVER_AT(INIT_DRIVERS, drv)

/* Modules register after enumeration. Retain their code only if a probe
 * actually claimed hardware; no callbacks may survive a failed init. */
#ifdef CIEL_MODULE
#define DEVICE_MODULE(drv, stage)                                          \
    static bool module_start(void)                                         \
    {                                                                      \
        if (!driver_register(&(drv)))                                      \
            return false;                                                  \
        for (size_t i = 0; i < device_count(); i++)                        \
            if (device_at(i)->driver == &(drv))                            \
                return true;                                               \
        return false;                                                      \
    }                                                                      \
    static void module_rollback(void) { driver_unregister(&(drv)); }        \
    const module_entry_t ciel_module = {                                   \
        MODULE_ABI, MODULE_BUILD, module_start, module_rollback             \
    }
#else
#define DEVICE_MODULE(drv, stage) REGISTER_DRIVER_AT(stage, drv)
#endif

void driver_model_init(void);
void driver_init_phase(init_phase_t phase);
bool driver_register(kernel_driver_t *driver);
bool driver_unregister(kernel_driver_t *driver);
size_t driver_count(void);
size_t device_count(void);
size_t driver_bind_all(void);

/* Bus implementations publish devices through these functions. */
kernel_device_t *device_register(const char *name, device_bus_t bus,
                                 void *bus_data);
void device_unregister(kernel_device_t *device);
kernel_device_t *device_at(size_t index);

/* PCI bus hook used by pci_scan(). Copies the bus record into model storage. */
kernel_device_t *driver_model_add_pci(const pci_device_t *pci);

#endif /* CIEL_DRIVER_H */
