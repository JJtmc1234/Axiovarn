/* SPDX-License-Identifier: GPL-3.0-only */
#ifdef AXV_SELFTEST
/* Suite arch_x86_64_exceptions. UNVERIFIED (not yet run in QEMU). Owner: L04-W13. */
#include "test_axv.h"

static volatile unsigned seen_vec = 0xFFFF, seen_count;

static int hook(struct ax_regs *r)
{
	seen_vec = (unsigned)r->vector;
	seen_count++;
	if (r->vector == 6)	/* #UD: skip the 2-byte ud2 (0F 0B) */
		r->rip += 2;
	return 1;
}

unsigned axv_test_exceptions(void)
{
	struct axv_suite s;
	axv_begin(&s, "arch_x86_64_exceptions");

	ax_exception_set_hook(3, hook);
	ax_exception_set_hook(6, hook);

	seen_vec = 0xFFFF; seen_count = 0;
	__asm__ volatile("int3");
	axv_check(&s, "int3_caught", seen_vec == 3 && seen_count == 1);

	seen_vec = 0xFFFF; seen_count = 0;
	__asm__ volatile("ud2");
	axv_check(&s, "ud2_caught", seen_vec == 6 && seen_count == 1);

	/* execution continued past both faults with sane state */
	seen_vec = 0xFFFF; seen_count = 0;
	__asm__ volatile("int3");
	axv_check(&s, "repeat_int3_caught", seen_vec == 3 && seen_count == 1);

	ax_exception_set_hook(3, (ax_exception_hook_fn)0);
	ax_exception_set_hook(6, (ax_exception_hook_fn)0);
	axv_end(&s);
	return s.fail;
}
#endif
