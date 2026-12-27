#include <arch/platform.h>
#include <arch/io.h>
#include <ciel/mm/memory.h>

void arch_early_init(void)
{
    gdt_init();
    idt_init();
    if (!arch_cpu_init(true))
        panic("Ciel requires CPUID, x87 and 4 MiB pages (PSE)");
    paging_init();
    timer_init(TIMER_HZ);
    rtc_init();
    sti();
    klog("[boot] timer: PIT %u Hz, rtc online\n", TIMER_HZ);
}
