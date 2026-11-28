/* SPDX-License-Identifier: GPL-3.0-only */
#ifdef AXV_SELFTEST
/* Suite arch_x86_64_spurious. UNVERIFIED. Owner: L04-W13.
 * Software-raises the LAPIC spurious vector (0xFF) and checks the kernel
 * returns without panic and without invoking an unrelated registered handler. */
#include "test_axv.h"
#include <ax/irq.h>

static volatile unsigned called;
static void probe(struct ax_regs *r, void *arg) { (void)r; (void)arg; called++; }

unsigned axv_test_spurious(void)
{
	struct axv_suite s;
	axv_begin(&s, "arch_x86_64_spurious");

	int v = ax_irq_alloc_vector();
	int reg = (v >= 32 && v <= 255 && v != 0xFF) &&
		  ax_irq_register((uint8_t)v, probe, 0) == 0;
	called = 0;
	__asm__ volatile("int $0xFF");		/* LAPIC spurious vector */
	axv_pass(&s, "spurious_vector_returns");	/* reaching here == no panic */
	axv_check(&s, "spurious_does_not_dispatch_other_handlers", !reg || called == 0);

	axv_end(&s);
	return s.fail;
}
#endif
