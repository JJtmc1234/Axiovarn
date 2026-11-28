/* SPDX-License-Identifier: GPL-3.0-only */
/* Suite mm_kstack: kernel stack with guard page; guard fault caught via W03's hook (vector 14).
 * Owner: L04-W13. */
#ifdef AXV_SELFTEST
#include "test_mm.h"
#include "../arch/x86_64/test_axv.h"
#include <ax/paging.h>
#include <ax/exception.h>
#include <ax/string.h>

static volatile uint64_t pf_addr, pf_err, pf_count;

static int pf_hook(struct ax_regs *r)
{
	uint64_t cr2;
	__asm__ volatile("mov %%cr2, %0" : "=r"(cr2));
	pf_addr = cr2;
	pf_err = r->error_code;
	pf_count++;
	r->rip += 3;			/* skip the 3-byte `movb $0, (%rax)` below */
	return 1;
}

unsigned axv_test_kstack(void)
{
	struct axv_suite s;
	axv_begin(&s, "mm_kstack_guard");

	uint8_t *st = ax_kstack_alloc(4);
	axv_check(&s, "alloc_nonnull_aligned", st != 0 && ((uintptr_t)st & 0xFFF) == 0);
	if (!st) {
		axv_end(&s);
		return s.fail;
	}
	axv_check(&s, "in_kstack_arena", (uint64_t)(uintptr_t)st >= AX_KSTACK_BASE &&
		  (uint64_t)(uintptr_t)st + 4 * 4096 <= AX_KSTACK_BASE + AX_KSTACK_SIZE);

	/* every usable byte is writable and holds data */
	memset(st, 0x5A, 4 * 4096);
	int ok = 1;
	for (int i = 0; i < 4 * 4096; i += 97)
		ok &= st[i] == 0x5A;
	axv_check(&s, "usable_pages_rw", ok);

	uint64_t guard = (uint64_t)(uintptr_t)st - 4096, ph = 0;
	axv_check(&s, "guard_page_unmapped", ax_translate(ax_aspace_kernel(), guard, &ph, 0) == -2);
	axv_check(&s, "page_above_top_unmapped", ax_translate(ax_aspace_kernel(), (uint64_t)(uintptr_t)st + 4 * 4096, &ph, 0) == -2);

	/* overflow touches the guard: must fault (not corrupt), and the fault is reported at the guard */
	pf_count = 0;
	axv_check(&s, "set_pf_hook", ax_exception_set_hook(14, pf_hook) == 0);
	__asm__ volatile("movb $0, (%0)" :: "a"(guard) : "memory");
	axv_check(&s, "guard_write_faults", pf_count == 1);
	axv_check(&s, "fault_addr_is_guard", pf_addr == guard);
	axv_check(&s, "fault_not_present_write", (pf_err & 1) == 0 && (pf_err & 2) == 2);
	ax_exception_set_hook(14, (ax_exception_hook_fn)0);

	/* two stacks do not share guard/usable pages */
	uint8_t *st2 = ax_kstack_alloc(2);
	axv_check(&s, "second_stack_distinct", st2 != 0 && (st2 + 2 * 4096 <= st - 4096 || st2 >= st + 4 * 4096 + 4096 - 4096));
	if (st2)
		ax_kstack_free(st2, 2);

	ax_kstack_free(st, 4);
	axv_check(&s, "free_unmaps_stack", ax_translate(ax_aspace_kernel(), (uint64_t)(uintptr_t)st, &ph, 0) == -2);

	axv_end(&s);
	return s.fail;
}
#endif
