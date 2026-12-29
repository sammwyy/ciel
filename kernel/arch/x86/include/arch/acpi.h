/* Early ACPI table discovery. Only the shared ACPI module owns AML. */
#ifndef CIEL_ACPI_H
#define CIEL_ACPI_H

#include <ciel/boot_info.h>
#include <ciel/types.h>

#define ACPI_MAX_CPUS 32

typedef struct {
    uint32_t lapic_address;
    uint8_t  apic_ids[ACPI_MAX_CPUS];
    size_t   cpu_count;
} acpi_madt_info_t;

/* Finds the RSDP supplied by the bootloader, walks
 * RSDT/XSDT to the MADT, and fills `out`. Returns false if no usable,
 * checksum-valid MADT was found - the caller should then treat the
 * machine as single-CPU rather than guess. */
bool acpi_find_madt(const boot_info_t *info, acpi_madt_info_t *out);
enum { AML_BATTERY = 1, AML_LID = 2, AML_VIDEO = 4, AML_THERMAL = 8 };
uint32_t acpi_power_rsdp(void);
unsigned acpi_power_hints(void);
void acpi_probe_power(const boot_info_t *info);
unsigned acpi_tpm_method(const boot_info_t *info);

#endif /* CIEL_ACPI_H */
