/* Ciel kernel entry point and boot sequence.
 *
 * kmain() runs the text-mode stage: it brings up the descriptor tables,
 * interrupts, memory, input, the filesystem and finally the graphics mode,
 * reporting each step on screen and on the serial port.  Once the display
 * has been switched to a linear framebuffer the desktop takes over and
 * never returns.
 */

#include <ciel/arch.h>
#include <ciel/async.h>
#include <ciel/audio.h>
#include <ciel/block.h>
#include <ciel/bus.h>
#include <ciel/catalog.h>
#include <ciel/ata.h>
#include <ciel/storage.h>
#include <ciel/uhci.h>
#include <ciel/virtio_blk.h>
#include <ciel/console.h>
#include <ciel/desktop.h>
#include <ciel/driver.h>
#include <ciel/e1000.h>
#include <ciel/fs.h>
#include <ciel/gfx.h>
#include <ciel/heap.h>
#include <ciel/input.h>
#include <ciel/io.h>
#include <ciel/kernel.h>
#include <ciel/memory_policy.h>
#include <ciel/module.h>
#include <ciel/mm.h>
#include <ciel/net.h>
#include <ciel/boot_info.h>
#include <ciel/pci.h>
#include <ciel/printf.h>
#include <ciel/runloop.h>
#include <ciel/selftest.h>
#include <ciel/smp.h>
#include <ciel/string.h>
#include <ciel/tar.h>
#include <ciel/thread.h>
#include <ciel/timer.h>
#include <ciel/tty.h>

typedef struct {
    int width;
    int height;
} screen_mode_t;

static const screen_mode_t screen_modes[] = {
    { 1024, 768 },
    { 800, 600 },
    { 640, 480 },
};

/* How long the text-mode stage stays on screen before the desktop starts. */
#define BOOT_STEP_DELAY_MS  180
#define BOOT_HOLD_MS        1200

static const char *boot_cmdline = "";

static void boot_banner(void)
{
    vga_text_set_color(VGA_LCYAN, VGA_BLACK);
    vga_text_write("\n  " CIEL_NAME " " CIEL_VERSION
                   " - a small graphical operating system\n");
    vga_text_set_color(VGA_DGRAY, VGA_BLACK);
    vga_text_write("  ============================================="
                   "==========\n\n");
    vga_text_set_color(VGA_LGRAY, VGA_BLACK);
}

/* Print "[ OK ] message" style progress with a short, visible pause. */
static void boot_step(const char *fmt, ...) PRINTFLIKE(1, 2);

static void boot_step(const char *fmt, ...)
{
    char    line[160];
    va_list ap;

    va_start(ap, fmt);
    kvsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);

    vga_text_set_color(VGA_LGREEN, VGA_BLACK);
    vga_text_write("  [ OK ] ");
    vga_text_set_color(VGA_LGRAY, VGA_BLACK);
    vga_text_write(line);
    vga_text_write("\n");
    serial_write("[boot] ");
    serial_write(line);
    serial_write("\n");
}

static void boot_note(const char *fmt, ...) PRINTFLIKE(1, 2);

static void boot_note(const char *fmt, ...)
{
    char    line[160];
    va_list ap;

    va_start(ap, fmt);
    kvsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);

    vga_text_set_color(VGA_DGRAY, VGA_BLACK);
    vga_text_write("         ");
    vga_text_write(line);
    vga_text_write("\n");
    vga_text_set_color(VGA_LGRAY, VGA_BLACK);
    serial_write("[boot]   ");
    serial_write(line);
    serial_write("\n");
}

static void boot_fail(const char *fmt, ...) PRINTFLIKE(1, 2);

static void boot_fail(const char *fmt, ...)
{
    char    line[160];
    va_list ap;

    va_start(ap, fmt);
    kvsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);

    vga_text_set_color(VGA_LRED, VGA_BLACK);
    vga_text_write("  [FAIL] ");
    vga_text_set_color(VGA_LGRAY, VGA_BLACK);
    vga_text_write(line);
    vga_text_write("\n");
    serial_write("[boot] FAIL ");
    serial_write(line);
    serial_write("\n");
}

static void pause_ms(uint32_t ms)
{
    timer_sleep(ms);
}

static void boot_warn(const char *message)
{
    vga_text_set_color(VGA_YELLOW, VGA_BLACK);
    vga_text_printf("  [WARN] %s\n", message);
    vga_text_set_color(VGA_LGRAY, VGA_BLACK);
    klog("[boot] WARN %s\n", message);
}

