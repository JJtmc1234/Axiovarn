/* SPDX-License-Identifier: GPL-3.0-only */
/* ax/early_alloc.h - smallest possible boot-time page source (T005, L04-W06).
 * Bump allocator over one region of usable RAM. Never frees. Exists so
 * ax_mmio_map can allocate page-table pages before the real PMM (ax/pmm.h).
 * Boot order (W14): memmap -> ax_early_alloc_init -> ax_mmio_init -> ax_pmm_init
 * with ax_early_alloc_used() passed as a reserved range. */
#ifndef AX_EARLY_ALLOC_H
#define AX_EARLY_ALLOC_H

#include <stddef.h>
#include <stdint.h>
#include <ax/memmap.h>   /* struct ax_region (W11) */

#define AX_EARLY_PAGES 64u   /* budget: 256 KiB */

/* Take the first region at or above 1 MiB (not zone LOW1M) with at least
 * AX_EARLY_PAGES pages and reserve its first AX_EARLY_PAGES pages. Regions come
 * from ax_memmap_build/ax_memmap_boot (usable only, page aligned, sorted), or
 * host-test fixtures. Returns 0, -22 (-EINVAL) for NULL, -16 (-EBUSY) if already
 * initialised, -12 (-ENOMEM) if no region qualifies. */
int ax_early_alloc_init(const struct ax_region *regions, size_t nregions, uint64_t hhdm_offset);

/* One zeroed 4 KiB page. Returns its physical address, 0 when exhausted or not
 * initialised. */
uint64_t ax_early_alloc_page(void);

/* [*base, *base + *len) handed out so far, or len 0 if none: the real PMM must
 * treat it as reserved (struct ax_pmm_range in ax/pmm.h). The whole budget
 * (AX_EARLY_PAGES) may keep being handed out after ax_pmm_init, so reserve
 * the full pool: see ax_early_alloc_pool(). */
void ax_early_alloc_used(uint64_t *base, uint64_t *len);

/* The whole pool [*base, *base + *len): reserve this one in ax_pmm_init, because
 * page-table pages may still be taken from it after the PMM is up. */
void ax_early_alloc_pool(uint64_t *base, uint64_t *len);

#endif
