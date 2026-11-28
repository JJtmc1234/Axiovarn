/* SPDX-License-Identifier: GPL-3.0-only */
/* ax/mmio.h - map device MMIO (T005 paging code implements it). Owner of header: L04-W14.
 * Limine's HHDM does NOT cover MMIO (real QEMU/KVM run by W09: hhdm+0xFED00000 triple-faults),
 * so LAPIC (xAPIC), IOAPIC and HPET registers need an explicit mapping. */
#ifndef AX_MMIO_H
#define AX_MMIO_H

#include <stddef.h>
#include <stdint.h>

/* Map [phys, phys+len) uncached and return its virtual address, or NULL on failure.
 * Until T005 provides it, callers must treat missing/NULL as "device unavailable" and return
 * an error rather than touching hhdm+phys. */
void *ax_mmio_map(uint64_t phys, size_t len);

/* ---- T005 extension (L04-W06, mm lead). The ax_mmio_map declaration above is unchanged. ----
 *
 * Works from the first line of arch_init, before the real PMM and before
 * ax_paging_init: it walks the live CR3 through the HHDM and takes new
 * page-table pages from ax/early_alloc.h. Single CPU, interrupts may be off.
 * Not callable from interrupt context or on more than one CPU at a time (v1).
 *
 * Virtual addresses come from the MMIO region of the kernel layout in
 * ax/paging.h (AX_MMIO_BASE, 64 GiB), never from hhdm+phys. VA space is a bump
 * allocator and is not reclaimed in v1.
 *
 * ax_mmio_map contract (tested by W13's QEMU suite):
 *  - strongly uncached (PWT|PCD), writable, supervisor, NX if EFER.NXE, 4 KiB
 *    pages. Assumes PAT indexes 2 and 3 are uncached (default; W05 must keep it).
 *  - the page offset of `phys` is preserved in the returned pointer.
 *  - idempotent and refcounted: mapping a range already inside a live mapping
 *    returns the same VA and increments its count.
 *  - returns NULL (and logs) for len == 0, phys+len overflow or a range ending above the
 *    CPU physical address width (1 << ax_mm_cpu_caps()->phys_bits, 36 if unreported,
 *    capped at 52; see ax/mmio_limit.h), an
 *    exhausted early page pool, an exhausted MMIO region, or if ax_mmio_init has
 *    not run. A failed call leaves nothing mapped.
 * ax_mmio_unmap: `virt`/`len` must lie inside a live mapping; drops one
 * reference, and the last unmap clears the PTEs and flushes (invlpg). Unknown or
 * already-unmapped ranges are ignored and logged. Page-table pages are kept. */
void ax_mmio_unmap(void *virt, size_t len);

/* Read-only mapping of cacheable physical memory that the HHDM may not cover,
 * for ACPI tables (RSDP/XSDT/MADT under Limine base revision 3 sit in
 * ACPI_RECLAIMABLE, which is not in the HHDM). Write-back, read-only, NX.
 * Returns the kernel virtual address of `phys`, or NULL. If the HHDM already
 * maps the whole range (rev 4) the HHDM address is returned and nothing is
 * mapped; otherwise it is mapped in the MMIO region (refcounted like
 * ax_mmio_map). Release with ax_phys_unmap_ro (a no-op for HHDM addresses). */
const void *ax_phys_map_ro(uint64_t phys, size_t len);
void ax_phys_unmap_ro(const void *virt, size_t len);

/* Record the HHDM offset (from ax_boot_info()). Call once, before the above.
 * Normally via ax_mm_early_init() (ax/mm.h). */
void ax_mmio_init(uint64_t hhdm_offset);

#endif
