/* Boot-only ELF32 ET_REL loader. No user syscall or search path reaches it. */
#include <arch/platform.h>
#include <arch/acpi.h>
#include <ciel/device/battery.h>
#include <ciel/mm/dma.h>
#include <ciel/device/driver.h>
#include <ciel/net/ethernet.h>
#include <ciel/net/wifi.h>
#include <ciel/core/digest.h>
#include <ciel/device/entropy.h>
#include <ciel/fs/vfs.h>
#include <ciel/mm/heap.h>
#include <ciel/core/module.h>
#include <ciel/lib/string.h>

enum { MAX_SECTIONS = 48, MAX_MODULES = 16, MAX_OBJECT = 128 * 1024, MAX_FILE = 160 * 1024 };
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
typedef struct {
    uint16_t vendor, device;
    uint32_t dependencies;
    char path[64];
    uint8_t hash[32];
} record_t;

#define EXPORT(fn) {#fn, (uintptr_t)fn}
static const struct { const char *name; uintptr_t address; } exports[] = {
    EXPORT(acpi_battery_rsdp), EXPORT(battery_attach), EXPORT(memmove),
    EXPORT(timer_monotonic_us), EXPORT(timer_sleep), EXPORT(pci_config_read8),
    EXPORT(driver_register), EXPORT(driver_unregister), EXPORT(ethernet_attach),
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
                     unsigned sym, const uintptr_t *base)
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
    for (unsigned i = 1; i < count; i++)
        if (base[i] && !(s[i].flags & WRITE))
            for (unsigned p = 0; p < s[i].size; p += PAGE_SIZE)
                if (!paging_module_permissions(base[i] + p, false))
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
            s[i].size > MAX_OBJECT - total) {
            klog("[mod ] invalid allocation for section %u\n", i);
            goto fail;
        }
        unsigned size = ALIGN_UP(s[i].size, PAGE_SIZE);
        total += size;
        void *p = pmm_alloc_contig(size / PAGE_SIZE);
        if (!p)
            goto fail;
        base[i] = (uintptr_t)p;
        memset(p, 0, size);
        if (s[i].type == PROGBITS)
            memcpy(p, bytes + s[i].offset, s[i].size);
    }
    if (relocate(bytes, s, h->shnum, sym, base))
        return true; /* boot lifetime; no runtime unload */
    klog("[mod ] relocation or initialization failed\n");
fail:
    for (unsigned i = 1; i < h->shnum; i++) {
        if (!base[i])
            continue;
        for (unsigned p = 0; p < s[i].size; p += PAGE_SIZE)
            paging_module_permissions(base[i] + p, true);
        pmm_free_contig((void *)base[i], ALIGN_UP(s[i].size, PAGE_SIZE) / PAGE_SIZE);
    }
    return false;
}

static bool activate(const record_t *records, unsigned count, unsigned i,
                     uint32_t *done, uint32_t visiting)
{
    if (*done & (1u << i))
        return true;
    const record_t *r = records + i;
    if ((visiting & (1u << i)) || r->dependencies >> count ||
        r->path[63] || !fs_relative_path(r->path)) {
        klog("[mod ] invalid record %u of %u, mask %x\n", i, count, r->dependencies);
        return false;
    }
    for (unsigned j = 0; j < count; j++)
        if ((r->dependencies & (1u << j)) &&
            !activate(records, count, j, done, visiting | (1u << i)))
            return false;
    fs_node_t *dir, *file;
    if (fs_resolve(fs_root(), "/system/drivers", &dir) ||
        fs_resolve(dir, r->path, &file) || !file->size || file->size > MAX_FILE) {
        klog("[mod ] missing or oversized file\n");
        return false;
    }
    size_t n = file->size;
    uint8_t *image = kmalloc(n);
    bool ok = image && fs_read_at(file, 0, image, n) &&
              module_digest_matches(image, n, r->hash);
    if (ok)
        ok = load(image, n);
    else
        klog("[mod ] read or digest failure\n");
    kfree(image);
    if (ok) {
        for (unsigned j = 0; j < count; j++)
            if (!records[j].path[63] && !strcmp(records[j].path, r->path) &&
                !memcmp(records[j].hash, r->hash, sizeof(r->hash)))
                *done |= 1u << j;
    }
    return ok;
}

void module_discover(const uint8_t expected[32])
{
    fs_node_t *file;
    if (fs_resolve(fs_root(), "/system/registry/drivers.idx", &file) ||
        !file->size || file->size % sizeof(record_t) ||
        file->size > MAX_MODULES * sizeof(record_t)) {
        klog("[mod ] no valid driver index\n");
        return;
    }
    record_t *records = kmalloc(file->size);
    if (!records || !fs_read_at(file, 0, records, file->size) ||
        !module_digest_matches(records, file->size, expected)) {
        klog("[mod ] rejected driver index\n");
        kfree(records);
        return;
    }
    unsigned count = file->size / sizeof(*records);
    uint32_t done = 0;
    for (unsigned i = 0; i < count; i++) {
        const record_t *r = records + i;
        if (r->vendor == 0xffff) {
            if (r->device == 1 && acpi_battery_rsdp()) {
                bool ok = activate(records, count, i, &done, 0);
                klog("[mod ] %s %.63s\n", ok ? "loaded" : "rejected", r->path);
            }
            continue;
        }
        for (unsigned j = 0; j < device_count(); j++) {
            kernel_device_t *d = device_at(j);
            const pci_device_t *pci = d->bus_data;
            if (!d->bound && d->bus == DEVICE_BUS_PCI && pci &&
                pci->vendor_id == r->vendor && pci->device_id == r->device) {
                bool ok = activate(records, count, i, &done, 0);
                klog("[mod ] %s %.63s\n", ok ? "loaded" : "rejected", r->path);
                break;
            }
        }
    }
    kfree(records);
}
