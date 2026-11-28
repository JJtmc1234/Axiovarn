/* SPDX-License-Identifier: GPL-3.0-only */
#ifdef AXV_SELFTEST
/* Suite arch_x86_64_ioapic. UNVERIFIED. Owner: L04-W13.
 * Real IOAPIC route: GSI 4 (ISA IRQ4, COM1). Enabling the THR-empty interrupt
 * on the 16550 asserts the line immediately; the handler reads IIR to clear it. */
#include "test_axv.h"
#include <ax/irq.h>
#include <ax/time.h>

#define COM1 0x3F8
#define COM1_GSI 4

static volatile unsigned hits;

static void handler(struct ax_regs *r, void *arg)
{
	(void)r; (void)arg;
	hits++;
	outb(COM1 + 1, 0x00);	/* disable UART interrupts */
	(void)inb(COM1 + 2);	/* read IIR: clears THRE */
}

unsigned axv_test_ioapic(void)
{
	struct axv_suite s;
	axv_begin(&s, "arch_x86_64_ioapic");

	int v = ax_irq_alloc_vector();
	axv_check(&s, "alloc_vector", v >= 32 && v <= 255);
	if (v < 32 || v > 255) { axv_end(&s); return s.fail; }

	hits = 0;
	axv_check(&s, "register", ax_irq_register((uint8_t)v, handler, 0) == 0);
	axv_check(&s, "route", ax_ioapic_route(COM1_GSI, (uint8_t)v, 0) == 0);

	ax_sti();
	outb(COM1 + 4, 0x08);	/* MCR OUT2: gates UART IRQ to the line */
	outb(COM1 + 1, 0x02);	/* IER: THR empty */
	uint64_t c0 = ax_rdtsc();
	while (!hits && ax_rdtsc() - c0 < 4000000000ULL)
		;
	outb(COM1 + 1, 0x00);
	axv_check(&s, "irq_delivered_via_ioapic", hits >= 1);

	axv_end(&s);
	return s.fail;
}
#endif
