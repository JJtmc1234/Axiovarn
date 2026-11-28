/* SPDX-License-Identifier: GPL-3.0-only */
/* kernel/mm/addr.c - address translation helpers for drivers (T023, L11-W03).
 *
 * ax_virt_to_phys: HHDM addresses by subtraction, anything else through
 * ax_translate on the kernel address space. Returns 0 for unmapped. Physical
 * frame 0 is never handed out by the PMM (ax/pmm.h excludes it), so no buffer a
 * driver can legitimately hold has phys 0 and 0 therefore means "unmapped".
 * Not for use before ax_paging_init when the address is outside the HHDM: the
 * kernel address space does not exist yet, so such addresses return 0.
 * ax_phys_to_virt_dma: alias of ax_phys_to_virt for drivers.
 * ax_phys_to_bus: identity on x86-64 without an IOMMU.
 *
 * Not SMP safe and not interrupt-safe in v1 (the page-table walker is not). The
 * HHDM fast path touches no shared state. */
#include <stdint.h>
#include <ax/pmm.h>	/* ax_pmm_hhdm_offset (combo 93a6d9f6) */
#include <ax/paging.h>
#include <ax/dma.h>

uint64_t ax_virt_to_phys(const void *virt)
{
	uint64_t v = (uint64_t)(uintptr_t)virt;
	uint64_t hhdm = ax_pmm_hhdm_offset();

	/* The HHDM occupies [hhdm_offset, AX_MMIO_BASE) by the layout in ax/paging.h
	 * (static-asserted there: MMIO, kstack arena and kernel image all start at or
	 * above AX_MMIO_BASE). hhdm == 0 (before ax_pmm_init) disables the fast path.
	 * Same offset ax_phys_to_virt uses. ax_hhdm_virt_to_phys does not range-check,
	 * so this test is required. */
	if (hhdm != 0 && v >= hhdm && v < AX_MMIO_BASE) {
		return v - hhdm;	/* 0 only for the HHDM base itself (frame 0, never allocated) */
	}

	struct ax_aspace *as = ax_aspace_kernel();
	uint64_t phys;
	if (!as || ax_translate(as, v, &phys, NULL) != 0)
		return 0;
	return phys;	/* exact address, page offset included */
}

void *ax_phys_to_virt_dma(uint64_t phys)
{
	return ax_phys_to_virt(phys);
}

uint64_t ax_phys_to_bus(uint64_t phys)
{
	return phys;
}
