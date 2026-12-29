/* Early ACPI table discovery using the 32-bit identity mapping. */

#include <arch/acpi.h>
#include <ciel/kernel.h>
#include <ciel/lib/string.h>

typedef struct PACKED {
    char     sig[8]; /* "RSD PTR " */
    uint8_t  checksum;
    char     oem_id[6];
    uint8_t  revision;
    uint32_t rsdt_address;
} acpi_rsdp_v1_t;

typedef struct PACKED {
    acpi_rsdp_v1_t v1;
    uint32_t length;
    uint64_t xsdt_address;
    uint8_t  extended_checksum;
    uint8_t  reserved[3];
} acpi_rsdp_v2_t;

typedef struct PACKED {
    char     sig[4];
    uint32_t length;
    uint8_t  revision;
    uint8_t  checksum;
    char     oem_id[6];
    char     oem_table_id[8];
    uint32_t oem_revision;
    uint32_t creator_id;
    uint32_t creator_revision;
} acpi_sdt_header_t;

typedef struct PACKED {
    acpi_sdt_header_t header;
    uint32_t local_apic_address;
    uint32_t flags;
    uint8_t  entries[0];
} acpi_madt_t;

typedef struct PACKED {
    uint8_t type;
    uint8_t length;
} acpi_madt_entry_t;

#define ACPI_MADT_TYPE_LOCAL_APIC 0
#define ACPI_MADT_LAPIC_ENABLED   (1u << 0)

typedef struct PACKED {
    acpi_madt_entry_t header;
    uint8_t  acpi_processor_id;
    uint8_t  apic_id;
    uint32_t flags;
} acpi_madt_lapic_t;

static bool checksum_ok(const void *data, size_t len)
{
    uint8_t sum = 0;
    for (size_t i = 0; i < len; i++)
        sum = (uint8_t)(sum + ((const uint8_t *)data)[i]);
    return sum == 0;
}

static const acpi_rsdp_v2_t *find_rsdp(const boot_info_t *info)
{
    if (!info->rsdp_address)
        return NULL;
    const acpi_rsdp_v2_t *rsdp =
        (const acpi_rsdp_v2_t *)(uintptr_t)info->rsdp_address;
    if (memcmp(rsdp->v1.sig, "RSD PTR ", 8) != 0 ||
        !checksum_ok(&rsdp->v1, sizeof(rsdp->v1)))
        return NULL;
    if (rsdp->v1.revision >= 2 &&
        (!rsdp->length || !checksum_ok(rsdp, rsdp->length)))
        return NULL;
    return rsdp;
}

static bool valid_table(const acpi_sdt_header_t *t, const char *signature)
{
    return t && (uintptr_t)t <= UINT32_MAX - sizeof(*t) &&
           !memcmp(t->sig, signature, 4) && t->length >= sizeof(*t) &&
           t->length <= 16 * 1024 * 1024 && t->length <= UINT32_MAX - (uintptr_t)t &&
           checksum_ok(t, t->length);
}

static uint32_t power_rsdp;
static unsigned hints;

uint32_t acpi_power_rsdp(void) { return power_rsdp; }
unsigned acpi_power_hints(void) { return hints; }

/* Hints for the boot loader only. The module checks decoded device IDs,
 * presence and method results before reporting any charge. */
static bool power_hint(const acpi_sdt_header_t *t)
{
    const uint8_t *p = (const uint8_t *)(t + 1);
    size_t n = t->length - sizeof(*t);
    for (size_t i = 0; i + 4 <= n; i++) {
        if ((p[i] == 0x41 && !memcmp(p + i, "\x41\xd0\x0c\x0a", 4)) ||
            (i + 7 <= n && !memcmp(p + i, "PNP0C0A", 7)) ||
            (i + 8 <= n && !memcmp(p + i, "ACPI0002", 8)))
            hints |= AML_BATTERY;
        if (!memcmp(p + i, "\x41\xd0\x0c\x0d", 4) ||
            (i + 7 <= n && !memcmp(p + i, "PNP0C0D", 7)))
            hints |= AML_LID;
        if (p[i] == '_' && !memcmp(p + i, "_BCL", 4))
            hints |= AML_VIDEO;
        if (p[i] == '_' && !memcmp(p + i, "_TMP", 4))
            hints |= AML_THERMAL;
    }
    return false; /* visit every SSDT, including those after a battery */
}

