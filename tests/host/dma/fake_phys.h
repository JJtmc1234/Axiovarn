/* SPDX-License-Identifier: MIT */
/* Host-test control interface of the fake physical allocator (tests/host/dma/fake_phys.c).
 * HOST-TESTED infrastructure only: it models the contract of ax/pmm.h, not L04's code. */
#ifndef FAKE_PHYS_H
#define FAKE_PHYS_H
#include <stddef.h>
#include <stdint.h>

/* (Re)create the fake machine: an arena of `pages` 4 KiB frames whose first frame has
 * physical address `phys_base` (page aligned). Backing memory is host heap (zero-filled
 * at reset, so tests that need dirty pages must dirty them explicitly, see fake_phys_dirty).
 * ax_boot_info()->hhdm_offset is set so that the out-of-line ax_phys_to_virt() (defined in fake_phys.c, as in kernel/mm/pmm.c on combo) maps phys -> arena (virt = phys + hhdm_offset, mod 2^64).
 * Frame 0 is never handed out (as in the real PMM). Frees everything from a previous reset. */
void fake_phys_reset(uint64_t phys_base, size_t pages);

/* Policy, like the real zones: ax_page_alloc without AX_ALLOC_DMA32 searches from the TOP of
 * the arena (keeps low memory), with AX_ALLOC_DMA32 from the bottom and only returns blocks
 * whose last byte is below 4 GiB. Blocks are naturally aligned to 2^order pages. order >
 * AX_PMM_ORDER_MAX fails. AX_ALLOC_ZERO zero-fills; otherwise the block is filled with 0xA5
 * so a caller that forgets to zero is caught. AX_ALLOC_LOW1M is honoured (below 1 MiB). */

/* Disable core dumps (RLIMIT_CORE=0, PR_SET_DUMPABLE=0). Also runs automatically as a constructor
 * in any binary linking fake_phys.c; test mains call it explicitly as well. */
void fake_phys_no_core(void);

/* Fault injection: fail (return 0) the next n ax_page_alloc calls. */
void fake_phys_fail_next(unsigned n);
/* While on, every block freed through ax_page_free is filled with 0xA5 (so a missing zero-fill
 * on reuse is visible). Default off; reset turns it off. */
void fake_phys_poison_on_free(int on);
/* Fill every free page with 0xA5 now (simulates dirty recycled memory). */
void fake_phys_dirty(void);

/* Observation. */
size_t   fake_phys_free_pages(void);
size_t   fake_phys_total_pages(void);
uint64_t fake_phys_alloc_calls(void);
uint64_t fake_phys_free_calls(void);
uint64_t fake_phys_last_order(void);      /* order of the last ax_page_alloc call */
uint32_t fake_phys_last_flags(void);      /* flags of the last ax_page_alloc call */
/* Bad frees (unaligned, out of range, wrong order, double free) are rejected and counted;
 * this is also what ax_pmm_bad_frees() returns. */
uint64_t fake_phys_bad_frees(void);
/* 1 if [phys, phys + 2^order pages) is currently allocated as exactly that block. */
int      fake_phys_is_allocated(uint64_t phys, unsigned order);

/* Host pointer for a physical address inside the arena, NULL otherwise (same as
 * ax_phys_to_virt but range checked). And the reverse. */
void    *fake_phys_phys_to_host(uint64_t phys);
uint64_t fake_phys_host_to_phys(const void *p);   /* (uint64_t)-1 if not in the arena */
/* Low-level: the value placed in ax_boot_info()->hhdm_offset. */
uint64_t fake_phys_hhdm_offset(void);

/* Fake kernel address space for ax_translate(): register extra virt->phys mappings that are
 * NOT in the HHDM (e.g. a kernel-image or vmalloc-like address). Page aligned, len multiple
 * of 4096. Up to 16 ranges. fake_translate_reset() drops them all. */
int  fake_translate_map(uint64_t virt, uint64_t phys, size_t len);
void fake_translate_reset(void);
uint64_t fake_translate_calls(void);

#endif
