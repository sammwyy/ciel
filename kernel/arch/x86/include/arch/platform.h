/* x86 architecture services: descriptor tables, interrupts, timer, RTC. */
#ifndef CIEL_ARCH_H
#define CIEL_ARCH_H

#include <ciel/kernel.h>
#include <ciel/types.h>

void arch_early_init(void);

/* Register frame pushed by the interrupt stubs (see arch/x86/isr.S). */
typedef struct {
    uint32_t ds, fs, gs;
    uint32_t edi, esi, ebp, esp_dummy, ebx, edx, ecx, eax; /* pusha */
    uint32_t int_no, err_code;
    uint32_t eip, cs, eflags, useresp, ss; /* pushed by the CPU */
} regs_t;

int arch_enter_user(uintptr_t entry, uintptr_t stack, uint32_t *save_esp);
int arch_resume_user(const regs_t *frame, uint32_t *save_esp);
NORETURN void arch_leave_user_esp(uint32_t saved_esp, int status);
NORETURN void arch_leave_user(int status);

/* Global descriptor table */
#define GDT_KERNEL_CODE 0x08
#define GDT_KERNEL_DATA 0x10
#define GDT_USER_CODE   0x1B
#define GDT_USER_DATA   0x23
#define GDT_USER_TLS    0x33
#define GDT_USER_FS     0x53

void gdt_init(void);
void gdt_bind_bsp(uint32_t apic_id);
bool gdt_init_ap(uint32_t apic_id);
void gdt_load_ap(uint32_t apic_id);
const void *gdt_pointer(void); /* the 6-byte GDTR image, for AP bring-up */
void gdt_set_kernel_stack(uintptr_t top);
void gdt_set_user_tls(uintptr_t top);
void gdt_set_user_fs(uintptr_t base);

/* Interrupt descriptor table */
typedef void (*irq_handler_t)(regs_t *regs);

void idt_init(void);
void idt_load_shared(void); /* lidt the existing table - for an AP core */
void irq_install(int irq, irq_handler_t handler);
void irq_uninstall(int irq);
/* Boot-lifetime PCI listeners must check and acknowledge their own device. */
typedef struct irq_listener {
    void (*ack)(void *context);
    void *context;
    struct irq_listener *next;
} irq_listener_t;
bool irq_listen(unsigned irq, irq_listener_t *listener);
uint32_t device_interrupts(void);

/* Programmable interrupt controller */
void pic_remap(int master_offset, int slave_offset);
void pic_mask_irq(int irq);
void pic_unmask_irq(int irq);
void pic_send_eoi(int irq);

/* Timer */
#define TIMER_HZ 1000u

void     timer_init(uint32_t frequency);
void timer_try_lapic(void);
unsigned timer_lapic_period(void);
bool timer_lapic_interrupt(regs_t *regs);
uint64_t timer_monotonic_us(void); /* BSP only, between idle intervals */
unsigned timer_phase_us(void);   /* position within the periodic BSP tick */
uint32_t timer_interrupts(void);
uint32_t timer_tick_step(void);
void timer_set_coarse(bool enable);
void timer_idle_until(uint64_t deadline);
uint64_t timer_ticks(void);       /* milliseconds since timer_init()      */
uint32_t timer_seconds(void);     /* whole seconds since timer_init()     */
void     timer_sleep(uint32_t ms);/* busy/HLT wait, requires interrupts   */

/* Real time clock */
typedef struct {
    uint16_t year;
    uint8_t  month, day, hour, minute, second;
    bool     valid;
} rtc_time_t;

void rtc_init(void);
void rtc_read(rtc_time_t *out);

/* CPU identification */
void cpu_brand_string(char *out, size_t size);
void cpu_vendor_string(char *out, size_t size);
void cpu_cache_info(uint32_t *l1d_kib, uint32_t *l1i_kib, uint32_t *l2_kib,
                    uint32_t *l3_kib, uint32_t *line_bytes);

/* The boot CPU selects one save format for all schedulable cores. */
enum { FPU_ALIGNMENT = 64, FPU_MAX_BYTES = 832 };
extern bool arch_avx2;
bool arch_cpu_init(bool bootstrap);
int arch_entropy(uint32_t words[8], bool seed);
bool arch_has_lapic(void);
bool arch_lapic_always_running(void);
uint32_t arch_cycle_sample(void);
bool arch_wc_available(void);
bool arch_pixel_simd(void);
void arch_copy_pixels(volatile uint32_t *dst, const uint32_t *src, unsigned count);
void arch_fill_pixels(uint32_t *dst, uint32_t color, unsigned count);
const char *arch_fpu_name(void);
size_t arch_fpu_size(void);
void arch_fpu_reset_image(void *zeroed);
void arch_fpu_save(void *image);
void arch_fpu_restore(const void *image);
void arch_user_fpu_disable(void);
void arch_user_fpu_enable(void);

/* Reboot / power off */
NORETURN void arch_reboot(void);
NORETURN void arch_shutdown(void);
NORETURN void arch_halt(void);
/* Enable interrupts and sleep until the next interrupt. */
void arch_idle(void);

#endif /* CIEL_ARCH_H */