static const acpi_sdt_header_t *lookup(const boot_info_t *info, const char *signature,
                                       bool (*match)(const acpi_sdt_header_t *))
{
    const acpi_rsdp_v2_t *rsdp = find_rsdp(info);
    if (!rsdp)
        return NULL;
    bool wide = rsdp->v1.revision >= 2 && rsdp->xsdt_address &&
                rsdp->xsdt_address <= UINT32_MAX;
    const acpi_sdt_header_t *root = (const void *)(uintptr_t)
        (wide ? rsdp->xsdt_address : rsdp->v1.rsdt_address);
    if (!valid_table(root, wide ? "XSDT" : "RSDT"))
        return NULL;

    size_t stride = wide ? 8 : 4;
    size_t count = (root->length - sizeof(*root)) / stride;
    const uint8_t *entries = (const uint8_t *)(root + 1);
    for (size_t i = 0; i < count; i++) {
        uint64_t addr = 0;
        memcpy(&addr, entries + i * stride, stride);
        const acpi_sdt_header_t *table = (const void *)(uintptr_t)addr;
        if (addr <= UINT32_MAX && valid_table(table, signature) &&
            (!match || match(table)))
            return table;
    }
    return NULL;
}

void acpi_probe_power(const boot_info_t *info)
{
    const acpi_sdt_header_t *fadt = lookup(info, "FACP", NULL);
    if (!fadt || fadt->length < 44)
        return;
    uint64_t addr = 0;
    if (fadt->length >= 148)
        memcpy(&addr, (const uint8_t *)fadt + 140, 8); /* X_DSDT */
    if (!addr)
        memcpy(&addr, (const uint8_t *)fadt + 40, 4);
    const acpi_sdt_header_t *dsdt = (const void *)(uintptr_t)addr;
    if (addr <= UINT32_MAX && valid_table(dsdt, "DSDT")) {
        power_hint(dsdt);
        lookup(info, "SSDT", power_hint);
        if (hints)
            power_rsdp = info->rsdp_address;
    }
}

unsigned acpi_tpm_method(const boot_info_t *info)
{
    const acpi_sdt_header_t *table = lookup(info, "TPM2", NULL);
    uint32_t method;
    uint64_t control;
    if (!table || table->length < 52)
        return 0;
    memcpy(&control, (const uint8_t *)table + 40, sizeof(control));
    memcpy(&method, (const uint8_t *)table + 48, sizeof(method));
    /* Accept only the PC Client MMIO window, never arbitrary ACPI pointers. */
    return method == 6 || (method == 7 && control == 0xfed40040u) ? method : 0;
}

bool acpi_find_madt(const boot_info_t *info, acpi_madt_info_t *out)
{
    memset(out, 0, sizeof(*out));
    const acpi_madt_t *madt = (const acpi_madt_t *)lookup(info, "APIC", NULL);
    if (!madt)
        return false;

    out->lapic_address = madt->local_apic_address;

    const uint8_t *p   = madt->entries;
    const uint8_t *end = (const uint8_t *)madt + madt->header.length;
    while (p + sizeof(acpi_madt_entry_t) <= end) {
        const acpi_madt_entry_t *entry = (const acpi_madt_entry_t *)p;
        if (entry->length == 0 || p + entry->length > end)
            break; /* malformed table - stop rather than run off the end */
        if (entry->type == ACPI_MADT_TYPE_LOCAL_APIC &&
            entry->length >= sizeof(acpi_madt_lapic_t)) {
            const acpi_madt_lapic_t *lapic = (const acpi_madt_lapic_t *)p;
            if ((lapic->flags & ACPI_MADT_LAPIC_ENABLED) &&
                out->cpu_count < ACPI_MAX_CPUS)
                out->apic_ids[out->cpu_count++] = lapic->apic_id;
        }
        p += entry->length;
    }
    return out->cpu_count > 0;
}
