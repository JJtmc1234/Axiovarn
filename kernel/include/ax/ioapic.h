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

#endif
