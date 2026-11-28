/* SPDX-License-Identifier: GPL-3.0-only */
/* kernel/mm/dma.c - DMA buffer allocator core (L11-W02, T023).
 *
 * Contiguous, zeroed buffers built on ax_page_alloc()/ax_page_free(). A request of
 * `size` bytes takes 2^order pages with order = ceil(log2(ceil(size/4096))); the whole
 * block is freed together (v1 wastes the rounding, e.g. 70 KiB -> 32 pages = 128 KiB).
 * Blocks are naturally aligned to their size by the buddy allocator, so any
 * align <= 4096 is satisfied by page alignment.
 *
 * Every live block is recorded in a fixed table so ax_dma_free() can reject unknown
 * pointers, double frees and size mismatches (counted, never forwarded to the PMM).
 *
 * NOT callable from IRQ context, single CPU only in v1 (table and PMM are unlocked):
 * callers serialise.
 * Block sizes: 70 KiB -> order 5 = 128 KiB; the whole block is zeroed (AX_ALLOC_ZERO), so no
 * stale tail data survives reuse. Hardening: size is bounded before page rounding (no wrap),
 * order capped at AX_PMM_ORDER_MAX, DMA32 checks phys + (4096 << order), a full table fails the
 * alloc without taking memory, free rejects unknown/interior/double/size-mismatched pointers.
 */
#include <stddef.h>
#include <stdint.h>
#include <ax/dma.h>
#include <ax/pmm.h>
#include <ax/paging.h>
#include "dma_stats.h"

#define DMA_PAGE_SIZE   4096u
#define DMA_PAGE_SHIFT  12
#define DMA_4G          (1ull << 32)
#define DMA_MAX_BYTES   ((uint64_t)DMA_PAGE_SIZE << AX_PMM_ORDER_MAX)

struct dma_entry {
    void    *virt;      /* NULL = free slot */
    uint64_t phys;
    uint32_t order;
    size_t   size;      /* size as requested; free must match */
};

static struct dma_entry table[AX_DMA_TABLE_MAX];
static struct ax_dma_stats stats;

/* Returns 1 and sets *order_out on success; 0 if size is 0 or larger than one max block. */
unsigned ax_dma_order_for(size_t size, unsigned *order_out)
{
    if (size == 0 || (uint64_t)size > DMA_MAX_BYTES)
        return 0;                       /* checked first: the add below cannot overflow */
    uint64_t pages = ((uint64_t)size + DMA_PAGE_SIZE - 1) >> DMA_PAGE_SHIFT;
    unsigned order = 0;
    while ((1ull << order) < pages)
        order++;
    if (order > AX_PMM_ORDER_MAX)
        return 0;
    *order_out = order;
    return 1;
}

static struct dma_entry *find(const void *virt)
{
    for (size_t i = 0; i < AX_DMA_TABLE_MAX; i++)
        if (table[i].virt == virt)      /* virt != NULL checked by caller */
            return &table[i];
    return NULL;
}

void *ax_dma_alloc_flags(size_t size, size_t align, uint32_t flags, uint64_t *phys_out)
{
    unsigned order;
    uint32_t pmm_flags = AX_ALLOC_ZERO;

    if (align == 0)
        align = 1;
    if ((align & (align - 1)) != 0 || align > DMA_PAGE_SIZE)
        goto fail;                      /* not a power of two, or > one page */
    if (flags & ~(uint32_t)AX_DMA_32BIT)
        goto fail;                      /* unknown flag bits */
    if (!ax_dma_order_for(size, &order))
        goto fail;
    if (flags & AX_DMA_32BIT)
        pmm_flags |= AX_ALLOC_DMA32;

    struct dma_entry *slot = find(NULL);    /* free slot (virt == NULL) */
    if (!slot)
        goto fail;                      /* table full: refuse before taking memory */

    uint64_t phys = ax_page_alloc(order, pmm_flags);
    if (phys == 0)
        goto fail;
    uint64_t bytes = (uint64_t)DMA_PAGE_SIZE << order;
    if ((flags & AX_DMA_32BIT) && phys + bytes > DMA_4G) {
        ax_page_free(phys, order);      /* PMM zone said low, but the block must end <= 4 GiB */
        goto fail;
    }

    slot->virt  = ax_phys_to_virt(phys);
    slot->phys  = phys;
    slot->order = order;
    slot->size  = size;
    stats.allocs++;
    stats.live++;
    stats.live_pages += 1ull << order;
    if (phys_out)
        *phys_out = phys;
    return slot->virt;

fail:
    stats.failures++;
    return NULL;
}

void *ax_dma_alloc(size_t size, size_t align, uint64_t *phys_out)
{
    return ax_dma_alloc_flags(size, align, 0, phys_out);
}

void ax_dma_free(void *virt, size_t size)
{
    if (!virt)
        return;                         /* NULL-safe, not counted */
    struct dma_entry *e = find(virt);
    if (!e || e->size != size) {
        stats.bad_frees++;              /* unknown, already freed, or wrong size */
        return;
    }
    uint64_t phys = e->phys;
    unsigned order = e->order;
    e->virt = NULL;
    e->phys = 0;
    e->order = 0;
    e->size = 0;
    ax_page_free(phys, order);
    stats.frees++;
    stats.live--;
    stats.live_pages -= 1ull << order;
}

void ax_dma_get_stats(struct ax_dma_stats *out)
{
    if (out)
        *out = stats;
}

uint64_t ax_dma_bad_frees(void)
{
    return stats.bad_frees;
}
