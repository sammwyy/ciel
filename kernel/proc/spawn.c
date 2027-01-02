#include "internal.h"
#include <ciel/mm/heap.h>
#include <arch/io.h>
#include <ciel/mm/memory.h>
#include <ciel/user_window.h>

static uint32_t next_pid = 1;
load_stats_t load_stats;

static bool pid_in_use(uint32_t pid)
{
    for (size_t i = 0; i < proc_slots; i++) {
        process_t *p = proc_table[i];
        if (p->state != PROCESS_UNUSED &&
            (p->pid == pid || p->group == pid || p->session == pid))
            return true;
    }
    return false;
}

static bool map_image_page(void *context, uintptr_t page)
{
    return user_space_map(context, page);
}

static void protect_image_page(void *context, uintptr_t page)
{
    user_space_readonly(context, page);
}

static bool prepare_user_stack(int argc, const char *const argv[],
                               uintptr_t *user_sp)
{
    uintptr_t top = USER_STACK_TOP;
    uintptr_t pointers[16];
    for (int i = argc - 1; i >= 0; i--) {
        if (!argv[i])
            return false;
        size_t length = strlen(argv[i]);
        if (length >= FS_PATH_MAX ||
            top < USER_STACK_TOP - 4096 + length + 1 + 128)
            return false;
        top -= length + 1;
        memcpy((void *)top, argv[i], length + 1);
        pointers[i] = top;
    }
    top &= ~(uintptr_t)3;
    if (top - (size_t)(argc + 2) * sizeof(uint32_t) <
        USER_STACK_TOP - 4096 + 128)
        return false;
    top -= (size_t)(argc + 2) * sizeof(uint32_t);
    uint32_t *frame = (uint32_t *)top;
    frame[0] = (uint32_t)argc;
    for (int i = 0; i < argc; i++)
        frame[i + 1] = (uint32_t)pointers[i];
    frame[argc + 1] = 0;
    *user_sp = top;
    return true;
}

static char shell_missing[FS_NAME_MAX];

const char *process_missing(void)
{
    return proc_current ? proc_current->libraries->child_missing : shell_missing;
}

