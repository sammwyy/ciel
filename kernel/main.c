/* Ciel kernel entry point and boot sequence.
 *
 * kmain() runs the text-mode stage: it brings up the descriptor tables,
 * interrupts, memory, input, the filesystem and finally the graphics mode,
 * reporting each step on screen and on the serial port.  Once the display
 * has been switched to a linear framebuffer the desktop takes over and
 * never returns.
 */

#include <arch/platform.h>
#include <ciel/core/async.h>
#include <ciel/fs/block.h>
#include <ciel/core/bus.h>
#include <ciel/fs/catalog.h>
#include <ciel/fs/storage.h>
#include <ciel/tty/console.h>
#include <ciel/desktop.h>
#include <ciel/device/driver.h>
#include <ciel/fs/vfs.h>
#include <ciel/gfx/graphics.h>
#include <ciel/mm/heap.h>
#include <ciel/kernel.h>
#include <ciel/mm/memory_policy.h>
#include <ciel/core/module.h>
#include <ciel/mm/memory.h>
#include <ciel/net/net.h>
#include <ciel/boot_info.h>
#include <ciel/lib/printf.h>
#include <ciel/sched/runloop.h>
#include <ciel/core/selftest.h>
#include <ciel/sched/smp.h>
#include <ciel/lib/string.h>
#include <ciel/sched/thread.h>
#include <ciel/sched/timer.h>
#include <ciel/tty/tty.h>

typedef struct {
    int width;
    int height;
} screen_mode_t;

static const screen_mode_t screen_modes[] = {
    { 1024, 768 },
    { 800, 600 },
    { 640, 480 },
};

/* Decorative delays are opt-in. Hardware waits are independent. */
#define BOOT_STEP_DELAY_MS  180
#define BOOT_HOLD_MS        1200

static const char *boot_cmdline = "";
static bool verbose, fast;

static void milestone(const char *stage)
{
    klog("[time] +%u ms %s\n", (unsigned)timer_ticks(), stage);
}

static void boot_banner(void)
{
    console_set_color(CONSOLE_LCYAN, CONSOLE_BLACK);
    console_write("\n  " CIEL_NAME " " CIEL_VERSION
                   " - a small graphical operating system\n");
    console_set_color(CONSOLE_DGRAY, CONSOLE_BLACK);
    console_write("  ============================================="
                   "==========\n\n");
    console_set_color(CONSOLE_LGRAY, CONSOLE_BLACK);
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

    klog("[boot] %s\n", line);
    if (fast)
        return;
    console_set_color(CONSOLE_LGREEN, CONSOLE_BLACK);
    console_write("  [ OK ] ");
    console_set_color(CONSOLE_LGRAY, CONSOLE_BLACK);
    console_write(line);
    console_write("\n");
}

static void boot_note(const char *fmt, ...) PRINTFLIKE(1, 2);

static void boot_note(const char *fmt, ...)
{
    char    line[160];
    va_list ap;

    va_start(ap, fmt);
    kvsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);

    klog("[boot]   %s\n", line);
    if (!verbose)
        return;
    console_set_color(CONSOLE_DGRAY, CONSOLE_BLACK);
    console_write("         ");
    console_write(line);
    console_write("\n");
    console_set_color(CONSOLE_LGRAY, CONSOLE_BLACK);
}

static void boot_fail(const char *fmt, ...) PRINTFLIKE(1, 2);

static void boot_fail(const char *fmt, ...)
{
    char    line[160];
    va_list ap;

    va_start(ap, fmt);
    kvsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);

    console_set_color(CONSOLE_LRED, CONSOLE_BLACK);
    console_write("  [FAIL] ");
    console_set_color(CONSOLE_LGRAY, CONSOLE_BLACK);
    console_write(line);
    console_write("\n");
    klog("[boot] FAIL %s\n", line);
}

static void pause_ms(uint32_t ms)
{
    if (verbose)
        timer_sleep(ms);
}

static void boot_warn(const char *message)
{
    console_set_color(CONSOLE_YELLOW, CONSOLE_BLACK);
    console_printf("  [WARN] %s\n", message);
    console_set_color(CONSOLE_LGRAY, CONSOLE_BLACK);
    klog("[boot] WARN %s\n", message);
}

