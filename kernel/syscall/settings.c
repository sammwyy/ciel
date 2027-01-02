#include "internal.h"
#include <ciel/core/accounts.h>
#include <ciel/fs/catalog.h>
#include <ciel/fs/disk.h>
#include <ciel/fs/recent.h>
#include <ciel/device/input.h>
#include <ciel/device/battery.h>
#include <ciel/device/aml.h>
#include <ciel/audio/audio.h>
#include <ciel/gfx/graphics.h>
#include <ciel/mm/memory_policy.h>
#include <ciel/mm/memory.h>
#include <ciel/mm/heap.h>
#include <ciel/net/ethernet.h>
#include <ciel/sched/runloop.h>
#include <ciel/sched/smp.h>
#include <ciel/sched/thread.h>
#include <uapi/ciel/display.h>
#include <uapi/ciel/settings.h>
#include <uapi/ciel/wifi.h>

static unsigned kernel_media_policy = CIEL_MEDIA_ASK;
static unsigned kernel_power_plan = CIEL_POWER_BALANCED;

static bool disk_manager(void)
{
    return !process_disk_access(false) && !strcmp(process_app_id(process_current_pid()), "org.ciel.diskman");
}

static int disk_io(uintptr_t address, bool write)
{
    ciel_disk_io_t io;
    if (process_disk_access(false))
        return CIEL_ERR_ACCESS;
    if (!copy_from_user(&io, address, sizeof(io)))
        return CIEL_ERR_INVALID;
    disk_operation_t *op = process_disk_operation();
    if (!disk_manager() && (!write || !disk_image_format_range(op, &io)))
        return CIEL_ERR_ACCESS;
    block_device_t *d = disk_device(io.device);
    if (!d)
        return CIEL_ERR_DEVICE_REMOVED;
    if (d->operation != op && (write || d->operation))
        return CIEL_ERR_BUSY;
    if (!io.sectors || io.sectors > 4096 / d->sector_size)
        return CIEL_ERR_INVALID;
    unsigned size = io.sectors * d->sector_size;
    uintptr_t buffer = (uintptr_t)io.buffer;
    if (!process_user_buffer(buffer, size, !write))
        return CIEL_ERR_INVALID;
    void *data = kmalloc(size);
    if (!data)
        return CIEL_ERR_NO_MEMORY;
    int r = CIEL_ERR_INVALID;
    if (!write || copy_from_user(data, buffer, size)) {
        r = fs_public_error(disk_transfer(d, io.lba, io.sectors, data, write));
        if (!r && !write && !copy_to_user(buffer, data, size))
            r = CIEL_ERR_INVALID;
    }
    kfree(data);
    return r;
}

