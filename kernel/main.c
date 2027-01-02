/* Ciel kernel entry point and boot sequence.
 *
 * kmain() runs the text-mode stage: it brings up the descriptor tables,
 * interrupts, memory, input, the filesystem and finally the graphics mode,
 * reporting each step on screen and on the serial port.  Once the display
 * has been switched to a linear framebuffer the desktop takes over and
 * never returns.
 */

#include <arch/platform.h>
#include <arch/acpi.h>
#include <arch/apm.h>
#include <ciel/device/tpm.h>
#include <arch/memory.h>
#include <ciel/core/accounts.h>
#include <ciel/core/async.h>
#include <ciel/fs/block.h>
#include <ciel/core/bus.h>
#include <ciel/fs/catalog.h>
#include <ciel/fs/disk.h>
#include <ciel/fs/storage.h>
#include <ciel/tty/console.h>
#include <ciel/desktop.h>
#include <ciel/device/driver.h>
#include <ciel/device/entropy.h>
#include <ciel/device/isa.h>
#include <ciel/fs/vfs.h>
#include <ciel/gfx/graphics.h>
#include <ciel/mm/heap.h>
#include <ciel/kernel.h>
#include <ciel/mm/memory_policy.h>
#include <ciel/core/module.h>
#include <ciel/mm/memory.h>
#include <ciel/net/ethernet.h>
#include <ciel/net/net.h>
#include <ciel/net/wifi.h>
#include <ciel/proc/process.h>
#include <ciel/boot_info.h>
#include <ciel/lib/printf.h>
#include <ciel/sched/runloop.h>
#include <ciel/core/selftest.h>
#include <ciel/sched/smp.h>
#include <ciel/lib/string.h>
#include <ciel/sched/thread.h>
#include <ciel/sched/timer.h>
#include <ciel/tty/tty.h>
#include <uapi/ciel/display.h>

typedef struct {
    int width;
    int height;
} screen_mode_t;

/* Decorative delays are opt-in. Hardware waits are independent. */
#define BOOT_STEP_DELAY_MS  180
#define BOOT_HOLD_MS        1200

static const char *boot_cmdline = "";
static bool verbose, fast;

static void milestone(const char *stage)
{
    klog("[time] +%04u ms  %s\n", (unsigned)timer_ticks(), stage);
}

static void boot_banner(void)
{
    console_set_color(CONSOLE_LCYAN, CONSOLE_BLACK);
    console_write("\n    " CIEL_NAME " " CIEL_VERSION "\n\n");
    console_set_color(CONSOLE_LGRAY, CONSOLE_BLACK);
}

static void boot_step(const char *label, const char *fmt, ...) PRINTFLIKE(2, 3);

static void boot_step(const char *label, const char *fmt, ...)
{
    char    line[160];
    va_list ap;

    va_start(ap, fmt);
    kvsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);

    klog("[boot] %s: %s\n", label, line);
    if (fast)
        return;
    console_set_color(CONSOLE_WHITE, CONSOLE_BLACK);
    console_printf("    %-12s", label);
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

    klog("[boot] %s\n", line);
    if (!verbose)
        return;
    console_set_color(CONSOLE_DGRAY, CONSOLE_BLACK);
    console_write("                ");
    console_write(line);
    console_write("\n");
    console_set_color(CONSOLE_LGRAY, CONSOLE_BLACK);
}

static void boot_adapter(const char *label, unsigned class_code)
{
    const pci_device_t *first = NULL;
    for (size_t i = 0; i < device_count(); i++) {
        const kernel_device_t *dev = device_at(i);
        const pci_device_t *pci = dev->bus_data;
        if (class_code == 4 && dev->bus == DEVICE_BUS_ISA && dev->bound &&
            !strcmp(dev->name, "isa:sb16")) {
            boot_step(label, "%s (ISA)", dev->driver->name);
            return;
        }
        if (dev->bus != DEVICE_BUS_PCI || !pci || pci->class_code != class_code ||
            (class_code == 4 && pci->subclass != 1 && pci->subclass != 3) ||
            (class_code == 2 && pci->subclass != 0))
            continue;
        if (dev->bound) {
            boot_step(label, "%s (%04x:%04x)", dev->driver->name, pci->vendor_id, pci->device_id);
            return;
        }
        if (!first)
            first = pci;
    }
    /* A firmware bridge-class function can supply the active NIC. */
    if (class_code == 2 && ethernet_available())
        boot_step(label, "Active");
    else if (first)
        boot_step(label, "No active driver (%04x:%04x)", first->vendor_id, first->device_id);
    else
        boot_step(label, "Not detected");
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
    console_write("    Error: ");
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
    console_printf("    Warning: %s\n", message);
    console_set_color(CONSOLE_LGRAY, CONSOLE_BLACK);
    klog("[boot] WARN %s\n", message);
}

