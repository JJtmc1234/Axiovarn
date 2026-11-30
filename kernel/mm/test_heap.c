/* SPDX-License-Identifier: GPL-3.0-only */
/* Suite mm_heap: kernel heap. Owner: L04-W13. */
#ifdef AXV_SELFTEST
#include "test_mm.h"
#include "../arch/x86_64/test_axv.h"
#include <ax/heap.h>
#include <ax/pmm.h>
#include <ax/string.h>

unsigned axv_test_heap(void)
{
	struct axv_suite s;
	axv_begin(&s, "mm_heap");

	uint8_t *a = ax_kmalloc(100);
	axv_check(&s, "kmalloc_nonnull_aligned16", a != 0 && ((uintptr_t)a & 15) == 0);
	axv_check(&s, "kmalloc_zero_returns_null", ax_kmalloc(0) == 0);
	axv_check(&s, "kfree_null_ok", (ax_kfree(0), 1));

	uint8_t *z = ax_kzalloc(1000);
	int zok = z != 0;
	for (int i = 0; z && i < 1000; i++)
		zok &= z[i] == 0;
	axv_check(&s, "kzalloc_zeroed", zok);

	/* no overlap between live blocks */
	if (a && z) {
		memset(a, 0x11, 100);
		memset(z, 0x22, 1000);
		int ok = 1;
		for (int i = 0; i < 100; i++)
			ok &= a[i] == 0x11;
		axv_check(&s, "blocks_do_not_overlap", ok);
	} else {
		axv_fail(&s, "blocks_do_not_overlap");
	}

	/* realloc preserves contents and grows */
	uint8_t *r = ax_krealloc(a, 5000);
	int rok = r != 0;
	for (int i = 0; r && i < 100; i++)
		rok &= r[i] == 0x11;
	axv_check(&s, "krealloc_grow_preserves", rok);
	r = ax_krealloc(r, 10);
	rok = r != 0;
	for (int i = 0; r && i < 10; i++)
		rok &= r[i] == 0x11;
	axv_check(&s, "krealloc_shrink_preserves", rok);
	axv_check(&s, "krealloc_null_is_malloc", ({ void *q = ax_krealloc(0, 64); int ok = q != 0; ax_kfree(q); ok; }));
	ax_kfree(r);
	ax_kfree(z);

	/* large (page-sized and bigger) */
	uint8_t *big = ax_kmalloc(1 << 20);
	int bok = big != 0;
	if (big) {
		memset(big, 0x7E, 1 << 20);
		bok &= big[0] == 0x7E && big[(1 << 20) - 1] == 0x7E;
	}
	axv_check(&s, "kmalloc_1mib", bok);
	ax_kfree(big);

	/* many small allocs, all distinct, then freed */
	void *p[256];
	int dok = 1;
	for (int i = 0; i < 256; i++) {
		p[i] = ax_kmalloc(32 + i);
		dok &= p[i] != 0;
		if (p[i])
			memset(p[i], i, 32 + i);
	}
	for (int i = 0; i < 256; i++)
		for (int j = i + 1; j < 256; j++)
			dok &= p[i] != p[j];
	for (int i = 0; i < 256; i++) {
		const uint8_t *b = p[i];
		for (int k = 0; b && k < 32 + i; k++)
			dok &= b[k] == (uint8_t)i;
	}
	axv_check(&s, "256_allocs_distinct_intact", dok);
	for (int i = 0; i < 256; i++)
		ax_kfree(p[i]);

	/* aligned */
	void *al = ax_kmalloc_aligned(100, 256);
	axv_check(&s, "kmalloc_aligned_256", al != 0 && ((uintptr_t)al & 255) == 0);
	ax_kfree(al);

	/* out of memory (T005 failure path): take every order-0 page from the pmm, then the heap must return
	 * NULL for anything that needs a new page, leak nothing, keep old blocks intact, and recover after the
	 * pages are given back. Added by L04-W07; the chain of pages is linked through the pages themselves. */
	{
		uint8_t *keep = ax_kmalloc(100);
		if (keep)
			memset(keep, 0x5a, 100);
		struct ax_heap_stats h0, h1;
		uint64_t head = 0, n = 0;
		for (;;) {
			uint64_t pg = ax_page_alloc(0, 0);
			if (!pg)
				break;
			*(uint64_t *)ax_phys_to_virt(pg) = head;
			head = pg;
			n++;
		}
		axv_check(&s, "oom_pmm_drained", n > 0 && ax_page_alloc(0, 0) == 0);
		ax_heap_stats(&h0);
		axv_check(&s, "oom_large_alloc_null", ax_kmalloc(100000) == 0);
		axv_check(&s, "oom_page_alloc_null", ax_kzalloc(4096) == 0);
		axv_check(&s, "oom_aligned_large_null", ax_kmalloc_aligned(3000, 2048) == 0);
		void *grown = keep ? ax_krealloc(keep, 200000) : (void *)1;
		axv_check(&s, "oom_realloc_grow_null", grown == 0);
		int intact = keep != 0;
		for (int i = 0; keep && i < 100; i++)
			if (keep[i] != 0x5a)
				intact = 0;
		axv_check(&s, "oom_realloc_failure_keeps_old_block", intact);
		ax_heap_stats(&h1);
		axv_check(&s, "oom_failures_leak_no_pages", h1.pages_from_pmm == h0.pages_from_pmm);
		axv_check(&s, "oom_failures_leak_no_bytes", h1.bytes_in_use == h0.bytes_in_use);
		/* small allocations may be served from existing slab pages or fail: either is fine, never a crash,
		 * and what we got must be usable and freeable */
		void *sm[64];
		int got = 0, usable = 1;
		for (int i = 0; i < 64; i++) {
			sm[i] = ax_kmalloc(40 + (i % 5) * 300);
			if (sm[i]) {
				memset(sm[i], 0x33, 40);
				got++;
			}
		}
		for (int i = 0; i < 64; i++)
			if (sm[i]) {
				if (((uint8_t *)sm[i])[39] != 0x33)
					usable = 0;
				ax_kfree(sm[i]);
			}
		axv_puts("heap oom: small allocs served while pmm drained: ");
		axv_putu((unsigned long)got);
		axv_puts("/64, pages drained: ");
		axv_putu((unsigned long)n);
		axv_puts("\n");
		axv_check(&s, "oom_small_allocs_usable_or_null", usable);
		while (head) {
			uint64_t nx = *(uint64_t *)ax_phys_to_virt(head);
			ax_page_free(head, 0);
			head = nx;
		}
		void *big = ax_kmalloc(100000);
		axv_check(&s, "oom_recovers_large_alloc", big != 0);
		ax_kfree(big);
		void *again = ax_kmalloc(100);
		axv_check(&s, "oom_recovers_small_alloc", again != 0);
		ax_kfree(again);
		ax_kfree(keep);
	}

	axv_end(&s);
	return s.fail;
}
#endif
