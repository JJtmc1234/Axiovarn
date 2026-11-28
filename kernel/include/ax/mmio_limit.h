/* SPDX-License-Identifier: GPL-3.0-only */
/* Pure physical-range check for ax_mmio_map / ax_phys_map_ro. Owner: L04-W06.
 * Header-only and free of kernel dependencies so a host test can include it.
 *
 * The limit is the CPU's physical address width (CPUID 0x80000008 EAX[7:0], from
 * ax_mm_cpu_caps()->phys_bits), not a fixed constant: firmware places 64-bit PCI
 * BARs high (OVMF put a virtio-net BAR4 at 0x380000000000, 56 TiB). */
#ifndef AX_MMIO_LIMIT_H
#define AX_MMIO_LIMIT_H

#include <stdint.h>

/* Effective width: 0 (unreported) or implausibly small (< 32, cannot even hold the
 * LAPIC at 0xFEE00000) falls back to 36, the architectural PAE default and what
 * ax_mm_cpu_probe uses when CPUID 0x80000008 is missing. Capped at 52: the PTE
 * address field is bits 12..51. */
static inline unsigned ax_mmio_eff_bits(unsigned phys_bits)
{
	if (phys_bits < 32)
		return 36;
	if (phys_bits > 52)
		return 52;
	return phys_bits;
}

/* 1 if [phys, phys+len) is non-empty, does not wrap, and ends at or below
 * 1 << eff_bits (so the last byte is addressable). */
static inline int ax_mmio_range_ok(uint64_t phys, uint64_t len, unsigned phys_bits)
{
	if (len == 0)
		return 0;
	uint64_t end = phys + len;
	if (end < phys)
		return 0;
	return end <= (1ull << ax_mmio_eff_bits(phys_bits));
}

#endif