static fs_result_t setup_account(mount_t *volume)
{
    account_setup_t form = {0};
    if (gfx_active())
        desktop_setup(&form);
    else
        tty_setup(&form);
    uint8_t salt[16];
    if (kernel_random(salt, sizeof(salt)) != sizeof(salt)) {
        /* A public salt needs uniqueness, not secrecy. Older PCs may
         * have no hardware RNG; mix the volume identity and setup time. */
        struct { uint8_t uuid[16]; rtc_time_t time; uint64_t us; char name[32]; } seed = {0};
        memcpy(seed.uuid, volume->uuid, 16);
        rtc_read(&seed.time);
        seed.us = timer_monotonic_us();
        strcpy(seed.name, form.name);
        uint8_t digest[32];
        sha256(&seed, sizeof(seed), digest);
        memcpy(salt, digest, sizeof(salt));
    }
    form.spanish_keyboard = keyboard_get_layout() == KEYBOARD_LAYOUT_ES;
    fs_result_t r = account_create(volume, &form, salt);
    secret_clear(&form, sizeof(form));
    key_event_t key;
    while (keyboard_poll(&key))
        ;
    if (!r)
        klog("[setup] administrator created\n");
    return r;
}

static int session_login(fs_node_t *auth)
{
    if (auth) {
        fs_node_t *file = fs_child(auth->parent, ".ciel-keyboard");
        char layout[2];
        bool es = file && file->size == 2 && fs_read_at(file, 0, layout, 2) && !memcmp(layout, "ES", 2);
        keyboard_set_layout(es ? KEYBOARD_LAYOUT_ES : KEYBOARD_LAYOUT_US);
    }
    if (gfx_active())
        return desktop_login(auth);
    return tty_login(auth);
}

/* The display is available to the login prompt, but the desktop and
 * application catalog must not see a home until authentication succeeds. */
static void start_session(bool relogin)
{
    fs_result_t profile = relogin ? fs_relogin(session_login) : storage_activate(boot_cmdline, session_login, setup_account);
    if (!relogin)
        storage_hide_profiles();
    if (!profile && !relogin && !account_installed() && session_login(NULL) != 0)
        profile = FS_ERR_ACCESS;
    if (!profile && !relogin)
        disk_restore_mounts();
    /* A failed refresh keeps the previous index. Never reuse it across users. */
    if (!profile && !catalog_refresh())
        profile = FS_ERR_NOMEM;
    if (profile) {
        if (gfx_active())
            gfx_shutdown(true);
        boot_fail("User volume: %s", fs_strerror(profile));
        tty_locked_recovery();
        kernel_loop_run(tty_step, NULL);
        panic("locked recovery exited");
    }
    catalog_seed_desktop();
}

typedef struct {
    const char *warning;
    bool can_graphics;
    bool tty_active;
    bool svcmgr_present;
} session_loop_t;

static int spawn_svcmgr(bool text_mode)
{
    fs_node_t *bin = NULL;
    if (fs_resolve(fs_root(), "/system/bin/svcmgr.elf", &bin) || !bin || bin->type != FS_FILE)
        return -1;
    const char *argv_text[] = { "/system/bin/svcmgr.elf", "--text" };
    const char *argv_gui[]  = { "/system/bin/svcmgr.elf" };
    int pid = process_spawn(bin, "/", text_mode ? 2 : 1, text_mode ? argv_text : argv_gui);
    if (pid > 0)
        klog("[boot] started service supervisor /system/bin/svcmgr.elf (pid=%d%s)\n",
             pid, text_mode ? ", text" : "");
    return pid;
}

static bool session_step(void *ctx)
{
    session_loop_t *s = (session_loop_t *)ctx;
    unsigned action = session_pending_action();
    if (action == CIEL_ACTION_REBOOT) {
        storage_sync_all();
        arch_reboot();
    } else if (action == CIEL_ACTION_SHUTDOWN) {
        storage_sync_all();
        arch_shutdown();
    } else if (action == CIEL_ACTION_LOGOUT) {
        return true;
    }

    if (display_dev_active()) {
        s->tty_active = false;
        return false;
    }

    if (session_console_requested() || !s->svcmgr_present) {
        if (!s->tty_active) {
            tty_start(s->warning, s->can_graphics);
            milestone("Text console ready");
            s->tty_active = true;
            s->warning = NULL;
        }
        if (tty_step(NULL)) {
            /* User typed 'gui' in the text console: ask svcmgr to start desktop,
             * or spawn desktop.elf directly if svcmgr isn't present. */
            fs_node_t *svc = NULL;
            if (!fs_resolve(fs_root(), "/system/bin/service.elf", &svc) && svc) {
                const char *argv[] = { "service", "start", "desktop" };
                process_spawn(svc, "/", 3, argv);
                session_console_handoff(false);
                s->tty_active = false;
            }
        }
    }
    return false;
}

