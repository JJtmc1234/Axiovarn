/* SPDX-License-Identifier: GPL-3.0-only */
/* Entry for the mm selftests. Owner: L04-W13. */
#ifdef AXV_SELFTEST
#include "test_mm.h"

unsigned ax_mm_selftest(void)
{
	unsigned f = 0;
	f += axv_test_mmio();
	f += axv_test_pmm();
	f += axv_test_heap();
	f += axv_test_map();
	f += axv_test_aspace();
	f += axv_test_copy();
	f += axv_test_kstack();
	f += axv_test_mm_copy();
	f += axv_test_mm_kstack();
	f += axv_test_pf();
	return f;
}
#endif
