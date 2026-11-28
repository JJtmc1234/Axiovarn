/* SPDX-License-Identifier: GPL-3.0-only */
/* ax/heap.h - extras for the kernel heap (T005, L04-W07).
 * Kernel heap API (owner: L04-W07). ax/alloc.h is only the L07 stub (ax_alloc/ax_free);
 * heap.c binds ax_alloc(n) = ax_kzalloc(n) and ax_free = ax_kfree.
 *
 * v1 limits: NOT callable from interrupt context or NMI. Same-CPU safety is
 * cli/restore-flags only; there is no SMP lock yet (TODO). Slab pages are never
 * returned to the page allocator. */
#ifndef AX_HEAP_H
#define AX_HEAP_H

#include <stddef.h>
#include <stdint.h>

void *ax_kmalloc(size_t size);           /* NULL on failure or size == 0; 16-byte aligned */
void *ax_kzalloc(size_t size);           /* zeroed */
void *ax_krealloc(void *p, size_t size); /* NULL p = kmalloc; size 0 = free, returns NULL;
                                          * on failure NULL and p stays valid */
void  ax_kfree(void *p);                 /* NULL is a no-op */

#define kmalloc(n)      ax_kmalloc(n)
#define kzalloc(n)      ax_kzalloc(n)
#define krealloc(p, n)  ax_krealloc((p), (n))
#define kfree(p)        ax_kfree(p)

/* align must be a power of two, 16..2048. Returns NULL otherwise (including 0 and <16) or on failure.
 * Memory is released with ax_kfree. */
void *ax_kmalloc_aligned(size_t size, size_t align);

/* Usable bytes behind p (>= the requested size), 0 for NULL. */
size_t ax_ksize(const void *p);

struct ax_heap_stats {
	uint64_t allocs;
	uint64_t frees;
	uint64_t bytes_in_use;   /* requested bytes currently allocated */
	uint64_t pages_from_pmm; /* pages taken from ax_page_alloc, not yet given back */
	uint64_t bugs;           /* corruption / double free reports (host builds only; the kernel panics) */
};
void ax_heap_stats(struct ax_heap_stats *out);

/* Fill freed memory with poison and verify it on reuse (catches use after free).
 * Default on. Red zones and double-free checks are always on.
 * Set it once, early: slots freed or created while it was 0 carry no poison, so turning it on
 * later makes their next reuse report a false "write after free". */
extern int ax_heap_poison;

#endif
