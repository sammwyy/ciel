/* Boot-only ELF32 ET_REL loader. No user syscall or search path reaches it. */
#include <arch/platform.h>
#include <arch/acpi.h>
#include <ciel/audio/audio.h>
#include <ciel/audio/output.h>
#include <ciel/device/battery.h>
#include <ciel/device/aml.h>
#include <ciel/device/input.h>
#include <ciel/device/usb.h>
#include <ciel/mm/dma.h>
#include <ciel/device/driver.h>
#include <ciel/net/ethernet.h>
#include <ciel/net/wifi.h>
#include <ciel/core/digest.h>
#include <ciel/device/entropy.h>
#include <ciel/fs/vfs.h>
#include <ciel/gfx/dispi.h>
#include <ciel/mm/heap.h>
#include <ciel/core/module.h>
#include <ciel/lib/string.h>

enum { MAX_SECTIONS = 48, MAX_OBJECT = 128 * 1024, MAX_FILE = 160 * 1024 };
enum { MAX_MODULES = 128, MAX_MATCHES = 4096, MAX_DEPENDENCIES = 1024 };
static uint32_t module_total_pages;

uint32_t module_memory_kib(void)
{
    return module_total_pages * (PAGE_SIZE / 1024);
}
enum { PROGBITS = 1, SYMTAB = 2, STRTAB = 3, NOTE = 7, NOBITS = 8, REL = 9 };
enum { WRITE = 1, ALLOC = 2, EXEC = 4 };
typedef struct PACKED {
    uint8_t ident[16];
    uint16_t type, machine;
    uint32_t version, entry, phoff, shoff, flags;
    uint16_t size, phsize, phnum, shsize, shnum, names;
} header_t;
typedef struct PACKED {
    uint32_t name, type, flags, address, offset, size, link, info, align, stride;
} section_t;
typedef struct PACKED {
    uint32_t name, value, size;
    uint8_t info, other;
    uint16_t section;
} symbol_t;
typedef struct PACKED { uint32_t offset, info; } reloc_t;
enum { TEXT, RODATA, DATA, GROUPS };
typedef struct {
    uintptr_t base;
    unsigned size;
} group_t;

static unsigned group(const section_t *s)
{
    return s->flags & WRITE ? DATA : s->flags & EXEC ? TEXT : RODATA;
}

/* tools/drivers.py stores each module once, followed by compact arrays
 * of hardware matches and dependency indices. All offsets count entries. */
typedef struct {
    char magic[4];
    uint16_t count, matches, dependencies, reserved;
} index_header_t;
typedef struct {
    char path[64];
    uint8_t hash[32];
    uint16_t first_match, matches, first_dep, dependencies;
} record_t;
typedef struct { uint16_t vendor, device; } match_t;
typedef struct {
    const record_t *records;
    const match_t *matches;
    const uint16_t *deps;
    uint8_t state[MAX_MODULES];
} index_t;
enum { UNTRIED, LOADED, FAILED };
enum {
    MAX_INDEX = sizeof(index_header_t) + MAX_MODULES * sizeof(record_t) +
                MAX_MATCHES * sizeof(match_t) + MAX_DEPENDENCIES * sizeof(uint16_t)
};

