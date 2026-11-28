/* SPDX-License-Identifier: GPL-3.0-only */
/* Kernel-side MADT glue: runs the pure parser (acpi_madt.c) and feeds the
 * LAPIC and I/O APIC drivers. Owner: L04-W06. Not host-tested (needs drivers). */
#ifndef AX_ARCH_X86_64_MADT_GLUE_H
#define AX_ARCH_X86_64_MADT_GLUE_H

#include <stdint.h>
#include "acpi_madt.h"

/* Parse the MADT reachable from rsdp_phys (physical) through the HHDM and
 * register every I/O APIC and ISA override with W07's driver. Call before
 * ax_pic_disable()/lapic_init()/ax_ioapic_init(). 0 ok, -1 no usable MADT. */
int ax_acpi_madt_init(uint64_t rsdp_phys, uint64_t hhdm_offset);

/* LAPIC physical base from the MADT (64-bit override honoured), 0 before init.
 * Pass to lapic_init(hhdm, base, flags). */
uint64_t ax_acpi_lapic_base(void);

/* Parsed table, NULL before a successful ax_acpi_madt_init (CPU list for SMP). */
const struct acpi_madt_info *ax_acpi_madt(void);

/* Program LINT0/LINT1 NMI for the calling CPU from the MADT NMI entries.
 * Call after lapic_init() on the BSP (and after lapic_enable_this_cpu() on APs). */
void ax_acpi_apply_nmi(void);

#endif
