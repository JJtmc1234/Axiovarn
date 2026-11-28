/* SPDX-License-Identifier: GPL-3.0-only */
/* Suite mm_heap: kernel heap. Owner: L04-W13. */
#ifdef AXV_SELFTEST
#include "test_mm.h"
#include "../arch/x86_64/test_axv.h"
#include <ax/heap.h>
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

	axv_end(&s);
	return s.fail;
}
#endif
