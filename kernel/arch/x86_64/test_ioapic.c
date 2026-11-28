/* SPDX-License-Identifier: GPL-3.0-only */
#ifdef AXV_SELFTEST
/* Suite arch_x86_64_ioapic. UNVERIFIED. Owner: L04-W13.
 * Real IOAPIC route: GSI 4 (ISA IRQ4, COM1). Enabling the THR-empty interrupt
 * on the 16550 asserts the line immediately; the handler reads IIR to clear it. */
#include "test_axv.h"
#include <ax/irq.h>
#include <ax/ioapic.h>
#include <ax/time.h>
#include "../../acpi/acpi_tables.h"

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

	/* ax_ioapic_has_override on the real MADT. The ACPI SCI is the u16 at offset 46 of the FACP (FADT). */
	{
		const uint8_t *fadt = ax_acpi_find_table("FACP", 0);
		unsigned sci = 0xFFFF;
		if (fadt && ax_acpi_table_len(fadt) >= 48)
			sci = fadt[46] | ((unsigned)fadt[47] << 8);
		if (fadt)
			ax_acpi_put_table(fadt);
		axv_puts("ioapic: FADT SCI GSI="); axv_putu(sci);
		axv_puts(" has_override[gsi 0..15]=");
		for (unsigned g = 0; g < 16; g++)
			axv_putc(ax_ioapic_has_override(g) ? '1' : '0');
		axv_puts(" isa->gsi:");
		for (unsigned i = 0; i < 16; i++) {
			unsigned g = ax_ioapic_isa_to_gsi((uint8_t)i);
			if (g != i) { axv_putc(' '); axv_putu(i); axv_puts("->"); axv_putu(g); }
		}
		axv_puts("\n");
		axv_check(&s, "fadt_sci_found", sci < 0xFFFF);
		axv_check(&s, "has_override_true_for_sci_gsi", sci < 0xFFFF && ax_ioapic_has_override(sci) == 1);
		axv_check(&s, "has_override_true_for_pit_gsi", ax_ioapic_isa_to_gsi(0) != 0 && ax_ioapic_has_override(ax_ioapic_isa_to_gsi(0)) == 1);
		axv_check(&s, "has_override_false_for_com1_gsi4", ax_ioapic_has_override(COM1_GSI) == 0);
	}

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
