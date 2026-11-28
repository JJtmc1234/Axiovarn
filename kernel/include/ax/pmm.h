/* SPDX-License-Identifier: GPL-3.0-only */
/* ax/pmm.h - physical memory manager (bitmap buddy). Owner: L04-W04 (T005).
 * Input regions come from W11's ax_memmap_build() (ax/memmap.h): page aligned,
 * USABLE only, sorted, kernel image carved out, split at zone boundaries.
 * Memory is touched only through hhdm_offset (virt = phys + hhdm_offset).
 * Not SMP safe and not callable from NMI; callers serialise (v1: BSP, cli guard
 * by the caller). Physical address 0 is never handed out (0 means failure). */
#ifndef AX_PMM_H
#define AX_PMM_H

#include <stddef.h>
#include <stdint.h>
#include <ax/memmap.h>

#define AX_PMM_PAGE_SHIFT 12
#define AX_PMM_PAGE_SIZE  (1ull << AX_PMM_PAGE_SHIFT)
/* Single definition of the page size macros (L04 ruling). Guarded so W06's
 * alloc.h stub, which uses the identical text, cannot redefine them. */
#ifndef AX_PAGE_SHIFT
#define AX_PAGE_SHIFT 12
#endif
#ifndef AX_PAGE_SIZE
#define AX_PAGE_SIZE  (1ull << AX_PAGE_SHIFT)
#endif
#define AX_PMM_ORDER_MAX  10

#define AX_PMM_OK       0
#define AX_PMM_EINVAL (-22)
#define AX_PMM_ENOMEM (-12)

/* Same values as W06's draft alloc.h so the two headers agree. */
#ifndef AX_ALLOC_ZERO
#define AX_ALLOC_ZERO  (1u << 0)  /* zero-fill the pages */
#define AX_ALLOC_DMA32 (1u << 1)  /* physical address below 4 GiB (and >= 1 MiB) */
#define AX_ALLOC_LOW1M (1u << 2)  /* below 1 MiB (frame 0 excluded) */
#endif

/* A physical range [base, base+len) that must never be handed out (W06's
 * ax_early_alloc_used(), and anything else the boot code still owns). */
struct ax_pmm_range { uint64_t base, len; };
#define AX_PMM_MAX_RESERVED 8

/* Build the allocator. Metadata (about 2 bits per page) is carved from the
 * first region that can hold it, skipping `reserved`. capacity_end is the
 * highest physical address (exclusive) the allocator will ever manage,
 * including regions added later by ax_pmm_add_region(); 0 means "end of the
 * highest region given". Returns AX_PMM_OK, AX_PMM_EINVAL or AX_PMM_ENOMEM. */
int ax_pmm_init(const struct ax_region *regions, size_t nregions, uint64_t hhdm_offset,
                const struct ax_pmm_range *reserved, size_t nreserved, uint64_t capacity_end);

/* Hand more memory to the allocator later (BOOTLOADER_RECLAIMABLE). Page
 * aligned [base,end), must lie below capacity_end and must not overlap memory
 * already managed. */
int ax_pmm_add_region(uint64_t base, uint64_t end);

/* 2^order contiguous, naturally aligned pages. Returns physical address or 0. */
uint64_t ax_page_alloc(unsigned order, uint32_t flags);
/* Free a block from ax_page_alloc (same order). Bad or double frees are
 * rejected and counted (stats.bad_frees via ax_pmm_bad_frees()). */
void ax_page_free(uint64_t phys, unsigned order);

/* Page counts, maintained by the PMM at runtime. Canonical definition (L04 ruling). */
struct ax_pmm_stats {
    uint64_t total_pages;                  /* pages given to the PMM (init + add_region) */
    uint64_t reserved_pages;               /* pages never handed out: reserved ranges, metadata, frame 0 */
    uint64_t zone_total[AX_ZONE_COUNT];    /* pages per zone as given */
    uint64_t free_pages[AX_ZONE_COUNT];    /* free pages per zone */
};
void ax_pmm_get_stats(struct ax_pmm_stats *out);
/* Same numbers as W11's struct, to feed ax_pmm_dump()/ax_pmm_stats_line() in memmap.h. */
void ax_pmm_get_memmap_stats(struct ax_memmap_stats *out);
uint64_t ax_pmm_bad_frees(void);

/* Direct-map translation: virt = phys + hhdm_offset. Valid once ax_pmm_init() has run
 * (the offset is recorded there). Only for physical RAM covered by the HHDM; MMIO
 * needs ax_mmio_map(). ax_hhdm_virt_to_phys accepts HHDM addresses only. */
void    *ax_phys_to_virt(uint64_t phys);
uint64_t ax_hhdm_virt_to_phys(const void *virt);
uint64_t ax_pmm_hhdm_offset(void);

#endif