int proc_spawn_image(fs_node_t *file, const char *cwd, int argc,
                     const char *const argv[], const app_entry_t *app, bool graphical,
                     const ciel_spawn_io_t *io, bool separate)
{
    process_t *parent = proc_current;
    process_t *p = NULL;
    for (size_t i = 0; i < proc_slots; i++) {
        process_t *slot = proc_table[i];
        if (slot->state == PROCESS_UNUSED) {
            p = slot;
            break;
        }
        if (!p && slot->state == PROCESS_EXITED && !slot->parent_pid)
            p = slot;
    }
    /* Desktop launches need room for the first frame as well as the
     * compositor's reserve. Check again after mapping the actual image. */
    size_t reserve = separate ? GUI_SURFACE_RESERVE + 128 * 1024 : 128 * 1024;
    if (pmm_free_bytes() < reserve + (PROCESS_KERNEL_STACK_FRAMES + 5) * PAGE_SIZE)
        return CIEL_ERR_NO_MEMORY;
    if (!p) {
        if (proc_slots % 8 == 0) {
            process_t **grown = krealloc(proc_table, (proc_slots + 8) * sizeof(*grown));
            if (!grown)
                return CIEL_ERR_NO_MEMORY;
            proc_table = grown;
        }
        p = kcalloc(1, sizeof(*p));
        if (!p)
            return CIEL_ERR_NO_MEMORY;
        proc_table[proc_slots++] = p;
    } else
        memset(p, 0, sizeof(*p));
    p->fd_limit = proc_fd_limit();
    p->files = kcalloc(p->fd_limit, sizeof(*p->files));
    if (!p->files)
        return CIEL_ERR_NO_MEMORY;
    p->kernel_stack = pmm_alloc_contig(PROCESS_KERNEL_STACK_FRAMES);
    if (!p->kernel_stack) {
        proc_release(p);
        return CIEL_ERR_NO_MEMORY;
    }
    p->libraries = kcalloc(1, sizeof(*p->libraries));
    if (!p->libraries || !user_space_init(&p->space)) {
        proc_release(p);
        return CIEL_ERR_NO_MEMORY;
    }
    p->space.fixed_pages += PROCESS_KERNEL_STACK_FRAMES;
    if (parent) {
        p->space.limit = parent->space.limit;
        p->space.budget = parent->space.budget;
        p->space.graphics_limit = parent->space.graphics_limit;
    }
    if (!user_space_map(&p->space, USER_STACK_TOP - 4096) ||
        !user_space_map(&p->space, USER_STACK_TOP - 8192) ||
        !user_space_map(&p->space, USER_TLS_BASE)) {
        proc_release(p);
        return CIEL_ERR_NO_MEMORY;
    }
    if (!proc_inherit(p, parent, io, separate) || (strcmp(cwd, "/") && !(p->cwd = kstrdup(cwd)))) {
        proc_release(p);
        return -1;
    }
    strlcpy(p->executable, file->name, sizeof(p->executable));
    if (argc == 1 && (!parent || !strcmp(parent->app_id, "org.ciel.terminal"))) {
        fs_node_t *trusted;
        p->authorized = !fs_resolve(fs_root(), "/system/bin/shell.elf", &trusted) &&
                        fs_same_object(file, trusted);
    }
    p->graphical_entry = graphical;
    /* An installed manifest can request a privilege, never grant it. Only
     * the actual desktop entry on the immutable system mount is eligible. */
    if (app && app->disk_prompt && !app->personal && file->vnode.mount &&
        (!strcmp(app->id, "org.ciel.diskman") || !strcmp(app->id, "org.ciel.installer") ||
         !strcmp(app->id, "org.ciel.updater")) && catalog_desktop(app) == file) {
        fs_node_t *system = fs_child(fs_root(), "system");
        p->disk_prompt = system && system->vnode.mount == file->vnode.mount;
    }
    if (graphical && app->instance_by_argument && argc == 2) {
        p->instance_key = kstrdup(argv[1]);
        if (!p->instance_key) {
            proc_release(p);
            return -1;
        }
    }
    if (app) {
        strlcpy(p->app_id, app->id, sizeof(p->app_id));
        if (fs_resolve(fs_root(), app->bundle, &p->bundle)) {
            proc_release(p);
            return -1;
        }
        p->bundle->pins++;
        fs_hold(p->bundle);
        p->libraries->personal = app->personal;
        p->libraries->private_lib = fs_child(p->bundle, "lib");
    } else if (file->parent == fs_child(fs_root(), "tests") && file->parent->readonly) {
        p->libraries->private_lib = fs_child(file->parent, "lib");
    }
    if (p->libraries->private_lib)
        fs_hold(p->libraries->private_lib);
    bool tls_interrupts = irq_save();
    user_space_activate(&p->space);
    *(uint32_t *)USER_TLS_TOP = USER_TLS_TOP;
    if (parent)
        user_space_activate(&parent->space);
    else
        user_space_kernel();
    irq_restore(tls_interrupts);

    bool interrupts = irq_save();
    user_space_activate(&p->space);
    void *entry = NULL;
    char *missing = parent ? parent->libraries->child_missing : shell_missing;
    *missing = 0;
    p->libraries->missing_out = missing;
    elf_program_t program;
    uint32_t start = arch_cycle_sample();
    bool loaded = elf_user_load(file, &program, &p->code, map_image_page, &p->space,
                                protect_image_page, &entry);
    uint32_t mapped = arch_cycle_sample();
    load_stats.elf_cycles += mapped - start;
    if (loaded) {
        loaded = dynlink_load(&program, sizeof(program), &p->space, p->libraries);
        load_stats.link_cycles += arch_cycle_sample() - mapped;
    }
    p->libraries->missing_out = NULL;
    if (loaded)
        loaded = prepare_user_stack(argc, argv, &p->user_sp);
    if (parent)
        user_space_activate(&parent->space);
    else
        user_space_kernel();
    irq_restore(interrupts);
    if (!loaded || (separate && pmm_free_bytes() < reserve)) {
        int error = *missing ? CIEL_APP_DEPENDENCY :
                    pmm_free_bytes() < reserve ? CIEL_ERR_NO_MEMORY : -1;
        proc_release(p);
        return error;
    }
    p->entry = (uintptr_t)entry;
    /* Queue the known entry page instead of entering ring 3 just to
     * fault back out. The read runs on the BSP after launch returns. */
    if (p->code.file)
        p->code.pending = ALIGN_DOWN(p->entry, PAGE_SIZE);
    p->parent_pid = parent ? parent->pid : 0;
    do {
        p->pid = next_pid;
        next_pid = next_pid == INT32_MAX ? 1 : next_pid + 1;
    } while (pid_in_use(p->pid));
    if (p->held && !p->group)
        p->group = p->pid;
    p->state = PROCESS_READY;
    proc_wake_notify(p);
    klog("[proc] spawned pid %u %s: %u KiB free\n", p->pid, p->executable,
         (unsigned)(pmm_free_bytes() / 1024));
    return (int)p->pid;
}
