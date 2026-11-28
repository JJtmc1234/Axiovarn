/* SPDX-License-Identifier: GPL-3.0-only */
/* kernel/mm/dma_stats.h - allocator statistics for ax_dma_alloc (L11-W02, T023).
 * Not part of the frozen ax/dma.h API; used by selftests and host tests. */
#ifndef AX_MM_DMA_STATS_H
#define AX_MM_DMA_STATS_H
#include <stddef.h>
#include <stdint.h>

#define AX_DMA_TABLE_MAX 64   /* live allocations tracked at once */

struct ax_dma_stats {
    uint64_t allocs;        /* successful allocations */
    uint64_t frees;         /* successful frees */
    uint64_t bad_frees;     /* rejected: unknown pointer, double free, size mismatch */
    uint64_t failures;      /* alloc calls that returned NULL (bad args, ENOMEM, table full) */
    uint64_t live;          /* allocations currently live */
    uint64_t live_pages;    /* pages (whole blocks, incl. rounding waste) currently held */
};
void ax_dma_get_stats(struct ax_dma_stats *out);
uint64_t ax_dma_bad_frees(void);
/* Order of the 2^order-page block for `size` bytes. Returns 1 and sets *order_out, or 0 if size is 0 or too big. */
unsigned ax_dma_order_for(size_t size, unsigned *order_out);
#endif