void sys_ioctl(regs_t *frame)
{
    if (frame->ecx == CIEL_IOCTL_FILE_SIZE) {
        uint64_t size;
        int r = process_file_size(frame->ebx, &size);
        frame->eax = r ? r : copy_to_user(frame->edx, &size, sizeof(size)) ? 0 : CIEL_ERR_INVALID;
        return;
    }
    if (frame->ecx == CIEL_IOCTL_FILE_SYNC) {
        frame->eax = process_file_sync(frame->ebx);
        return;
    }
    if (frame->ebx != 0) {
        frame->eax = (uint32_t)-1;
        return;
    }
    switch (frame->ecx) {
    case CIEL_IOCTL_DISK_GENERATION:
        frame->eax = block_generation();
        return;
    case CIEL_IOCTL_MEDIA_GET:
        frame->eax = kernel_media_policy;
        return;
    case CIEL_IOCTL_MEDIA_SET:
        if (!disk_manager() || frame->edx > CIEL_MEDIA_IGNORE)
            break;
        kernel_media_policy = frame->edx;
        frame->eax = 0;
        return;
    case CIEL_IOCTL_DISK_LIST: {
        ciel_disk_info_t info;
        if (!copy_from_user(&info, frame->edx, sizeof(info)))
            break;
        int status = disk_list(&info, process_disk_operation());
        if (status == 1 && !copy_to_user(frame->edx, &info, sizeof(info)))
            break;
        frame->eax = status;
        return;
    }
    case CIEL_IOCTL_DISK_ACCESS:
        frame->eax = process_disk_access(true);
        return;
    case CIEL_IOCTL_DISK_LOCK: {
        if (!disk_manager()) {
            frame->eax = CIEL_ERR_ACCESS;
            return;
        }
        block_device_t *d = disk_device(frame->edx);
        if (d && (d->protected_disk || d->read_only || d->write_error || !d->write || !d->flush))
            frame->eax = CIEL_ERR_ACCESS;
        else if (d && d->refs)
            frame->eax = CIEL_ERR_BUSY;
        else
            frame->eax = fs_public_error(disk_lock(process_disk_operation(), d));
        return;
    }
    case CIEL_IOCTL_DISK_UNLOCK:
        if (process_disk_access(false)) {
            frame->eax = CIEL_ERR_ACCESS;
            return;
        }
        disk_finish(process_disk_operation());
        frame->eax = 0;
        return;
    case CIEL_IOCTL_DISK_IMAGE: {
        ciel_image_t image;
        const char *id = process_app_id(process_current_pid());
        if (process_disk_access(false) ||
            (strcmp(id, "org.ciel.installer") && strcmp(id, "org.ciel.updater"))) {
            frame->eax = CIEL_ERR_ACCESS;
            return;
        }
        if (!copy_from_user(&image, frame->edx, sizeof(image)) ||
            !process_user_buffer(frame->edx, sizeof(image), true))
            break;
        disk_operation_t *op = process_disk_operation();
        int r = fs_public_error(disk_image(op, &image, !strcmp(id, "org.ciel.updater")));
        if (!r && !copy_to_user(frame->edx, &image, sizeof(image))) {
            disk_finish(op);
            r = CIEL_ERR_INVALID;
        }
        frame->eax = r;
        return;
    }
    case CIEL_IOCTL_DISK_READ:
    case CIEL_IOCTL_DISK_WRITE:
        frame->eax = disk_io(frame->edx, frame->ecx == CIEL_IOCTL_DISK_WRITE);
        return;
    case CIEL_IOCTL_DISK_APPLY: {
        ciel_disk_request_t request;
        if (!copy_from_user(&request, frame->edx, sizeof(request)))
            break;
        if (!disk_manager() &&
            !(display_dev_owner() == process_current_pid() &&
              request.action == CIEL_DISK_UNMOUNT)) {
            frame->eax = CIEL_ERR_ACCESS;
            return;
        }
        frame->eax = fs_public_error(disk_apply(&request, process_disk_operation()));
        if (!frame->eax)
            block_changed();
        return;
    }
    case CIEL_IOCTL_MOUSE_SPEED_GET:
        frame->eax = mouse_speed();
        return;
    case CIEL_IOCTL_MOUSE_SPEED_SET:
        if (frame->edx < 1 || frame->edx > 4)
            break;
        mouse_set_speed(frame->edx);
        frame->eax = 0;
        return;
    case CIEL_IOCTL_KBD_GET_LAYOUT:
        frame->eax = keyboard_get_layout();
        return;
    case CIEL_IOCTL_KBD_SET_LAYOUT:
        if (frame->edx > CIEL_KBD_ES)
            break;
        keyboard_set_layout(frame->edx == CIEL_KBD_US ? KEYBOARD_LAYOUT_US : KEYBOARD_LAYOUT_ES);
        frame->eax = 0;
        return;
    case CIEL_IOCTL_POWER_GET:
        frame->eax = kernel_power_plan;
        return;
    case CIEL_IOCTL_PANEL_GET:
        frame->eax = copy_to_user(frame->edx, panel_status(), sizeof(ciel_panel_t)) ?
                     0 : CIEL_ERR_INVALID;
        return;
    case CIEL_IOCTL_BRIGHTNESS:
    case CIEL_IOCTL_POWER_SET: {
        const char *id = process_app_id(process_current_pid());
        bool is_desktop = display_dev_owner() == process_current_pid();
        if (!is_desktop && (!id || strcmp(id, "org.ciel.control_panel")))
            break;
        if (frame->ecx == CIEL_IOCTL_BRIGHTNESS) {
            if (!panel_request(frame->edx))
                break;
        } else {
            if (frame->edx >= CIEL_POWER_COUNT)
                break;
            kernel_power_plan = frame->edx;
        }
        frame->eax = 0;
        return;
    }
    case CIEL_IOCTL_BATTERY_GET:
        frame->eax = copy_to_user(frame->edx, battery_status(), sizeof(ciel_battery_t)) ?
                     0 : CIEL_ERR_INVALID;
        return;
    case CIEL_IOCTL_AUDIO_GET: {
        ciel_audio_settings_t settings = {
            .volume = audio_get_volume(), .muted = audio_is_muted(),
        };
        frame->eax = copy_to_user(frame->edx, &settings, sizeof(settings)) ? 0 : -1;
        return;
    }
    case CIEL_IOCTL_AUDIO_SET: {
        ciel_audio_settings_t settings;
        if (!copy_from_user(&settings, frame->edx, sizeof(settings)) ||
            settings.volume > 100 || settings.muted > 1)
            break;
        audio_set_volume((uint8_t)settings.volume);
        audio_set_muted(settings.muted != 0);
        frame->eax = 0;
        return;
    }
    case CIEL_IOCTL_WIFI_STATUS:
    case CIEL_IOCTL_WIFI_JOIN:
    case CIEL_IOCTL_WIFI_LEAVE:
    case CIEL_IOCTL_NET_GET:
    case CIEL_IOCTL_NET_MANUAL:
    case CIEL_IOCTL_NET_DHCP:
    case CIEL_IOCTL_NET_PING:
    case CIEL_IOCTL_NET_DNS:
    case CIEL_IOCTL_NET_DNS6:
    case CIEL_IOCTL_NET_START:
    case CIEL_IOCTL_NET_POLL:
    case CIEL_IOCTL_NET_DNS_CACHE:
    case CIEL_IOCTL_NET_DNS_FLUSH:
    case CIEL_IOCTL_NET_DNS_SET:
        frame->eax = network_settings(frame);
        return;
    case CIEL_IOCTL_PROFILE_PERSISTENT: {
        fs_node_t *home;
        if (fs_resolve(fs_root(), known_path(CIEL_PATH_HOME), &home))
            break;
        frame->eax = home->vnode.mount != NULL;
        return;
    }
    case CIEL_IOCTL_SCANOUT_STATS: {
        ciel_scanout_stats_t stats;
        gfx_scanout_stats(&stats);
        stats.timer_irqs = timer_interrupts();
        frame->eax = copy_to_user(frame->edx, &stats, sizeof(stats)) ? 0 : -1;
        return;
    }
    case CIEL_IOCTL_MEMORY_MAP: {
        ciel_memory_map_t map;
        process_memory_map(&map);
        frame->eax = copy_to_user(frame->edx, &map, sizeof(map)) ? 0 : -1;
        return;
    }
    case CIEL_IOCTL_CPU_STATS: {
        ciel_cpu_stats_t s;
        memset(&s, 0, sizeof(s));
        ciel_load_info_t load = {0};
        process_load(&load);
        uint32_t n = smp_cpu_count();
        if (n < 1) n = 1;
        if (n > CIEL_MAX_STATS_CPUS) n = CIEL_MAX_STATS_CPUS;
        s.cpu_count = n;
        s.uptime_ms = (uint32_t)timer_ticks();
        s.user_ms = load.user_ms;
        s.context_switches = process_context_switches() + thread_context_switches();
        s.interrupts = timer_interrupts() + device_interrupts();
        s.ap_jobs = thread_ap_jobs();
        s.kernel_threads = (uint32_t)thread_active();
        cpu_cache_info(&s.l1d_kib, &s.l1i_kib, &s.l2_kib, &s.l3_kib, &s.cache_line_bytes);
        cpu_brand_string(s.brand, sizeof(s.brand));
        strlcpy(s.fpu, arch_fpu_name(), sizeof(s.fpu));
        for (uint32_t i = 0; i < n; i++) {
            uint32_t apic = smp_cpu_apic_id(i);
            s.core_apic_id[i] = (uint8_t)apic;
            if (i == 0 || apic == smp_bsp_apic_id())
                s.core_idle_ms[i] = kernel_loop_idle_ticks() * (1000u / TIMER_HZ);
            else
                s.core_idle_ms[i] = thread_ap_idle_ticks(apic) * (1000u / TIMER_HZ);
        }
        frame->eax = copy_to_user(frame->edx, &s, sizeof(s)) ? 0 : -1;
        return;
    }
    case CIEL_IOCTL_IO_STATS: {
        ciel_io_stats_t s;
        memset(&s, 0, sizeof(s));
        s.uptime_ms = (uint32_t)timer_ticks();
        block_io_stats(&s);
        ethernet_io_stats(&s);
        frame->eax = copy_to_user(frame->edx, &s, sizeof(s)) ? 0 : -1;
        return;
    }
    case CIEL_IOCTL_GPU_INFO: {
        ciel_gpu_info_t g;
        gfx_gpu_info(&g);
        frame->eax = copy_to_user(frame->edx, &g, sizeof(g)) ? 0 : -1;
        return;
    }
    case CIEL_IOCTL_GPU3D_SUBMIT: {
        ciel_gpu3d_submit_t req;
        if (!copy_from_user(&req, frame->edx, sizeof(req)))
            break;
        if (!req.width || !req.height ||
            req.width > CIEL_GPU3D_MAX_WIDTH ||
            req.height > CIEL_GPU3D_MAX_HEIGHT ||
            (uint64_t)req.width * req.height > CIEL_GPU3D_MAX_PIXELS ||
            req.vertex_count > CIEL_GPU3D_MAX_VERTICES ||
            (req.vertex_count % 3u) != 0)
            break;
        size_t px_bytes = (size_t)req.width * req.height * sizeof(uint32_t);
        if (!process_user_buffer(req.pixels_addr, px_bytes, true))
            break;
        const ciel_gpu3d_vert_t *verts = NULL;
        if (req.vertex_count) {
            size_t v_bytes = (size_t)req.vertex_count * sizeof(ciel_gpu3d_vert_t);
            if (!process_user_buffer(req.vertices_addr, v_bytes, false))
                break;
            verts = (const ciel_gpu3d_vert_t *)(uintptr_t)req.vertices_addr;
        }
        frame->eax = (uint32_t)gfx_gpu3d_submit(
            &req, verts, (uint32_t *)(uintptr_t)req.pixels_addr);
        return;
    }
    case CIEL_IOCTL_DISPLAY_ROOMY:
        frame->eax = memory_policy()->cache_windows && gfx_width() >= 760 &&
                     pmm_free_bytes() >= 4 * 1024 * 1024;
        return;
    case CIEL_IOCTL_DISPLAY_FIT:
        frame->eax = gfx_fit_status();
        return;
    case CIEL_IOCTL_DISPLAY_LIST: {
        ciel_display_modes_t modes;
        if (!gfx_modes(&modes) || !copy_to_user(frame->edx, &modes, sizeof(modes)))
            break;
        frame->eax = 0;
        return;
    }
    case CIEL_IOCTL_DISPLAY_OPTS_GET: {
        ciel_display_opts_t opts;
        gfx_display_opts(&opts);
        if (!copy_to_user(frame->edx, &opts, sizeof(opts)))
            break;
        frame->eax = 0;
        return;
    }
    case CIEL_IOCTL_IPC_BIND: {
        char name[48];
        if (!copy_string(frame->edx, name, sizeof(name)))
            break;
        frame->eax = (uint32_t)process_ipc_bind(name);
        return;
    }
    case CIEL_IOCTL_IPC_ACCEPT:
        frame->eax = (uint32_t)process_ipc_accept((int)frame->edx);
        return;
    case CIEL_IOCTL_IPC_CONNECT: {
        char name[48];
        if (!copy_string(frame->edx, name, sizeof(name)))
            break;
        frame->eax = (uint32_t)process_ipc_connect(name);
        return;
    }
    case CIEL_IOCTL_EXIT_REASON:
        frame->eax = process_exit_reason(frame->edx);
        return;
    case CIEL_IOCTL_KLOG: {
        char line[160];
        if (!copy_string(frame->edx, line, sizeof(line)))
            break;
        klog("%s\n", line);
        frame->eax = 0;
        return;
    }
    case CIEL_IOCTL_CATALOG_REFRESH:
        catalog_refresh();
        frame->eax = catalog_generation();
        return;
    case CIEL_IOCTL_CATALOG_LIST: {
        ciel_catalog_entry_t out;
        if (!copy_from_user(&out, frame->edx, sizeof(out)))
            break;
        size_t count = 0;
        const app_entry_t *entries = catalog_entries(&count);
        uint32_t idx = out.index;
        memset(&out, 0, sizeof(out));
        out.generation = catalog_generation();
        if (idx == ~0u) {
            out.index = (uint32_t)count;
            frame->eax = copy_to_user(frame->edx, &out, sizeof(out)) ? 0 : (uint32_t)-1;
            return;
        }
        if (idx >= count) {
            frame->eax = 0;
            return;
        }
        const app_entry_t *a = &entries[idx];
        out.index = idx;
        out.revision = a->revision;
        if (a->personal) out.flags |= CIEL_CAT_PERSONAL;
        if (a->shortcut) out.flags |= CIEL_CAT_SHORTCUT;
        if (a->conflict) out.flags |= CIEL_CAT_CONFLICT;
        if (a->single_instance) out.flags |= CIEL_CAT_SINGLE;
        if (catalog_available(a)) out.flags |= CIEL_CAT_AVAILABLE;
        if (a->id) strlcpy(out.id, a->id, sizeof(out.id));
        if (a->name) strlcpy(out.name, a->name, sizeof(out.name));
        if (a->version) strlcpy(out.version, a->version, sizeof(out.version));
        if (a->summary) strlcpy(out.summary, a->summary, sizeof(out.summary));
        if (a->bundle) strlcpy(out.bundle, a->bundle, sizeof(out.bundle));
        if (a->exec) strlcpy(out.exec, a->exec, sizeof(out.exec));
        if (a->category) strlcpy(out.category, a->category, sizeof(out.category));
        if (a->icon_name) strlcpy(out.icon_name, a->icon_name, sizeof(out.icon_name));
        if (a->icon_key) strlcpy(out.icon_key, a->icon_key, sizeof(out.icon_key));
        frame->eax = copy_to_user(frame->edx, &out, sizeof(out)) ? 1 : (uint32_t)-1;
        return;
    }
    case CIEL_IOCTL_POWER_ACTION:
        if (frame->edx == CIEL_ACTION_REBOOT) {
            arch_reboot();
            frame->eax = 0;
            return;
        }
        if (frame->edx == CIEL_ACTION_SHUTDOWN) {
            arch_shutdown();
            frame->eax = 0;
            return;
        }
        if (frame->edx == CIEL_ACTION_LOGOUT) {
            session_request_action(CIEL_ACTION_LOGOUT);
            frame->eax = 0;
            return;
        }
        break;
    case CIEL_IOCTL_ACCOUNT_VERIFY: {
        char pass[64];
        if (!copy_string(frame->edx, pass, sizeof(pass)))
            break;
        bool ok = account_verify_current(pass);
        memset(pass, 0, sizeof(pass));
        frame->eax = ok ? 0 : (uint32_t)-1;
        return;
    }
    case CIEL_IOCTL_RECENT_LIST: {
        ciel_recent_entry_t out;
        if (!copy_from_user(&out, frame->edx, sizeof(out)))
            break;
        recent_files_t *list = recent_load();
        uint32_t idx = out.index;
        memset(&out, 0, sizeof(out));
        out.index = idx;
        if (list) {
            out.total = (uint32_t)list->count;
            if (idx < list->count)
                strlcpy(out.path, list->paths[idx], sizeof(out.path));
            kfree(list);
        }
        frame->eax = copy_to_user(frame->edx, &out, sizeof(out)) ?
                     (idx < out.total ? 1 : 0) : (uint32_t)-1;
        return;
    }
    case CIEL_IOCTL_RECENT_CLEAR:
        frame->eax = recent_clear() ? 0 : (uint32_t)-1;
        return;
    case CIEL_IOCTL_CLIP_HIST_GET: {
        ciel_clip_entry_t out;
        if (!copy_from_user(&out, frame->edx, sizeof(out)))
            break;
        uint32_t idx = out.index;
        size_t total = clipboard_history_count();
        memset(&out, 0, sizeof(out));
        out.index = idx;
        out.total = (uint32_t)total;
        if (idx < total) {
            size_t len = 0;
            const char *txt = clipboard_history_at(idx, &len);
            out.kind = CIEL_CLIPBOARD_TEXT;
            out.length = (uint32_t)len;
            if (txt && len) {
                size_t copy = MIN(len, sizeof(out.text) - 1);
                memcpy(out.text, txt, copy);
                out.text[copy] = '\0';
            }
        }
        frame->eax = copy_to_user(frame->edx, &out, sizeof(out)) ?
                     (idx < total ? 1 : 0) : (uint32_t)-1;
        return;
    }
    case CIEL_IOCTL_CLIP_HIST_SELECT:
        frame->eax = clipboard_history_select(frame->edx) ? 0 : (uint32_t)-1;
        return;
    case CIEL_IOCTL_CONSOLE_HANDOFF:
        session_console_handoff(frame->edx != 0);
        frame->eax = 0;
        return;
    case CIEL_IOCTL_KEY_HELD:
        frame->eax = keyboard_held((uint16_t)(frame->edx & 0xffffu),
                                   (uint16_t)(frame->edx >> 16)) ? 1 : 0;
        return;
    case CIEL_IOCTL_KBD_FAST_REPEAT:
        keyboard_set_fast_repeat(frame->edx != 0);
        frame->eax = 0;
        return;
    case CIEL_IOCTL_DISP_ACQUIRE: {
        ciel_disp_info_t info;
        int r = display_dev_acquire(&info);
        if (!r && !copy_to_user(frame->edx, &info, sizeof(info))) {
            display_dev_release(false);
            r = CIEL_ERR_INVALID;
        }
        frame->eax = (uint32_t)r;
        return;
    }
    case CIEL_IOCTL_DISP_RELEASE:
        frame->eax = (uint32_t)display_dev_release(frame->edx != 0);
        return;
    case CIEL_IOCTL_DISP_PRESENT: {
        ciel_disp_present_t req;
        if (!copy_from_user(&req, frame->edx, sizeof(req)))
            break;
        int r = display_dev_present(&req);
        if (!r && !copy_to_user(frame->edx, &req, sizeof(req)))
            r = CIEL_ERR_INVALID;
        frame->eax = (uint32_t)r;
        return;
    }
    case CIEL_IOCTL_DISP_INPUT: {
        ciel_disp_input_t inp;
        int r = display_dev_input(&inp);
        if (!r && !copy_to_user(frame->edx, &inp, sizeof(inp)))
            r = CIEL_ERR_INVALID;
        frame->eax = (uint32_t)r;
        return;
    }
    case CIEL_IOCTL_DISP_RESIZE: {
        ciel_disp_resize_t req;
        if (!copy_from_user(&req, frame->edx, sizeof(req)))
            break;
        int r = display_dev_resize(&req);
        if (!copy_to_user(frame->edx, &req, sizeof(req)))
            r = CIEL_ERR_INVALID;
        frame->eax = (uint32_t)r;
        return;
    }
    case CIEL_IOCTL_DISP_POLL_WIN: {
        ciel_disp_info_t info;
        int r = display_dev_poll_window(&info);
        if (r == 1 && !copy_to_user(frame->edx, &info, sizeof(info)))
            r = CIEL_ERR_INVALID;
        frame->eax = (uint32_t)r;
        return;
    }
    case CIEL_IOCTL_DISP_SLEEP:
        frame->eax = (uint32_t)display_dev_sleep(frame->edx != 0);
        return;
    case CIEL_IOCTL_DISP_CURSOR: {
        ciel_disp_cursor_t req;
        if (!copy_from_user(&req, frame->edx, sizeof(req)))
            break;
        frame->eax = (uint32_t)display_dev_cursor(&req);
        return;
    }
    case CIEL_IOCTL_DISP_SET_OPTS: {
        ciel_disp_opts_req_t req;
        if (!copy_from_user(&req, frame->edx, sizeof(req)))
            break;
        int r = display_dev_set_opts(&req);
        if (!copy_to_user(frame->edx, &req, sizeof(req)))
            r = CIEL_ERR_INVALID;
        frame->eax = (uint32_t)r;
        return;
    }
    case CIEL_IOCTL_DISP_GFX_BUDGET: {
        if (display_dev_owner() != process_current_pid()) {
            frame->eax = (uint32_t)CIEL_ERR_ACCESS;
            return;
        }
        ciel_disp_gfx_budget_t req;
        if (!copy_from_user(&req, frame->edx, sizeof(req)))
            break;
        if (req.update) {
            process_graphics_update(req.pid, req.bytes);
            frame->eax = 0;
        } else {
            req.room = (uint32_t)process_graphics_room(req.pid);
            frame->eax = copy_to_user(frame->edx, &req, sizeof(req)) ? 0 : (uint32_t)CIEL_ERR_INVALID;
        }
        return;
    }
    }
    frame->eax = (uint32_t)-1;
}