#define EXPORT(fn) {#fn, (uintptr_t)fn}
static const struct { const char *name; uintptr_t address; } exports[] = {
    EXPORT(acpi_power_rsdp), EXPORT(aml_publish), EXPORT(aml_services),
    EXPORT(panel_lid_attach), EXPORT(panel_video_attach), EXPORT(panel_thermal_attach),
    EXPORT(battery_attach), EXPORT(memmove), EXPORT(arch_halt),
    EXPORT(timer_monotonic_us), EXPORT(timer_sleep), EXPORT(pci_config_read8),
    EXPORT(driver_register), EXPORT(driver_unregister), EXPORT(ethernet_attach),
    EXPORT(usb_network_bind), EXPORT(usb_audio_bind), EXPORT(audio_detach_queue),
    EXPORT(audio_get_volume), EXPORT(audio_is_muted),
    EXPORT(device_at), EXPORT(device_count), EXPORT(pci_io_bar), EXPORT(wifi_present),
    EXPORT(audio_available), EXPORT(audio_attach_queue), EXPORT(audio_attach_cyclic),
    EXPORT(pmm_alloc_isa), EXPORT(pmm_free_contig), EXPORT(strcmp), EXPORT(strlen),
    EXPORT(dispi_attach), EXPORT(gfx_register_display),
    EXPORT(gfx_register_gpu3d), EXPORT(gfx_unregister_gpu3d),
    EXPORT(gfx_width), EXPORT(gfx_height),
    EXPORT(gfx_firmware_mode), EXPORT(gfx_mark_all_dirty),
    EXPORT(rect_intersect), EXPORT(rect_empty), EXPORT(rect_subtract), EXPORT(pci_find_class),
    EXPORT(irq_listen), EXPORT(pmm_free_bytes), EXPORT(panic),
    {"scanout_stats", (uintptr_t)&scanout_stats},
    EXPORT(pci_bar), EXPORT(pci_config_read32), EXPORT(pci_enable_memory),
    EXPORT(pci_enable_bus_master), EXPORT(dma_alloc), EXPORT(dma_zero),
    EXPORT(dma_free), EXPORT(kcalloc), EXPORT(kfree), EXPORT(klog),
    EXPORT(memset), EXPORT(memcpy), EXPORT(irq_install), EXPORT(memcmp),
    EXPORT(pci_mmio), EXPORT(pci_config_write16), EXPORT(pci_config_read16),
    EXPORT(ethernet_available), EXPORT(wifi_attach), EXPORT(timer_ticks),
    EXPORT(kernel_random), EXPORT(secret_clear), EXPORT(module_digest_matches),
    EXPORT(fs_root), EXPORT(fs_resolve), EXPORT(fs_read_at), EXPORT(kmalloc)
};

static uintptr_t external(const char *name)
{
    for (unsigned i = 0; i < ARRAY_SIZE(exports); i++)
        if (!strcmp(exports[i].name, name))
            return exports[i].address;
    return 0;
}

static bool fits(size_t offset, size_t bytes, size_t limit)
{
    return offset <= limit && bytes <= limit - offset;
}

static bool executable(const section_t *s, unsigned count, const uintptr_t *base,
                       uintptr_t address)
{
    for (unsigned i = 1; i < count; i++)
        if (base[i] && (s[i].flags & EXEC) && address >= base[i] &&
            address - base[i] < s[i].size)
            return true;
    return false;
}

static bool relocate(const uint8_t *bytes, const section_t *s, unsigned count,
                     unsigned sym, const uintptr_t *base, const group_t *groups)
{
    if (!sym || s[sym].link >= count || s[sym].stride != sizeof(symbol_t) ||
        s[sym].size % sizeof(symbol_t))
        return false;
    const section_t *strings = s + s[sym].link;
    const char *names = (const char *)bytes + strings->offset;
    if (strings->type != STRTAB || !strings->size || names[strings->size-1])
        return false;
    const symbol_t *table = (const void *)(bytes + s[sym].offset);
    unsigned n = s[sym].size / sizeof(*table);
    const module_entry_t *entry = NULL;
    for (unsigned i = 1; i < n; i++) {
        const symbol_t *smb = table + i;
        unsigned j = smb->section;
        if (smb->name >= strings->size)
            return false;
        if (j == 0xfff1 && (smb->info & 15) == 4)
            continue; /* ELF file symbol */
        if (j >= count || (j && !fits(smb->value, smb->size, s[j].size)))
            return false;
        const char *name = names + smb->name;
        if (!j && !external(name))
            return false;
        if (!strcmp(name, "ciel_module")) {
            if (entry || !base[j] || (s[j].flags & (WRITE | EXEC)) ||
                smb->size != sizeof(*entry) || smb->info != 0x11)
                return false;
            entry = (const void *)(base[j] + smb->value);
        }
    }
    for (unsigned i = 1; i < count; i++) {
        if (s[i].type != REL)
            continue;
        unsigned j = s[i].info;
        if (s[i].link != sym || j >= count || !base[j] ||
            s[i].stride != sizeof(reloc_t) || s[i].size % sizeof(reloc_t))
            return false;
        const reloc_t *rel = (const void *)(bytes + s[i].offset);
        for (unsigned r = 0; r < s[i].size / sizeof(*rel); r++) {
            unsigned k = rel[r].info >> 8, kind = rel[r].info & 255;
            if (!k || k >= n || (kind != 1 && kind != 2) ||
                !fits(rel[r].offset, 4, s[j].size))
                return false;
            unsigned section = table[k].section;
            if (section >= count || (section && !base[section]))
                return false;
            uintptr_t value = section ? base[section] + table[k].value :
                                        external(names + table[k].name);
            uintptr_t target = base[j] + rel[r].offset;
            uint32_t addend;
            memcpy(&addend, (void *)target, 4);
            addend += value - (kind == 2 ? target : 0);
            memcpy((void *)target, &addend, 4);
        }
    }
    if (!entry || entry->abi != MODULE_ABI ||
        strncmp(entry->build, MODULE_BUILD, sizeof(entry->build)) ||
        !executable(s, count, base, (uintptr_t)entry->init) ||
        !executable(s, count, base, (uintptr_t)entry->cleanup))
        return false;
    for (unsigned i = TEXT; i <= RODATA; i++)
        for (unsigned p = 0; p < groups[i].size; p += PAGE_SIZE)
            if (!paging_module_permissions(groups[i].base + p, false))
                return false;
    if (entry->init())
        return true;
    entry->cleanup();
    return false;
}

