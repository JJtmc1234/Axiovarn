/* SPDX-License-Identifier: GPL-3.0-only */
/* ax/memmap.h - memory map normalization and PMM statistics glue (T005, L04-W11).
 * Pure logic, no hardware access: host-testable. Consumed by the PMM (W04). */
#ifndef AX_MEMMAP_H
#define AX_MEMMAP_H

#include <stddef.h>
#include <stdint.h>
#include <ax/boot.h>

#define AX_MEMMAP_MAX_COPY 256         /* max entries/regions handled (matches boot.c) */
#define AX_LOW1M_END   0x100000ull      /* zone LOW1M:  [0, 1 MiB)        */
#define AX_DMA32_END   0x100000000ull   /* zone DMA32:  [1 MiB, 4 GiB)    */
                                        /* zone NORMAL: [4 GiB, ...)      */

enum ax_zone { AX_ZONE_LOW1M = 0, AX_ZONE_DMA32, AX_ZONE_NORMAL, AX_ZONE_COUNT };

/* A page-aligned run of usable RAM, [base, end). Never crosses a zone boundary. */
struct ax_region {
    uint64_t base;
    uint64_t end;
    int      zone;      /* enum ax_zone */
};

/* Turn a raw memory map into sorted, disjoint, page-aligned usable regions.
 *  - only AX_MEM_USABLE entries are kept (reclaimable types are the PMM's call later)
 *  - ranges are shrunk inward to page boundaries; empty results dropped
 *  - overlapping/adjacent entries are merged, input order does not matter
 *  - [kimg_start, kimg_end) is carved out (pass 0,0 for none)
 *  - regions are split at zone boundaries
 * Returns the number of regions written, or (size_t)-1 if max is too small. */
size_t ax_memmap_build(const struct ax_memmap_entry *in, size_t n,
                       uint64_t kimg_start, uint64_t kimg_end,
                       struct ax_region *out, size_t max);

/* Same as ax_memmap_build for AX_MEM_BOOTLOADER_RECLAIMABLE, with no kernel-image
 * carve-out. For the PMM to add once boot data is no longer needed. */
size_t ax_memmap_build_reclaimable(const struct ax_memmap_entry *in, size_t n,
                                   struct ax_region *out, size_t max);

/* ax_memmap_build over L06's ax_boot_memmap_count/entry. */
size_t ax_memmap_boot(uint64_t kimg_start, uint64_t kimg_end,
                      struct ax_region *out, size_t max);

/* Page counts. The PMM (W04) maintains free_pages[], total_pages and reserved_pages at
 * runtime; ax_pmm_stats_from_regions only seeds the initial numbers. */
struct ax_memmap_stats {
    uint64_t total_pages;
    uint64_t reserved_pages;               /* pages taken out of the free pool after init */
    uint64_t zone_total[AX_ZONE_COUNT];    /* pages per zone, as given to the PMM */
    uint64_t free_pages[AX_ZONE_COUNT];    /* free pages per zone */
};

/* Initial stats: everything in the regions is free. */
void ax_pmm_stats_from_regions(struct ax_memmap_stats *s,
                               const struct ax_region *r, size_t n);

/* Format one line, no newline: "pmm: total=N free=N low1m=N dma32=N normal=N"
 * (pages; free = sum of free_pages[], zone numbers are free pages per zone). Returns length, truncating to size. */
size_t ax_pmm_stats_line(const struct ax_memmap_stats *s, char *buf, size_t size);

/* Print the line above, with newline, to the console (printk). Kernel only. */
void ax_pmm_dump(const struct ax_memmap_stats *s);

#endif
