/* SPDX-License-Identifier: GPL-3.0-only */
/* ax/arch.h - architecture entry point. Owner: L04-W14. */
#ifndef AX_ARCH_H
#define AX_ARCH_H

/* Called by kmain (L06) after serial_init and with ax_boot_info() valid, IF=0.
 * Order: gdt -> idt -> exceptions -> acpi_madt -> pic_disable -> lapic ->
 * ioapic -> irq -> clock calibrate -> lapic timer -> sti. Returns with IF=1 only when
 * AX_ARCH_ENABLE_INTERRUPTS=1 and the memory manager came up. */
void arch_init(void);

/* 1 once arch_init() brought up the memory manager (PMM, MMIO mapper, paging); 0 if it is
 * disabled (AX_ARCH_ENABLE_MM=0), not linked, or a step failed (logged). Valid after arch_init().
 * MMIO users (ax_mmio_map, PCI/ECAM) must check it. */
int ax_mm_is_ready(void);

#endif
