/* SPDX-License-Identifier: GPL-3.0-only */
#ifdef AXV_SELFTEST
/* Harness entry for L04 T006 suites. UNVERIFIED. Owner: L04-W13.
 * L06's kernel entry (or W15's stub) calls ax_arch_selftest() after arch_init()
 * when built with CONFIG_AXV_SELFTEST=y (see test.mk). */
#include "test_axv.h"

unsigned ax_arch_selftest(void)
{
	unsigned f = 0;
	f += axv_test_exceptions();
	f += axv_test_fpu();
	f += axv_test_lapic();
	f += axv_test_ipi();
	f += axv_test_spurious();
	f += axv_test_timer();
	f += axv_test_delay();
	f += axv_test_ioapic();
	f += axv_test_ist();
	return f;
}
#endif