/* Reserve bootloader payloads before the heap acquires its first frame. */
static void reserve_initrd(const boot_info_t *info)
{
    if (info->initrd_end > info->initrd_start) {
        klog("[boot] ramfs module 0x%08x..0x%08x\n",
             info->initrd_start, info->initrd_end);
        pmm_reserve_range(info->initrd_start,
                          info->initrd_end - info->initrd_start);
    }
}

void kmain(uint32_t magic, uint32_t info_addr)
{
    const boot_info_t *info = (const boot_info_t *)(uintptr_t)info_addr;

    serial_init();
    vga_text_init();
    boot_banner();

    klog("[boot] " CIEL_NAME " " CIEL_VERSION " starting, magic=0x%08x "
         "boot_info=0x%08x\n",
         magic, info_addr);

    if (magic != CIEL_BOOT_MAGIC || !info ||
        info->size != sizeof(*info) ||
        info->version != CIEL_BOOT_VERSION ||
        info->command_line[127] || info->memory_count > BOOT_MEMORY_ENTRIES) {
        boot_fail("boot: invalid handoff 0x%08x", magic);
        panic("invalid boot information");
    }

    boot_cmdline = info->command_line;
    boot_step("boot: Ciel BIOS loader, drive 0x%02x", info->bios_drive);

    /* Platform */
    gdt_init();
    boot_step("gdt: flat 32-bit segments loaded");
    idt_init();
    boot_step("idt: vectors installed, i8259 PIC remapped");

    if (!arch_fpu_init())
        panic("CPU lacks FXSAVE/SSE2 - Ciel requires them");
    boot_step("fpu: SSE2 (FXSAVE/FXRSTOR) enabled");

    paging_init();
    boot_step("mm: paging enabled, identity-mapped");

    timer_init(TIMER_HZ);
    rtc_init();
    sti();
    boot_step("timer: PIT %u Hz, rtc online", TIMER_HZ);
    pause_ms(BOOT_STEP_DELAY_MS);

    char cpu[64];
    cpu_brand_string(cpu, sizeof(cpu));
    boot_note("cpu: %s", cpu);

    /* Memory */
    pmm_init(info);
    reserve_initrd(info);
    heap_init();
    async_init();
    bus_init();
    thread_init();
    ktimer_init();
    driver_model_init();
#ifdef CIEL_BUILTIN_NIC
    e1000_driver_register();
#endif
    virtio_blk_driver_register();
    audio_driver_register();
    boot_step("mm: heap and physical allocator online");
    boot_note("async: worker pool online");
    boot_note("sched: kernel threads online (private stacks, PIT preemption)");
    boot_note("mm: %u MiB usable, %u regions, %u MiB free",
              (uint32_t)(pmm_total_bytes() / (1024 * 1024)),
              (uint32_t)pmm_region_count(),
              (uint32_t)(pmm_free_bytes() / (1024 * 1024)));
    pause_ms(BOOT_STEP_DELAY_MS);

    /* SMP */
    size_t cpus = smp_init(info);
    if (cpus > 1)
        boot_step("smp: %u cpus online", (uint32_t)cpus);
    else
        boot_note("smp: single-core");

    /* Input */
    keyboard_init();
    boot_step("i8042: keyboard on irq1");
    bool mouse = mouse_init();
    if (mouse)
        boot_step("i8042: mouse on irq12");
    else
        boot_note("i8042: no mouse detected, keyboard only");
    pause_ms(BOOT_STEP_DELAY_MS);

    /* Storage */
    size_t ata_disks = ata_pio_init();
    boot_note("ata: %u disk(s) detected (PIO)", (uint32_t)ata_disks);

    /* Filesystem */
    fs_init();
    boot_step("vfs: ramfs mounted on /");
    for (size_t i = 0; i < ata_pio_count(); i++)
        storage_mount_device(ata_pio_device(i));
    boot_note("vfs: %u nodes in tree", (uint32_t)fs_node_count());
    pause_ms(BOOT_STEP_DELAY_MS);

#ifdef CIEL_TEST
    const bool testing = true;
    if (strstr(boot_cmdline, "selftest")) {
        boot_step("selftest: running (log on ttyS0)");
        int failures = selftest_run();
        if (failures)
            boot_fail("selftest: %d failure(s), see serial log", failures);
        else
            boot_step("selftest: all tests passed");
        pause_ms(BOOT_STEP_DELAY_MS);
    }

#else
    const bool testing = false;
#endif

    /* Devices */
    size_t devices = pci_scan();
    driver_bind_all();
    for (size_t i = 0; i < virtio_blk_count(); i++)
        storage_mount_device(virtio_blk_device(i));
    size_t usb_disks = uhci_usb_init();
    if (usb_disks)
        storage_mount_device(uhci_usb_device(0));
    fs_result_t root_status = storage_root(boot_cmdline, testing);
    if (root_status)
        boot_fail("root: %s (%s)", fs_strerror(root_status), boot_cmdline);
    boot_note("initrd: %u bytes reserved, 0 retained files, 0 pages released",
              info->initrd_end - info->initrd_start);
    fs_seal();
#ifndef CIEL_BUILTIN_NIC
    if (!root_status)
        module_discover(info->driver_index_hash);
#endif
    fs_result_t profile = root_status ? FS_OK : storage_activate(boot_cmdline);
    if (profile)
        boot_note("using ramfs profile: %s", fs_strerror(profile));
    if (!root_status && !catalog_refresh())
        boot_note("software catalog: insufficient memory");
    bool network = net_init();
    if (network)
        net_async_init();
    boot_step("pci: %u device(s) found", (uint32_t)devices);
    size_t bound = 0;
    for (size_t i = 0; i < device_count(); i++)
        bound += device_at(i)->bound;
    boot_note("driver: %u devices, %u drivers bound",
              (uint32_t)device_count(), (uint32_t)bound);
    boot_note("net: %s", network ? "dhcp configured" : "unavailable");

    memory_policy_init(pmm_free_bytes());
    const memory_policy_t *policy = memory_policy();
    unsigned slots = block_cache_expand(policy->cache_sectors);
    boot_note("RAM: %s; disk cache: %u sectors; shell buffers: %u KiB",
              policy->name, slots, (unsigned)(policy->stream_limit / 1024));
    if (slots < policy->cache_sectors)
        boot_warn("Not enough memory to expand the disk cache.");

    const char *warning = NULL;
    if (root_status)
        warning = root_status == FS_ERR_EXIST ? "Ambiguous system root; recovery console." :
                                               "System root unavailable; recovery console.";
    else if (pmm_free_bytes() < 4 * 1024 * 1024)
        warning = "Low RAM: graphical desktop disabled; Live commands available.";
    else if (!policy->cache_windows)
        warning = "Low RAM: compact UI, window cache off, smaller disk and shell buffers.";
    if (warning)
        boot_warn(warning);

    bool graphical = !root_status && pmm_free_bytes() >= 4 * 1024 * 1024;
    if (!graphical || strstr(boot_cmdline, "ciel.mode=text")) {
        tty_start(warning, graphical);
        kernel_loop_run(tty_step, NULL);
    }

    boot_note("mm: %u KiB free before graphics",
              (uint32_t)(pmm_free_bytes() / 1024));

    /* Graphics is optional: preserve the text console if no adapter or
     * sufficient contiguous RAM is available for a back buffer. */
    for (;;) {
        vga_text_set_color(VGA_YELLOW, VGA_BLACK);
        vga_text_write("\n  Starting the graphical desktop ...\n");
        vga_text_set_color(VGA_LGRAY, VGA_BLACK);
        pause_ms(BOOT_HOLD_MS);

        bool graphics = false;
        bool fits = false;
        for (size_t i = 0; i < ARRAY_SIZE(screen_modes); i++) {
            size_t bytes = (size_t)screen_modes[i].width *
                           (size_t)screen_modes[i].height * 4;
            if (pmm_free_bytes() < bytes + 3 * 1024 * 1024)
                continue;
            fits = true;
            if (gfx_init(screen_modes[i].width, screen_modes[i].height)) {
                graphics = true;
                break;
            }
        }
        if (graphics)
            break;

        const char *fallback = fits ? "No supported display; graphical desktop disabled." :
                                      "Low RAM: graphical desktop disabled.";
        boot_warn(fallback);
        tty_start(fallback, true);
        kernel_loop_run(tty_step, NULL);
    }
    vga_text_disable(); /* text console memory is no longer displayed */
    klog("[boot] graphics mode active, entering desktop\n");

    /* Desktop */
    desktop_start();
    klog("[mem ] desktop: %u KiB free\n", (unsigned)(pmm_free_bytes() / 1024));
    kernel_loop_run(desktop_step, NULL);

    panic("desktop loop returned unexpectedly");
}