void kmain(uint32_t magic, uint32_t info_addr)
{
    const boot_info_t *info = (const boot_info_t *)(uintptr_t)info_addr;

    driver_init_phase(INIT_EARLY);

    klog("[boot] " CIEL_NAME " " CIEL_VERSION "\n");

    if (magic != CIEL_BOOT_MAGIC || !info ||
        info->size != sizeof(*info) ||
        info->version != CIEL_BOOT_VERSION ||
        info->command_line[127] || info->memory_count > BOOT_MEMORY_ENTRIES ||
        info->initrd_start || info->initrd_end) {
        console_init(NULL);
        boot_fail("Invalid loader handoff (magic=0x%08x, info=0x%08x)", magic, info_addr);
        panic("invalid boot information");
    }

    const boot_framebuffer_t *display = gfx_boot_display(info);
    if (info->preferred_width && info->preferred_height)
        klog("[boot] Monitor preference: %ux%u\n",
             info->preferred_width, info->preferred_height);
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
    klog("[boot] %s\n", boot_cmdline);
    if (info->bios_drive == UINT32_MAX)
        boot_note("UEFI x64");
    else
        boot_note("BIOS drive 0x%02x", info->bios_drive);

    /* Platform */
    arch_early_init();
    milestone("Platform initialized");
    char cpu[64];
    cpu_brand_string(cpu, sizeof(cpu));
    boot_step("Processor", "%s", cpu);
    boot_note("FPU: %s", arch_fpu_name());
    klog("[cpu ] pixel rows: %s, memory: %s\n",
         arch_avx2 ? "AVX2" : arch_pixel_simd() ? "SSE2" : "scalar",
         arch_erms ? "ERMS" : "scalar");
    boot_note("Paging: identity mapping");
    pause_ms(BOOT_STEP_DELAY_MS);

    /* Memory */
    pmm_init(info);
    if (pmm_free_bytes() >= 4 * 1024 * 1024 && paging_framebuffer_wc(display))
        gfx_enable_wc();
    heap_init();
    async_init();
    bus_init();
    thread_init();
    ktimer_init();
    driver_model_init();
    milestone("Memory and scheduler initialized");
    boot_step("Memory", "%u KiB usable, %u KiB free",
              (uint32_t)(pmm_total_bytes() / 1024), (uint32_t)(pmm_free_bytes() / 1024));
    boot_note("Physical memory regions: %u", (uint32_t)pmm_region_count());
    pause_ms(BOOT_STEP_DELAY_MS);

    /* SMP */
    size_t cpus = smp_init(info);
    boot_note("CPUs online: %u", (uint32_t)cpus);
    timer_try_lapic();
    tpm_init(acpi_tpm_method(info));
#ifndef CIEL_NO_MODULES
    acpi_probe_power(info);
#endif

    driver_init_phase(INIT_INPUT);
    driver_init_phase(INIT_LEGACY);
    pause_ms(BOOT_STEP_DELAY_MS);

    /* Filesystem */
    fs_init();
    boot_note("RAMFS: %u initial nodes", (uint32_t)fs_node_count());
    pause_ms(BOOT_STEP_DELAY_MS);

#ifdef CIEL_TEST
    const bool testing = true;
    tty_test_hook(selftest_fault);
    if (strstr(boot_cmdline, "selftest")) {
        boot_step("Self-test", "Running (details on COM1)");
        int failures = selftest_run(cpus);
        if (failures)
            boot_fail("Kernel self-test failures: %d. See COM1 for details.", failures);
        else
            boot_step("Self-test", "Passed");
        pause_ms(BOOT_STEP_DELAY_MS);
    }

#else
    const bool testing = false;
#endif

    /* Devices */
    driver_init_phase(INIT_DRIVERS);
    driver_init_phase(INIT_BUS);
#ifndef CIEL_NO_MODULES
    isa_publish(boot_cmdline, (const void *)BOOT_PNP_BASE, info->pnp_bytes);
    apm_publish(info);
#endif
    driver_bind_all();
    driver_init_phase(INIT_HOST);
    driver_init_phase(INIT_COMPANION);
    milestone("Device enumeration complete");
    storage_discover();
    fs_result_t root_status = storage_root(boot_cmdline, testing);
    if (root_status)
        boot_fail("System volume: %s", fs_strerror(root_status));
    else {
        boot_step("System", "%s", strstr(boot_cmdline, "root=disk:") ? "Installed system" :
                  strstr(boot_cmdline, "root=live:") ? "Live ISO (read-only)" : "EXT2 (read-only)");
        milestone("System volume mounted");
    }
    fs_seal();
#ifndef CIEL_NO_MODULES
    if (!root_status)
        module_discover(info->driver_index_hash);
    apm_finish();
#endif
    if (root_status)
        storage_hide_profiles();
    driver_init_phase(INIT_FALLBACK);
    boot_adapter("Audio", 4);
    if (wifi_present())
        boot_step("Wi-Fi", "RTL8821CE (use wifi connect)");
    else
        boot_adapter("Ethernet", 2);
    bool network = net_init();
    bool worker_ready = net_available() && net_async_init();
    size_t bound = 0;
    for (size_t i = 0; i < device_count(); i++)
        bound += device_at(i)->bound;
    boot_note("Devices with drivers: %u of %u", (uint32_t)bound, (uint32_t)device_count());
    if (network) {
        char address[16];
        net_format_address(net_config()->address, address, sizeof(address));
        boot_step("Network", "%s (DHCP)", address);
    } else if (wifi_present()) {
        boot_step("Network", "Wi-Fi disconnected");
    } else {
        boot_step("Network", "%s", worker_ready ? "DHCP pending" :
                  net_available() ? "No DHCP lease" : "No interface");
    }

    memory_policy_init(pmm_free_bytes());
    milestone("Services initialized");
    const memory_policy_t *policy = memory_policy();
    unsigned slots = block_cache_expand(policy->cache_slots);
    boot_note("Memory profile: %s, disk cache: %u slots", policy->name, slots);
    if (slots < policy->cache_slots)
        boot_warn("Not enough memory to expand the disk cache.");

    const char *warning = NULL;
    if (root_status == FS_ERR_EXIST)
        warning = "Ambiguous system root. Disconnect duplicate media.";
    else if (root_status && strstr(boot_cmdline, "root=disk:")) {
        if (root_status == FS_ERR_NOENT)
            warning = "Installed root not found. Check the disk and controller.";
        else if (root_status == FS_ERR_IO)
            warning = "Cannot read installed disk. Check the drive and retry.";
        else if (root_status == FS_ERR_CORRUPT)
            warning = "Installed root damaged or update incomplete. Check from Live.";
        else
            warning = "Installed root unavailable. Check the system files from Live.";
    } else if (root_status)
        warning = "System root unavailable. Check the boot media.";
    fs_node_t *desktop_bin = NULL;
    bool has_desktop = !root_status &&
                       !fs_resolve(fs_root(), "/system/bin/desktop.elf", &desktop_bin) &&
                       desktop_bin && desktop_bin->type == FS_FILE;
    bool enough_ram = !root_status && pmm_free_bytes() >= 4 * 1024 * 1024;
    if (!warning && has_desktop && !enough_ram)
        warning = "Insufficient memory for the desktop. Using the text console.";
    else if (has_desktop && !policy->cache_windows)
        boot_note("Window caching disabled");
    if (warning)
        boot_warn(warning);

    bool text_boot = !has_desktop || !enough_ram || strstr(boot_cmdline, "ciel.mode=text") != NULL;
    if (!text_boot) {
        boot_note("%u KiB free before graphics",
                  (uint32_t)(pmm_free_bytes() / 1024));
        boot_step("Session", "Starting graphical login");
        pause_ms(BOOT_HOLD_MS);
        if (gfx_init_auto()) {
            console_disable();
        } else {
            warning = "No supported display mode. Using the text console.";
            boot_warn(warning);
            text_boot = true;
        }
    }

    if (!root_status)
        start_session(false);

    for (;;) {
        session_console_handoff(text_boot);
        int svc_pid = root_status ? -1 : spawn_svcmgr(text_boot);
        session_loop_t loop = {
            .warning = warning,
            .can_graphics = enough_ram,
            .tty_active = false,
            .svcmgr_present = svc_pid > 0,
        };
        warning = NULL;
        kernel_loop_run(session_step, &loop);

        /* Clean session teardown on logout before re-authenticating. */
        process_end_session();
        if (wifi_present())
            wifi_request(NULL);
        disk_end_session();
        klog("[desk] session ended\n");
        if (!text_boot && !gfx_active()) {
            if (gfx_init_auto())
                console_disable();
        }
        start_session(true);
    }
}
