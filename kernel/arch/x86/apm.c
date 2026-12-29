/* The loader owns the real-mode connection. Disconnect through the same
 * protected-mode gate if no module successfully claims it. */
#include <arch/apm.h>
#include <arch/io.h>
#include <ciel/device/driver.h>

static struct PACKED { uint32_t offset; uint16_t selector; } entry;
static kernel_device_t *device;

static bool call(unsigned function, unsigned bx, unsigned cx, apm_result_t *result)
{
    unsigned ax = 0x5300 | function;
    bool saved = irq_save(), ok;
    __asm__ volatile(
        "pushl %%ebp; push %%ds; push %%es; push %%fs; push %%gs\n\t"
        "lcall *%4\n\t"
        "pop %%gs; pop %%fs; pop %%es; pop %%ds; popl %%ebp; cld"
        : "+a"(ax), "+b"(bx), "+c"(cx), "=@ccnc"(ok)
        : "m"(entry)
        : "edx", "esi", "edi", "memory");
    irq_restore(saved);
    if (result)
        *result = (apm_result_t){ax, bx, cx};
    return ok;
}

static apm_interface_t interface = {.call = call};

static bool segment(uint16_t base, uint16_t length, unsigned minimum)
{
    return base >= minimum && length && (unsigned)base * 16 + length <= 0x100000;
}

void apm_publish(const boot_info_t *info)
{
    const boot_apm_t *bios = &info->apm;
    if (info->rsdp_address || bios->version != 0x0102 ||
        bios->offset >= bios->length32 || !segment(bios->code32, bios->length32, 0xc000) ||
        !segment(bios->code16, bios->length16, 0xc000) ||
        !segment(bios->data, bios->data_length, 0x9000))
        return;
    gdt_apm(bios);
    entry.offset = bios->offset;
    entry.selector = 7 << 3;
    device = device_register("apm:bios", DEVICE_BUS_APM, &interface);
}

void apm_finish(void)
{
    if (!entry.selector || (device && device->bound))
        return;
    call(4, 0, 0, NULL);
    if (device)
        device_unregister(device);
    entry.selector = 0;
    gdt_apm(NULL);
    klog("[apm ] released unclaimed BIOS interface\n");
}

void apm_poll(uint64_t now)
{
    static uint64_t next;
    if (interface.events && now >= next) {
        next = now + 900;
        interface.events();
    }
}
