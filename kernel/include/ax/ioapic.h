/* SPDX-License-Identifier: GPL-3.0-only */
/* Axiovarn I/O APIC driver interface (T006, L04-W07). */
#ifndef AX_IOAPIC_H
#define AX_IOAPIC_H

#include <stdint.h>

/* ax_ioapic_route flags. Owned here (L04 ruling); ax/irq.h includes this header. */
#define AX_IOAPIC_EDGE        0u        /* default */
#define AX_IOAPIC_LEVEL       (1u << 0)
#define AX_IOAPIC_ACTIVE_HIGH 0u        /* default */
#define AX_IOAPIC_ACTIVE_LOW  (1u << 1)
#define AX_IOAPIC_MASKED      (1u << 2) /* leave the pin masked after routing */
#define AX_IOAPIC_FROM_MADT   (1u << 3) /* use the ISA override trigger/polarity for this GSI if any */

/* MADT/MPS INTI flags as found in ACPI MADT type 2 entries */
#define AX_MPS_POL_MASK   0x3u
#define AX_MPS_POL_HIGH   0x1u
#define AX_MPS_POL_LOW    0x3u
#define AX_MPS_TRIG_MASK  0xCu
#define AX_MPS_TRIG_EDGE  0x4u
#define AX_MPS_TRIG_LEVEL 0xCu

#define AX_IOAPIC_MAX 16

/* All functions return 0 on success and -1 on error, matching ax/irq.h. */
#define AX_IOAPIC_EINVAL (-1)
#define AX_IOAPIC_ENOENT (-1)
#define AX_IOAPIC_ENOSPC (-1)

/* Called by MADT glue before ax_ioapic_init. */
int ax_ioapic_add(uint8_t id, uint64_t phys_base, uint32_t gsi_base);
int ax_ioapic_add_override(uint8_t isa_irq, uint32_t gsi, uint16_t madt_flags);

/* Map every added I/O APIC via ax_mmio_map (HHDM does not cover MMIO; the argument is ignored
 * and kept only to match arch_init), mask all pins.
 * Destination is ax_lapic_id() (BSP). Returns -1 if no IOAPIC was added or a mapping fails. */
int ax_ioapic_init(uint64_t hhdm_unused);
/* Route a GSI to vector on the BSP. 0 on success, -1 on error. */
int ax_ioapic_route(uint32_t gsi, uint8_t vector, uint32_t flags);
int ax_ioapic_mask(uint32_t gsi);
int ax_ioapic_unmask(uint32_t gsi);

/* ISA irq 0-15 to GSI through overrides (identity if none). */
uint32_t ax_ioapic_isa_to_gsi(uint8_t isa_irq);

/* 1 if the MADT had an interrupt source override (type 2) entry whose GSI is `gsi`, else 0.
 * Works any time after ax_ioapic_add_override calls, before or after ax_ioapic_init.
 *  - It is keyed by the GSI, not by the ISA source: an entry "ISA 0 -> GSI 2" makes
 *    has_override(2) 1 and has_override(0) 0.
 *  - Identity entries count (ISA 9 -> GSI 9 is an override). So does an entry whose flags are 0
 *    ("conforms to the bus"): it exists, but it carries no trigger/polarity, so AX_IOAPIC_FROM_MADT
 *    then gives edge/active-high.
 *  - Only ISA sources 0-15 can have an entry; a GSI of 16 or more has one only if some ISA IRQ was
 *    remapped onto it. There is one entry per ISA source, the last add wins.
 *
 * Why this exists: AX_IOAPIC_FROM_MADT with NO override and a GSI below 16 gives the ISA default,
 * edge/active-high. The ACPI SCI is level/active-low on real hardware when the MADT has no
 * override for it (QEMU q35 does send one). A caller routing the SCI, or any non-ISA-style
 * pin below 16, must check this: if ax_ioapic_has_override(gsi) is 0, route with
 * AX_IOAPIC_LEVEL | AX_IOAPIC_ACTIVE_LOW chosen by the caller (without relying on FROM_MADT);
 * if it is 1, AX_IOAPIC_FROM_MADT applies the firmware's choice. */
int ax_ioapic_has_override(uint32_t gsi);

#endif
