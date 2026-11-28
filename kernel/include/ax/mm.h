/* SPDX-License-Identifier: GPL-3.0-only */
/* ax/mm.h - early memory-management bring-up (T005, L04-W06). */
#ifndef AX_MM_H
#define AX_MM_H

/* First mm call on the BSP, from arch_init before LAPIC/IOAPIC/HPET/ACPI:
 * copies the boot memory map into a region list, sets up ax_early_alloc and the
 * MMIO mapper, and checks that the HHDM does not overlap the MMIO region.
 * Returns 0, or a negative value (logged). */
int ax_mm_early_init(void);

/* Boot-time self-check of the MMIO mapper on real hardware registers (LAPIC,
 * IOAPIC, HPET, ACPI RSDP). Prints "mm-early:" lines to the log. Returns the
 * number of failed checks. Call after ax_mm_early_init. */
int ax_mm_early_selftest(void);

#endif
