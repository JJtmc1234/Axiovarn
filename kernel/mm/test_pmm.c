/* SPDX-License-Identifier: GPL-3.0-only */
/* Suite mm_pmm: physical page allocator. Owner: L04-W13. */
#ifdef AXV_SELFTEST
#include "test_mm.h"
#include "../arch/x86_64/test_axv.h"
#include <ax/pmm.h>
#include <ax/string.h>

static uint64_t free_total(void)
{
	struct ax_pmm_stats st;
	uint64_t t = 0;
	ax_pmm_get_stats(&st);
	for (int i = 0; i < AX_ZONE_COUNT; i++)
		t += st.free_pages[i];
	return t;
}

static int all_zero(const void *p, size_t n)
{
	const volatile uint8_t *b = p;
	for (size_t i = 0; i < n; i++)
		if (b[i])
			return 0;
	return 1;
}

unsigned axv_test_pmm(void)
{
	struct axv_suite s;
	axv_begin(&s, "mm_pmm");

	uint64_t f0 = free_total();
	axv_check(&s, "has_free_pages", f0 > 1000);

	uint64_t a = ax_page_alloc(0, 0);
	axv_check(&s, "alloc_nonzero_aligned", a != 0 && (a & 0xFFF) == 0);
	axv_check(&s, "accounting_alloc", free_total() == f0 - 1);
	ax_page_free(a, 0);
	axv_check(&s, "accounting_free_restores", free_total() == f0);

	/* distinct frames */
	uint64_t b1 = ax_page_alloc(0, 0), b2 = ax_page_alloc(0, 0);
	axv_check(&s, "distinct_frames", b1 && b2 && b1 != b2);
	ax_page_free(b1, 0);
	ax_page_free(b2, 0);

	/* natural alignment of higher orders */
	uint64_t o3 = ax_page_alloc(3, 0);
	axv_check(&s, "order3_aligned_32k", o3 != 0 && (o3 & (8 * 4096 - 1)) == 0);
	axv_check(&s, "order3_accounting", free_total() == f0 - 8);
	ax_page_free(o3, 3);

	/* zero flag: dirty a page, free it, get zeroed pages back */
	uint64_t d = ax_page_alloc(0, 0);
	if (d) {
		memset(ax_phys_to_virt(d), 0xAA, 4096);
		ax_page_free(d, 0);
	}
	uint64_t z = ax_page_alloc(0, AX_ALLOC_ZERO);
	axv_check(&s, "zero_flag_zeroes", z != 0 && all_zero(ax_phys_to_virt(z), 4096));
	ax_page_free(z, 0);
	uint64_t z3 = ax_page_alloc(2, AX_ALLOC_ZERO);
	if (z3) {
		memset(ax_phys_to_virt(z3), 0x55, 4 * 4096);
		ax_page_free(z3, 2);
	}
	z3 = ax_page_alloc(2, AX_ALLOC_ZERO);
	axv_check(&s, "zero_flag_order2", z3 != 0 && all_zero(ax_phys_to_virt(z3), 4 * 4096));
	if (z3)
		ax_page_free(z3, 2);

	/* zones */
	uint64_t dm = ax_page_alloc(0, AX_ALLOC_DMA32);
	axv_check(&s, "dma32_below_4g", dm != 0 && dm < (1ull << 32));
	if (dm)
		ax_page_free(dm, 0);
	uint64_t lo = ax_page_alloc(0, AX_ALLOC_LOW1M);
	axv_check(&s, "low1m_below_1m", lo != 0 && lo < (1ull << 20));
	if (lo)
		ax_page_free(lo, 0);

	/* bad frees are rejected and counted, not accepted */
	uint64_t bf0 = ax_pmm_bad_frees();
	uint64_t g = ax_page_alloc(0, 0);
	ax_page_free(g, 0);
	ax_page_free(g, 0);			/* double free */
	axv_check(&s, "double_free_rejected", ax_pmm_bad_frees() == bf0 + 1 && free_total() == f0);
	ax_page_free(0x123, 0);		/* unaligned */
	axv_check(&s, "unaligned_free_rejected", ax_pmm_bad_frees() == bf0 + 2 && free_total() == f0);

	axv_check(&s, "order_too_big_fails", ax_page_alloc(AX_PMM_ORDER_MAX + 1, 0) == 0);

	/* exhaustion: allocate every order-0 page (singly linked through the pages), then free */
	uint64_t head = 0, n = 0;
	for (;;) {
		uint64_t p = ax_page_alloc(0, 0);
		if (!p)
			break;
		*(uint64_t *)ax_phys_to_virt(p) = head;
		head = p;
		n++;
	}
	axv_check(&s, "exhaustion_returns_zero", n > 0 && ax_page_alloc(0, 0) == 0);
	axv_check(&s, "exhaustion_took_all_free", n >= f0 - 600 && free_total() <= 600);
	while (head) {
		uint64_t nx = *(uint64_t *)ax_phys_to_virt(head);
		ax_page_free(head, 0);
		head = nx;
	}
	axv_check(&s, "exhaustion_free_restores", free_total() == f0);
	axv_check(&s, "alloc_works_after_exhaustion", ({ uint64_t q = ax_page_alloc(0, 0); int ok = q != 0; if (q) ax_page_free(q, 0); ok; }));

	axv_end(&s);
	return s.fail;
}
#endif
