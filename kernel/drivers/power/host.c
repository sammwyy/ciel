/* uACPI host services. Only the BSP enters the interpreter, synchronously
 * at boot and between scheduler iterations. No SCI, GPE or AML worker. */
#include <arch/acpi.h>
#include <arch/io.h>
#include <arch/platform.h>
#include <ciel/device/pci.h>
#include <ciel/kernel.h>
#include <ciel/mm/heap.h>
#include <uacpi/kernel_api.h>

uacpi_status uacpi_kernel_get_rsdp(uacpi_phys_addr *addr)
{
    *addr = acpi_battery_rsdp();
    return *addr ? UACPI_STATUS_OK : UACPI_STATUS_NOT_FOUND;
}

void *uacpi_kernel_map(uacpi_phys_addr addr, size_t len)
{
    if (!addr || addr > UINT32_MAX || len > UINT32_MAX - addr)
        return UACPI_MAP_FAILED;
    return (void *)(uintptr_t)addr;
}

void uacpi_kernel_unmap(void *addr, size_t len) {}
void uacpi_kernel_log(uacpi_log_level level, const char *s) { klog("[aml ] %s", s); }
void *uacpi_kernel_alloc(size_t n) { return kmalloc(n); }
void uacpi_kernel_free(void *p) { kfree(p); }
uint64_t uacpi_kernel_get_nanoseconds_since_boot(void) { return timer_monotonic_us() * 1000; }
void uacpi_kernel_sleep(uint64_t ms) { timer_sleep(MIN(ms, 1000)); }

void uacpi_kernel_stall(uint8_t us)
{
    uint64_t end = timer_monotonic_us() + us;
    while (timer_monotonic_us() < end)
        __asm__ volatile("pause");
}

uacpi_thread_id uacpi_kernel_get_thread_id(void) { return (void *)1; }
uacpi_interrupt_state uacpi_kernel_disable_interrupts(void) { return irq_save(); }
void uacpi_kernel_restore_interrupts(uacpi_interrupt_state state) { irq_restore(state); }
void *uacpi_kernel_create_spinlock(void) { return (void *)1; }
void uacpi_kernel_free_spinlock(void *lock) {}
uacpi_cpu_flags uacpi_kernel_lock_spinlock(void *lock) { return irq_save(); }
void uacpi_kernel_unlock_spinlock(void *lock, uacpi_cpu_flags state) { irq_restore(state); }

void *uacpi_kernel_create_semaphore(uint32_t units)
{
    uint32_t *p = kmalloc(sizeof(*p));
    if (p)
        *p = units;
    return p;
}

void uacpi_kernel_free_semaphore(void *p) { kfree(p); }
void uacpi_kernel_signal_semaphore(void *p) { (*(uint32_t *)p)++; }

uacpi_status uacpi_kernel_wait_for_semaphore(void *p, uint16_t timeout)
{
    /* No other thread can signal a contended semaphore. */
    if (!*(uint32_t *)p)
        return UACPI_STATUS_TIMEOUT;
    (*(uint32_t *)p)--;
    return UACPI_STATUS_OK;
}

void *uacpi_kernel_create_work_item(void) { return (void *)1; }
void uacpi_kernel_free_work_item(void *item) {}
void uacpi_kernel_schedule_work(uacpi_work_type type, void *item, uacpi_work_handler fn, void *ctx)
{
    fn(ctx);
}

uacpi_status uacpi_kernel_wait_for_work_completion(void) { return UACPI_STATUS_OK; }
uacpi_status uacpi_kernel_handle_firmware_request(uacpi_firmware_request *req)
{
    return UACPI_STATUS_DENIED;
}

uacpi_status uacpi_kernel_io_map(uacpi_io_addr base, size_t len, void **out)
{
    if (base > 65535 || len > 65536 - base)
        return UACPI_STATUS_MAPPING_FAILED;
    *out = (void *)(uintptr_t)base;
    return UACPI_STATUS_OK;
}

void uacpi_kernel_io_unmap(void *p) {}

uacpi_status uacpi_kernel_pci_device_open(uacpi_pci_address a, void **out)
{
    if (a.segment || a.device >= 32 || a.function >= 8)
        return UACPI_STATUS_NOT_FOUND;
    uacpi_pci_address *p = kmalloc(sizeof(*p));
    if (!p)
        return UACPI_STATUS_OUT_OF_MEMORY;
    *p = a;
    *out = p;
    return UACPI_STATUS_OK;
}

void uacpi_kernel_pci_device_close(void *p) { kfree(p); }

/* Battery queries may inspect PCI configuration and system ports. Do not
 * reconfigure PCI devices or claim control of system I/O through AML. */
#define ACCESS(bits, input) \
uacpi_status uacpi_kernel_io_read##bits(void *p, size_t off, uint##bits##_t *v) \
{ \
    *v = input((uintptr_t)p + off); \
    return UACPI_STATUS_OK; \
} \
uacpi_status uacpi_kernel_pci_read##bits(void *p, size_t off, uint##bits##_t *v) \
{ \
    uacpi_pci_address *a = p; \
    if (off > 256 - sizeof(*v) || off % sizeof(*v)) \
        return UACPI_STATUS_INVALID_ARGUMENT; \
    *v = pci_config_read##bits(a->bus, a->device, a->function, off); \
    return UACPI_STATUS_OK; \
} \
uacpi_status uacpi_kernel_io_write##bits(void *p, size_t off, uint##bits##_t v) \
{ return UACPI_STATUS_DENIED; } \
uacpi_status uacpi_kernel_pci_write##bits(void *p, size_t off, uint##bits##_t v) \
{ return UACPI_STATUS_DENIED; }

ACCESS(8, inb)
ACCESS(16, inw)
ACCESS(32, inl)
