/* SPDX-License-Identifier: GPL-3.0-only */
/* Suite mm_kstack: ax_kstack_alloc/free on the real PMM and mapping layer.
 * Compiled only with -DAXV_SELFTEST=1. Owner: L04-W08. UNVERIFIED until run in QEMU.
 * W13: call axv_test_mm_kstack() from ax_mm_selftest() after paging init (ax_paging_init). */
#ifdef AXV_SELFTEST
#include <stddef.h>
#include <stdint.h>
#include <ax/pmm.h>
#include <ax/paging.h>
#include <ax/string.h>
#include "../arch/x86_64/test_axv.h"

unsigned axv_test_mm_kstack(void);

static int mapped(uint64_t va)
{
	uint64_t p;
	return ax_translate(ax_aspace_kernel(), va, &p, NULL) == 0;
}

unsigned axv_test_mm_kstack(void)
{
	struct axv_suite s;
	axv_begin(&s, "mm_kstack");
	struct ax_pmm_stats st0, st1;

	/* warm up so lazily created page-table pages do not count as leaks */
	void *w = ax_kstack_alloc(1);
	ax_kstack_free(w, 1);
	ax_pmm_get_stats(&st0);

	void *a = ax_kstack_alloc(4), *b = ax_kstack_alloc(2);
	axv_check(&s, "alloc_nonnull", a && b);
	if (!a || !b) { axv_end(&s); return s.fail; }
	uint64_t la = (uint64_t)(uintptr_t)a, lb = (uint64_t)(uintptr_t)b;

	axv_check(&s, "in_kstack_arena", la >= AX_KSTACK_BASE && la < AX_KSTACK_BASE + AX_KSTACK_SIZE);
	axv_check(&s, "guard_page_unmapped", !mapped(la - AX_PAGE_SIZE) && !mapped(lb - AX_PAGE_SIZE));
	int pages = 1;
	for (int i = 0; i < 4; i++) pages &= mapped(la + (uint64_t)i * AX_PAGE_SIZE);
	for (int i = 0; i < 2; i++) pages &= mapped(lb + (uint64_t)i * AX_PAGE_SIZE);
	axv_check(&s, "stack_pages_mapped", pages);
	axv_check(&s, "stacks_do_not_overlap",
		  la + 4 * AX_PAGE_SIZE <= lb - AX_PAGE_SIZE || lb + 2 * AX_PAGE_SIZE <= la - AX_PAGE_SIZE);

	/* the stack is real memory: write and read back every byte of both */
	volatile uint8_t *pa = a, *pb = b;
	int ok = 1;
	for (size_t i = 0; i < 4 * AX_PAGE_SIZE; i++) pa[i] = (uint8_t)(i * 31 + 7);
	for (size_t i = 0; i < 2 * AX_PAGE_SIZE; i++) pb[i] = (uint8_t)(i * 17 + 3);
	for (size_t i = 0; i < 4 * AX_PAGE_SIZE; i++) if (pa[i] != (uint8_t)(i * 31 + 7)) ok = 0;
	for (size_t i = 0; i < 2 * AX_PAGE_SIZE; i++) if (pb[i] != (uint8_t)(i * 17 + 3)) ok = 0;
	axv_check(&s, "stack_memory_rw", ok);

	/* still mapped after a space switch to a fresh space (kernel half is shared) */
	struct ax_aspace *cur = ax_aspace_current(), *tmp = ax_aspace_new();
	if (tmp) {
		ax_aspace_switch(tmp);
		axv_check(&s, "visible_in_other_space", pa[0] == 7 && pb[0] == 3);
		ax_aspace_switch(cur);
		ax_aspace_destroy(tmp);
	} else {
		axv_skip(&s, "visible_in_other_space");
	}

	ax_kstack_free(a, 4);
	ax_kstack_free(b, 2);
	axv_check(&s, "free_unmaps", !mapped(la) && !mapped(lb));
	ax_pmm_get_stats(&st1);
	axv_check(&s, "free_returns_frames", memcmp(st1.free_pages, st0.free_pages, sizeof st0.free_pages) == 0);

	/* 50 mixed cycles balance, and VA is reused */
	void *r1 = ax_kstack_alloc(3);
	ax_kstack_free(r1, 3);
	void *r2 = ax_kstack_alloc(3);
	axv_check(&s, "va_reused", r1 && r1 == r2);
	ax_kstack_free(r2, 3);
	for (int i = 0; i < 50; i++) {
		void *x = ax_kstack_alloc(1 + (size_t)(i % 4));
		if (!x) { axv_fail(&s, "cycles_balance"); goto done; }
		ax_kstack_free(x, 1 + (size_t)(i % 4));
	}
	ax_pmm_get_stats(&st1);
	axv_check(&s, "cycles_balance", memcmp(st1.free_pages, st0.free_pages, sizeof st0.free_pages) == 0);

	axv_check(&s, "zero_and_oversize_rejected", ax_kstack_alloc(0) == NULL && ax_kstack_alloc(65) == NULL);
done:
	axv_end(&s);
	return s.fail;
}
#endif
