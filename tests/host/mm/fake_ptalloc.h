/* SPDX-License-Identifier: MIT */
/* fake_ptalloc.h - fake page-table-page allocator for host tests (L04-W09, T005).
 * Hands out zeroed 4 KiB pages from a range of the fake physical arena (which must already be
 * backed with fake_phys_back). Detects double free, bad free (unaligned / outside the range /
 * never allocated), poisons freed pages (0xDE) so use-after-free shows up, supports fault
 * injection, and reports leaks. Matches the shapes a walker callback needs:
 *     uint64_t (*alloc_page)(void)      -> fake_pt_alloc
 *     void *(*phys_to_virt)(uint64_t)   -> fake_p2v (fake_phys.h)
 * Errors are counted and printed to stderr, never abort, so tests can assert on them. */
#ifndef FAKE_PTALLOC_H
#define FAKE_PTALLOC_H
#include <stdint.h>
#include <stddef.h>

/* Manage [base, base + npages*4096). Re-init resets all state. 0 or -1 (bad range, unbacked). */
int fake_ptalloc_init(uint64_t base, uint64_t npages);
void fake_ptalloc_fini(void);

uint64_t fake_pt_alloc(void);            /* phys of a zeroed page, 0 if exhausted or injected failure */
void fake_pt_free(uint64_t phys);

/* Fault injection: the n-th next allocation (0 = the very next) and all after it fail, until
 * fake_pt_fail_after(UINT64_MAX) clears it. */
void fake_pt_fail_after(uint64_t n);

uint64_t fake_pt_live(void);             /* pages currently allocated */
uint64_t fake_pt_total_allocs(void);     /* successful allocations since init */
uint64_t fake_pt_errors(void);           /* double frees + bad frees seen */
uint64_t fake_pt_leaks(void);            /* alias for live: call at the end of a test */
int fake_pt_is_allocated(uint64_t phys);
#endif