static bool load(const uint8_t *bytes, size_t length)
{
    const header_t *h = (const void *)bytes;
    if (length < sizeof(*h) || memcmp(h->ident, "\177ELF\1\1\1", 7) ||
        h->type != 1 || h->machine != 3 || h->version != 1 || h->phnum ||
        h->size != sizeof(*h) || h->shsize != sizeof(section_t) ||
        h->shnum < 2 || h->shnum > MAX_SECTIONS ||
        !fits(h->shoff, h->shnum * sizeof(section_t), length)) {
        klog("[mod ] invalid ELF header\n");
        return false;
    }
    const section_t *s = (const void *)(bytes + h->shoff);
    uintptr_t base[MAX_SECTIONS] = {0};
    group_t groups[GROUPS] = {0};
    unsigned sym = 0, total = 0;
    for (unsigned i = 1; i < h->shnum; i++) {
        if ((s[i].type != NOBITS && !fits(s[i].offset, s[i].size, length)) ||
            s[i].type == 4 || s[i].align > PAGE_SIZE ||
            (s[i].align & (s[i].align - 1))) {
            klog("[mod ] invalid section %u\n", i);
            goto fail;
        }
        if (s[i].type == SYMTAB) {
            if (sym)
                goto fail;
            sym = i;
        }
        if (!(s[i].flags & ALLOC) || !s[i].size || s[i].type == NOTE)
            continue;
        if ((s[i].type != PROGBITS && s[i].type != NOBITS) ||
            (s[i].flags & (WRITE | EXEC)) == (WRITE | EXEC) ||
            s[i].size > MAX_OBJECT) {
            klog("[mod ] invalid allocation for section %u\n", i);
            goto fail;
        }
        group_t *g = &groups[group(s + i)];
        unsigned offset = ALIGN_UP(g->size, MAX(1u, s[i].align));
        if (offset > MAX_OBJECT - s[i].size)
            goto fail;
        base[i] = offset;
        g->size = offset + s[i].size;
    }
    for (group_t *g = groups; g < groups + GROUPS; g++) {
        if (!g->size)
            continue;
        g->size = ALIGN_UP(g->size, PAGE_SIZE);
        total += g->size;
        if (total > MAX_OBJECT)
            goto fail;
        g->base = (uintptr_t)pmm_alloc_contig(g->size / PAGE_SIZE);
        if (!g->base)
            goto fail;
        memset((void *)g->base, 0, g->size);
    }
    for (unsigned i = 1; i < h->shnum; i++) {
        if (!(s[i].flags & ALLOC) || !s[i].size || s[i].type == NOTE)
            continue;
        base[i] += groups[group(s + i)].base;
        if (s[i].type == PROGBITS)
            memcpy((void *)base[i], bytes + s[i].offset, s[i].size);
    }
    klog("[mod ] image %u B, text/ro/data %u/%u/%u KiB\n", (unsigned)length,
         groups[TEXT].size / 1024, groups[RODATA].size / 1024, groups[DATA].size / 1024);
    if (relocate(bytes, s, h->shnum, sym, base, groups)) {
        module_total_pages += total / PAGE_SIZE;
        return true; /* boot lifetime; no runtime unload */
    }
    klog("[mod ] relocation or initialization failed\n");
fail:
    for (group_t *g = groups; g < groups + GROUPS; g++) {
        if (!g->base)
            continue;
        for (unsigned p = 0; p < g->size; p += PAGE_SIZE)
            paging_module_permissions(g->base + p, true);
        pmm_free_contig((void *)g->base, g->size / PAGE_SIZE);
    }
    return false;
}