void kmain(uint32_t magic, uint32_t info_addr)
{
    const boot_info_t *info = (const boot_info_t *)(uintptr_t)info_addr;

    driver_init_phase(INIT_EARLY);

    klog("[boot] " CIEL_NAME " " CIEL_VERSION " starting, magic=0x%08x "
         "boot_info=0x%08x\n",
         magic, info_addr);

    if (magic != CIEL_BOOT_MAGIC || !info ||
        info->size != sizeof(*info) ||
        info->version != CIEL_BOOT_VERSION ||
        info->command_line[127] || info->memory_count > BOOT_MEMORY_ENTRIES ||
        info->initrd_start || info->initrd_end) {
        console_init(NULL);
        boot_fail("boot: invalid handoff 0x%08x", magic);
        panic("invalid boot information");
    }

    const boot_framebuffer_t *display = gfx_boot_display(info);
    if (display)
        klog("[boot] firmware framebuffer %ux%u pitch=%u\n",
             display->width, display->height, display->pitch);
    else if (info->framebuffer.address)
        klog("[boot] rejected invalid firmware framebuffer\n");
    console_init(display);
    boot_cmdline = info->command_line;
    verbose = strstr(boot_cmdline, "ciel.boot=verbose") != NULL;
    fast = strstr(boot_cmdline, "ciel.boot=fast") != NULL;
    if (!fast)
        boot_banner();
    boot_step("boot: Ciel BIOS loader, drive 0x%02x", info->bios_drive);

    /* Platform */
    arch_early_init();
    milestone("platform");
    boot_step("fpu: %s", arch_fpu_name());
    boot_step("mm: paging enabled, identity-mapped");
    pause_ms(BOOT_STEP_DELAY_MS);

    char cpu[64];
    cpu_brand_string(cpu, sizeof(cpu));
    boot_note("cpu: %s", cpu);

    /* Memory */
    pmm_init(info);
    heap_init();
    async_init();
    bus_init();
    thread_init();
    ktimer_init();
    driver_model_init();
    milestone("core");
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

    driver_init_phase(INIT_INPUT);
    driver_init_phase(INIT_LEGACY);
    pause_ms(BOOT_STEP_DELAY_MS);

    /* Filesystem */
    fs_init();
    boot_step("vfs: ramfs mounted on /");
    boot_note("vfs: %u nodes in tree", (uint32_t)fs_node_count());
    pause_ms(BOOT_STEP_DELAY_MS);

#ifdef CIEL_TEST
    const bool testing = true;
    tty_test_hook(selftest_fault);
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
    driver_init_phase(INIT_DRIVERS);
    driver_init_phase(INIT_BUS);
    driver_bind_all();
    driver_init_phase(INIT_HOST);
    driver_init_phase(INIT_COMPANION);
    milestone("devices");
    storage_discover();
    fs_result_t root_status = storage_root(boot_cmdline, testing);
    if (root_status)
        boot_fail("root: %s (%s)", fs_strerror(root_status), boot_cmdline);
    boot_note("initrd: 0 bytes reserved, 0 retained files, 0 pages released");
    fs_seal();
    milestone("system root");
#ifndef CIEL_NO_MODULES
    if (!root_status)
        module_discover(info->driver_index_hash);
#endif
    fs_result_t profile = root_status ? FS_OK : storage_activate(boot_cmdline, tty_login);
    storage_hide_profiles();
    if (profile) {
        boot_fail("profile: %s", fs_strerror(profile));
        tty_locked_recovery();
        kernel_loop_run(tty_step, NULL);
        panic("locked recovery exited");
    }
    if (!root_status && !catalog_refresh())
        boot_note("software catalog: insufficient memory");
    driver_init_phase(INIT_FALLBACK);
    bool network = net_init();
    if (network)
        net_async_init();
    size_t bound = 0;
    for (size_t i = 0; i < device_count(); i++)
        bound += device_at(i)->bound;
    boot_note("driver: %u devices, %u drivers bound",
              (uint32_t)device_count(), (uint32_t)bound);
    boot_note("net: %s", network ? "dhcp configured" : "unavailable");

    memory_policy_init(pmm_free_bytes());
    milestone("services");
    const memory_policy_t *policy = memory_policy();
    unsigned slots = block_cache_expand(policy->cache_sectors);
    boot_note("RAM: %s; disk cache: %u sectors", policy->name, slots);
    if (slots < policy->cache_sectors)
        boot_warn("Not enough memory to expand the disk cache.");

    const char *warning = NULL;
    if (root_status)
        warning = root_status == FS_ERR_EXIST ? "Ambiguous system root; recovery console." :
                                               "System root unavailable; recovery console.";
    else if (pmm_free_bytes() < 4 * 1024 * 1024)
        warning = "Low RAM: graphical desktop disabled; Live commands available.";
    else if (!policy->cache_windows)
        warning = "Low RAM: compact UI, window cache off, smaller disk cache.";
    if (warning)
        boot_warn(warning);

    bool graphical = !root_status && pmm_free_bytes() >= 4 * 1024 * 1024;
    if (!graphical || strstr(boot_cmdline, "ciel.mode=text")) {
        tty_start(warning, graphical);
        milestone("console");
        kernel_loop_run(tty_step, NULL);
    }

    boot_note("mm: %u KiB free before graphics",
              (uint32_t)(pmm_free_bytes() / 1024));

    /* Graphics is optional: preserve the text console if no adapter or
     * sufficient contiguous RAM is available for a back buffer. */
    for (;;) {
        console_set_color(CONSOLE_YELLOW, CONSOLE_BLACK);
        if (!fast)
            console_write("\n  Starting the graphical desktop ...\n");
        console_set_color(CONSOLE_LGRAY, CONSOLE_BLACK);
        pause_ms(BOOT_HOLD_MS);

        bool graphics = false;
        bool fits = false;
        for (size_t i = 0; i < ARRAY_SIZE(screen_modes); i++) {
            size_t bytes = (size_t)screen_modes[i].width *
                           (size_t)screen_modes[i].height * 4;
            if (pmm_free_bytes() < bytes + 3 * 1024 * 1024)
                continue;
            fits = true;
            if (gfx_init(screen_modes[i].width, screen_modes[i].height, display)) {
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
    console_disable(); /* text console memory is no longer displayed */
    klog("[boot] graphics mode active, entering desktop\n");

    /* Desktop */
    desktop_start();
    milestone("desktop");
    klog("[mem ] desktop: %u KiB free, %u KiB peak\n",
         (unsigned)(pmm_free_bytes() / 1024), pmm_peak_kib());
    kernel_loop_run(desktop_step, NULL);

    panic("desktop loop returned unexpectedly");
}