static bool load_record(const record_t *r)
{
    fs_node_t *dir, *file;
    if (fs_resolve(fs_root(), "/system/drivers", &dir) ||
        fs_resolve(dir, r->path, &file) || !file->size || file->size > MAX_FILE) {
        klog("[mod ] missing or oversized file\n");
        return false;
    }
    size_t n = file->size;
    unsigned before = pmm_free_bytes() / 1024;
    uint8_t *image = kmalloc(n);
    bool ok = image && fs_read_at(file, 0, image, n) &&
              module_digest_matches(image, n, r->hash);
    if (ok)
        ok = load(image, n);
    else
        klog("[mod ] read or digest failure\n");
    kfree(image);
    klog("[mod ] %.63s: free %u -> %u KiB, boot peak %u KiB\n", r->path,
         before, (unsigned)(pmm_free_bytes() / 1024), pmm_peak_kib());
    return ok;
}

enum { BATTERY = 1, USB_HOST_PRESENT, PS2_AUX, ISA_SB16, APM_BIOS,
       ACPI_LID, ACPI_VIDEO, ACPI_THERMAL, SYNAPTICS, USB_NETWORK,
       ACPI_POWER, ALPS, USB_AUDIO, PCI_CLASS = 0x100, PCI_REV = 0x200 };

static bool valid_matches(const match_t *ids, unsigned count)
{
    for (unsigned i = 0; i < count; i++) {
        if (ids[i].vendor != 0xffff)
            continue;
        unsigned tag = ids[i].device;
        if (tag >= BATTERY && tag <= USB_AUDIO)
            continue;
        if (++i >= count)
            return false;
        switch (tag & 0xff00) {
        case PCI_CLASS:
            if (ids[i].device)
                return false;
            break;
        case PCI_REV:
            if (ids[i].vendor == 0xffff)
                return false;
            break;
        default:
            return false;
        }
    }
    return true;
}

static bool parse_index(index_t *index, const index_header_t *h, size_t size)
{
    if (memcmp(h->magic, "CDI2", 4) || h->reserved || !h->count || h->count > MAX_MODULES ||
        h->matches > MAX_MATCHES || h->dependencies > MAX_DEPENDENCIES ||
        size != sizeof(*h) + h->count * sizeof(record_t) + h->matches * sizeof(match_t) +
                h->dependencies * sizeof(uint16_t))
        return false;
    index->records = (const void *)(h + 1);
    index->matches = (const void *)(index->records + h->count);
    index->deps = (const void *)(index->matches + h->matches);
    unsigned matches = 0, deps = 0;
    for (unsigned i = 0; i < h->count; i++) {
        const record_t *r = index->records + i;
        if (r->path[63] || !fs_relative_path(r->path) || !r->matches ||
            r->first_match != matches || r->first_dep != deps ||
            matches + r->matches > h->matches || deps + r->dependencies > h->dependencies ||
            !valid_matches(index->matches + matches, r->matches))
            return false;
        for (unsigned j = 0; j < i; j++)
            if (!strcmp(index->records[j].path, r->path))
                return false;
        for (unsigned j = 0; j < r->dependencies; j++)
            if (index->deps[deps+j] >= i)
                return false; /* backward references only, no cycles */
        matches += r->matches;
        deps += r->dependencies;
    }
    return matches == h->matches && deps == h->dependencies;
}

static bool activate(index_t *index, unsigned i)
{
    if (index->state[i] != UNTRIED)
        return index->state[i] == LOADED;
    const record_t *r = index->records + i;
    index->state[i] = FAILED;
    for (unsigned j = 0; j < r->dependencies; j++)
        if (!activate(index, index->deps[r->first_dep+j]))
            return false;
    if (!load_record(r))
        return false;
    index->state[i] = LOADED;
    return true;
}

static bool matches_hardware(const match_t *ids, unsigned count)
{
    static const char *const hints[] = {
        [ISA_SB16] = "isa:sb16", [APM_BIOS] = "apm:bios",
        [SYNAPTICS] = "ps2:synaptics", [ALPS] = "ps2:alps"
    };
    for (unsigned i = 0; i < count; i++) {
        unsigned tag = ids[i].vendor == 0xffff ? ids[i].device : 0;
        if (tag && tag < PCI_CLASS) {
            if (tag == USB_NETWORK || tag == USB_AUDIO) {
                if (tag == USB_NETWORK ? usb_network_candidate() : usb_audio_candidate())
                    return true;
                continue;
            }
            unsigned power = acpi_power_hints();
            if ((tag == BATTERY && (power & AML_BATTERY)) ||
                (tag == ACPI_LID && (power & AML_LID)) ||
                (tag == ACPI_VIDEO && (power & AML_VIDEO)) ||
                (tag == ACPI_THERMAL && (power & AML_THERMAL)) ||
                (tag == ACPI_POWER && power) ||
                (tag == USB_HOST_PRESENT && usb_host_present()) ||
                (tag == PS2_AUX && mouse_ps2_present()))
                return true;
            if (tag < ARRAY_SIZE(hints) && hints[tag]) {
                device_bus_t bus = tag == ISA_SB16 ? DEVICE_BUS_ISA :
                                   tag == APM_BIOS ? DEVICE_BUS_APM :
                                   DEVICE_BUS_PS2;
                for (size_t j = 0; j < device_count(); j++) {
                    const kernel_device_t *d = device_at(j);
                    if (d->bus == bus && d->bus_data && !d->bound && !strcmp(d->name, hints[tag]))
                        return true;
                }
            }
            continue;
        }
        if (tag)
            i++;
        for (size_t j = 0; j < device_count(); j++) {
            const kernel_device_t *d = device_at(j);
            const pci_device_t *pci = d->bus_data;
            if (d->bound || d->bus != DEVICE_BUS_PCI || !pci)
                continue;
            if ((tag & 0xff00) == PCI_CLASS) {
                if ((pci->class_code << 8 | pci->subclass) == ids[i].vendor &&
                    pci->prog_if == (uint8_t)tag)
                    return true;
            } else if ((!tag || pci->revision == (uint8_t)tag) &&
                       pci->vendor_id == ids[i].vendor && pci->device_id == ids[i].device)
                return true;
        }
    }
    return false;
}

void module_discover(const uint8_t expected[32])
{
    fs_node_t *file;
    if (fs_resolve(fs_root(), "/system/registry/drivers.idx", &file) ||
        file->size < sizeof(index_header_t) || file->size > MAX_INDEX) {
        klog("[mod ] no valid driver index\n");
        return;
    }
    size_t size = file->size;
    index_header_t *header = kmalloc(size);
    index_t index = {0};
    if (!header || !fs_read_at(file, 0, header, size) ||
        !module_digest_matches(header, size, expected) || !parse_index(&index, header, size)) {
        klog("[mod ] rejected driver index\n");
        kfree(header);
        return;
    }
    for (unsigned i = 0; i < header->count; i++) {
        const record_t *r = index.records + i;
        if (index.state[i] != UNTRIED || !matches_hardware(index.matches + r->first_match, r->matches))
            continue;
        bool ok = activate(&index, i);
        klog("[mod ] %s %.63s\n", ok ? "loaded" : "rejected", r->path);
    }
    kfree(header);
}
